/*
 * TapKey's random numbers (rng.c): an entropy pool for keys and nonces.
 */
#ifndef RNG_H
#define RNG_H

#include <stdint.h>

void    rng_begin(void);        /* from app_setup(), before interrupts: the
                                   Ascon self-test, the watchdog seed */
void    rng_poll(void);         /* from the loop: a batch of samples now
                                   and then */
uint8_t rng_ready(void);        /* seeded, and every credited source healthy */
uint8_t rng_get(uint8_t *out, uint8_t n);
                                /* n bytes, or 0 (and none) if not ready */
uint8_t rng_status(void);       /* RNG_ST_* */

#define RNG_ST_ASCON    0x01    /* the permutation passed its self-test */
#define RNG_ST_SEEDED   0x02    /* 512 credited bits have gone in */
#define RNG_ST_BG_FAIL  0x04    /* the bandgap failed a health test */
#define RNG_ST_WDT_FAIL 0x08    /* the watchdog seed failed one */

#endif
