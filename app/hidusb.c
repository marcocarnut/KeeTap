/*
 * The app's half of what v1's DigiHidUSB did: see hidusb.h.
 *
 * DigiMacro's app/hidusb.c, brought to KeeTap's 32U4 core: the clock on the
 * 32U4's Timer1, no serial to make (the core says the chip's own), and READ
 * and WRITE confined to DigiMacro's 512-byte map -- the upper half of the
 * EEPROM is KeeTap's, and holds the signer's key.
 */
#include <stdint.h>
#include <string.h>
#include <avr/io.h>
#include <avr/boot.h>
#include <avr/interrupt.h>
#include <avr/eeprom.h>

#include "core.h"
#include "hidusb.h"
#include "keymap_us.h"
#include "clocklearn.h"

#include "rng.h"
#include "signer.h"
#ifdef RNG_PROBE
void rngProbe(uint8_t *v);     /* keetap.c */
void rngProbeSamples(uint8_t *v);   /* rng.c */
void rngProbeWdt(uint8_t *v);
#include "rng.h"
#endif
#ifdef PAD_PROBE
void padProbe(uint8_t *v);     /* keetap.c */
void beepProbe(uint8_t *v);
#endif

/* ===================================================================== */
/* Time                                                                  */
/* ===================================================================== */

/* Timer1 in CTC mode, CK/64 and a compare at 250: a tick every 1.000 ms
   off the crystal. Timer0 is the remote's (keetap.c). The core uses no
   interrupts, so nothing here has to let one in. */
static volatile uint16_t ms;    /* sixteen bits: all anything here compares,
                                   and half the interrupt of thirty-two */
static uint8_t tenth;

/* The clock, for {totp}: seconds since 1970 and milliseconds into the
   second, as DigiMacro 19 keeps it -- set by the page (CLOCK, behind the
   hold and the password) or by digimacro-host (KEYAUTH with the time), and
   lost at a replug.

   The Beetle's 16 MHz is a ceramic resonator, not a crystal: measured
   (2026-11-19), it runs +880 ppm fast, 76 s a day. So, as DigiMacro 19
   does, the clock counts the host's time: the USB controller's frame
   number (UDFNUM, 11 bits) moves once a millisecond with the host's
   crystal. clock_poll() adds the frames since it last looked -- it must
   look within 2.048 s, and hidPoll() does, all the time. While the host
   sleeps there are no frames, and the clock runs on the timer's
   milliseconds instead, corrected by the error frames-against-ticks has
   shown (clk_ppm), so a night's sleep costs little. */
static uint32_t clk_s;
static uint16_t clk_ms;
static uint8_t  clk_ok;         /* it has been set since power-on */
static uint16_t clk_frame, clk_tick;    /* where clock_poll() last looked */
static int16_t  clk_ppm;        /* the timer's error, ticks against frames */
static int32_t  clk_frac;       /* its correction owed, in ppm-ms */
static uint32_t cal_frames, cal_ticks;  /* frames and ticks while both ran */
static int16_t  clk_trim;       /* the owner's, on top: 0.01 ppm (TK_CLOCK_TRIM) */
static int32_t  clk_tfrac;      /* its correction owed, in 0.01 ppm-ms */
static uint8_t  clk_frames;     /* the last poll went by the frames */

/* The trim, learned (clocklearn.h): from one set to the next, kept here --
   a replug loses the clock, and what it was measured against with it. */
static uint32_t lrn_since;      /* the set this interval began at, seconds */
static uint32_t lrn_timer_ms;   /* of it, kept by the timer */
static int32_t  lrn_acc_ms;     /* what the sets too soon to judge took out */
static uint8_t  lrn_on;         /* an interval running, the trim unchanged */
static uint8_t  lrn_what = CLK_LEARN_NONE;      /* the last set's verdict */
static int16_t  lrn_corr;       /* ...the correction it applied, 0.01 ppm */
static int32_t  lrn_err_ms;     /* ...what it found the clock off by */
static uint32_t lrn_span_s;     /* ...over how long */

