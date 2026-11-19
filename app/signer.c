/*
 * TapKey's signer (M5): ECDSA P-256 over a digest the host computed, keys in
 * the EEPROM's key slots wrapped with the agent's share, nonces precomputed
 * in RAM, every signature approved by a tap (PLAN.md, D9-D11, D16, D19).
 *
 * Nonces. The slow half of a signature, R = k*G, depends on neither the key
 * nor the message: it is done ahead, while the board is idle, and kept as
 * the tuple (1/k mod n, r = R.x mod n). At the request only the cheap half
 * is left, s = (1/k)(e + r*d) mod n, and the tuple is wiped: no k signs
 * twice, and a power cut loses them all rather than reusing one. R = k*G is
 * the comb (../microecc) driven a column at a time from the loop, so the
 * board goes on answering USB and watching the pad while it works (D11).
 * k, the comb's random Z and the inversion's blinding come from the pool
 * (rng.c) and only from it: until it is seeded, nothing.
 *
 * Keys. Slot i holds d XOR a keystream drawn from the Ascon permutation
 * keyed by the agent's share, the slot and a counter bumped at every keygen
 * (so no two keys see the same stream); TK_OWN holds an 8-byte check of the
 * share and the counters. A board with no key takes the first share it is
 * given and keeps its check; after that only that share unlocks the slots,
 * and a wrong one is refused. Unlocked, d and its public key live in RAM
 * until the board is unplugged. Without the share an EEPROM dump is noise;
 * an app update wipes the slots anyway (the core, D9).
 *
 * Requests. A request names a slot and carries the digest; the board beeps
 * and waits for a tapped code whose macro says {sign N} (that slot) or
 * {refuse}, for SIGNER_TIMEOUT_MS at most. Only one at a time.
 */
#include <string.h>
#include <avr/eeprom.h>

#include "layout.h"
#include "ecc/uECC.h"
#include "ecc/uECC_vli.h"
#include "rng.h"
#include "signer.h"

#define W       32                      /* bytes: AVR words are bytes */
#define SLOTS   TK_KEY_SLOTS

#define SLOT_ADDR(i)    ((uint8_t *)(TK_KEY_ADDR + W * (i)))
#define CHECK_ADDR      ((uint8_t *)(TK_OWN + 0))       /* 8: the share's check */
#define COUNT_ADDR(i)   ((uint8_t *)(TK_OWN + 8 + 4 * (i)))  /* 4 each */
#define CHECK_LEN       8

void ascon_permute(uint8_t *state, uint8_t rounds);     /* ascon_permute.S */
extern uint16_t millis(void);                           /* hidusb.c */

/* ---- the tuples ------------------------------------------------------ */

static uint8_t     tup_n;
static uECC_word_t tup_kinv[SIGNER_TUPLES][W], tup_r[SIGNER_TUPLES][W];

/* ---- the keys -------------------------------------------------------- */

static uint8_t     share[W], have_share;
static uECC_word_t key_d[SLOTS][W];     /* native order */
static uint8_t     key_pub[SLOTS][2 * W];       /* x || y, big-endian */
static uint8_t     key_ready;           /* slots with d and pub in RAM */
static uint8_t     want_pub;            /* slots whose pub is to be computed */
static uint8_t     want_new = 0xFF;     /* a slot to make a key for */

/* ---- the job on the comb --------------------------------------------- */

enum { IDLE, TUPLE, PUB, NEW };
static uint8_t        job, job_slot;
static uECC_CombState comb;
static uECC_word_t    job_k[W], job_b[W];       /* k (or d), the blinding */
static uint16_t       job_t, last_ms;

/* ---- the request ----------------------------------------------------- */

static uint8_t  req_state = SIGNER_NONE, req_id, req_slot;
#define ACTIVE(st)      ((st) >= SIGNER_PENDING)        /* pending or approved */
static uint8_t  req_digest[W], req_sig[2 * W];
static uint16_t req_t;

/* ===================================================================== */

/* The Ascon permutation as a sponge, as the pool uses it: what goes in,
   then n bytes out. Domain-separated by its first byte. */
