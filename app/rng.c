/*
 * KeeTap's random numbers: an entropy pool for the signer's keys and nonces,
 * after DigisparkRNG (../DigisparkRNG/clockdrift_rng): raw samples absorbed
 * into an Ascon sponge, each credited with less than it was measured to
 * hold, health tests on every credited source, and nothing out until enough
 * has been credited -- fail closed.
 *
 * Sources, measured on the Beetle (2026-11-19; PLAN.md, M4):
 *
 *   the bandgap   the internal 1.1 V reference converted against AVcc
 *                 (MUX 0x1E): SP 800-90B non-IID 0.79 bits per sample (low
 *                 byte), credited 1/4. Sampled in batches from the loop,
 *                 between the pad's readings, each batch after one discarded
 *                 conversion. Measured again in place (app 20, RNG_PROBE,
 *                 the pool's own samples as absorbed, 1M): 1.36 bits.
 *   the watchdog  its 128 kHz RC oscillator against the resonator, as
 *                 DigisparkRNG uses it: the cycles between two of its 16 ms
 *                 ticks. Only at power-on, from app_setup() -- after that
 *                 the core's supervision keeps restarting it. Measured over
 *                 10 power-ons (1,280 intervals, too few for a firm figure):
 *                 3.19 bits per interval. Credited 1/2, its health tests cut
 *                 off for 0.5 bits.
 *
 * Credits are counted in quarter bits. 512 credited bits seed the pool;
 * after that the sponge squeezes on demand, ratcheted after every request
 * (128 bits of the state zeroed and permuted, twice) so that what came out
 * cannot be recovered from a later state, while the bandgap goes on being
 * absorbed. A source that fails a health test is absorbed no more and
 * credits nothing, until a reboot; the pool, short of credit, then never
 * becomes ready.
 */
#include <avr/io.h>
#include <avr/pgmspace.h>
#include <string.h>

#include "rng.h"

void ascon_permute(uint8_t *state, uint8_t rounds);   /* ascon_permute.S */

#define BG_MUX          0x1E            /* the bandgap */
#define BG_BATCH        16              /* samples a batch, after a discard */
#define BG_CREDIT       1               /* quarter bits a sample */
#define BG_RCT          52              /* SP 800-90B cutoffs for H = 0.79, */
#define BG_APT          374             /* alpha 2^-40 (rawdump.py cutoffs) */
#define WDT_SAMPLES     128             /* ~2 s at power-on */
#define WDT_CREDIT      2
#define WDT_RCT         81              /* ...for H = 0.5 */
#define WDT_APT         432
#define APT_WINDOW      512
#define SEED_QUARTERS   (512 * 4)
#define BATCH_EVERY_MS  50              /* once seeded: ~80 credited bits/s */

typedef struct {
    uint8_t  last, repeats, sample, failed;
    uint16_t count, index;
} health_t;

static uint8_t  st[40];                 /* the sponge: 64-bit rate, 256 capacity */
static uint8_t  pos;                    /* where the next byte is absorbed */
static uint16_t credit;                 /* quarter bits since the last seed */
static uint8_t  status;
static health_t bg, wdt;
static uint16_t lastBatch;

extern uint16_t millis(void);           /* hidusb.c */

/* SP 800-90B's repetition count and adaptive proportion tests on one
   source's samples. A failure latches. */
static uint8_t healthy(health_t *h, uint8_t s, uint8_t rct, uint16_t apt)
{
    if (h->failed)
        return 0;
    if (s == h->last && h->repeats) {
        if (++h->repeats >= rct)
            h->failed = 1;
    } else {
        h->last = s;
        h->repeats = 1;
    }
    if (h->index == 0) {
        h->sample = s;
        h->count = 1;
    } else if (s == h->sample && ++h->count >= apt) {
        h->failed = 1;
    }
    if (++h->index == APT_WINDOW)
        h->index = 0;
    return !h->failed;
}

static void absorb(uint8_t b)
{
    st[pos] ^= b;
    if (++pos == 8) {
        ascon_permute(st, 12);
        pos = 0;
    }
}

static void earn(uint16_t q)
{
    if (credit < 0xFFFF - q)
        credit += q;
    if (credit >= SEED_QUARTERS)
        status |= RNG_ST_SEEDED;
}

#ifdef RNG_PROBE
/* RNG_PROBE builds keep the raw samples as they are absorbed, for
   measuring them in place (tools/rawcap.py inplace): the bandgap's low
   bytes, as the health tests see them. */
static uint8_t probe_buf[96], probe_n;

void rngProbeSamples(uint8_t *v)        /* 0x7A: [3] = how many, from [4] */
{
    uint8_t n = probe_n > 32 ? 32 : probe_n;
    memcpy(v + 4, probe_buf, n);
    memmove(probe_buf, probe_buf + n, probe_n - n);
    probe_n -= n;
    v[3] = n;
}
#define PROBE_KEEP(s)   do { if (probe_n < sizeof probe_buf) probe_buf[probe_n++] = (s); } while (0)
#else
#define PROBE_KEEP(s)   do { } while (0)
#endif

#ifdef RNG_SIM_NOISE
/* The simulator's ADC has no noise, which (rightly) fails the health
   tests: a build for sim tests only adds some, so the pool's logic can be
   tested. Never in a build for a board. */
