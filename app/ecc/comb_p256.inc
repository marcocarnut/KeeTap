/* Fixed-base signed comb for k*G on secp256r1 (w = 4 teeth, d = 64 columns, 8-point table).
 * Odd-digit recoding as in mbedTLS's ecp_comb_recode_core; k even is handled as (n - k) with the
 * result negated. Every step is a Jacobian doubling (a = -3) + mixed addition; table lookups
 * scan all 8 entries with masks. Exact model: comb/comb_model.py. If a mixed addition hits the
 * (negligible-probability) exceptional case H == 0, comb_mult_G returns 0 and the caller falls
 * back to the generic ladder. */
#if uECC_P256_COMB && (uECC_WORD_SIZE == 1) && uECC_SUPPORTS_secp256r1
#include <avr/pgmspace.h>
#include <string.h>
#include "comb_table.h"

#define CB 32
#define C_MUL(r, a, b) uECC_vli_modMult_fast(r, a, b, &curve_secp256r1)
#define C_SQR(r, a)    uECC_vli_modSquare_fast(r, a, &curve_secp256r1)
#define C_ADD(r, a, b) uECC_vli_modAdd(r, a, b, curve_secp256r1.p, CB)
#define C_SUB(r, a, b) uECC_vli_modSub(r, a, b, curve_secp256r1.p, CB)

static void comb_cond_neg_y(uint8_t *y, uint8_t neg, uint8_t *tmp) {   /* y = neg ? p - y : y */
    uint8_t mask = -neg, j;
    uECC_vli_sub(tmp, curve_secp256r1.p, y, CB);
    for (j = 0; j < CB; j++) y[j] ^= (y[j] ^ tmp[j]) & mask;
}

static void comb_select(uint8_t *pt, uint8_t digit, uint8_t *tmp) {
    uint8_t idx = (digit & 0x0f) >> 1, i, j;
    memset(pt, 0, 2 * CB);
    for (i = 0; i < 8; i++) {
        uint8_t mask = (uint8_t)(((uint16_t)(uint8_t)(i ^ idx) - 1) >> 8);
        for (j = 0; j < 2 * CB; j++) pt[j] |= pgm_read_byte(&comb_table_p256[i][j]) & mask;
    }
    comb_cond_neg_y(pt + CB, digit >> 7, tmp);
}

/* dbl-2001-b, a = -3: 3M + 5S */
static void comb_dbl(uint8_t *X, uint8_t *Y, uint8_t *Z, uint8_t t[][CB]) {
    C_SQR(t[0], Z);                         /* delta */
    C_SQR(t[1], Y);                         /* gamma */
    C_MUL(t[2], X, t[1]);                   /* beta */
    C_SUB(t[3], X, t[0]);
    C_ADD(t[4], X, t[0]);
    C_MUL(t[3], t[3], t[4]);
    C_ADD(t[4], t[3], t[3]);
    C_ADD(t[3], t[4], t[3]);                /* alpha = 3(X-delta)(X+delta) */
    C_ADD(Z, Y, Z);
    C_SQR(Z, Z);
    C_SUB(Z, Z, t[1]);
    C_SUB(Z, Z, t[0]);                      /* Z3 = (Y+Z)^2 - gamma - delta */
    C_ADD(t[2], t[2], t[2]);
    C_ADD(t[2], t[2], t[2]);                /* 4 beta */
    C_SQR(X, t[3]);
    C_ADD(t[4], t[2], t[2]);
    C_SUB(X, X, t[4]);                      /* X3 = alpha^2 - 8 beta */
    C_SUB(t[2], t[2], X);
    C_MUL(t[2], t[3], t[2]);
    C_SQR(t[1], t[1]);
    C_ADD(t[1], t[1], t[1]);
    C_ADD(t[1], t[1], t[1]);
    C_ADD(t[1], t[1], t[1]);                /* 8 gamma^2 */
    C_SUB(Y, t[2], t[1]);                   /* Y3 = alpha(4 beta - X3) - 8 gamma^2 */
}

/* madd-2007-bl: 7M + 4S. Returns 0 on the exceptional case H == 0 (result then garbage). */
static uint8_t comb_madd(uint8_t *X, uint8_t *Y, uint8_t *Z, const uint8_t *x2, const uint8_t *y2,
                         uint8_t t[][CB]) {
    uint8_t ok;
    C_SQR(t[0], Z);                         /* Z1Z1 */
    C_MUL(t[1], x2, t[0]);                  /* U2 */
    C_MUL(t[2], y2, Z);
    C_MUL(t[2], t[2], t[0]);                /* S2 */
    C_SUB(t[1], t[1], X);                   /* H */
    ok = !uECC_vli_isZero(t[1], CB);
    C_SQR(t[3], t[1]);                      /* HH */
    C_ADD(t[4], t[3], t[3]);
    C_ADD(t[4], t[4], t[4]);                /* I = 4 HH */
    C_MUL(t[5], t[1], t[4]);                /* J = H I */
    C_SUB(t[2], t[2], Y);
    C_ADD(t[2], t[2], t[2]);                /* r = 2 (S2 - Y1) */
    C_MUL(t[4], X, t[4]);                   /* V = X1 I */
    C_SQR(X, t[2]);
    C_SUB(X, X, t[5]);
    C_SUB(X, X, t[4]);
    C_SUB(X, X, t[4]);                      /* X3 = r^2 - J - 2V */
    C_SUB(t[4], t[4], X);
    C_MUL(t[4], t[2], t[4]);
    C_MUL(t[5], Y, t[5]);
    C_ADD(t[5], t[5], t[5]);
    C_SUB(Y, t[4], t[5]);                   /* Y3 = r (V - X3) - 2 Y1 J */
    C_ADD(Z, Z, t[1]);
    C_SQR(Z, Z);
    C_SUB(Z, Z, t[0]);
    C_SUB(Z, Z, t[3]);                      /* Z3 = (Z1 + H)^2 - Z1Z1 - HH */
    return ok;
}