static void kdf(uint8_t *out, uint8_t n, uint8_t domain, uint8_t slot,
                const uint8_t *count)
{
    uint8_t s[40], pos = 0;
    const uint8_t *parts[2] = { share, count };
    const uint8_t  lens[2]  = { W, count ? 4 : 0 };

    memset(s, 0, sizeof s);
    s[0] = 'T'; s[1] = 'K'; s[2] = domain; s[3] = slot; s[4] = 1;  /* v1 */
    ascon_permute(s, 12);
    for (uint8_t p = 0; p < 2; p++)
        for (uint8_t i = 0; i < lens[p]; i++) {
            s[pos] ^= parts[p][i];
            if (++pos == 8) {
                ascon_permute(s, 12);
                pos = 0;
            }
        }
    s[pos] ^= 0x80;                     /* the padding */
    s[39] ^= 1;                         /* and the switch to squeezing */
    while (n) {
        ascon_permute(s, 12);
        for (uint8_t i = 0; i < 8 && n; i++, n--)
            *out++ = s[i];
    }
    memset(s, 0, sizeof s);
}

#define KDF_CHECK       'C'
#define KDF_WRAP        'W'

static uint8_t slot_stored(uint8_t i)
{
    for (uint8_t j = 0; j < W; j++)
        if (eeprom_read_byte(SLOT_ADDR(i) + j) != 0xFF)
            return 1;
    return 0;                           /* erased, or wiped by an update */
}

/* d <-> what slot i holds, under its counter */
static void wrap(uint8_t i, uint8_t *d)
{
    uint8_t ks[W], count[4];

    eeprom_read_block(count, COUNT_ADDR(i), 4);
    kdf(ks, W, KDF_WRAP, i, count);
    for (uint8_t j = 0; j < W; j++)
        d[j] ^= ks[j];
    memset(ks, 0, sizeof ks);
}

static int rng_fn(uint8_t *dest, unsigned size)
{
    return rng_get(dest, size);
}

/* A uniform integer in [1, n-1]: rejection, as micro-ecc's own does. */
static uint8_t random_n(uECC_word_t *x)
{
    const uECC_word_t *n = uECC_curve_n(uECC_secp256r1());

    for (uint8_t tries = 0; tries < 64; tries++) {
        if (!rng_get(x, W))
            return 0;
        if (!uECC_vli_isZero(x, W) && uECC_vli_cmp(n, x, W) == 1)
            return 1;
    }
    return 0;
}

/* ===================================================================== */
/* The comb's jobs                                                       */
/* ===================================================================== */

/* k (a new random one, or slot's d) and a random Z for the comb, b to blind
   the inversion */
static uint8_t job_start(uint8_t what, uint8_t slot)
{
    uECC_word_t lambda[W];              /* < n < p: a valid Z */
    uint8_t ok;

    if (what == PUB)
        memcpy(job_k, key_d[slot], W);
    ok = (what == PUB || random_n(job_k)) && random_n(job_b) && random_n(lambda)
         && uECC_comb_start(&comb, job_k, lambda);
    memset(lambda, 0, sizeof lambda);
    if (!ok) {
        memset(job_k, 0, sizeof job_k);
        return 0;
    }
    job = what;
    job_slot = slot;
    job_t = millis();
    return 1;
}

static void job_drop(void)
{
    if (job != IDLE)
        uECC_comb_finish(&comb, 0);     /* steps left: only wipes */
    memset(job_k, 0, sizeof job_k);
    memset(job_b, 0, sizeof job_b);
    job = IDLE;
}

/* A new key into slot i: its counter bumped, d wrapped and stored */
static void store_new(uint8_t i)
{
    uint8_t count[4], d[W];

    eeprom_read_block(count, COUNT_ADDR(i), 4);
    for (uint8_t j = 0; j < 4 && !++count[j]; j++)
        ;
    eeprom_update_block(count, COUNT_ADDR(i), 4);
    uECC_vli_nativeToBytes(d, W, key_d[i]);     /* stored big-endian */
    wrap(i, d);
    eeprom_update_block(d, SLOT_ADDR(i), W);
    memset(d, 0, sizeof d);
}