static uint16_t sim_noise(uint16_t v)
{
    static uint16_t x = 0xACE1;
    x ^= x << 7;
    x ^= x >> 9;
    x ^= x << 8;
    return v + (x & 15);
}
#else
#define sim_noise(v)    (v)
#endif

static uint16_t convert(void)
{
    ADCSRA |= (1 << ADSC);
    while (ADCSRA & (1 << ADSC))
        ;
    return ADC;
}

/* A batch of bandgap samples. The pad's reading sets the ADC up its own way
   each time, so this one sets it here and leaves it. */
static void bg_batch(void)
{
    if (bg.failed)
        return;
    ADCSRB &= ~(1 << MUX5);
    ADMUX = (1 << REFS0) | BG_MUX;      /* AVcc reference, the bandgap */
    convert();                          /* the one after a change: discarded */
    for (uint8_t i = 0; i < BG_BATCH; i++) {
        uint16_t v = sim_noise(convert());
        PROBE_KEEP((uint8_t)v);
        absorb(v);
        absorb(v >> 8);
        if (!healthy(&bg, v, BG_RCT, BG_APT)) {
            status |= RNG_ST_BG_FAIL;
            return;
        }
        earn(BG_CREDIT);
    }
}

/* The watchdog against the resonator, at power-on: the watchdog borrowed in
   interrupt mode (the core lends it to app_setup() and takes it back),
   interrupts off so its flag is polled rather than taken, Timer3 counting
   CPU cycles. */
#ifdef RNG_PROBE
static uint8_t wdt_probe[WDT_SAMPLES];  /* the boot's intervals, low bytes */

void rngProbeWdt(uint8_t *v)            /* 0x79: [1] = from (0..127), 32 bytes */
{
    uint8_t at = v[1] & (WDT_SAMPLES - 1);
    memcpy(v + 4, wdt_probe + at, 32);
    v[3] = 32;
}
#endif

static void wdt_seed(void)
{
    uint16_t last = 0, earned = 0;

    TCCR3A = 0;
    TCCR3B = (1 << CS30);
    asm volatile ("cli\n\twdr");
    WDTCSR = (1 << WDCE) | (1 << WDE);
    WDTCSR = (1 << WDIF) | (1 << WDIE);         /* interrupt mode, 16 ms */
    TIFR3 = (1 << TOV3);
    for (uint8_t i = 0; i <= WDT_SAMPLES; i++) {
        uint8_t wraps = 0;                      /* Timer3 wraps every 4.1 ms: */
        while (!(WDTCSR & (1 << WDIF))) {       /* give up after ~1 s, the */
            if (TIFR3 & (1 << TOV3)) {          /* watchdog borrowed and no */
                TIFR3 = (1 << TOV3);            /* core reset to fall back on */
                if (++wraps == 0) {
                    wdt.failed = 1;
                    goto done;
                }
            }
        }
        uint16_t t = TCNT3;
        WDTCSR = (1 << WDIF) | (1 << WDIE);     /* a one clears the flag */
        uint16_t d = t - last;
        last = t;
        if (!i)
            continue;                           /* the first: from nothing */
#ifdef RNG_PROBE
        wdt_probe[i - 1] = d;
#endif
        absorb(d);
        absorb(d >> 8);
        if (healthy(&wdt, d, WDT_RCT, WDT_APT))
            earned += WDT_CREDIT;
    }
done:
    if (wdt.failed)                             /* none of it credited */
        status |= RNG_ST_WDT_FAIL;
    else
        earn(earned);
    WDTCSR = (1 << WDCE) | (1 << WDE);
    WDTCSR = 0;                                 /* the core sets it again */
    TCCR3B = 0;
}

void rng_begin(void)
{
    /* Ascon-XOF128's IV; P12 of it must give the published initial state */
    static const uint8_t PROGMEM iv[8] = { 0x03, 0x00, 0xcc, 0x00, 0x00, 0x08, 0x00, 0x00 };
    static const uint8_t PROGMEM want[8] = { 0xeb, 0x47, 0x94, 0x8d, 0x76, 0xce, 0x82, 0xda };

    memset(st, 0, sizeof st);
    memcpy_P(st, iv, 8);
    ascon_permute(st, 12);
    if (!memcmp_P(st, want, 8))
        status |= RNG_ST_ASCON;
    wdt_seed();
}

void rng_poll(void)
{
    uint16_t now = millis();

    if (!(status & RNG_ST_SEEDED) || (uint16_t)(now - lastBatch) >= BATCH_EVERY_MS) {
        lastBatch = now;
        bg_batch();
    }
}

uint8_t rng_ready(void)
{
    return (status & (RNG_ST_ASCON | RNG_ST_SEEDED | RNG_ST_BG_FAIL))
        == (RNG_ST_ASCON | RNG_ST_SEEDED);
}

uint8_t rng_status(void)
{
    return status;
}

/* Squeezed 8 bytes at a time, domain-separated from absorbing, then the
   ratchet. */
uint8_t rng_get(uint8_t *out, uint8_t n)
{
    if (!rng_ready())
        return 0;
    while (n) {
        st[39] ^= 0x80;
        ascon_permute(st, 12);
        for (uint8_t i = 0; i < 8 && n; i++, n--)
            *out++ = st[i];
    }
    for (uint8_t i = 0; i < 2; i++) {
        memset(st, 0, 8);
        ascon_permute(st, 12);
    }
    pos = 0;
    return 1;
}
