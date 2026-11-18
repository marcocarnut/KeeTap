/*
 * A test app for the core (M1): exercises the core <-> app contract.
 *
 *   INFO     [5] = 0xA5 (the app's mark), [6] = APP_VER
 *   0x60     READ EEPROM: address, count -> data (ungated: tests only)
 *   0x61     WRITE EEPROM: address, count, data (behind the password)
 *   0x62     UNLOCK: hidUnlock(); refused unless right
 *   0x68     UPDATE: opens the update window again
 *   0x70     TYPE: presses and releases 'a' (usage 4)
 *   0x71     HANG: stops calling corePoll() (the watchdog must catch it)
 *   0x72     CRASH: jumps to 0
 *   0x73     SECS: [4..5] = tenths of a second counted, little-endian
 *
 * Counts the update window in GPIOR2 (layout.h) with Timer1, in tenths.
 */
#include <avr/io.h>
#include <avr/eeprom.h>
#include <stdint.h>
#include "core.h"

static uint8_t want;            /* 0x70..0x72, from app_request to app_loop */
static uint16_t tenths;
static uint8_t typing;          /* 0 idle, 1 press to send, 2 release to send */

void app_setup(void)
{
    DDRC |= _BV(PC7);           /* the Beetle's LED */
    TCCR1A = 0;
    TCCR1B = _BV(WGM12) | _BV(CS12) | _BV(CS10);    /* CTC, F_CPU/1024 */
    OCR1A  = F_CPU / 1024 / 10 - 1;                 /* a tenth of a second */
}

void app_loop(void)
{
    corePoll();
    if (TIFR1 & _BV(OCF1A)) {
        TIFR1 = _BV(OCF1A);
        tenths++;
        if (DM_WINDOW != 255)
            DM_WINDOW++;
        if (!(tenths % 5))
            PINC = _BV(PC7);    /* blink */
    }
    if (want == 0x70)
        typing = 1, want = 0;
    if (typing && hidReady()) {
        uint8_t r[HID_KBD_LEN] = { HID_REPORT_KBD, 0, 0, typing == 1 ? 4 : 0, 0, 0 };
        if (hidSend(r, sizeof r))
            typing = typing == 1 ? 2 : 0;
    }
    if (want == 0x71)
        for (;;) ;              /* no corePoll(): the watchdog's */
    if (want == 0x72)
        asm volatile ("jmp 0");
}

uint8_t app_request(uint8_t *v)
{
    uint16_t addr = v[1] | v[2] << 8;
    uint8_t n = v[3] > DM_VND_CHUNK ? DM_VND_CHUNK : v[3];
    switch (v[0]) {
    case 0x40:
        v[5] = 0xA5;
        v[6] = APP_VER;
        return 1;
    case 0x60:
        eeprom_read_block(v + DM_VND_DATA, (const void *)addr, n);
        return 1;
    case 0x61:
        if (!hidUnlocked())
            return 0;
        eeprom_update_block(v + DM_VND_DATA, (void *)addr, n);
        return 1;
    case 0x62:
        return hidUnlock(v + DM_VND_DATA, v[3]) == DM_PASS_RIGHT;
    case 0x68:
        DM_WINDOW = 0;
        return 1;
    case 0x70: case 0x71: case 0x72:
        want = v[0];
        return 1;
    case 0x73:
        v[4] = tenths & 0xFF;
        v[5] = tenths >> 8;
        return 1;
    }
    return 0;
}
