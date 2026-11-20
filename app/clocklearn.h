/*
 * The clock's trim, learned (hidusb.c): when a set finds the clock already
 * running since an earlier one, what it was off by over how long is the
 * error the trim has left, and the trim takes it out.
 *
 * Pure arithmetic, so the host can test it (test/test_clocklearn.c).
 *
 * The board counts the host's USB frames, so the error learned is the
 * host's crystal against true time (the drift run of 2026-11-20: -18.3 ppm
 * against NTP, 0.0 against the laptop's own raw clock). It is the host's,
 * not the board's: a board moved to another computer learns again there.
 */
#ifndef CLOCKLEARN_H
#define CLOCKLEARN_H

#include <stdint.h>

#ifndef CLK_LEARN_MIN_S
#define CLK_LEARN_MIN_S   21600         /* six hours: a set's ms over that is 0.05 ppm */
#endif
#define CLK_LEARN_MAX_S   (200UL * 86400)       /* keeps the arithmetic in 32 bits */
#define CLK_LEARN_MAX     10000         /* a correction of 100 ppm, in 0.01 ppm */
#define CLK_TRIM_MAX      30000         /* 300 ppm */

/* What the last set made of it (CLOCK's read, [16]) */
#define CLK_LEARN_NONE    0             /* no set has found the clock running */
#define CLK_LEARN_APPLIED 1
#define CLK_LEARN_SHORT   2             /* under CLK_LEARN_MIN_S (or over the max) */
#define CLK_LEARN_SLEPT   3             /* the host slept: the timer kept time */
#define CLK_LEARN_BIG     4             /* over 100 ppm, or the trim would pass 300 */
#define CLK_LEARN_CHANGED 5             /* the trim was changed meanwhile */

/* err_ms: the board's time minus the set's, as the set came (positive:
   the board ran fast). elapsed_s: since the earlier set, by the set's time.
   timer_ms: how much of that the timer kept, the host's frames not coming.
   *trim: the trim in force all along (0.01 ppm); the new one, if applied.
   *corr: the correction applied, 0.01 ppm. */
static inline uint8_t clk_learn(int32_t err_ms, uint32_t elapsed_s,
                                uint32_t timer_ms, int16_t *trim, int16_t *corr)
{
    *corr = 0;
    if (elapsed_s < CLK_LEARN_MIN_S || elapsed_s > CLK_LEARN_MAX_S)
        return CLK_LEARN_SHORT;
    /* the timer's error against the frames is learned in whole ppm, and a
       resonator wanders with temperature: a thousandth of the time on it
       is all the trim can take without learning those too */
    if (timer_ms > elapsed_s)
        return CLK_LEARN_SLEPT;
    /* 100 ppm is 0.1 ms a second: more, and it was not the crystal */
    uint32_t mag = err_ms < 0 ? -(uint32_t)err_ms : (uint32_t)err_ms;
    if (mag * 10 > elapsed_s)
        return CLK_LEARN_BIG;
    /* err/elapsed in 0.01 ppm is err_ms * 1e5 / elapsed_s: as err_ms * 1000
       over hundreds of seconds, which stays below 2^31 for err_ms up to
       elapsed_s / 10 and elapsed_s up to 200 days */
    int32_t q = (int32_t)((elapsed_s + 50) / 100);
    int32_t e = err_ms * 1000;
    int32_t c = (e + (e < 0 ? -q / 2 : q / 2)) / q;     /* rounded */
    int32_t t = (int32_t)*trim - c;     /* fast: less */
    if (t > CLK_TRIM_MAX || t < -CLK_TRIM_MAX)
        return CLK_LEARN_BIG;
    *trim = (int16_t)t;
    *corr = (int16_t)-c;
    return CLK_LEARN_APPLIED;
}

#endif
