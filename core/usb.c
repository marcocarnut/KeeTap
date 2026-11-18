/*
 * The core's USB device: the 32U4's own controller, polled (no interrupts),
 * presenting DigiMacro's HID personality -- one HID interface carrying the
 * keyboard (report 1), the 36-byte vendor feature report (report 2, what the
 * page talks to) and a relative mouse (report 3), plus an interface of vendor
 * class with no endpoints, for WebUSB on Android Chrome (which won't claim a
 * HID interface; the board takes the same feature reports sent there).
 *
 * The engine is EPDPages' (../EPDPages/src/usbdev.c): the same register
 * handling and the same send routine, which also spells the serial number
 * from the chip's signature row as it goes out (20 hex digits, as LUFA has
 * them). DigiMacro's report descriptor is copied byte for byte.
 */
#include <avr/boot.h>
#include <avr/io.h>
#include <avr/pgmspace.h>
#include <stdbool.h>

#include "core.h"
#include "usb.h"

#define USB_VID        0x16C0           /* obdev's shared keyboard ID, as */
#define USB_PID        0x27DB           /* DigiMacro's, until pid.codes */
#define EP_KBD         1
#define EP_KBD_SIZE    8

#define STR_MANUFACTURER  1
#define STR_PRODUCT       2
#define STR_SERIAL        3

#if F_CPU == 16000000
#define PLL_PSC  _BV(PINDIV)
#else
#define PLL_PSC  0
#endif

/* ---- descriptors ---- */

/* DigiMacro's, unchanged (../DigiMacro/core/core.c): the keyboard with its
 * lock lights, the vendor collection's one feature report, the mouse. */
static const uint8_t PROGMEM reportDesc[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x85, HID_REPORT_KBD,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x03,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x03,
    0x95, 0x03, 0x75, 0x08, 0x25, 0x65,
    0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0xC0,

    0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01,
    0x85, HID_REPORT_VND,
    0x09, 0x02, 0x26, 0xFF, 0x00,
    0x95, DM_VND_LEN, 0xB1, 0x02,
    0xC0,

    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,
    0x85, HID_REPORT_PTR,
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
    0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F,
    0x75, 0x08, 0x95, 0x02, 0x81, 0x06,
    0xC0, 0xC0
};

static const uint8_t PROGMEM deviceDesc[] = {
    18, 1,
    0x00, 0x02,                         /* USB 2.0 */
    0, 0, 0,                            /* class: by interface */
    64,                                 /* EP0 */
    USB_VID & 0xFF, USB_VID >> 8,
    USB_PID & 0xFF, USB_PID >> 8,
    0x00, 0x01,                         /* release 1.00 */
    STR_MANUFACTURER, STR_PRODUCT, STR_SERIAL,
    1,
};

#define CONFIG_SIZE  (9 + 9 + 9 + 7 + 9)
#define HID_DESC_AT  (9 + 9)
static const uint8_t PROGMEM configDesc[] = {
    9, 2, CONFIG_SIZE, 0, 2, 1, 0, 0x80, 50,    /* 2 interfaces, 100 mA */
    9, 4, 0, 0, 1, 3, 0, 0, 0,                  /* 0: HID, not boot, 1 endpoint */
    9, 0x21, 0x11, 0x01, 0, 1, 0x22,            /* HID 1.11, one report descriptor */
        sizeof reportDesc & 0xFF, sizeof reportDesc >> 8,
    7, 5, 0x80 | EP_KBD, 3, EP_KBD_SIZE, 0, 10, /* interrupt IN, 10 ms */
    9, 4, 1, 0, 0, 0xFF, 0, 0, 0,               /* 1: vendor, no endpoints (WebUSB) */
};
_Static_assert(sizeof configDesc == CONFIG_SIZE, "configuration's length");