/* It also counts the core's update window, in tenths (layout.h). */
ISR(TIMER1_COMPA_vect)
{
    ms++;
    if (++tenth == 100) {
        tenth = 0;
        uint8_t w = DM_WINDOW + 1;
        if (w) DM_WINDOW = w;           /* stops at 0xFF */
    }
}

uint16_t millis(void)
{
    uint8_t sreg = SREG;
    cli();
    uint16_t m = ms;
    SREG = sreg;
    return m;
}

static inline uint16_t ticks(void) { return (uint16_t)millis(); }

/* The frame number, read so that a carry between the two bytes can't
   show up as a jump of 256. */
static uint16_t frame(void)
{
    uint8_t h, l;
    do {
        h = UDFNUMH;
        l = UDFNUML;
    } while (h != UDFNUMH);
    return l | (uint16_t)(h & 7) << 8;
}

static void clock_add(uint16_t m)
{
    /* the trim: m ms plus m * trim * 1e-8 */
    clk_tfrac += (int32_t)m * clk_trim;
    int8_t fix = clk_tfrac / 100000000L;
    clk_tfrac -= (int32_t)fix * 100000000L;
    if (fix < 0 && (uint16_t)-fix > m) {        /* not enough to take from: */
        clk_tfrac += (int32_t)fix * 100000000L; /* owe it to the next */
        fix = 0;
    }
    clk_ms += m + fix;
    while (clk_ms >= 1000) {
        clk_ms -= 1000;
        clk_s++;
    }
}

/* The trim, from the EEPROM: at power-on and after every WRITE. A trim
   changed in the middle of an interval leaves nothing to learn from it. */
static void clock_trim_load(void)
{
    uint16_t t = eeprom_read_word((const uint16_t *)TK_CLOCK_TRIM);
    int16_t trim = t == 0xFFFF ? 0 : (int16_t)t;
    if (trim != clk_trim)
        lrn_on = 0;
    clk_trim = trim;
}

/* The clock brought up to now: by the host's frames when they are coming
   and agree with the timer to within a sixteenth, by the corrected timer
   when not (the host asleep, or a gap over the counter's 2.048 s).

   The agreement window must be symmetric. Polled a tick at a time, a
   frame and a tick that swap order give df 2 then 0 for dt 1 and 1; the
   frames must take both or the sum stops telescoping. App 19 accepted
   the 2 and refused the 0 (the timer's 1 counted instead): a millisecond
   gained at every swap, +45% on the board (2026-11-19).

   And it must be judged over 16 ms or more. A tick at a time, frames that
   have stopped (the host asleep) give df 0 for dt 1, within the window's
   two: app 22 took that as the frames agreeing, and its clock stood still
   while the host slept (seen in the simulator, which makes no frames,
   2026-11-20). Over 16 ms, 0 frames against 16 ticks is plainly refused.
   Only a read or a set (exact) brings in the last few ms before that. */
static void clock_poll(uint8_t exact)
{
    uint16_t f = frame(), t = ticks();
    uint16_t df = (f - clk_frame) & 0x7FF, dt = t - clk_tick;

    if (!dt || (dt < 16 && !exact))
        return;
    clk_frame = f;
    clk_tick = t;
    int16_t off = (int16_t)df - (int16_t)dt;
    if (dt < 2000 && off <= (int16_t)(dt / 16 + 2) && -off <= (int16_t)(dt / 16 + 2)) {
        clock_add(df);
        clk_frames = 1;
        cal_frames += df;
        cal_ticks += dt;
        if (cal_ticks >= 60000) {       /* a minute of both: the timer's error */
            int32_t e = (int32_t)(cal_ticks - cal_frames) * 1000000 / (int32_t)cal_ticks;
            if (e > -5000 && e < 5000)  /* a resonator's, not nonsense */
                clk_ppm = e;
            cal_frames = cal_ticks = 0;
        }
        return;
    }
    clk_frames = 0;
    if (lrn_timer_ms < 0xFFFF0000UL)
        lrn_timer_ms += dt;
    clk_frac -= (int32_t)dt * clk_ppm;  /* fast by clk_ppm: take it back */
    int16_t fix = clk_frac / 1000000;
    clk_frac -= (int32_t)fix * 1000000;
    clock_add(dt + fix);
}

