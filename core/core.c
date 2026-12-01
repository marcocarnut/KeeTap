/*
 * KeeTap's core: the bootloader in the ATmega32U4's boot section, and the
 * only part of a board that USB can never rewrite.
 *
 * DigiMacro's core (../DigiMacro/core/core.c) brought to the 32U4: it is the
 * USB device (usb.c: native, polled), it writes the app's pages and decides
 * whether there is an app to run, and it checks the password that guards
 * those pages, app or no app. Everything else is the app's, where it can be
 * fixed by an update. Differences from DigiMacro's, all forced by the chip
 * or by what a KeeTap keeps:
 *
 *  - it is the bootloader (BOOTRST), at CORE_START: only the boot section
 *    may write flash on the 32U4. The app starts at 0 and owns the vectors.
 *  - no interrupts: USB is polled, in corePoll(), so app_request() runs from
 *    there and not from inside a driver's interrupt.
 *  - pages are 128 bytes, four reports each; writes don't stall the CPU
 *    (the app's section is RWW), so there is no dance around the host's
 *    polls.
 *  - no FREAD: nothing reads flash over USB.
 *  - the key slot in EEPROM (layout.h) is erased before an update takes its
 *    first page.
 *
 * It cannot be fixed without a programmer, so it is kept small and dull.
 */
#include <stdint.h>
#include <string.h>
#include <avr/io.h>
#include <avr/pgmspace.h>
#include <avr/eeprom.h>
#include <avr/wdt.h>
#include <avr/boot.h>
#include <util/delay.h>
#include <util/crc16.h>

#include "layout.h"
#include "core.h"
#include "usb.h"

#define flashByte(a)        pgm_read_byte((const uint8_t *)(a))
#define flashWord(a)        pgm_read_word((const uint16_t *)(a))
/* the app's header slots, as word addresses for icall */
#define APP(slot, type)     ((type)(uintptr_t)((APP_HDR + 4 * (slot)) / 2))
#define NORETURN            __attribute__((noreturn))

typedef void    (*appVoid)(void);
typedef uint8_t (*appReq)(uint8_t *);

/* ---- start-up: no C runtime (no vector table, no .data; .bss zeroed
   here, .noinit left as it was) ---- */

/* The reset vector, the core's first word (BOOTRST starts there). */
__attribute__((naked, used, section(".vectors"))) static void reset(void)
{
    asm volatile ("rjmp init2");
}

__attribute__((naked, used, section(".init2"))) static void init2(void)
{
    asm volatile ("clr __zero_reg__\n\t"
                  "out __SREG__, __zero_reg__\n\t"
                  "ldi r28, %0\n\t"
                  "ldi r29, %1\n\t"
                  "out __SP_H__, r29\n\t"
                  "out __SP_L__, r28\n\t"
                  /* .bss zeroed: X from __bss_start to __bss_end */
                  "ldi r26, lo8(__bss_start)\n\t"
                  "ldi r27, hi8(__bss_start)\n\t"
                  "1: cpi r26, lo8(__bss_end)\n\t"
                  "ldi r24, hi8(__bss_end)\n\t"
                  "cpc r27, r24\n\t"
                  "breq 2f\n\t"
                  "st X+, __zero_reg__\n\t"
                  "rjmp 1b\n\t"
                  "2:" :: "M" (RAMEND & 0xFF), "M" (RAMEND >> 8));
}

__attribute__((naked, used, section(".init9"))) static void init9(void)
{
    asm volatile ("jmp main");
}

/* ---- state ---- */

/* The core's flags, as bits of GPIOR0 (sbi/cbi/sbic: 2 bytes each). GPIOR1
   is the app's; GPIOR2 the update window (layout.h). */
