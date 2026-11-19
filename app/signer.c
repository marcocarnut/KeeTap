/*
 * TapKey's signer (M5): ECDSA P-256 over a digest the host computed, with
 * nonces precomputed in RAM (PLAN.md, D10).
 *
 * The slow half of a signature, R = k*G, does not depend on the key or the
 * message: it is done ahead, while the board is idle, and kept as the tuple
 * (1/k mod n, r = R.x mod n). At the request only the cheap half is left:
 *
 *      s = (1/k) * (e + r*d) mod n
 *
 * a few modular multiplications, milliseconds. A tuple is wiped when it is
 * used, so no k ever signs twice.
 *
 * k comes from the pool (rng.c) and only from it: until the pool is seeded
 * there are no tuples, no keys, no signatures. 1/k is computed blinded, as
 * micro-ecc's own uECC_sign() does, so modInv's timing tells nothing of k.
 *
 * R = k*G is the comb (../microecc), driven a column at a time from the
 * loop, so the board goes on answering USB and watching the pad while it
 * works (D11).
 *
 * For now the key is held in RAM only and the verbs that drive this exist
 * only in SIGNER_LAB builds (hidusb.c): the key slots, the wrapping with the
 * agent's share, the protocol and {sign}/{refuse} come next.
 */
#include <string.h>

#include "ecc/uECC.h"
#include "ecc/uECC_vli.h"
#include "rng.h"
#include "signer.h"

#define W       32                      /* bytes: AVR words are bytes */

extern uint16_t millis(void);           /* hidusb.c */

static uint8_t     tup_n;               /* tuples ready */
static uECC_word_t tup_kinv[SIGNER_TUPLES][W], tup_r[SIGNER_TUPLES][W];
static uECC_word_t key_d[W];            /* native order */
static uint8_t     key_pub[2 * W];      /* x || y, big-endian */
static uint8_t     key_ok, key_wanted;

/* The job in progress, a column of the comb at each signer_poll() */
enum { IDLE, TUPLE, KEY };
static uint8_t        job;
static uECC_CombState comb;
static uECC_word_t    job_k[W], job_b[W];       /* k (or d), the blinding */
static uint16_t       job_t, last_ms;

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

/* k (or d) and a random Z for the comb, b to blind the inversion */
static uint8_t job_start(uint8_t what)
{
    uECC_word_t lambda[W];              /* < n < p: a valid Z */
    uint8_t ok = random_n(job_k) && random_n(job_b) && random_n(lambda)
              && uECC_comb_start(&comb, job_k, lambda);
    memset(lambda, 0, sizeof lambda);
    if (!ok)
        return 0;
    job = what;
    job_t = millis();
    return 1;
}

/* The comb done: R = k*G, native x || y */
static void job_finish(void)
{
    const uECC_word_t *n = uECC_curve_n(uECC_secp256r1());
    uint8_t R[2 * W];

    if (uECC_comb_finish(&comb, R)) {
        if (job == KEY) {
            memcpy(key_d, job_k, W);
            uECC_vli_nativeToBytes(key_pub, W, R);
            uECC_vli_nativeToBytes(key_pub + W, W, R + W);
            key_ok = 1;
        } else {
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
        }
    }
    last_ms = millis() - job_t;
    memset(R, 0, sizeof R);
    memset(job_k, 0, sizeof job_k);
    memset(job_b, 0, sizeof job_b);
    job = IDLE;
}

void signer_begin(void)
{
    uECC_set_rng(rng_fn);
}

/* From the loop: a column of the comb (about 13 ms), so USB and the pad
   go on being served; between jobs, a keygen asked for, else a tuple while
   there's room. */
void signer_poll(void)
{
    if (job != IDLE) {
        if (!uECC_comb_step(&comb))
            job_finish();
        return;
    }
    if (!rng_ready())
        return;
    if (key_wanted) {
        key_wanted = 0;
        job_start(KEY);
    } else if (tup_n < SIGNER_TUPLES) {
        job_start(TUPLE);
    }
}

/* A new key, made over the next polls; the old one gone now. A tuple in
   progress is dropped: the key's job takes the comb. */
void signer_keygen(void)
{
    if (job != IDLE)
        uECC_comb_finish(&comb, 0);     /* not ok (steps left): only wipes */
    job = IDLE;
    key_ok = 0;
    memset(key_d, 0, sizeof key_d);
    memset(key_pub, 0, sizeof key_pub);
    key_wanted = 1;
}

uint8_t signer_public(uint8_t pub[64])
{
    if (!key_ok)
        return 0;
    memcpy(pub, key_pub, sizeof key_pub);
    return 1;
}

/* r || s, big-endian, for the 32-byte digest: from the newest tuple. */
uint8_t signer_sign(const uint8_t digest[32], uint8_t sig[64])
{
    const uECC_word_t *n = uECC_curve_n(uECC_secp256r1());
    uECC_word_t e[W], s[W];

    if (!key_ok || !tup_n)
        return 0;
    uint8_t i = --tup_n;
    uECC_word_t *r = tup_r[i], *kinv = tup_kinv[i];

    uECC_vli_bytesToNative(e, digest, W);       /* bits2int: 256 bits as is */
    if (uECC_vli_cmp(n, e, W) != 1)
        uECC_vli_sub(e, e, n, W);
    uECC_vli_modMult(s, r, key_d, n, W);        /* r*d */
    uECC_vli_modAdd(s, s, e, n, W);             /* + e */
    uECC_vli_modMult(s, s, kinv, n, W);         /* / k */
    uint8_t ok = !uECC_vli_isZero(s, W);
    if (ok) {
        uECC_vli_nativeToBytes(sig, W, r);
        uECC_vli_nativeToBytes(sig + W, W, s);
    }
    memset(kinv, 0, W);                         /* never again */
    memset(r, 0, W);
    memset(e, 0, sizeof e);
    memset(s, 0, sizeof s);
    return ok;
}

uint8_t  signer_tuples(void)  { return tup_n; }
uint8_t  signer_has_key(void) { return key_ok; }
uint16_t signer_last_ms(void) { return last_ms; }
