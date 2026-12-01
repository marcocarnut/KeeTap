/*
 * The contract between KeeTap's core and its app: where each lives, how each
 * calls the other, what the core checks before running an app.
 *
 * DigiMacro's (../DigiMacro/core/layout.h) brought to the ATmega32U4. The
 * one big difference: on the 32U4 only code in the boot section may write
 * flash, so the core is the bootloader -- it lives at the top of the chip,
 * in the boot section (hfuse 0xD8: 4 KB, BOOTRST), and the app below it
 * starts at 0 with its own interrupt vectors.
 *
 * Both halves are built against this file. Once a core is on a board it
 * changes only with a programmer, so everything here is forever for that
 * board: add at the end, never move or renumber.
 *
 * Included from C and from assembler, hence only #defines.
 */
#ifndef LAYOUT_H
#define LAYOUT_H

/* ---- flash ---------------------------------------------------------- */

#define PAGE            128             /* SPM_PAGESIZE on the 32U4 */
#define APP_START       0x0000
#define APP_END         0x7000          /* the boot section's start: 4 KB */
#define CORE_START      APP_END

/* ---- the app's header, right after its vector table -----------------
 *
 * The app owns the chip's vector table at 0 (43 vectors of 4 bytes; the
 * core uses no interrupts, so IVSEL stays 0). Right after it, a table of
 * jmps the core calls through, then what the core checks before it runs
 * any of it:
 *
 *   magic 'T','K'
 *   length    bytes from APP_START to the end of the image; a CRC-16
 *             (avr-libc's _crc16_update, from 0xFFFF) of those bytes
 *             follows them, little-endian
 *   version   the app's own, for INFO
 *   api       CORE_API as the app was built: a core runs no app built
 *             for another
 */
#define APP_VECTORS_LEN (43 * 4)
#define APP_HDR         (APP_START + APP_VECTORS_LEN)  /* 0x00AC */
#define APP_SETUP       0               /* once, at boot, before USB */
#define APP_LOOP        1               /* over and over */
#define APP_REQUEST     2               /* a request the core does not
                                           answer alone: see core.h */
#define APP_SLOTS       3               /* jmps, 4 bytes each */

#define APP_MAGIC       (APP_HDR + 4 * APP_SLOTS)      /* 0x00B8 */
#define APP_LENGTH      (APP_MAGIC + 2)
#define APP_VERSION     (APP_MAGIC + 4)
#define APP_API         (APP_MAGIC + 5)
#define APP_CODE        (APP_MAGIC + 6) /* where the app's own code starts */

#define APP_MAGIC0      0x54            /* 'T', as a number for the assembler */
#define APP_MAGIC1      0x4B            /* 'K' */

/* ---- the core's table, at the very top of the chip -------------------
 *
 * The app calls the core through these rjmps, never directly, so an app
 * does not care how the core inside is laid out -- only that it is this
 * API. Sixteen slots; the unused ones return at once. */
#define CORE_SLOTS      16
#define CORE_TABLE      (0x8000 - 2 * CORE_SLOTS)      /* 0x7FE0 */
#define CORE_API        1               /* KeeTap's own line, from 1 */

/* slot, name -- add at the end, never renumber */
#define CORE_CALLS(X)                   \
    X(0, corePoll)                      \
    X(1, hidReady)                      \
    X(2, hidAwake)                      \
    X(3, hidSend)                       \
    X(4, hidRestart)                    \
    X(5, hidReport)                     \
    X(6, hidPassSet)                    \
    X(7, hidUnlock)                     \
    X(8, hidUnlocked)                   \
    X(9, hidLock)
#define CORE_USED       10

/* ---- RAM ------------------------------------------------------------
 *
 * The core's variables go from the bottom of RAM; the app's start here;
 * the stack, shared, comes down from the top. The core's build checks
 * that it ends below this. */
#define APP_RAM         0x0200