typedef struct {
    uint8_t app          : 1;   /* DM_CORE_APP: a valid app is running */
    uint8_t update       : 1;   /* DM_CORE_UPDATE: taking pages */
    uint8_t awake        : 1;   /* the host has written the lock lights */
    uint8_t unlocked     : 1;   /* this session; a replug locks */
    uint8_t passWait     : 1;   /* a wrong password: see passPause() */
    uint8_t pageWanted   : 1;   /* a whole page is in, to be written */
    uint8_t commitWanted : 1;
    uint8_t keyWiped     : 1;   /* this update has erased the key slot */
} coreFlags;
#define F               (*(volatile coreFlags *)&GPIOR0)
#define mode            (GPIOR0 & (DM_CORE_APP | DM_CORE_UPDATE))

/* All of it zeroed at start-up (init2) but restartMark, which must outlive
   a reset. */
uint8_t vnd[DM_VND_LEN];
static struct {
    uint8_t  pageBuf[PAGE];
    uint16_t pageAt;
    uint8_t  pageFill;          /* the quarters of pageBuf in, as bits */
    uint8_t  halted;            /* DM_CORE_HALTED: see mayRun() */
    uint16_t commitWait;
    uint16_t idleTurns;
} s;

/* softReset()'s word to the next start: the reset was the core's own. */
#define RESTART_MARK    0x7A4B
static uint16_t restartMark __attribute__((section(".noinit")));

/* The watchdog's timed sequence, once (avr-libc's would be inline at each
   place). Interrupts may be on while the app runs. */
static void __attribute__((noinline)) wdtSet(uint8_t v)
{
    asm volatile ("in __tmp_reg__, __SREG__\n\tcli\n\twdr\n\t"
                  "sts %0, %1\n\tsts %0, %2\n\tout __SREG__, __tmp_reg__"
                  :: "n" (_SFR_MEM_ADDR(WDTCSR)), "r" ((uint8_t)(_BV(WDCE) | _BV(WDE))), "r" (v));
}
#define WDT_ON(t)   wdtSet(_BV(WDE) | ((t) & 8 ? _BV(WDP3) : 0) | ((t) & 7))
#define WDT_OFF()   wdtSet(0)

/* The core keeps no clock, so its waits are counted in turns: a poll and a
   tenth of a millisecond. With no app running, nothing ends the session
   but this: 65536 turns, about seven seconds, with neither a page nor the
   right password. */
static void turn(void)
{
    wdt_reset();
    usb_poll();
    _delay_us(100);
    if (!F.app && ++s.idleTurns == 0)
        hidLock();
}

/* ---- the password (core.h) ---- */

uint8_t __attribute__((noinline)) hidPassSet(void)
{
    return eeprom_read_byte((const uint8_t *)DM_PASS_ADDR) != 0xFF;
}

uint8_t __attribute__((noinline)) hidUnlocked(void)
{
    return !hidPassSet() || F.unlocked;
}

void hidLock(void)
{
    F.unlocked = 0;
}

/* Compared in full whatever happens, so the time says nothing about how
   much was right. A wrong one costs a second, during which others are
   turned away unread. */
uint8_t __attribute__((noinline)) hidUnlock(const uint8_t *p, uint8_t n)
{
    uint8_t diff = 0;

    if (!hidPassSet())
        return DM_PASS_RIGHT;
    if (F.passWait || n > DM_PASS_LEN)
        return DM_PASS_UNCHECKED;
    const uint8_t *e = (const uint8_t *)DM_PASS_ADDR;
    for (uint8_t i = 0; i < DM_PASS_LEN; i++, n--)
        diff |= eeprom_read_byte(e++) ^ ((int8_t)n > 0 ? *p++ : 0);
    if (diff) {
        F.passWait = 1;
        return DM_PASS_WRONG;
    }
    F.unlocked = 1;
    s.idleTurns = 0;
    return DM_PASS_RIGHT;
}

/* The second a wrong password costs, taken in the loop, with USB served. */
static void passPause(void)
{
    if (!F.passWait)
        return;
    for (uint16_t i = 10000; i; i--)
        turn();
    F.passWait = 0;
}

/* ---- the app ---- */