/* The comb done: R = k*G, native x || y */
static void job_finish(void)
{
    const uECC_word_t *n = uECC_curve_n(uECC_secp256r1());
    uint8_t R[2 * W];

    if (uECC_comb_finish(&comb, R)) {
        if (job == TUPLE) {
            uECC_word_t *r = tup_r[tup_n], *kinv = tup_kinv[tup_n];
            memcpy(r, R, W);                    /* R.x */
            if (uECC_vli_cmp(n, r, W) != 1)
                uECC_vli_sub(r, r, n, W);       /* < 2n: once is enough */
            if (!uECC_vli_isZero(r, W)) {
                uECC_vli_modMult(kinv, job_k, job_b, n, W);     /* 1/(k*b), */
                uECC_vli_modInv(kinv, kinv, n, W);
                uECC_vli_modMult(kinv, kinv, job_b, n, W);      /* times b */
                tup_n++;
            }
        } else {
            uint8_t i = job_slot;
            if (job == NEW) {
                memcpy(key_d[i], job_k, W);
                store_new(i);
            }
            uECC_vli_nativeToBytes(key_pub[i], W, R);
            uECC_vli_nativeToBytes(key_pub[i] + W, W, R + W);
            key_ready |= 1 << i;
        }
    }
    last_ms = millis() - job_t;
    memset(R, 0, sizeof R);
    memset(job_k, 0, sizeof job_k);
    memset(job_b, 0, sizeof job_b);
    job = IDLE;
}

/* ===================================================================== */
/* Signing                                                               */
/* ===================================================================== */

/* r || s for the request's digest, from the newest tuple */
static uint8_t sign_now(void)
{
    const uECC_word_t *n = uECC_curve_n(uECC_secp256r1());
    uECC_word_t e[W], s[W];
    uint8_t i = --tup_n;
    uECC_word_t *r = tup_r[i], *kinv = tup_kinv[i];

    uECC_vli_bytesToNative(e, req_digest, W);   /* bits2int: 256 bits as is */
    if (uECC_vli_cmp(n, e, W) != 1)
        uECC_vli_sub(e, e, n, W);
    uECC_vli_modMult(s, r, key_d[req_slot], n, W);      /* r*d */
    uECC_vli_modAdd(s, s, e, n, W);                     /* + e */
    uECC_vli_modMult(s, s, kinv, n, W);                 /* / k */
    uint8_t ok = !uECC_vli_isZero(s, W);
    if (ok) {
        uECC_vli_nativeToBytes(req_sig, W, r);
        uECC_vli_nativeToBytes(req_sig + W, W, s);
    }
    memset(kinv, 0, W);                         /* never again */
    memset(r, 0, W);
    memset(e, 0, sizeof e);
    memset(s, 0, sizeof s);
    return ok;
}

static void req_end(uint8_t st)
{
    req_state = st;
    memset(req_digest, 0, sizeof req_digest);
}

/* ===================================================================== */
/* The interface                                                         */
/* ===================================================================== */

void signer_begin(void)
{
    uECC_set_rng(rng_fn);
}

/* From the loop: the request's clock and its signature, then a column of
   the comb (~13 ms), or, between jobs, the next job: a new key, a public
   key, a tuple while there's room. */
void signer_poll(void)
{
    if (req_state == SIGNER_PENDING
        && (uint16_t)(millis() - req_t) >= SIGNER_TIMEOUT_MS)
        req_end(SIGNER_TIMEOUT);
    if (req_state == SIGNER_APPROVED && tup_n)
        req_end(sign_now() ? SIGNER_OK : SIGNER_ERROR);

    if (job != IDLE) {
        if (!uECC_comb_step(&comb))
            job_finish();
        return;
    }
    if (!rng_ready())
        return;
    if (want_new < SLOTS) {
        uint8_t i = want_new;
        want_new = 0xFF;
        job_start(NEW, i);
    } else if (want_pub) {
        uint8_t i = want_pub & 1 ? 0 : 1;
        want_pub &= ~(1 << i);
        job_start(PUB, i);
    } else if (tup_n < SIGNER_TUPLES) {
        job_start(TUPLE, 0);
    }
}

/* SHARE: the agent's 32 bytes. Refused (0) if the board is bound to
   another; else the stored slots unwrap and their public keys follow. */