/* ---- EEPROM (1 KB) --------------------------------------------------
 *
 *   0x000..0x37F   the macro table, 896 bytes (DigiMacro's 480, nearly
 *                  doubled)
 *   0x380..0x39F   DigiMacro's 32 bytes of settings, each at its offset
 *                  from DigiMacro's 0x1E0 (TK_SETTINGS), password included
 *                  (DM_PASS_ADDR: core.h)
 *   0x3A0..0x3BF   KeeTap's own settings: 0x3A0 the signer's share check
 *                  (8), 0x3A8 its slots' counters (4 each), 0x3B0 the
 *                  clock's trim (int16, 0.01 ppm; 0xFFFF = none)
 *   0x3C0..0x3FF   the key area: two slots of 32 bytes for the signer's
 *                  keys, wrapped. No USB verb reads or writes it (the app's
 *                  READ and WRITE stop below it), and the core erases it
 *                  before it takes the first page of any update -- new
 *                  firmware gets the share the keys are wrapped with, so it
 *                  must not find them there. */
#define TK_TABLE_TOP    0x380
#define TK_SETTINGS     0x380           /* DigiMacro's 0x1E0 */
#define TK_OWN          0x3A0
#define TK_CLOCK_TRIM   (TK_OWN + 0x10)
#define TK_SIGNER_OWN   TK_OWN          /* the share's check and the counters: */
#define TK_SIGNER_OWN_LEN 16            /* WRITE skips them (from app 23) */
#define TK_KEY_ADDR     0x3C0
#define TK_KEY_LEN      64
#define TK_KEY_SLOTS    2

/* ---- the update window ----------------------------------------------
 *
 * As DigiMacro's: GPIOR2 counts tenths of a second, stopping at 255; the
 * core zeroes it at boot, the app's clock counts it, and the app zeroes it
 * again to open the window when its owner asks to update. While an app
 * runs, the first page is taken only within the window -- and only with
 * the password, if one is set. With no app there is no window, only the
 * password. */
#define DM_WINDOW       GPIOR2
#define DM_WINDOW_TENTHS 60             /* six seconds */

/* ---- the verbs the core answers ------------------------------------- */

#define DM_FUNC_INFO    0x40    /* who this is; the app adds its part */
#define DM_FUNC_UNLOCK  0x62    /* count, password: the core's with no app,
                                   the app's (calling the core) with one */
#define DM_FUNC_PAGE    0x65    /* address, 32 bytes: a quarter of a page.
                                   The last quarter writes it. */
#define DM_FUNC_COMMIT  0x67    /* check the new app, and start it */
/* 0x66, DigiMacro's FREAD, is not answered: nothing reads flash over USB. */

/* INFO, as the core fills it: DigiMacro's layout, and the board at [20].
   [5..6] are the app's, and so is [7] but for the password's two bits. */
#define DM_INFO_PROTO   3       /* [3] DM_PROTOCOL_VERSION */
#define DM_INFO_COREVER 4       /* [4] DM_CORE_VERSION */
#define DM_INFO_FUSES   8       /* [8..11] low, high, extended, lock */
#define DM_INFO_CORE    12      /* [12] core state, below */
#define DM_INFO_APPVER  13      /* [13] the app's version, 0 if none */
#define DM_INFO_API     14      /* [14] CORE_API */
#define DM_INFO_START   15      /* [15..16] APP_START */
#define DM_INFO_END     17      /* [17..18] APP_END */
#define DM_INFO_PAGE    19      /* [19] PAGE */
#define DM_INFO_BOARD   20      /* [20] the board: TK_BOARD_*; 0 on a
                                   DigiMacro, whose INFO ends at [19] */
#define TK_INFO_SERIAL  21      /* [21..30] the chip's serial, from app 22:
                                   signature row 0x0E..0x17 as read, each
                                   byte spelled low digit first in the USB
                                   serial (core/usb.c). The app fills it in:
                                   WebHID shows no USB serial */
#define TK_SERIAL_LEN   10

#define TK_BOARD_BEETLE 1       /* KeeTap on an ATmega32U4 Beetle */

#define DM_CORE_APP     0x01    /* a valid app is running */
#define DM_CORE_UPDATE  0x02    /* taking pages: the app is gone */
#define DM_CORE_HALTED  0x04    /* an app is there, but the watchdog reset
                                   the board while it ran, or it crashed to
                                   0, so it was not started again: core
                                   only, until a replug or an update */

#endif /* LAYOUT_H */