#define W(c)  (c), 0                    /* a UTF-16 character */
static const uint8_t PROGMEM strLang[] = { 4, 3, 0x09, 0x04 };
static const uint8_t PROGMEM strMaker[] = {
    2 + 2 * 14, 3, W('p'), W('o'), W('s'), W('t'), W('c'), W('o'), W('g'),
    W('i'), W('t'), W('o'), W('.'), W('o'), W('r'), W('g'),
};
static const uint8_t PROGMEM strProduct[] = {
    2 + 2 * 6, 3, W('T'), W('a'), W('p'), W('K'), W('e'), W('y'),
};
#undef W
static const uint8_t PROGMEM zeros[2] = { 0, 0 };

/* ---- state ---- */

static uint8_t config;                  /* SET_CONFIGURATION's, 0: none */
static uint8_t idleRate;
static const uint8_t PROGMEM kbdIdle[HID_KBD_LEN] = { HID_REPORT_KBD };  /* no keys */

/* ---- the controller ---- */

static void ep_setup(uint8_t n, uint8_t cfg0, uint8_t cfg1)
{
    UENUM   = n;
    UECONX  = _BV(EPEN);
    UECFG0X = cfg0;
    UECFG1X = cfg1 | _BV(ALLOC);
}

void usb_init(void)
{
    config = 0;
    UHWCON = _BV(UVREGE);
    USBCON = _BV(USBE) | _BV(FRZCLK);
    PLLCSR = PLL_PSC;
    PLLCSR = PLL_PSC | _BV(PLLE);
    while (!(PLLCSR & _BV(PLOCK)));
    USBCON = _BV(USBE) | _BV(OTGPADE);
    UDIEN  = 0;
    UDINT  = 0;
    UDCON  = 0;                         /* attach, full speed */
}

/* off the bus: the host sees it unplugged */
void usb_detach(void)
{
    UDCON  = _BV(DETACH);
    USBCON = _BV(FRZCLK);
    PLLCSR = 0;
    UHWCON = 0;
    config = 0;
}

/* ---- control transfers ---- */

/* until the host is ready for an IN packet (true), or ends the stage */
static bool in_ready(void)
{
    while (!(UEINTX & (_BV(TXINI) | _BV(RXOUTI))));
    return UEINTX & _BV(TXINI);
}

/* a status stage with no data: an empty IN packet */
static void ack(void)
{
    in_ready();
    UEINTX &= ~_BV(TXINI);
}

#define SRC_RAM     0
#define SRC_ROM     1
#define SRC_SERIAL  2

/* EPDPages' usbdev_send, unchanged: the data stage of a request asking for
 * up to want bytes, len bytes from p (flash, RAM, or the serial's string
 * descriptor made as it goes out from the signature row), in packets, then
 * the host's status stage. In: r25:24 p, r23:22 len, r21:20 want, r18 src. */
