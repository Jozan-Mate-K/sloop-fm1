/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of the song deck's USB audio output in src/usb.c (FELUCCA_UAC_OUT):
 *   packets (spk_take, as spk_service gives them: 44 / 45 frames a ms at 44.1 kHz, 48 at 48 kHz, the host's clock
 *   off by up to +-0.1 %) against renders of HALF_FRAMES at the I2S rate (spk_render_start, then spk_mix per block
 *   of 32, the blocks spread over a render as long as the load makes it):
 *   - nothing to play: spk_mix leaves the output alone (the goldens stay the same);
 *   - the ring's fill settles near SPK_T and stays there: no underrun, no drop, minutes long;
 *   - a sine comes out as the same sine (resampled: 48 -> 44.1 kHz, drift), clean;
 *   - the song goes on top of the mix, clamped to the output stage's bound, and into out2 (USB AUDIO = FULL);
 *   - the stream stopping fades out without a step, then leaves the output alone; a new stream starts again.
 * The SIE is never touched. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#ifndef HALF_FRAMES
#error "-DHALF_FRAMES=n (src/core.h; run_tests.sh passes it)"
#endif
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
#define FELUCCA_OTA 0
#define FELUCCA_CDC 0
#define FELUCCA_UAC 1
static void fm1_delay_ms(uint32_t ms) { (void)ms; }
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"   /* SIE register macros (never touched here) */
#include "../firmware/src/usb.c"

#define FS_DEV (750000.0 / 17.0)               /* the I2S rate, 44117.6 Hz */
#define CAP_N (44118u * 40u)

static int fails;
static int check(const char *what, int ok)
{
    printf("%-72s %s\n", what, ok ? "ok" : "FAIL");
    if (!ok)
        fails++;
    return ok;
}

/* the host: a sine (L) and its half inverted (R) at `hz`, its clock `drift` off */
static double host_hz, host_drift, sine_f = 1000.0, sine_amp = 16000.0;
static uint32_t host_n, host_acc;
static int host_on;
static void host_packet(void)
{
    uint32_t p[64], n = host_hz > 46000.0 ? 48u : 44u, i;
    if (host_hz < 46000.0 && (host_acc += 100u) >= 1000u) {   /* the 44.1 pattern: 44 x 9, 45 */
        host_acc -= 1000u;
        n++;
    }
    for (i = 0; i < n; i++, host_n++) {
        double v = sin(2 * M_PI * sine_f * host_n / host_hz);
        p[i] = (uint32_t)(uint16_t)(int16_t)lrint(sine_amp * v) | (uint32_t)(uint16_t)(int16_t)lrint(-sine_amp / 2 * v) << 16;
    }
    spk_take(p, n);
}

/* the FM-1: renders of HALF_FRAMES in blocks of 32, spread over 7 .. 85 % of a half; out = mix_val before the song */
static int16_t cap_l[CAP_N], cap_r[CAP_N];
static uint32_t cap_n, fill_lo, fill_hi, renders;
static int32_t mix_val, max_abs, max_step, last_l;
static int use_out2, out2_ok = 1;
static uint64_t now_ns, next_half, next_pkt, next_block, block_dt;
static uint32_t blocks_left, lcg = 12345;
#define HALF_NS ((double)HALF_FRAMES / FS_DEV * 1e9)

static void render_block(void)
{
    int32_t o[64], o2[64];
    uint32_t i;
    for (i = 0; i < 64u; i++)
        o[i] = o2[i] = mix_val;
    spk_mix(o, use_out2 ? o2 : 0, 32);
    for (i = 0; i < 32u; i++) {
        int32_t l = o[2 * i] - mix_val, d = l - last_l;
        if (use_out2 && (o2[2 * i] != o[2 * i] || o2[2 * i + 1] != o[2 * i + 1]))
            out2_ok = 0;
        if (abs(o[2 * i]) > max_abs)
            max_abs = abs(o[2 * i]);
        if (abs(o[2 * i + 1]) > max_abs)
            max_abs = abs(o[2 * i + 1]);
        if (abs(d) > max_step)
            max_step = abs(d);
        last_l = l;
        if (cap_n < CAP_N) {
            cap_l[cap_n] = (int16_t)l;
            cap_r[cap_n++] = (int16_t)(o[2 * i + 1] - mix_val);
        }
    }
}

