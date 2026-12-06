/* Pitch check for the YM3812 engine: render an isolated carrier tone and
 * estimate its fundamental by autocorrelation. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "ym3812.h"

static void w(ym3812_t *c, unsigned reg, unsigned val) { ym3812_write(c, (uint8_t)reg, (uint8_t)val); }

static double estimate_freq(const int16_t *buf, size_t n, double rate)
{
    /* Count positive-going zero crossings on the DC-removed signal. */
    double mean = 0.0;
    size_t i, crossings = 0;
    for (i = 0; i < n; i++) mean += buf[i];
    mean /= (double)n;
    for (i = 1; i < n; i++) {
        if ((double)buf[i - 1] - mean <= 0.0 && (double)buf[i] - mean > 0.0) {
            crossings++;
        }
    }
    return crossings ? (double)crossings * rate / (double)(n - 1) : 0.0;
}

static double run(unsigned fnum, unsigned block, unsigned mult, double rate)
{
    ym3812_t *c = ym3812_create((uint32_t)rate);
    int16_t *buf;
    size_t n = (size_t)rate; /* one second */
    double f;
    if (!c) { printf("create failed\n"); exit(1); }
    ym3812_reset(c);

    /* Channel 0: additive mode, carrier only. */
    w(c, 0x20, mult & 0x0F);   /* op0 MULT */
    w(c, 0x23, mult & 0x0F);   /* op1 MULT */
    w(c, 0x40, 0x3F);          /* op0 TL silent */
    w(c, 0x43, 0x00);          /* op1 TL loud */
    w(c, 0x60, 0xF0);          /* op0 AR=15 DR=0 */
    w(c, 0x63, 0xF0);          /* op1 AR=15 DR=0 */
    w(c, 0x80, 0x00);          /* op0 SL=0 RR=0 */
    w(c, 0x83, 0x00);          /* op1 SL=0 RR=0 */
    w(c, 0xE0, 0x00);          /* op0 waveform sine */
    w(c, 0xE3, 0x00);          /* op1 waveform sine */
    w(c, 0xC0, 0x01);          /* additive connection */
    w(c, 0xA0, fnum & 0xFF);
    w(c, 0xB0, ((block & 7) << 2) | ((fnum >> 8) & 3) | 0x20); /* key on */

    buf = (int16_t *)malloc(n * sizeof(int16_t));
    ym3812_generate(c, buf, n);
    f = estimate_freq(buf + 2000, n - 4000, rate);
    ym3812_destroy(c);
    free(buf);
    return f;
}

int main(void)
{
    const double rate = (double)YM3812_NATIVE_RATE;
    struct { unsigned fnum, block, mult; double expect; const char *name; } cases[] = {
        { 580, 4, 1, 440.00, "A4 fnum=580 block=4 mult=1" },
        { 290, 4, 1, 220.00, "A3 fnum=290 block=4 mult=1" },
        { 580, 5, 1, 880.00, "A5 fnum=580 block=5 mult=1" },
        { 580, 4, 2, 880.00, "A5 fnum=580 block=4 mult=2" },
        { 0x2AE, 4, 1, 49716.0 * 0x2AE / 65536.0, "reference fnum=0x2AE" }
    };
    size_t i;
    printf("native rate %u Hz\n", (unsigned)YM3812_NATIVE_RATE);
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        double f = run(cases[i].fnum, cases[i].block, cases[i].mult, rate);
        double cents = f > 0.0 && cases[i].expect > 0.0
                     ? 1200.0 * log(f / cases[i].expect) / log(2.0) : 0.0;
        printf("%-34s measured %8.2f Hz  expected %8.2f Hz  (%+6.1f cents)\n",
               cases[i].name, f, cases[i].expect, cents);
    }
    return 0;
}