void usbdev_send(const uint8_t* p, uint16_t len, uint16_t want, uint8_t src);
#define send(p, len, want, src)  usbdev_send((p), (len), (want), (src))
asm (
"	.section .text.usbdev_send,\"ax\",@progbits\n"
"	.global usbdev_send\n"
"	.type usbdev_send, @function\n"
"usbdev_send:\n"
"	movw r26, r24\n"
"	cp   r20, r22\n"
"	cpc  r21, r23\n"
"	brsh 1f\n"
"	movw r22, r20\n"
"1:	clt\n"
"	cp   r22, r20\n"
"	cpc  r23, r21\n"
"	brsh 2f\n"
"	mov  r24, r22\n"
"	andi r24, 63\n"
"	brne 2f\n"
"	set\n"
"2:	lds  r24, 0xE8\n"
"	andi r24, (1 << 0) | (1 << 2)\n"
"	breq 2b\n"
"	lds  r24, 0xE8\n"
"	sbrs r24, 0\n"
"	rjmp 9f\n"
"	ldi  r25, 64\n"
"	cp   r22, r25\n"
"	cpc  r23, r1\n"
"	brsh 3f\n"
"	mov  r25, r22\n"
"3:	sub  r22, r25\n"
"	sbc  r23, r1\n"
"4:	subi r25, 1\n"
"	brcs 8f\n"
"	cpi  r18, 1\n"
"	brne 5f\n"
"	movw r30, r26\n"
"	lpm  r24, Z\n"
"	rjmp 7f\n"
"5:	brsh 6f\n"
"	ld   r24, X\n"
"	rjmp 7f\n"
"6:	ldi  r24, 2 + 2 * 20\n"
"	cpi  r26, 0\n"
"	breq 7f\n"
"	ldi  r24, 3\n"
"	cpi  r26, 1\n"
"	breq 7f\n"
"	ldi  r24, 0\n"
"	sbrc r26, 0\n"
"	rjmp 7f\n"
"	mov  r19, r26\n"
"	subi r19, 2\n"
"	mov  r30, r19\n"
"	lsr  r30\n"
"	lsr  r30\n"
"	subi r30, -0x0E\n"
"	clr  r31\n"
"	ldi  r24, 0x21\n"
"	out  0x37, r24\n"
"	lpm  r24, Z\n"
"	sbrc r19, 1\n"
"	swap r24\n"
"	andi r24, 15\n"
"	cpi  r24, 10\n"
"	brlo 10f\n"
"	subi r24, -('A' - 10 - '0')\n"
"10:	subi r24, -'0'\n"
"7:	adiw r26, 1\n"
"	sts  0xF1, r24\n"
"	rjmp 4b\n"
"8:	lds  r24, 0xE8\n"
"	andi r24, ~(1 << 0)\n"
"	sts  0xE8, r24\n"
"	cp   r22, r1\n"
"	cpc  r23, r1\n"
"	brne 2b\n"
"	brtc 9f\n"
"	clt\n"
"	rjmp 2b\n"
"9:	lds  r24, 0xE8\n"
"	sbrs r24, 2\n"
"	rjmp 9b\n"
"	lds  r24, 0xE8\n"
"	andi r24, ~(1 << 2)\n"
"	sts  0xE8, r24\n"
"	ret\n"
"	.size usbdev_send, . - usbdev_send\n"
"	.text\n"
);

/* A SET_REPORT's data stage: the vendor report into vnd (a leading ID byte,
 * which Linux sends and Windows does not, skipped: no command is 2), then
 * answered by the core (core_vendor) before the status stage; any other
 * report is the lock lights, which mean the host has a keyboard. */
static void set_report(uint8_t id)
{
    while (!(UEINTX & (_BV(RXOUTI) | _BV(RXSTPI))));
    if (UEINTX & _BV(RXSTPI))
        return;                         /* the host gave up on it */
    uint8_t n = UEBCLX, at = 0;
    if (id == HID_REPORT_VND) {
        while (n--) {
            uint8_t b = UEDATX;
            if (at == 0 && b == HID_REPORT_VND && n >= DM_VND_LEN)
                continue;
            if (at < DM_VND_LEN)
                vnd[at++] = b;
        }
    }
    UEINTX &= ~_BV(RXOUTI);
    if (id == HID_REPORT_VND)
        core_vendor();
    else
        core_awake();
    ack();
}

/* GET_REPORT's answer for the vendor report: its ID, then the report, as
 * the HID spec has it for numbered reports (the page looks for the ID
 * either way: ../DigiMacro/web/index.html, idInPayload). */
static uint8_t vndOut[1 + DM_VND_LEN];