/* That second taken as beginning now: the senders wait for a second to
   begin before sending. */
void hidClockSet(uint32_t t)
{
    clock_poll(1);
    if (clk_ok) {               /* it was running: how far off is it? */
        if (!lrn_on) {
            lrn_what = CLK_LEARN_CHANGED;
        } else if (clk_s - t + 2000 < 4000) {   /* within 2000 s, either way */
            int16_t trim = clk_trim;
            lrn_err_ms = lrn_acc_ms + (int32_t)(clk_s - t) * 1000 + clk_ms;
            lrn_span_s = t - lrn_since;
            lrn_what = clk_learn(lrn_err_ms, lrn_span_s, lrn_timer_ms,
                                 &trim, &lrn_corr);
            if (lrn_what == CLK_LEARN_APPLIED) {
                eeprom_update_word((uint16_t *)TK_CLOCK_TRIM, trim);
                clk_trim = trim;
                clk_tfrac = 0;
            } else if (lrn_what == CLK_LEARN_SHORT && lrn_span_s < CLK_LEARN_MIN_S) {
                /* Too soon -- the page sets the clock whenever it opens:
                   the interval goes on, owed what this set took out. */
                lrn_acc_ms = lrn_err_ms;
                clk_s = t;
                clk_ms = 0;
                clk_frac = 0;
                return;
            }
        } else {
            lrn_what = CLK_LEARN_BIG;
            lrn_err_ms = 0;
            lrn_span_s = 0;
        }
    }
    lrn_since = t;
    lrn_timer_ms = 0;
    lrn_acc_ms = 0;
    lrn_on = 1;
    clk_s = t;
    clk_ms = 0;
    clk_frac = 0;
    clk_ok = 1;
}

uint8_t hidClock(uint32_t *t, uint16_t *m)
{
    clock_poll(1);
    *t = clk_s;
    if (m) *m = clk_ms;
    return clk_ok;
}

/* ===================================================================== */
/* The window                                                            */
/* ===================================================================== */

static uint16_t allowUntil;
static uint8_t  allowOpen;
static uint8_t  restartWanted;
static uint16_t restartAsked;

/* Whatever the last request carried or the last answer held -- a password,
   a key, a chunk of EEPROM -- stays in the report until the next one,
   and anybody who can reach the device can read it back. So it is wiped
   wherever it might have held something, and when the window closes. */
static void wipe(void)
{
    memset(hidReport() + DM_VND_DATA, 0, DM_VND_CHUNK);
}

void hidAllow(uint16_t t)
{
    allowUntil = ticks() + t;
    allowOpen = 1;
}

/* Must be asked at least every 32 seconds or so while the window might be
   open: the comparison is sixteen bits of milliseconds, and asked later than
   that it would read an expired window as open again. */
uint8_t hidAllowed(void)
{
    if (allowOpen && (int16_t)(ticks() - allowUntil) >= 0) {
        allowOpen = 0;
        hidLock();              /* the session ends with the window */
        /* Not INFO's answer, which holds nothing secret -- and INFO asks
           this while filling itself in, so wiping would wipe the core's
           half of it: its version, the region, the page size. */
        if (hidReport()[0] != DM_FUNC_INFO) wipe();
    }
    return allowOpen;
}

/* ===================================================================== */
/* Start                                                                 */
/* ===================================================================== */

/* No serial to make: the core spells the chip's own (core/usb.c). The
   bytes at DM_SERIAL_ADDR stay where DigiMacro has them, unused. */
void hidBegin(void)
{
    clock_trim_load();
    TCCR1A = 0;
    TCCR1B = (1 << WGM12) | (1 << CS11) | (1 << CS10);
    OCR1A  = F_CPU / 64 / 1000 - 1;
    TIMSK1 |= (1 << OCIE1A);
    sei();                      /* the core leaves them off: the app's own */
}

/* ===================================================================== */
/* The loop                                                              */
/* ===================================================================== */