/* k * G in steps, so a caller can do other things between them (TapKey precomputes nonces
   while it keeps serving USB and its touch pad): uECC_comb_start, then uECC_comb_step until it
   returns 0 (64 steps, a doubling and an addition each), then uECC_comb_finish. */
int uECC_comb_start(uECC_CombState *s, const uint8_t *k, const uint8_t *lambda) {
    uint8_t m[CB], t[2][CB], c = 0, i, j, mask;
    if (uECC_vli_isZero(k, CB) || uECC_vli_cmp(curve_secp256r1.n, k, CB) != 1) return 0;
    s->odd = k[0] & 1;
    mask = s->odd - 1;
    /* m = odd ? k : n - k   (always odd) */
    uECC_vli_sub(m, curve_secp256r1.n, k, CB);
    for (j = 0; j < CB; j++) m[j] = k[j] ^ ((k[j] ^ m[j]) & mask);
    /* comb columns: bit j of x[i] = bit (i + 64 j) of m */
    for (i = 0; i < 64; i++) {
        uint8_t v = 0;
        for (j = 0; j < 4; j++) {
            uint8_t bit = i + 64 * j;   /* < 256 */
            v |= ((m[bit >> 3] >> (bit & 7)) & 1) << j;
        }
        s->x[i] = v;
    }
    s->x[64] = 0;
    /* make x[1..64] odd; x[i-1] gets sign bit 0x80 when negated */
    for (i = 1; i <= 64; i++) {
        uint8_t cc = s->x[i] & c, adj;
        s->x[i] ^= c; c = cc;
        adj = 1 - (s->x[i] & 1);
        c |= s->x[i] & (s->x[i - 1] * adj);
        s->x[i] ^= s->x[i - 1] * adj;
        s->x[i - 1] |= adj << 7;
    }
    memset(m, 0, CB);
    comb_select(s->X, s->x[64], t[0]);      /* X || Y */
    if (lambda) {
        C_SQR(t[0], lambda);
        C_MUL(s->X, s->X, t[0]);
        C_MUL(t[0], t[0], lambda);
        C_MUL(s->Y, s->Y, t[0]);
        memcpy(s->Z, lambda, CB);
    } else {
        memset(s->Z, 0, CB); s->Z[0] = 1;
    }
    s->i = 64;
    s->ok = 1;
    return 1;
}

/* One column; returns the columns left. */
uint8_t uECC_comb_step(uECC_CombState *s) {
    uint8_t T[2 * CB], t[6][CB];
    if (!s->i) return 0;
    s->i--;
    comb_dbl(s->X, s->Y, s->Z, t);
    comb_select(T, s->x[s->i], t[0]);
    s->ok &= comb_madd(s->X, s->Y, s->Z, T, T + CB, t);
    return s->i;
}

/* result (x||y, 64 B, native) = k * G; 0 on the exceptional case (negligible: try another k).
   Wipes the state. */
int uECC_comb_finish(uECC_CombState *s, uint8_t *result) {
    uint8_t t[3][CB], ok = s->ok && !s->i;
#ifdef COMB_FORCE_FAIL   /* test-only: exercise the callers' fallback path */
    ok = 0;
#endif
    if (ok) {
        uECC_vli_modInv(t[0], s->Z, curve_secp256r1.p, CB);
        C_SQR(t[1], t[0]);
        C_MUL(result, s->X, t[1]);
        C_MUL(t[1], t[1], t[0]);
        C_MUL(result + CB, s->Y, t[1]);
        comb_cond_neg_y(result + CB, !s->odd, t[2]);
    }
    memset(s, 0, sizeof *s);
    return ok;
}

/* result (x||y, 64 B) = k * G for 0 < k < n. lambda (nullable): random projective Z. */
static uint8_t comb_mult_G(uint8_t *result, const uint8_t *k, const uint8_t *lambda) {
    uECC_CombState s;
    if (!uECC_comb_start(&s, k, lambda)) return 0;
    while (uECC_comb_step(&s))
        ;
    return uECC_comb_finish(&s, result);
}
#endif
