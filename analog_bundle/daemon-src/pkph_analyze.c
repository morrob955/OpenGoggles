/* Replay harness: feeds a pkph.bin dump ({lost,len,payload} x N) through the
 * vendored fm_cvbs demod and logs per-line sync state plus the framebuffer,
 * so the half-scene/half-noise picture can be diagnosed off-stream.
 * Usage: pkph_analyze <pkph.bin> [despike] [invert_fm] [rate_hz] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fm_cvbs_demod.h"

static uint8_t pay[8192];

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s pkph.bin [despike] [invert_fm] [rate]\n", argv[0]); return 1; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "open %s\n", argv[1]); return 1; }

    fm_cvbs_demod_t D;
    memset(&D, 0, sizeof D);
    uint32_t rate = argc > 4 ? (uint32_t)strtoul(argv[4], 0, 0) : 15360000u;
    fm_cvbs_init(&D, rate, argc > 7 ? atoi(argv[7]) : 1);
    if (argc > 2) D.despike = atoi(argv[2]);
    if (argc > 3) D.invert_fm = atoi(argv[3]);
    if (argc > 5) D.calm = atoi(argv[5]);
    if (argc > 6) D.calm_reach = atoi(argv[6]);

    int field = 0, lines_logged = 0;
    uint32_t prev_line = 0xffffffffu, prev_hsync = 0;
    for (;;) {
        uint32_t lost = 0, len = 0;
        if (fread(&lost, 4, 1, f) != 1) break;
        if (fread(&len, 4, 1, f) != 1) break;
        if (len > sizeof pay) len = (uint32_t)sizeof pay;
        if (fread(pay, 1, len, f) != len) break;
        if (lost) fm_cvbs_skip(&D, lost);
        for (uint32_t off = 0; off < len; off += 512) {
            uint32_t k = len - off < 512 ? len - off : 512;
            int fe = fm_cvbs_process_phase8(&D, pay + off, k);
            if ((uint32_t)D.cur_line != prev_line) {
                prev_line = (uint32_t)D.cur_line;
                if (lines_logged < 600) {
                    printf("L f=%d cur=%d miss=%d ema=%.3f blank=%.3f sl=%.3f wl=%.3f lp=%.1f clr=%d bamp=%.3f snr=%.1f\n",
                           field, D.cur_line, D.missed_hsync, (double)D.sync_h_ema,
                           (double)D.blank_ref, (double)D.sync_level, (double)D.white_level,
                           (double)D.line_pos, D.color_locked, (double)D.last_burst_amp,
                           (double)D.est_snr_db);
                    lines_logged++;
                }
            }
            if (fe > 0) {
                static uint32_t p_mix = 0, p_tot = 0, p_e = 0, p_hold = 0, p_torn = 0;
                uint32_t dm = D.calm_n_mix - p_mix, dt = D.calm_n_tot - p_tot;
                uint32_t de = D.calm_sum_e - p_e, dh = D.calm_n_hold - p_hold, dr = D.calm_n_torn - p_torn;
                p_mix = D.calm_n_mix; p_tot = D.calm_n_tot; p_e = D.calm_sum_e;
                p_hold = D.calm_n_hold; p_torn = D.calm_n_torn;
                printf("F %d lpf=%u clr=%d std=%d miss=%d mix=%u/%u hold=%u torn=%u eavg=%.1f\n",
                       field + 1,
                       D.hsync_count - prev_hsync, D.color_locked,
                       D.detected_std == CVBS_STD_PAL ? 2 : 1, D.missed_hsync,
                       dm, dt, dh, dr, dt ? (double)de / (double)dt : 0.0);
                prev_hsync = D.hsync_count;
                field++;
                if (field % 10 == 0 && field <= 60) {
                    char p[80];
                    snprintf(p, sizeof p, "/data/local/tmp/odji/fb%03d.ppm", field);
                    FILE *o = fopen(p, "wb");
                    if (o) {
                        fprintf(o, "P6\n640 %d\n255\n", D.out_h);
                        for (int y = 0; y < D.out_h; y++)
                            for (int x = 0; x < 640; x++) {
                                uint32_t px = D.fb[y * 640 + x];
                                fputc((px >> 16) & 255, o);
                                fputc((px >> 8) & 255, o);
                                fputc(px & 255, o);
                            }
                        fclose(o);
                    }
                }
            }
        }
    }
    printf("fields=%d hsync=%u clr=%d\n", field, D.hsync_count, D.color_locked);
    {
        int hist[8] = {0}, tot = 0;
        for (int y = 0; y < D.out_h; y++) {
            int n = (int)D.line_noise[y];
            hist[n < 7 ? n : 7]++;
            tot++;
        }
        printf("ln_hist 0..7+: %d %d %d %d %d %d %d %d /%d\n",
               hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7], tot);
    }
    return 0;
}