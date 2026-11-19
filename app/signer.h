/*
 * TapKey's signer (signer.c): ECDSA P-256 keys in the key slots, wrapped
 * with the agent's share; nonces precomputed in RAM; a tap approves.
 */
#ifndef SIGNER_H
#define SIGNER_H

#include <stdint.h>

#define SIGNER_TUPLES     4             /* precomputed (1/k, r): 64 bytes each */
#define SIGNER_TIMEOUT_MS 30000         /* a request waits this long for a tap */

/* A request's states, as signer_request()/signer_result() give them. The
   finished ones are the garmin agent's statuses (protocol.py). */
#define SIGNER_OK         0
#define SIGNER_DENIED     1             /* {refuse} */
#define SIGNER_ERROR      2             /* no such request; a failed signature */
#define SIGNER_BUSY       3             /* another is waiting */
#define SIGNER_TIMEOUT    4
#define SIGNER_LOCKED     5             /* no such key, or not unlocked */
#define SIGNER_CANCELLED  6
#define SIGNER_NONE       0x7F          /* none since power-on */
#define SIGNER_PENDING    0x80          /* waiting for a tap */
#define SIGNER_APPROVED   0x81          /* tapped; waiting for a tuple */

void     signer_begin(void);    /* from app_setup(): the RNG for micro-ecc */
void     signer_poll(void);     /* from the loop */

uint8_t  signer_share(const uint8_t *share);    /* 32 bytes; 0: refused */
uint8_t  signer_keygen(uint8_t slot);   /* 0: no share, or no such slot */
uint8_t  signer_public(uint8_t slot, uint8_t pub[64]);  /* 0: not ready */
uint8_t  signer_request(uint8_t slot, uint8_t id, const uint8_t *digest);
uint8_t  signer_result(uint8_t id, uint8_t sig[64]);
void     signer_cancel(uint8_t id);

uint8_t  signer_approve(uint8_t slot);  /* {sign N}: 0, nothing to approve */
uint8_t  signer_refuse(void);           /* {refuse}: 0, nothing to refuse */

uint8_t  signer_pending(void);
uint8_t  signer_tuples(void);
uint8_t  signer_ready(void);    /* slots unlocked, public key known */
uint8_t  signer_stored(void);   /* slots holding a key */
uint8_t  signer_has_share(void);
uint16_t signer_last_ms(void);  /* the last comb job, ms */

#endif