/* Whether there is an app built for this core: the magic, the API, a
   length that fits, and the CRC-16 that follows the image. An update
   erases page 0 before anything else and writes it last, so an update cut
   off half way fails this. */
static uint8_t appValid(void)
{
    if (flashWord(APP_MAGIC) != (APP_MAGIC0 | APP_MAGIC1 << 8)
        || flashByte(APP_API) != CORE_API)
        return 0;
    uint16_t len = flashWord(APP_LENGTH);
    if (len < APP_CODE - APP_START || len > APP_END - APP_START - 2)
        return 0;
    /* ...over the CRC too: a right one leaves 0 */
    uint16_t crc = 0xFFFF;
    for (uint16_t a = APP_START; a < APP_START + len + 2; a++)
        crc = _crc16_update(crc, flashByte(a));
    return crc == 0;
}

/* Before any page is taken, and before a restart: interrupts off for good
   (the core never turns them on), the watchdog off, the EEPROM idle. */
static void quiet(void)
{
    asm volatile ("cli");
    WDT_OFF();
    eeprom_busy_wait();
}

/* ---- requests ---- */

static void refuse(void)
{
    vnd[0] = DM_REFUSED;
}

static const uint8_t PROGMEM infoFixed[DM_INFO_BOARD + 1] = {
    DM_MAGIC0, DM_MAGIC1, DM_PROTOCOL_VERSION, DM_CORE_VERSION,
    0, 0, 0,                            /* [5..7] the app's */
    0, 0, 0, 0,                         /* [8..11] fuses */
    0, 0,                               /* [12] core state, [13] app version */
    CORE_API,
    (uint8_t)APP_START, APP_START >> 8,
    (uint8_t)APP_END, APP_END >> 8,
    PAGE,
    TK_BOARD_BEETLE,
};

/* A quarter of a page; the last quarter asks for the write, which happens
   in update(). Quarters come in order, each page from its first. */
static void takePage(uint16_t addr, uint8_t n)
{
    uint8_t q = (addr & (PAGE - 1)) / DM_VND_CHUNK;

    if (n != DM_VND_CHUNK || (addr & (DM_VND_CHUNK - 1))
        || addr >= APP_END || F.pageWanted
        || (q && (s.pageFill != (1 << q) - 1 || s.pageAt != (addr & ~(PAGE - 1))))) {
        refuse();
        return;
    }
    memcpy(s.pageBuf + q * DM_VND_CHUNK, vnd + DM_VND_DATA, DM_VND_CHUNK);
    s.idleTurns = 0;
    s.pageAt = addr & ~(PAGE - 1);
    s.pageFill = q ? s.pageFill | 1 << q : 1;
    if (q == PAGE / DM_VND_CHUNK - 1) {
        F.pageWanted = 1;
        vnd[0] = 0;             /* not written yet: see pageWrite() */
    }
}