static void control(void)
{
    uint8_t  type = UEDATX, req = UEDATX;
    uint8_t  v0 = UEDATX, v1 = UEDATX;
    (void)UEDATX; (void)UEDATX;         /* wIndex: any interface will do */
    uint8_t  l0 = UEDATX, l1 = UEDATX;
    uint16_t want = l0 | (l1 << 8);
    UEINTX &= ~_BV(RXSTPI);

    if ((type & 0x60) == 0x20) {        /* class: HID's, on either interface */
        switch (req) {
        case 0x01:                      /* GET_REPORT */
            if (v0 == HID_REPORT_VND) {
                vndOut[0] = HID_REPORT_VND;
                for (uint8_t i = 0; i < DM_VND_LEN; i++)
                    vndOut[1 + i] = vnd[i];
                send(vndOut, sizeof vndOut, want, SRC_RAM);
            } else
                send(kbdIdle, sizeof kbdIdle, want, SRC_ROM);
            return;
        case 0x09:                      /* SET_REPORT */
            set_report(v0);
            return;
        case 0x02:                      /* GET_IDLE */
            send(&idleRate, 1, want, SRC_RAM);
            return;
        case 0x0A:                      /* SET_IDLE */
            idleRate = v1;
            ack();
            return;
        case 0x03:                      /* GET_PROTOCOL: report */
            send(zeros + 1, 1, want, SRC_ROM);
            return;
        case 0x0B:                      /* SET_PROTOCOL */
            ack();
            return;
        }
    } else switch (req) {               /* standard */
        case 6:                         /* GET_DESCRIPTOR */
        {
            const uint8_t* d;
            uint16_t len;
            if (v1 == 1)
                d = deviceDesc, len = sizeof deviceDesc;
            else if (v1 == 2)
                d = configDesc, len = sizeof configDesc;
            else if (v1 == 0x22)
                d = reportDesc, len = sizeof reportDesc;
            else if (v1 == 0x21)
                d = configDesc + HID_DESC_AT, len = 9;
            else if (v1 == 3 && v0 == STR_SERIAL) {
                send(0, 2 + 2 * 20, want, SRC_SERIAL);
                return;
            } else if (v1 == 3 && v0 == 0)
                d = strLang, len = sizeof strLang;
            else if (v1 == 3 && v0 == STR_MANUFACTURER)
                d = strMaker, len = sizeof strMaker;
            else if (v1 == 3 && v0 == STR_PRODUCT)
                d = strProduct, len = sizeof strProduct;
            else
                break;
            send(d, len, want, SRC_ROM);
            return;
        }

        case 5:                         /* SET_ADDRESS: after the status stage */
            UDADDR = v0 & 0x7F;
            ack();
            while (!(UEINTX & _BV(TXINI)));
            UDADDR |= _BV(ADDEN);
            return;

        case 9:                         /* SET_CONFIGURATION */
            config = v0;
            if (config) {
                ep_setup(EP_KBD, 0xC1, 0x00);   /* interrupt IN, 8, one bank */
                UERST = _BV(EP_KBD);
                UERST = 0;
            }
            UENUM = 0;
            ack();
            return;

        case 8:                         /* GET_CONFIGURATION */
            send(&config, 1, want, SRC_RAM);
            return;

        case 0:                         /* GET_STATUS: bus powered, no wakeup */
        case 0x0A:                      /* GET_INTERFACE: alternate 0 */
            send(zeros, req ? 1 : 2, want, SRC_ROM);
            return;

        case 1:                         /* CLEAR_FEATURE: we never halt */
        case 3:                         /* SET_FEATURE */
        case 0x0B:                      /* SET_INTERFACE: alternate 0 */
            ack();
            return;
    }
    UECONX |= _BV(STALLRQ);             /* anything else */
}

void usb_poll(void)
{
    if (UDINT & _BV(EORSTI)) {          /* a bus reset: unaddressed, unconfigured */
        UDINT &= ~_BV(EORSTI);
        config = 0;
        ep_setup(0, 0x00, 0x30);        /* control, 64 */
    }
    UENUM = 0;
    if (UEINTX & _BV(RXSTPI))
        control();
}

uint8_t hidReady(void)
{
    return config != 0;
}

/* one interrupt report, if the last one has gone */
uint8_t hidSend(const uint8_t *r, uint8_t n)
{
    if (!config)
        return 0;
    UENUM = EP_KBD;
    if (!(UEINTX & _BV(TXINI)))
        return 0;
    while (n--)
        UEDATX = *r++;
    UEINTX &= ~(_BV(TXINI) | _BV(FIFOCON));
    return 1;
}
