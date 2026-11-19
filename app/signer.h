/*
 * TapKey's signer (signer.c): ECDSA P-256 with nonces precomputed in RAM.
 */
#ifndef SIGNER_H
#define SIGNER_H

#include <stdint.h>

#define SIGNER_TUPLES   4       /* precomputed (1/k, r): 64 bytes of RAM each */

void     signer_begin(void);    /* from app_setup(): the RNG for micro-ecc */
void     signer_poll(void);     /* from the loop: keygen asked for, or a
                                   tuple ahead -- each most of a second */
void     signer_keygen(void);   /* a new key, made at the next poll */
uint8_t  signer_public(uint8_t pub[64]);        /* x || y, or 0: no key */
uint8_t  signer_sign(const uint8_t digest[32], uint8_t sig[64]);
                                /* r || s, or 0: no key, or no tuple ready */
uint8_t  signer_tuples(void);
uint8_t  signer_has_key(void);
uint16_t signer_last_ms(void);  /* the last precompute or keygen, ms */

#endif