/* RESTART is noted when it arrives and done here, a moment later: it
   arrives inside the USB driver, and the host has not yet seen the
   request complete. */
void hidPoll(void)
{
    corePoll();
    clock_poll(0);
    if (restartWanted && (uint16_t)(ticks() - restartAsked) > 50) {
        restartWanted = 0;
        allowOpen = 0;
        hidKeyForget();         /* as if replugged: the key goes */
        wipe();
        hidRestart();
    }
}

/* ===================================================================== */
/* Typing                                                                */
/* ===================================================================== */

/* The keyboard's report or the mouse's: its id says which, and so how long */
static void sendRaw(const uint8_t *r)
{
    uint16_t t = ticks();

    while (!hidSend(r, r[0] == HID_REPORT_KBD ? HID_KBD_LEN : 4)) {
        corePoll();
        if ((uint16_t)(ticks() - t) > 50) return;   /* the host is not asking */
    }
}

static uint8_t kbd[HID_KBD_LEN];

static void __attribute__((noinline)) sendReport(uint8_t modifier, uint8_t key)
{
    kbd[0] = HID_REPORT_KBD;
    kbd[1] = modifier;
    kbd[3] = key;
    sendRaw(kbd);
}

/* The mouse. A TV takes only a relative one, so the board keeps where it
   put the cursor, in the page's steps -- 128 across, 64 down -- and moves by
   the difference: both axes together while each has a way to go, then
   straight on. A move to 0 slams against that edge instead, fast, so the
   cursor ends there wherever it was -- {0,0} is home, and a macro that
   starts there is right whatever moved the cursor meanwhile. A step is 8
   counts, as two reports of 4, slowly, so that acceleration scales every
   step alike; {x*a,y*b} makes them 4a and 4b for one move.
   test/pointer_test.c runs this code, from here to hidPoint()'s end. */
static uint8_t ptr[4];          /* id, buttons, dx, dy */
static uint8_t ptrX, ptrY, ptrToX;
static uint8_t ptrS[2];         /* the next move's counts a report, x and y, xor 4 */

static void ptrSend(int8_t dx, int8_t dy)
{
    ptr[0] = HID_REPORT_PTR;
    ptr[2] = dx;
    ptr[3] = dy;
    sendRaw(ptr);
    sendRaw(ptr);
}

/* One axis a step nearer, by s counts: what to send for it */
static int8_t __attribute__((noinline)) ptrStep(uint8_t *at, uint8_t to, uint8_t s)
{
    if (*at < to) { ++*at; return s; }
    if (*at > to) { --*at; return -s; }
    return 0;
}

void __attribute__((noinline)) hidPoint(uint8_t what)
{
    if (what & 0x80) { ptrToX = what & 0x7F; return; }  /* y moves */
    if (what & 0x40) {
        /* Both axes a step at a time, while each still has a way to go:
           a diagonal, then straight on */
        uint8_t toY = what & 0x3F;
        /* to an edge: 30 steps of 127, fast, which acceleration only
           lengthens */
        if (!ptrToX) { ptrX = 30; ptrS[0] = 127 ^ 4; }
        if (!toY) { ptrY = 30; ptrS[1] = 127 ^ 4; }
        while (ptrX != ptrToX || ptrY != toY) {
            int8_t dx = ptrStep(&ptrX, ptrToX, ptrS[0] ^ 4);
            ptrSend(dx, ptrStep(&ptrY, toY, ptrS[1] ^ 4));
        }
        ptrS[0] = ptrS[1] = 0;  /* the scale is the one move's */
        return;
    }
    if (!(what & PTR_BUTTONS)) {    /* {x*a,y*b}'s scale, before the move */
        ptrS[(what >> 4) & 1] = (what & 0x0F) ^ 4;
        return;
    }
    ptr[1] = what & 3;          /* the buttons down now: none is a release */
    ptrSend(0, 0);
    if (what & PTR_CLICK) {     /* ...and up again */
        ptr[1] = 0;
        ptrSend(0, 0);
    }
}

