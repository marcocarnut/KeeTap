/*
 * v1's protocol, as the app now answers it: READ, WRITE, the password, the
 * host check, RESTART, and INFO's state bits -- and v2's UPDATE and LEARN. With it, what used to be the
 * USB library's and is now the app's: the clock, the window, typing.
 *
 * Linked into every app, and replaced with it, so a bug here is fixed by an
 * update. The firmware provides the hooks, as it did in v1.
 */
#ifndef HIDUSB_H
#define HIDUSB_H

#include <stdint.h>
#include <avr/io.h>
#include <avr/pgmspace.h>
#include "core.h"

/* The app's version, in INFO's [13] (from its header: app/apphdr.S, set
   by the Makefile). TapKey's app counts on from DigiMacro's, which the page
   reads features from: 19 is DigiMacro 19's -- the mouse, {clear}, {Gui}
   alone, {totp} and the clock (but not its trim: a crystal needs none) --
   on TapKey's core. */

#define DM_FUNC_RESTART     0x42    /* off the bus and back, as if replugged */
#define DM_FUNC_READ        0x60    /* address, count -> EEPROM */
#define DM_FUNC_WRITE       0x61    /* address, count, data */
/* UNLOCK 0x62 is in layout.h: with no app, the core answers it */
#define DM_FUNC_SETPASS     0x63    /* count, password; count 0 clears it */
/* HOSTAUTH 0x64 was v2's host key: gone with {host}, and refused */
#define DM_FUNC_UPDATE      0x68    /* open the update window: six seconds
                                       for the first page (layout.h) */
#define DM_FUNC_LEARN       0x69    /* type the remote's next button */
#define DM_FUNC_KEYAUTH     0x6A    /* count, the secrets' key; needs no gate */
#define DM_FUNC_PROVE       0x6B    /* count, 8 bytes -> them encrypted under
                                       the check value; needs no gate */
#define DM_FUNC_CLOCK       0x6C    /* count 0: [4..7] seconds since 1970,
                                       [8..9] ms, [10] set -- no gate; count
                                       4: set it from [4..7], both gates */

/* TapKey's signer (signer.c); 0x50.. is free in DigiMacro's numbering */
#define TK_FUNC_SIGNER      0x50    /* where it stands */
#define TK_FUNC_SHARE       0x51    /* count 32: the agent's share */
#define TK_FUNC_PUBKEY      0x52    /* [1] slot, [2] half -> 32 bytes */
#define TK_FUNC_KEYGEN      0x53    /* [1] slot: a new key (both gates) */
#define TK_FUNC_SIGN        0x54    /* [1] slot, [2] id, count 32: digest */
#define TK_FUNC_RESULT      0x55    /* [2] id, [1] half -> [1] state */
#define TK_FUNC_CANCEL      0x56    /* [2] id */
#define TK_FUNC_RANDOM      0x57    /* -> [3] 32 and 32 bytes of the pool's,
                                       or 0: not seeded; [1..2] as asked */

#define DM_INFO_EESIZE      5       /* [5..6] EEPROM size */
#define DM_INFO_STATE       7       /* [7] the state byte */

#define DM_ST_OPEN          0x01
/* PASSWORD 0x02 and UNLOCKED 0x04 are the core's: core.h */
#define DM_ST_SOFTLOCK      0x08
#define DM_ST_HARDLOCK      0x10
/* 0x20 and 0x40 were v2's host trust and host key */
#define DM_ST_KEY           0x80    /* the secrets' key is held */

#define DM_CHECK_ADDR       (TK_SETTINGS + 0x04)    /* the secrets' check value, 8 bytes */
#define DM_KEY_LEN          16

#ifdef __cplusplus
extern "C" {
#endif

void     hidBegin(void);        /* from app_setup(): the clock; interrupts on */
void     hidPoll(void);         /* from app_loop(), and often: the core's
                                   corePoll() and what has to wait for the
                                   loop. The watchdog wants it every second */
uint16_t millis(void);         /* wraps every 65 s: compare differences */
void     hidAllow(uint16_t ms); /* somebody is at the board, briefly */
uint8_t  hidAllowed(void);      /* ask at least every 32 s: see hidusb.c */
void     hidKey(uint8_t modifier, uint8_t key);
void     hidTypeChar(char c, uint8_t mod);  /* US layout; mod adds to it */
void     hidPoint(uint8_t what);    /* 1xxxxxxx x, 01yyyyyy y and moves, else: */
#define PTR_BUTTONS     0x20    /* ...the buttons in bits 0-1 are down, */
#define PTR_CLICK       0x10    /* ...and then up again */

/* The firmware's: the lockout and the secrets' key. Checking the
   password is the core's (core.h); what a right or wrong one means for the
   lockout, and a new one, are the firmware's to hear about. */
void    hidPassWrong(void);     /* a wrong password: a wrong code */
void    hidPassRight(void);     /* the right one: the lockout clears */
void    hidPassChanged(void);   /* a new one, or none: a clean slate */
void    hidLearn(void);         /* LEARN: the firmware's, if it has a remote */
uint8_t hidLockState(void);
uint8_t hidKeyState(void);
uint8_t hidKeyAuth(const uint8_t *p, uint8_t n);
uint8_t hidProve(uint8_t *p, uint8_t n);
void    hidKeyForget(void);
void    hidClockSet(uint32_t t);            /* seconds since 1970, now */
uint8_t hidClock(uint32_t *t, uint16_t *m); /* -> whether it has been set */

#ifdef __cplusplus
}
#endif
#endif /* HIDUSB_H */