uint8_t signer_share(const uint8_t *s)
{
    uint8_t check[CHECK_LEN], stored = 0, ok = 1;

    for (uint8_t i = 0; i < SLOTS; i++)
        if (slot_stored(i))
            stored |= 1 << i;
    memcpy(share, s, W);
    kdf(check, CHECK_LEN, KDF_CHECK, 0, 0);
    if (!stored) {
        eeprom_update_block(check, CHECK_ADDR, CHECK_LEN);      /* bound now */
    } else {
        uint8_t diff = 0;
        for (uint8_t j = 0; j < CHECK_LEN; j++)
            diff |= check[j] ^ eeprom_read_byte(CHECK_ADDR + j);
        ok = !diff;
    }
    memset(check, 0, sizeof check);
    if (!ok) {
        memset(share, 0, sizeof share);
        return 0;
    }
    if (have_share)
        return 1;                       /* the same again: nothing to do */
    have_share = 1;
    for (uint8_t i = 0; i < SLOTS; i++) {
        if (!(stored & (1 << i)))
            continue;
        uint8_t d[W];
        eeprom_read_block(d, SLOT_ADDR(i), W);
        wrap(i, d);
        uECC_vli_bytesToNative(key_d[i], d, W);
        memset(d, 0, sizeof d);
        want_pub |= 1 << i;
    }
    return 1;
}

/* KEYGEN: a new key for slot i, made over the next polls; the old one gone
   now. Needs the share (and the caller, both gates). */
uint8_t signer_keygen(uint8_t i)
{
    if (i >= SLOTS || !have_share)
        return 0;
    if (job != IDLE && job_slot == i && job != TUPLE)
        job_drop();
    if (ACTIVE(req_state) && req_slot == i)
        req_end(SIGNER_ERROR);
    key_ready &= ~(1 << i);
    want_pub &= ~(1 << i);
    memset(key_d[i], 0, W);
    memset(key_pub[i], 0, 2 * W);
    want_new = i;
    return 1;
}

uint8_t signer_public(uint8_t i, uint8_t pub[64])
{
    if (i >= SLOTS || !(key_ready & (1 << i)))
        return 0;
    memcpy(pub, key_pub[i], 2 * W);
    return 1;
}

/* A request: slot, the host's id for it, the digest. SIGNER_PENDING if
   taken; else why not. */
uint8_t signer_request(uint8_t slot, uint8_t id, const uint8_t *digest)
{
    if (ACTIVE(req_state))
        return SIGNER_BUSY;
    if (slot >= SLOTS || !(key_ready & (1 << slot)))
        return SIGNER_LOCKED;
    req_id = id;
    req_slot = slot;
    memcpy(req_digest, digest, W);
    memset(req_sig, 0, sizeof req_sig);
    req_t = millis();
    req_state = SIGNER_PENDING;
    return SIGNER_PENDING;
}

/* Where request id stands: its state, and r || s when SIGNER_OK. A result
   is given until the next request. */
uint8_t signer_result(uint8_t id, uint8_t sig[64])
{
    if (id != req_id || req_state == SIGNER_NONE)
        return SIGNER_ERROR;
    if (req_state == SIGNER_OK)
        memcpy(sig, req_sig, sizeof req_sig);
    return req_state;
}

void signer_cancel(uint8_t id)
{
    if (id == req_id && ACTIVE(req_state))
        req_end(SIGNER_CANCELLED);
}

/* From the macros: {sign N} approves a request for slot N, {refuse} turns
   down any; 0 if there was none to act on (and the macro stops there). */
uint8_t signer_approve(uint8_t slot)
{
    if (req_state != SIGNER_PENDING || slot != req_slot)
        return 0;
    req_state = SIGNER_APPROVED;
    return 1;
}

uint8_t signer_refuse(void)
{
    if (req_state != SIGNER_PENDING)
        return 0;
    req_end(SIGNER_DENIED);
    return 1;
}

uint8_t  signer_pending(void)   { return req_state == SIGNER_PENDING; }
uint8_t  signer_tuples(void)    { return tup_n; }
uint8_t  signer_ready(void)     { return key_ready; }
uint8_t  signer_has_share(void) { return have_share; }
uint16_t signer_last_ms(void)   { return last_ms; }

uint8_t signer_stored(void)
{
    uint8_t m = 0;
    for (uint8_t i = 0; i < SLOTS; i++)
        if (slot_stored(i))
            m |= 1 << i;
    return m;
}