static void vndAnswer(void)
{
    uint16_t addr = vnd[1] | ((uint16_t)vnd[2] << 8);
    uint8_t  n    = vnd[3];
    uint8_t  app  = F.app;

    if (n > DM_VND_CHUNK)
        n = DM_VND_CHUNK;

    switch (vnd[0]) {
    case DM_FUNC_INFO:
        memset(vnd + 1, 0, DM_VND_LEN - 1);
        memcpy_P(vnd + 1, infoFixed, sizeof infoFixed);
        /* the fuses and lock bits: low, high, extended, lock at Z = 0, 3,
           2, 1 -- an SPMCSR write and an LPM within three cycles */
        for (uint8_t i = 0; i < 4; i++) {
            uint8_t sreg = SREG;
            asm volatile ("cli");
            vnd[DM_INFO_FUSES + i] = boot_lock_fuse_bits_get(-i & 3);
            SREG = sreg;
        }
        vnd[7] = !hidPassSet() ? DM_ST_UNLOCKED
               : F.unlocked ? DM_ST_PASSWORD | DM_ST_UNLOCKED : DM_ST_PASSWORD;
        vnd[DM_INFO_CORE] = mode | s.halted;
        if (app) {
            vnd[DM_INFO_APPVER] = flashByte(APP_VERSION);
            APP(APP_REQUEST, appReq)(vnd);
        }
        break;

    case DM_FUNC_UNLOCK:
        /* with an app, the app's (it has the window and the lockout, and
           asks hidUnlock() itself); without one, the core's alone */
        if (app)
            goto toApp;
        if (hidUnlock(vnd + DM_VND_DATA, n) != DM_PASS_RIGHT)
            refuse();
        memset(vnd + DM_VND_DATA, 0, DM_VND_CHUNK);     /* the password */
        break;

    case DM_FUNC_PAGE:
        /* the password, app or no app; while an app runs, the window too.
           Nothing after a commit: the app it checked is the one that starts. */
        if (!hidUnlocked() || F.commitWanted
            || (app && DM_WINDOW >= DM_WINDOW_TENTHS))
            refuse();
        else
            takePage(addr, n);
        break;

    case DM_FUNC_COMMIT:
        if (!F.update || F.pageWanted || !appValid())
            refuse();
        else
            F.commitWanted = 1;
        break;

    default:
    toApp:
        if (!app || !APP(APP_REQUEST, appReq)(vnd))
            refuse();
        break;
    }
}

/* usb.c's calls, from inside a SET_REPORT */
void core_vendor(void)
{
    vndAnswer();
}

void core_awake(void)
{
    F.awake = 1;
}

uint8_t hidAwake(void)
{
    return F.awake;
}

uint8_t *hidReport(void)
{
    return vnd;
}

/* As if unplugged and plugged back in: the host has to write the lock
   lights again before it counts as having a keyboard, and the session is
   locked. The first read after it is INFO's. Not from app_request(). */
void hidRestart(void)
{
    F.awake = 0;
    F.unlocked = 0;
    usb_detach();
    vnd[0] = DM_FUNC_INFO;
    vndAnswer();
    for (uint8_t i = 30; i; i--) {     /* 300 ms off the bus */
        wdt_reset();
        _delay_ms(10);
    }
    usb_init();
}

/* ---- writing flash ---- */

/* The SPM commands pageWrite() allows while it writes, 0 the rest of the
   time: each SPM takes its command from here at the last moment, so a CPU
   jumping into the middle of the writer (a sagging supply) does nothing. */
static volatile uint8_t spmArm;
#define SPM_ARM     (_BV(PGWRT) | _BV(PGERS) | _BV(SPMEN))

/* One SPM: cmd masked by spmArm, at z; then until it's done; then the
   app's section readable again. A fill takes its word in r1:r0. */
static void __attribute__((noinline)) spmDo(uint8_t cmd, uint16_t a)
{
    uint8_t t;
    asm volatile ("lds %0, %2\n\tand %0, %1\n\tout %3, %0\n\tspm"
                  : "=&d" (t) : "r" (cmd), "i" (&spmArm), "I" (_SFR_IO_ADDR(SPMCSR)), "z" (a));
    boot_spm_busy_wait();
}

static void __attribute__((noinline)) spmFill(uint16_t a, uint16_t w)
{
    asm volatile ("movw r0, %1\n\tldi r25, %2\n\tout %3, r25\n\tspm\n\tclr r1"
                  :: "z" (a), "r" (w), "M" (_BV(SPMEN)), "I" (_SFR_IO_ADDR(SPMCSR)) : "r25");
}

static void rwwOn(void)
{
    boot_rww_enable();
    boot_spm_busy_wait();
}

static void spmErase(uint16_t a)
{
    spmDo(_BV(PGERS) | _BV(SPMEN), a);
    rwwOn();
}

/* After a commit: off the bus, and a real reset, so the new app starts on
   a chip in its power-on state. The watchdog does it, and leaves a mark no
   start-up clears, so main() knows this reset was the core's own. */
static void NORETURN softReset(void)
{
    quiet();
    usb_detach();
    restartMark = RESTART_MARK;
    WDT_ON(WDTO_15MS);
    for (;;)
        ;
}

