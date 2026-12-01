/*
 * The core's API, as an app sees it, and what both halves must agree on
 * about the USB device: report IDs, the vendor report's shape. DigiMacro's
 * (../DigiMacro/core/core.h), the same calls with the same meaning.
 */
#ifndef CORE_H
#define CORE_H

#include <stdint.h>
#include "layout.h"

#define HID_REPORT_KBD      1       /* the keyboard's reports */
#define HID_REPORT_VND      2       /* the feature report */
#define HID_REPORT_PTR      3       /* the mouse's: id, buttons, dx, dy */
#define HID_KBD_LEN         6       /* id, modifier, reserved, three keys */
#define HID_PTR_LEN         4

/*   [0] command   [1] address low   [2] address high   [3] count   [4..] data */
#define DM_VND_LEN          36
#define DM_VND_DATA         4
#define DM_VND_CHUNK        (DM_VND_LEN - DM_VND_DATA)
#define DM_REFUSED          0xEE    /* comes back in place of the command */

#define DM_MAGIC0           'D'
#define DM_MAGIC1           'M'
#define DM_PROTOCOL_VERSION 3
#define DM_CORE_VERSION     6       /* 6: KeeTap's 32U4 core (INFO [20]
                                       says which board); 5 and below are
                                       DigiMacro's ATtiny85 cores */

/* The password: twelve bytes, zero-padded, the first 0xFF for none -- at
   DigiMacro's offset in its settings (0x1F4 there), which on KeeTap are at
   TK_SETTINGS (layout.h). The core checks it; the app sets it. */
#define DM_PASS_ADDR        (TK_SETTINGS + 0x14)
#define DM_PASS_LEN         12

/* INFO's state byte [7]: the core's two bits. The app adds the rest. */
#define DM_ST_PASSWORD      0x02    /* a password is stored */
#define DM_ST_UNLOCKED      0x04    /* ...and has been given this session */

/* What hidUnlock() says */
#define DM_PASS_WRONG       0       /* compared, and wrong: costs a second */
#define DM_PASS_RIGHT       1       /* right, or there is no password */
#define DM_PASS_UNCHECKED   2       /* turned away unread: within a second
                                       of a wrong one, or too long */

#ifdef __cplusplus
extern "C" {
#endif

/* The core's side: what an app may call, through the table. */
void     corePoll(void);        /* often: at least every second (watchdog);
                                   USB requests wait for it in between */
uint8_t  hidReady(void);        /* enumerated */
uint8_t  hidAwake(void);        /* ...and the host has written the lock
                                   lights: it has a keyboard now */
uint8_t  hidSend(const uint8_t *r, uint8_t n);
                                /* one interrupt report, if the last has
                                   gone; 0 if not yet -- poll and retry */
void     hidRestart(void);      /* off the bus and back, as if replugged */
uint8_t *hidReport(void);       /* the vendor report, DM_VND_LEN bytes:
                                   for wiping it when a secret is done */
uint8_t  hidPassSet(void);      /* is there a password? */
uint8_t  hidUnlock(const uint8_t *p, uint8_t n);
                                /* check one: DM_PASS_*. Right unlocks the
                                   session; wrong pauses guessing a second */
uint8_t  hidUnlocked(void);     /* no password, or it has been given */
void     hidLock(void);         /* the session is over: the window closed */

/* The app's side: what the core calls, through the app's header.
 *
 * app_setup() runs before the core connects to USB, under an 8 s watchdog.
 * It must not type. app_loop() runs from then on, over and over, with the
 * watchdog at 2 s, reset by corePoll().
 *
 * app_request() is called from corePoll(), with the report in v, for every
 * request but PAGE and COMMIT. For INFO the core has filled in its part,
 * and the app adds its own. Anything else is the app's to answer, gates and
 * all, returning 1 -- or 0 for a command it does not know, which the core
 * then refuses. Never call corePoll() from there.
 *
 * The app owns the vector table at 0, and any interrupts it turns on. The
 * core turns all of them off (quiet()) before it takes a page, and the
 * watchdog too: the code they would jump to is about to be rewritten.
 * An app that hangs is reset by the watchdog, and one that crashes into
 * address 0 starts with no reset reason; either way the core does not
 * start it again (DM_CORE_HALTED). A replug runs it again. */
void     app_setup(void);
void     app_loop(void);
uint8_t  app_request(uint8_t *v);

#ifdef __cplusplus
}
#endif
#endif /* CORE_H */
