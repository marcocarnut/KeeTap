/* clk_learn() (app/clocklearn.h) on the host: the arithmetic the board
   does when a set finds its clock running. make test runs it. */
#include <stdio.h>
#include <stdlib.h>
#include "../app/clocklearn.h"

static int fails;

static void expect(int32_t err_ms, uint32_t span, uint32_t timer, int16_t trim0,
                   uint8_t what, int16_t trim1, const char *why)
{
    int16_t trim = trim0, corr;
    uint8_t w = clk_learn(err_ms, span, timer, &trim, &corr);
    int ok = w == what && trim == trim1 && corr == (int16_t)(trim1 - trim0);
    printf("  %s %s (verdict %u, trim %d -> %d, correction %d)\n",
           ok ? "ok  " : "FAIL", why, w, trim0, trim, corr);
    fails += !ok;
}

int main(void)
{
    /* the drift run: 0.633 s slow over 34199 s is -18.5 ppm: trim +18.51 */
    expect(-633, 34199, 0, 0, CLK_LEARN_APPLIED, 1851, "the overnight run: -18.5 ppm, trimmed +18.51");
    expect(633, 34199, 0, 0, CLK_LEARN_APPLIED, -1851, "the same, fast");
    expect(-633, 34199, 0, 1000, CLK_LEARN_APPLIED, 2851, "on top of the trim in force");
    expect(0, 21600, 0, 1851, CLK_LEARN_APPLIED, 1851, "spot on: nothing changes");
    expect(-1, 86400, 0, 0, CLK_LEARN_APPLIED, 1, "a ms a day: 0.01 ppm");
    expect(-2160, 21600, 0, 0, CLK_LEARN_APPLIED, 10000, "100 ppm: the most taken");
    expect(-2161, 21600, 0, 0, CLK_LEARN_BIG, 0, "past 100 ppm: not the crystal");
    expect(-2160, 21600, 0, 25000, CLK_LEARN_BIG, 25000, "a trim past 300 ppm: refused");
    expect(-500, 21599, 0, 0, CLK_LEARN_SHORT, 0, "under six hours");
    expect(-500, 200UL * 86400 + 1, 0, 0, CLK_LEARN_SHORT, 0, "over 200 days");
    expect(-1728000, 200UL * 86400, 0, 0, CLK_LEARN_APPLIED, 10000, "200 days at 100 ppm: in 32 bits");
    expect(1728000, 200UL * 86400, 0, -20000, CLK_LEARN_APPLIED, -30000, "...and fast, to -300 ppm");
    expect(-633, 34199, 34199, 0, CLK_LEARN_APPLIED, 1851, "the timer a thousandth of it: still");
    expect(-633, 34199, 34200, 0, CLK_LEARN_SLEPT, 0, "more: the host slept");
    printf(fails ? "FAIL (%d)\n" : "PASS\n", fails);
    return fails != 0;
}