/* Page 0 goes last: any other page erases it first, so the board cannot
   boot an app that is half old and half new (the CRC covers page 0). */
static void pageWrite(void)
{
    uint16_t a = s.pageAt;

    spmArm = SPM_ARM;
    if (a != APP_START && flashWord(APP_START) != 0xFFFF)
        spmErase(APP_START);
    spmDo(_BV(PGERS) | _BV(SPMEN), a);
    for (uint8_t i = 0; i < PAGE; i += 2)
        spmFill(a + i, s.pageBuf[i] | ((uint16_t)s.pageBuf[i + 1] << 8));
    spmDo(_BV(PGWRT) | _BV(SPMEN), a);
    spmArm = 0;
    rwwOn();

    /* the answer the host reads next: the page, or a refusal if the flash
       does not hold what was sent */
    uint8_t ok = 1;
    for (uint8_t i = 0; i < PAGE; i++)
        if (flashByte(a + i) != s.pageBuf[i])
            ok = 0;
    vnd[0] = ok ? DM_FUNC_PAGE : DM_REFUSED;
    vnd[1] = (uint8_t)a;
    vnd[2] = a >> 8;
    F.pageWanted = 0;
    s.pageFill = 0;
}

/* The key slot erased, a byte at a time, with USB served between: before
   an update's first page, whatever app comes next must not find the key
   (layout.h). Bytes already erased cost nothing. */
static void wipeKey(void)
{
    for (uint8_t i = 0; i < TK_KEY_LEN; i++) {
        eeprom_update_byte((uint8_t *)(TK_KEY_ADDR + i), 0xFF);
        usb_poll();
    }
    F.keyWiped = 1;
}

/* The loop while pages arrive, and nothing of the app with it: an update
   never returns to the app, whose code is about to be rewritten. */
static void NORETURN __attribute__((noinline)) update(void)
{
    quiet();
    F.app = 0;
    F.update = 1;
    if (!F.keyWiped)
        wipeKey();
    for (;;) {
        turn();
        passPause();
        if (F.pageWanted)
            pageWrite();
        if (F.commitWanted && ++s.commitWait > 1000)    /* 100 ms: the host
                                                           reads the answer first */
            softReset();
    }
}

/* Called often, by the app or by the loop below. */
void corePoll(void)
{
    wdt_reset();                /* the app is alive: see main() */
    usb_poll();
    passPause();
    if (F.pageWanted)
        update();
}

/* Whether the app may run, from why the chip started (MCUSR's flags). A
   watchdog reset means the app stopped calling corePoll(), unless the core
   caused it (softReset()'s mark). A start with no reason at all is a jump
   into the core -- a crash, through the app's reset vector or not, which
   would only crash again. Either way the app is not started, and the core
   alone answers. A replug is a power-on, and runs it again. */
static uint8_t mayRun(uint8_t why)
{
    uint8_t own = restartMark == RESTART_MARK;
    restartMark = 0;
    if (why & _BV(WDRF))
        return own;
    return why != 0;
}

/* The app is set up before USB, under an 8 s watchdog, then 2 s per turn
   of its loop (corePoll() resets it). */
static void appStart(uint8_t why)
{
    uint8_t run = mayRun(why);
    if (!appValid())
        return;
    if (!run) {
        s.halted = DM_CORE_HALTED;
        return;
    }
    F.app = 1;
    WDT_ON(WDTO_8S);
    APP(APP_SETUP, appVoid)();
    WDT_ON(WDTO_2S);
}

int main(void)
{
    uint8_t why = MCUSR;
    MCUSR = 0;
    GPIOR0 = 0;
    DM_WINDOW = 0;              /* the seconds after a replug: layout.h */
    WDT_OFF();

    appStart(why);
    hidRestart();
    for (;;) {
        corePoll();
        if (F.app)
            APP(APP_LOOP, appVoid)();
        else
            turn();             /* the core alone: its session counts down */
    }
}