static void run(uint32_t ms)
{
    uint64_t end = now_ns + (uint64_t)ms * 1000000u;
    for (;;) {
        uint64_t t = end;
        if (next_half < t)
            t = next_half;
        if (blocks_left && next_block < t)
            t = next_block;
        if (next_pkt < t)
            t = next_pkt;
        now_ns = t;
        if (now_ns >= end)
            break;
        if (now_ns == next_half) {
            uint64_t len;
            uint32_t fill;
            next_half += (uint64_t)HALF_NS;
            lcg = lcg * 1103515245u + 12345u;
            len = (uint64_t)(HALF_NS * (0.07 + 0.78 * ((lcg >> 8) % 1000u) / 1000.0));
            spk_render_start();
            fill = spk_w - spk_r;
            if (spk.play) {
                renders++;
                if (renders > 200u) {                  /* (settled) */
                    fill_lo = fill < fill_lo ? fill : fill_lo;
                    fill_hi = fill > fill_hi ? fill : fill_hi;
                }
            }
            blocks_left = HALF_FRAMES / 32u;
            block_dt = len / blocks_left;
            next_block = now_ns + block_dt;
        } else if (blocks_left && now_ns == next_block) {
            render_block();
            if (--blocks_left)
                next_block += block_dt;
        } else if (now_ns == next_pkt) {
            next_pkt += (uint64_t)(1e6 / (1.0 + host_drift));
            if (host_on)
                host_packet();
            else if (spk.age < 255u)
                spk.age += 2u;                         /* (spk_service: 2 polls a ms) */
        }
    }
}

static void stream(double hz, double drift)       /* the host selects alt 1 at hz */
{
    spk.alt = 1;
    spk.r48 = hz > 46000.0;
    host_hz = hz;
    host_drift = drift;
    host_on = 1;
    host_n = host_acc = 0;
}

static void reset_stats(void)
{
    cap_n = 0;
    fill_lo = 0xFFFFFFFFu;
    fill_hi = 0;
    renders = 0;
    max_abs = max_step = 0;
    spk.drops = spk.unders = 0;
}

/* a sine of f at fs in y[0..n): the fitted amplitude and the SNR (the residual after a least-squares fit of sine,
 * cosine and DC together: a window holds a fraction of a cycle more, so its mean is not the DC) */
static void sine_fit(const int16_t *y, uint32_t n, double f, double fs, double *amp, double *snr)
{
    double A[3][4] = {{0}}, x[3], e = 0, p = 0;
    uint32_t i, j, k;
    for (i = 0; i < n; i++) {
        double b[3] = {sin(2 * M_PI * f * i / fs), cos(2 * M_PI * f * i / fs), 1.0};
        for (j = 0; j < 3u; j++) {
            for (k = 0; k < 3u; k++)
                A[j][k] += b[j] * b[k];
            A[j][3] += b[j] * y[i];
        }
    }
    for (j = 0; j < 3u; j++)                           /* Gauss-Jordan (the matrix is positive definite) */
        for (k = 0; k < 3u; k++) {
            double r = A[k][j] / A[j][j];
            uint32_t c;
            if (k == j)
                continue;
            for (c = j; c < 4u; c++)
                A[k][c] -= r * A[j][c];
        }
    for (j = 0; j < 3u; j++)
        x[j] = A[j][3] / A[j][j];
    for (i = 0; i < n; i++) {
        double fit = x[0] * sin(2 * M_PI * f * i / fs) + x[1] * cos(2 * M_PI * f * i / fs);
        p += fit * fit;
        e += (y[i] - x[2] - fit) * (y[i] - x[2] - fit);
    }
    *amp = sqrt(x[0] * x[0] + x[1] * x[1]);
    *snr = 10 * log10(p / (e > 1e-9 ? e : 1e-9));
}

/* over 2048-frame windows of the capture from `from`, every 4th: each window's own frequency (the best fit
 * within 0.05 % of f, the sine's frequency as the FM-1 should play it; golden section) and the worst SNR at it.
 * The step's trim moves the pitch by a few parts in 10^5 (a fraction of a cent): a fit at one fixed frequency
 * would count that as noise. f_dev: the largest deviation of a window's frequency from f, relative. */