void hidKey(uint8_t modifier, uint8_t key)
{
    sendReport(modifier, key);
    sendReport(0, 0);
}

/* A character as a US keyboard types it; nothing for one it has no key for.
   The layout is the app's to choose, which is why it is up here and not in
   the core, which could never change it. */
void hidTypeChar(char c, uint8_t mod)
{
    uint8_t entry;

    switch (c) {
    case '\r':
    case '\n': hidKey(mod, 0x28); return;
    case '\t': hidKey(mod, 0x2B); return;
    case '\b': hidKey(mod, 0x2A); return;
    }
    if (c < KEYMAP_FIRST || c > KEYMAP_LAST) return;
    entry = pgm_read_byte(&keymapUS[(uint8_t)c - KEYMAP_FIRST]);
    if (entry == 0) return;
    if (entry & KEYMAP_SHIFT) mod |= 0x02;
    hidKey(mod, entry & 0x7F);
}

/* ===================================================================== */
/* Requests                                                              */
/* ===================================================================== */

/* Whether an address is in the part of the EEPROM READ and WRITE reach:
   the table and the settings, up to the key area (layout.h), which only
   the signer's own code ever touches. INFO says it as the EEPROM's size. */
#define DM_EE_SIZE      TK_KEY_ADDR
#define IN_EEPROM(a)    ((uint16_t)(a) < DM_EE_SIZE)

#if DM_ST_OPEN != 1
#error "INFO takes hidAllowed()'s 0 or 1 as DM_ST_OPEN"
#endif

/* From inside the USB driver: answer at once, and leave anything slow for
   hidPoll(). */
