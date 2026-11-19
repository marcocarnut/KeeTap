/* Barrett reduction modulo the secp256r1 group order n (8-bit word builds only).
 * Replaces the generic bit-serial uECC_vli_mmod (~900k cycles on AVR) for the handful of
 * mod-n multiplications in sign/verify. Input: 64-byte product < 2^512. Branch-free.
 * mu = floor(2^512 / n) = 2^256 + MU_LO. HAC algorithm 14.42 with b = 2^8, k = 32. */
#if uECC_P256_BARRETT_N && (uECC_WORD_SIZE == 1) && uECC_SUPPORTS_secp256r1
#include <avr/pgmspace.h>
#include <string.h>
static const uint8_t mu_lo_p256n[32] PROGMEM = {
    0xfe,0x9b,0xdf,0xee,0x85,0xfd,0x2f,0x01,0x21,0x6c,0x1a,0xdf,0x52,0x05,0x19,0x43,
    0xff,0xff,0xff,0xff,0xfe,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x00,0x00,0x00,0x00 };

/* r[0..32] -= n if r >= n, constant time */
static void cond_sub_n_33(uint8_t *r) {
    uint8_t t[33], borrow = 0, mask;
    for (uint8_t i = 0; i < 33; i++) {
        uint16_t d = (uint16_t)r[i] - (i < 32 ? curve_secp256r1.n[i] : 0) - borrow;
        t[i] = d; borrow = (d >> 8) & 1;
    }
    mask = borrow - 1;            /* 0xff if no borrow (r >= n) */
    for (uint8_t i = 0; i < 33; i++) r[i] ^= (r[i] ^ t[i]) & mask;
}

static int mmod_n_p256_hook(uint8_t *result, uint8_t *x, const uint8_t *mod) {
    uint8_t mu[32], a[66], r[33];
    const uint8_t *q1 = x + 31;   /* q1 = floor(x / 2^248), 33 bytes; q1[32] = x[63] */
    uint16_t c = 0;
    uint8_t i;
    if (mod != curve_secp256r1.n) return 0;
    memcpy_P(mu, mu_lo_p256n, 32);
    /* q2 = q1 * mu = q1_lo*MU_LO + (q1[32]*MU_LO + q1) * 2^256 */
    uECC_vli_mult(a, q1, mu, 32);
    a[64] = a[65] = 0;
    for (i = 0; i < 32; i++) { c += a[32 + i] + (uint16_t)q1[32] * mu[i]; a[32 + i] = c; c >>= 8; }
    c += a[64]; a[64] = c; a[65] = c >> 8; c = 0;
    for (i = 0; i < 33; i++) { c += a[32 + i] + q1[i]; a[32 + i] = c; c >>= 8; }
    a[65] += c;
    /* q3 = floor(q2 / 2^264) = a[33..65]; a[65] is nonzero only if x >= n*2^256 (both
     * operands >= n). r2 = q3*n mod 2^264 = q3_lo*n + ((a[65]*n[0]) mod 2^8)*2^256 */
    uint8_t q3hi = a[65];
    memcpy(mu, a + 33, 32);
    uECC_vli_mult(a, mu, curve_secp256r1.n, 32);
    a[32] += (uint8_t)(q3hi * curve_secp256r1.n[0]);
    /* r = (x mod 2^264) - r2  (mod 2^264); then at most two subtractions of n */
    c = 0;
    for (i = 0; i < 33; i++) { uint16_t d = (uint16_t)x[i] - a[i] - c; r[i] = d; c = (d >> 8) & 1; }
    cond_sub_n_33(r);
    cond_sub_n_33(r);
    memcpy(result, r, 32);
    return 1;
}
#endif