static double amp_lo, amp_hi, f_dev;
static double worst_snr(uint32_t from, double f)
{
    double worst = 1e9, amp, snr;
    uint32_t i, k;
    amp_lo = 1e9;
    amp_hi = 0;
    f_dev = 0;
    for (i = from; i + 2048u <= cap_n; i += 4u * 2048u) {
        double a = f * 0.9995, b = f * 1.0005, g = (sqrt(5.0) - 1) / 2, x1 = b - g * (b - a), x2 = a + g * (b - a), s1, s2;
        sine_fit(cap_l + i, 2048u, x1, FS_DEV, &amp, &s1);
        sine_fit(cap_l + i, 2048u, x2, FS_DEV, &amp, &s2);
        for (k = 0; k < 30u; k++) {
            if (s1 > s2) {
                b = x2, x2 = x1, s2 = s1, x1 = b - g * (b - a);
                sine_fit(cap_l + i, 2048u, x1, FS_DEV, &amp, &s1);
            } else {
                a = x1, x1 = x2, s1 = s2, x2 = a + g * (b - a);
                sine_fit(cap_l + i, 2048u, x2, FS_DEV, &amp, &s2);
            }
        }
        sine_fit(cap_l + i, 2048u, (a + b) / 2, FS_DEV, &amp, &snr);
        worst = snr < worst ? snr : worst;
        amp_lo = amp < amp_lo ? amp : amp_lo;
        amp_hi = amp > amp_hi ? amp : amp_hi;
        f_dev = fabs((a + b) / 2 / f - 1) > f_dev ? fabs((a + b) / 2 / f - 1) : f_dev;
    }
    return worst;
}

static void test_rate(double hz, double drift, const char *name)
{
    double snr;
    char what[160];
    memset(&spk, 0, sizeof spk);
    spk_w = spk_r = 0;
    stream(hz, drift);
    reset_stats();
    run(30000);
    snr = worst_snr(44118u * 15u, sine_f * (1.0 + drift));   /* (settled: the trim takes ~3 s a step of drift) */
    snprintf(what, sizeof what, "%s: fill %u..%u, no underrun or drop over 30 s", name, fill_lo, fill_hi);
    check(what, spk.unders == 0 && spk.drops == 0 && spk.starts == 1 && fill_lo + 300u > SPK_T && fill_hi < SPK_T + 300u);
    snprintf(what, sizeof what, "%s: the same sine (SNR %.1f dB, amplitude %.0f..%.0f, pitch within %.1f ppm)", name,
             snr, amp_lo, amp_hi, f_dev * 1e6);
    check(what, snr > 65.0 && amp_lo > 15900.0 && amp_hi < 16100.0 && f_dev < 50e-6);
}

int main(void)
{
    double snr;
    uint32_t i;
    int same = 1;
    printf("-- USB audio output (the song deck)\n");
    memset(&spk, 0, sizeof spk);
    {   /* nothing plays: out untouched */
        int32_t o[64];
        for (i = 0; i < 64u; i++)
            o[i] = (int32_t)i * 1000 - 32000;
        spk_render_start();
        spk_mix(o, 0, 32);
        for (i = 0; i < 64u; i++)
            same &= o[i] == (int32_t)i * 1000 - 32000;
        check("no stream: the output is left as it was", same && !spk.play);
    }
    test_rate(44100.0, 0.0, "44.1 kHz");
    test_rate(44100.0, 0.001, "44.1 kHz, the host 0.1 % fast");
    test_rate(44100.0, -0.001, "44.1 kHz, the host 0.1 % slow");
    test_rate(48000.0, 0.0, "48 kHz");
    test_rate(48000.0, 0.0005, "48 kHz, the host 0.05 % fast");

    /* on top of a loud mix: clamped to the knee's bound, the same in out2 */
    mix_val = 30000;
    use_out2 = 1;
    reset_stats();
    run(2000);
    check("a loud mix + the song: clamped to +-32767, out2 the same", max_abs <= 32767 && max_abs >= 32000 && out2_ok);
    mix_val = 0;
    use_out2 = 0;
    run(200);                                          /* (back to the plain song before the next check) */

    /* the host stops: a fade from the last frame, no step, then the output left alone */
    reset_stats();
    host_on = 0;
    run(200);
    for (i = cap_n > 2000u ? cap_n - 2000u : 0, same = 1; i < cap_n; i++)
        same &= cap_l[i] == 0 && cap_r[i] == 0;
    check("the stream stops: faded out (one underrun), then silence", spk.unders == 1 && !spk.play && !spk.gain && same);
    check("... without a step (no change between frames larger than the sine's own)",
          max_step <= (int32_t)(2 * M_PI * sine_f / FS_DEV * sine_amp) + 50);
    spk.alt = 0;
    run(100);
    check("alt 0: the stale frames flushed", spk_w == spk_r);

    /* a new stream starts again */
    stream(44100.0, 0.0);
    reset_stats();
    spk.starts = 0;
    run(10000);
    snr = worst_snr(44118u * 2u, sine_f);
    check("a new stream: primed and playing again, clean", spk.starts == 1 && spk.unders == 0 && snr > 65.0);

    printf(fails ? "SPK TEST FAILED (%d)\n" : "spk: all ok\n", fails);
    return fails != 0;
}