uint8_t app_request(uint8_t *v)
{
    uint16_t addr = v[1] | ((uint16_t)v[2] << 8);
    uint8_t  n    = v[3];
    uint8_t *d    = v + DM_VND_DATA;
    uint8_t  f    = v[0];

    if (n > DM_VND_CHUNK) n = DM_VND_CHUNK;

    /* No gate: the worst LEARN does is type the remote's next button as hex
       rather than play it, once, and it reads nothing. */
    if (f == DM_FUNC_LEARN) {
        hidLearn();
        return 1;
    }

    switch (f) {
    case DM_FUNC_INFO:
        /* The core has filled in what it knows. INFO answers whatever the
           gates say: it tells a page what it would have to do. */
        v[DM_INFO_EESIZE]     = (uint8_t)DM_EE_SIZE;
        v[DM_INFO_EESIZE + 1] = (uint8_t)(DM_EE_SIZE >> 8);
        v[DM_INFO_STATE] |= hidAllowed()     /* 0 or 1: DM_ST_OPEN */
                          | hidLockState()
                          | hidKeyState();
        for (uint8_t i = 0; i < TK_SERIAL_LEN; i++)  /* the USB serial's bytes */
            v[TK_INFO_SERIAL + i] = boot_signature_byte_get(0x0E + i);
        return 1;

    case DM_FUNC_KEYAUTH:
        /* No gate: the point is a program on the host doing it with nobody
           at the board. It can do nothing else. */
        if (!hidKeyAuth(d, n)) goto refuse;
        goto done;              /* the key, whether it was right or not */

    case DM_FUNC_PROVE:
        /* No gate either: its answer is all it gives, and that is what a
           client checks before it sends the key above. */
        if (!hidProve(d, n)) goto refuseKept;
        return 1;


    case DM_FUNC_CLOCK:
        if (n == 0) {           /* reading it: no gate */
            uint32_t t;
            uint16_t m;
            uint8_t ok = hidClock(&t, &m);
            for (uint8_t i = 0; i < 4; i++) d[i] = t >> (8 * i);
            d[4] = m;
            d[5] = m >> 8;
            d[6] = ok;
            d[7] = clk_trim;    /* [11..12] the trim, 0.01 ppm */
            d[8] = clk_trim >> 8;
            d[9] = clk_ppm;     /* [13..14] the timer's error, learned, ppm */
            d[10] = clk_ppm >> 8;
            d[11] = clk_frames; /* [15] going by the host's frames */
            /* the trim, learned: [16] the last set's verdict
               (clocklearn.h), [17..18] its correction, [19..22] what it
               found the clock off by, ms, [23..26] over how many seconds;
               [27..30] seconds into the interval now running, [31] 1 if
               one is (set since power-on, the trim unchanged), [32..35]
               how much of it the timer kept, ms */
            d[12] = lrn_what;
            d[13] = lrn_corr;
            d[14] = lrn_corr >> 8;
            for (uint8_t i = 0; i < 4; i++) {
                d[15 + i] = lrn_err_ms >> (8 * i);
                d[19 + i] = lrn_span_s >> (8 * i);
                d[23 + i] = (t - lrn_since) >> (8 * i);
                d[28 + i] = lrn_timer_ms >> (8 * i);
            }
            d[27] = ok && lrn_on;
            return 1;
        }
        break;                  /* setting it: both gates, below */

    case DM_FUNC_UPDATE:
    case DM_FUNC_RESTART:
    case DM_FUNC_READ:
    case DM_FUNC_WRITE:
    case DM_FUNC_UNLOCK:
    case DM_FUNC_SETPASS:
        break;

#ifdef RNG_PROBE
    case 0x7B:
        rngProbe(v);            /* raw entropy, for measuring: never in a release */
        return 1;
    case 0x7A:
        rngProbeSamples(v);     /* the pool's own bandgap samples, as absorbed */
        return 1;
    case 0x79:
        rngProbeWdt(v);         /* the boot's watchdog intervals */
        return 1;
    case 0x78:                  /* the pool: [4] status, [5..20] 16 bytes */
        v[4] = rng_status();
        if (!rng_get(v + 5, 16))
            memset(v + 5, 0, 16);
        return 1;
#endif
    /* The signer (signer.c). None of these needs a gate: SHARE is the
       agent's, and a wrong one is refused; a request does nothing until
       somebody taps {sign N}. KEYGEN, which replaces a key, needs both. */
    case TK_FUNC_SIGNER:        /* [4] slots stored, [5] unlocked, [6] share
                                   given, [7] tuples, [8] pool, [9] request
                                   waiting, [10..11] the last comb job, ms */
        d[0] = signer_stored();
        d[1] = signer_ready();
        d[2] = signer_has_share();
        d[3] = signer_tuples();
        d[4] = rng_status();
        d[5] = signer_pending();
        d[6] = (uint8_t)signer_last_ms();
        d[7] = signer_last_ms() >> 8;
        return 1;
    case TK_FUNC_SHARE:         /* count 32 */
        if (n != 32 || !signer_share(d)) goto refuse;
        goto done;
    case TK_FUNC_RANDOM:        /* -> [3] 32, and 32 bytes; 0: not seeded */
        /* The board as a random number generator, for anybody (PractRand
           over tools/ktrand.py). The same squeeze the signer's keys and
           nonces come from, ratchet and all (rng.c): what comes out is the
           sponge's rate after a permutation, its 256-bit capacity never,
           so it says nothing of what the signer gets before or after.
           [1..2] stay as asked, to tell one's own answer by. */
        if (rng_get(d, 32)) {
            v[3] = 32;
        } else {
            v[3] = 0;
            memset(d, 0, 32);
        }
        return 1;
    case TK_FUNC_PUBKEY: {      /* [1] slot, [2] 0/1: x or y */
        uint8_t pub[64];
        v[3] = signer_public(v[1], pub) ? 32 : 0;
        memcpy(d, pub + (v[2] ? 32 : 0), 32);
        memset(pub, 0, sizeof pub);
        return 1;
    }
    case TK_FUNC_SIGN:          /* [1] slot, [2] id, count 32: the digest ->
                                   [4] SIGNER_PENDING, or why not */
        if (n != 32) goto refuse;
        d[0] = signer_request(v[1], v[2], d);
        memset(d + 1, 0, 31);
        return 1;
    case TK_FUNC_RESULT: {      /* [2] id, [1] 0/1: r or s -> [1] the
                                   state, [3] 32 and the half when OK */
        uint8_t sig[64], half = v[1];
        v[1] = signer_result(v[2], sig);
        v[3] = v[1] == SIGNER_OK ? 32 : 0;
        if (v[3]) memcpy(d, sig + (half ? 32 : 0), 32);
        memset(sig, 0, sizeof sig);
        return 1;
    }
    case TK_FUNC_CANCEL:        /* [2] id */
        signer_cancel(v[2]);
        return 1;
    case TK_FUNC_KEYGEN:        /* [1] slot: both gates, below */
        break;

#ifdef PAD_PROBE
    case 0x7E:
        /* A build for tuning the pad only (make PAD_PROBE=1): its live
           readings, ungated. Never in a release: a host watching the pad
           would see codes being tapped. */
        padProbe(v);
        return 1;
    case 0x7D:
        beepProbe(v);           /* [4..5] Hz, [6..7] ms */
        return 1;
#endif

    default:
        return 0;               /* the core refuses it */
    }

    /* Two gates: the window says somebody is at the board, the password
       that they are the right somebody. Both, or neither if no password is
       set; UNLOCK is how the second is passed. */
    if (!hidAllowed() || (f != DM_FUNC_UNLOCK && !hidUnlocked()))
        goto refuse;            /* refused, it may still carry a password */

    switch (f) {
    case DM_FUNC_UPDATE:
        /* Somebody at the board, with the password: the core may take
           pages for the next six seconds. */
        DM_WINDOW = 0;
        break;

    case TK_FUNC_KEYGEN:
        /* Somebody at the board, with the password, and the agent's share
           given: the old key in the slot is gone, the new one comes. */
        if (!signer_keygen(v[1])) goto refuse;
        break;

    case DM_FUNC_CLOCK:
        if (n != 4) goto refuse;
        hidClockSet(d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24);
        break;

    case DM_FUNC_RESTART:
        restartWanted = 1;
        restartAsked = ticks();
        break;

    case DM_FUNC_UNLOCK: {
        /* The core checks it and keeps the session; what it means for the
           lockout is the firmware's. One turned away unread counts for
           nothing. */
        uint8_t r = hidUnlock(d, n);
        if (r == DM_PASS_RIGHT) {
            if (hidPassSet()) hidPassRight();
            goto done;
        }
        if (r == DM_PASS_WRONG) hidPassWrong();
        goto refuse;
    }

    case DM_FUNC_SETPASS:
        /* Zero bytes clears it. Reaching here at all meant getting past both
           gates; the new one is then given to the core, so the session goes
           on under it. */
        if (n > DM_PASS_LEN) goto refuse;
        for (uint8_t i = 0; i < DM_PASS_LEN; i++)
            eeprom_update_byte((uint8_t *)(DM_PASS_ADDR + i),
                               n == 0 ? 0xFF : (i < n ? d[i] : 0));
        hidPassChanged();
        hidUnlock(d, n);
        goto done;

    case DM_FUNC_READ:
        for (; n; n--, addr++)
            *d++ = IN_EEPROM(addr) ? eeprom_read_byte((const uint8_t *)addr)
                                   : 0xFF;
        break;

    case DM_FUNC_WRITE:
        /* All but the signer's own: the share's check and the slots'
           counters (layout.h). Written back from a backup, an older
           counter would have the next key reuse a keystream, and another
           check would let another share unwrap the keys into nonsense. */
        for (; n && IN_EEPROM(addr); n--, addr++, d++)
            if (addr < TK_SIGNER_OWN || addr >= TK_SIGNER_OWN + TK_SIGNER_OWN_LEN)
                eeprom_update_byte((uint8_t *)addr, *d);
        clock_trim_load();      /* it might have been the trim */
        hidKeyForget();         /* the secrets, or their check value, may
                                   not be what the key was for any more */
        goto done;              /* it might have been the password */
    }
    return 1;

    /* The ways out that wipe what the request carried, refused or not */
refuse:
    wipe();
refuseKept:                     /* PROVE's: it carried nothing secret */
    v[0] = DM_REFUSED;
    return 1;
done:
    wipe();
    return 1;
}
