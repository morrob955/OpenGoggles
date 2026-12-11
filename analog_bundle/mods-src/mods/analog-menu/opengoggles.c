/*
 * opengoggles.c — OpenGoggles: the analog suite for DJI Goggles 3.
 *
 * A fullscreen mod for the odji-mods loader (LD_PRELOAD into dji_glasses).
 * It draws into the live 1920x1080 ARGB dmabuf surfaces and offers:
 *
 *   - a fullscreen gradient UI with rounded cards, pills and a hero
 *     channel grid (11 bands x 8 channels)
 *   - four flat pages: CHANNELS / PICTURE / RADIO / SYSTEM
 *   - instant channel tuning: left/right is the channel knob
 *   - a DIGITAL <-> ANALOG mode switch with an armed/link interlock + trial
 *   - auto-search, frequency editing, fine tune, no-signal view
 *   - signal readout (bars + dB), link/die/temperature status
 *   - a stats page, a mods page and a theme picker
 *   - pending-value editing ("OK sends it") and a 15 s trial for risky changes
 *   - role-based themes with hot reload (default: the OpenGoggles theme)
 *   - settings persisted as key:value in /data/local/tmp/odji/analog.conf
 *
 * The actual SDR switch is a backend action: the mod appends lines to
 * /data/local/tmp/odji/analog.cmd and reads /data/local/tmp/odji/analog.status.
 * It never touches RF itself.
 *
 * Controls: raw 5-way + BACK, read directly from /dev/input/event0/event3.
 *   left/right  channel knob (CHANNELS hero) / page switch / value edit
 *   up/down     zone + row navigation
 *   center      open/edit/apply
 *   back        step back / close
 * The D-pad left/right direction can be flipped with the SYSTEM > D-PAD L/R
 * row (or the dpad_swap setting in analog.conf); the default is SWAPPED
 * because the G3 remote's codes arrive reversed for most users.
 * In the live view (panel hidden) the arrows do nothing (bump-safe).
 *
 * Show/hide: touch/rm /data/local/tmp/odji/analog-on.
 *
 * License: MIT. Original code; the 5x7 font and the surface-blit technique
 * are ours (same as mods/mods/overlay-panel). UX patterns (pending, trial,
 * role-based themes) are inspired by fpvOS/Kestrel and AnalogAscention
 * (both GPL-3.0) — ideas only, no code copied.
 */

#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>

#include "api.h"

#define AM_FRAME_W 1920
#define AM_FRAME_H 1080
#define AM_MAX_SURF 8

#define AM_DIR        "/data/local/tmp/odji"
#define AM_FLAG_ON    AM_DIR "/analog-on"
#define AM_FLAG_TOUCH AM_DIR "/analog-touch"
#define AM_FLAG_OVERLAY AM_DIR "/overlay-on"
#define AM_CONF_FILE  AM_DIR "/analog.conf"
#define AM_CMD_FILE   AM_DIR "/analog.cmd"
#define AM_STATUS     AM_DIR "/analog.status"
#define AM_MODS_FILE  AM_DIR "/mods.list"
#define AM_MODS_AVAIL AM_DIR "/mods.available"
#define AM_ENABLED_DIR AM_DIR "/enabled"
#define AM_SCREEN_SYSFS "/sys/class/backlight/aw99703-bl/brightness"
#define AM_SCREEN_STOCK 1453   /* stock N3 level */
#define AM_SCREEN_MIN   300    /* never go black from the menu */
#define AM_LOG_FILE   AM_DIR "/analog-menu.log"
#define AM_THEME_DIR  AM_DIR "/themes"
#define AM_BG_DIR     AM_DIR "/bg"
#define AM_BG_CONF    AM_DIR "/bg.conf"
#define AM_SND_MODE   AM_DIR "/sounds.mode"
#define AM_FLAG_SHOT  AM_DIR "/analog-shot"
#define AM_SHOT_FILE  AM_DIR "/analog-shot.ppm"
#define AM_KEYCMD     AM_DIR "/analog.keycmd"
#define AM_DEFAULT_THEME "opengoggles"
#define AM_TRIAL_MS   15000
#define AM_VERSION    "1.0.0"
#define AM_BG_MAX     16

#define AM_NPAGE      4
#define AM_ZONE_TABS  (-3)
#define AM_ZONE_BAND  (-2)
#define AM_ZONE_GRID  (-1)

/* ------------------------------------------------------------- themes --- */

typedef struct { int x, y, w, h; } am_rect_t;

typedef struct {
    char     name[64];
    uint32_t text;
    uint32_t data;
    uint32_t accent;
    uint32_t ground;
    uint32_t quiet;
    uint32_t border;
    uint32_t line;
    uint32_t ground2;   /* gradient bottom (defaults to ground) */
    uint32_t card;      /* card / pill fill */
    uint32_t warn;      /* trial + pending banners */
    int      bg_alpha;
    am_rect_t panel;
    int      font_scale;
    char     bg_image[128];
} am_theme_t;

typedef struct {
    int mode;          /* 0 digital, 1 analog */
    int band;          /* 0..10 A,B,E,F,R,L,D,U,O,H,X */
    int channel;       /* 0..7 */
    int freq_mhz;      /* 4900..6000 */
    int fine_tune;     /* 99 = AUTO, else -3..3 */
    int standard;      /* 0 AUTO, 1 NTSC, 2 PAL */
    int scan_bands;    /* 0 ALL 88, 1 COMMON 48 */
    int banner;        /* 0 OFF, 1 BRIEF, 2 ALWAYS */
    int signal_readout;/* 0 BARS, 1 DB, 2 BOTH */
    int without_signal;/* 0 STATIC, 1 BLACK, 2 SPECTRUM */
    int menu_side;     /* legacy, unused by the fullscreen UI */
    int startup;       /* 0 ALWAYS DIGITAL, 1 REMEMBER */
    int theme_idx;
    char theme[64];
    char theme_label[64];  /* pretty name from theme.json ("OpenGoggles") */
    int dvr_source;    /* 0 SCREEN, 1 FPV */
    int dvr_log;       /* 0 OFF, 1 WITH DVR, 2 ALWAYS */
    int debug;
    int dpad_swap;     /* 1 = swap the L/R key codes (default; G3 remotes
                         report left/right reversed to this menu) */
    int brightness, contrast, saturation;
    int screen_bright;  /* hardware backlight 0..100 (100 = stock 1453) */
    int aspect;        /* 0 4:3, 1 16:9, 2 ZOOM */
    int mirror, flip;
    int antenna;       /* 0 AUTO, 1 ANT2, 2 ANT3, 3 RX0, 4 RX1, 5 MIMO, 6 DIV */
    int route;         /* 0 HOST16, 1 HOST8, 2 AP8, 3 RAW */
    int gain;          /* 0 AUTO, 1..10 */
    int preset_slot;   /* 0..2 */
    int dvr_quality;   /* 4/6/8 Mbit/s */
    int sounds;        /* 0 OFF, 1 UI only, 2 ALL */
    char bg_home[64];  /* "stock" or a file in /data/local/tmp/odji/bg */
    char bg_idle[64];
} am_settings_t;

typedef struct {
    int  link, armed, signal_db, temp_c, frames, uptime_s;
    int  recording;      /* DVR recording state, if the backend reports it */
    char die[32];
    char air_model[48], air_sw[32], air_hw[32];
    char scan_mask[32]; /* hex, 88 bits: 11 bands x 8 channels */
} am_status_t;

typedef struct {
    int blade;          /* page 0..3: CHANNELS/PICTURE/RADIO/SYSTEM */
    int row[AM_NPAGE];  /* row cursor per page; page 0 uses AM_ZONE_* */
    int editing;        /* changing a value */
    int pending;        /* value changed but not applied */
    int pending_val;
    int trial;          /* risky change applied, waiting for keep */
    long trial_deadline;
    int trial_prev;     /* previous mode for revert */
    int stats;
    int mods_page;
    int mods_sel;
    int theme_page;
    int theme_sel;
    int theme_dirty;    /* a picker applied a theme; reload after conf write */
    int chan_band, chan_ch;
    int scan_running;
    long scan_start;
    char action[64];    /* backend action queued by the last OK */
    char toast[96];
    long toast_until;
    int dirty;
    int backend_dirty;  /* a backend-relevant setting changed */
    int bg_dirty;       /* the background choice changed */
    int snd_dirty;      /* the sounds mode changed */
    int screen_dirty;   /* the hardware backlight changed */
    am_settings_t backup; /* snapshot for BACK/undo while editing */
} am_ui_t;

static const char *const AM_BANDS[11] = {
    "A", "B", "E", "F", "R", "L", "D", "U", "O", "H", "X"
};

/* Standard 5.8 GHz band table (MHz). The backend may correct these. */
static const int AM_BAND_FREQ[11][8] = {
    {5865,5845,5825,5805,5785,5765,5745,5725},
    {5733,5752,5771,5790,5809,5828,5847,5866},
    {5705,5685,5665,5645,5885,5905,5925,5945},
    {5740,5760,5780,5800,5820,5840,5860,5880},
    {5658,5695,5732,5769,5806,5843,5880,5917},
    {5333,5373,5413,5453,5493,5533,5573,5613},
    {5362,5399,5436,5473,5510,5547,5584,5621},
    {5325,5348,5371,5394,5417,5440,5463,5486},
    {5474,5492,5510,5528,5546,5564,5582,5600},
    {5653,5703,5753,5803,5853,5903,5953,6003},
    {4990,5020,5050,5080,5110,5140,5170,5200}
};

static int am_clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static uint32_t am_rgb(const char *s)
{
    unsigned v = 0;
    if (!s || s[0] != '#') return 0xFFFFFFFFu;
    for (int i = 1; i <= 6; i++) {
        char c = s[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
        else return 0xFFFFFFFFu;
        v = (v << 4) | d;
    }
    return 0xFF000000u | v;
}

static const char *am_json_find(const char *json, const char *key)
{
    char pat[96];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != ':') return NULL;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static int am_json_str(const char *json, const char *key, char *out, size_t n)
{
    const char *p = am_json_find(json, key);
    if (!p || *p != '"') return -1;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < n) out[i++] = *p++;
    out[i] = 0;
    return 0;
}

static int am_json_int(const char *json, const char *key, int *out)
{
    const char *p = am_json_find(json, key);
    if (!p) return -1;
    char *end = NULL;
    long v = strtol(p, &end, 0);
    if (end == p) return -1;
    *out = (int)v;
    return 0;
}

static int am_json_color(const char *json, const char *key, uint32_t *out)
{
    char s[16];
    if (am_json_str(json, key, s, sizeof s) != 0) return -1;
    *out = am_rgb(s);
    return 0;
}

static uint32_t am_blend(uint32_t dst, uint32_t src, int a);

static void am_theme_defaults(am_theme_t *t)
{
    memset(t, 0, sizeof *t);
    snprintf(t->name, sizeof t->name, "%s", AM_DEFAULT_THEME);
    t->text   = 0xFFF2F7FFu;
    t->data   = 0xFF7DD3FCu;
    t->accent = 0xFF22D3EEu;
    t->ground = 0xFF0B1220u;
    t->ground2 = 0xFF04060Bu;
    t->quiet  = 0xFF5B6B7Fu;
    t->border = 0xFF1E3A5Fu;
    t->line   = 0xFF182233u;
    t->card   = 0xFF101B2Du;
    t->warn   = 0xFFF59E0Bu;
    t->bg_alpha = 255;
    t->panel.x = 0; t->panel.y = 0;
    t->panel.w = AM_FRAME_W; t->panel.h = AM_FRAME_H;
    t->font_scale = 2;
}

int am_theme_parse(const char *json, am_theme_t *t)
{
    am_theme_defaults(t);
    am_json_str(json, "name", t->name, sizeof t->name);
    am_json_color(json, "text", &t->text);
    am_json_color(json, "border", &t->border);
    am_json_color(json, "line", &t->line);
    /* role model with legacy fallbacks */
    if (am_json_color(json, "ground", &t->ground) != 0)
        am_json_color(json, "bg", &t->ground);
    if (am_json_color(json, "quiet", &t->quiet) != 0)
        am_json_color(json, "dim", &t->quiet);
    if (am_json_color(json, "data", &t->data) != 0)
        am_json_color(json, "accent", &t->data);
    if (am_json_color(json, "accent2", &t->accent) != 0) {
        if (am_json_color(json, "accent", &t->accent) != 0)
            t->accent = t->data;
    }
    if (am_json_color(json, "ground2", &t->ground2) != 0)
        t->ground2 = t->ground;
    if (am_json_color(json, "card", &t->card) != 0)
        t->card = am_blend(0xFF000000u, t->ground, 60);
    if (am_json_color(json, "warn", &t->warn) != 0)
        t->warn = 0xFFF59E0Bu;
    am_json_int(json, "bg_alpha", &t->bg_alpha);
    am_json_int(json, "font_scale", &t->font_scale);
    am_json_str(json, "background_image", t->bg_image, sizeof t->bg_image);

    const char *p = am_json_find(json, "panel");
    if (p && *p == '{') {
        const char *e = strchr(p, '}');
        if (e) {
            char block[256];
            size_t n = (size_t)(e - p + 1);
            if (n >= sizeof block) n = sizeof block - 1;
            memcpy(block, p, n);
            block[n] = 0;
            am_json_int(block, "x", &t->panel.x);
            am_json_int(block, "y", &t->panel.y);
            am_json_int(block, "w", &t->panel.w);
            am_json_int(block, "h", &t->panel.h);
        }
    }
    t->bg_alpha = am_clampi(t->bg_alpha, 0, 255);
    t->font_scale = am_clampi(t->font_scale, 1, 4);
    t->panel.w = am_clampi(t->panel.w, 640, AM_FRAME_W);
    t->panel.h = am_clampi(t->panel.h, 400, AM_FRAME_H);
    t->panel.x = am_clampi(t->panel.x, 0, AM_FRAME_W - t->panel.w);
    t->panel.y = am_clampi(t->panel.y, 0, AM_FRAME_H - t->panel.h);
    return 0;
}/* --------------------------------------------------------------- font --- */

typedef struct { char ch; unsigned char rows[7]; } am_glyph_t;

static const am_glyph_t AM_GLYPHS[] = {
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x19,0x15,0x13,0x13,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}},
    {'3', {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {'-', {0x00,0x00,0x00,0x0E,0x00,0x00,0x00}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
    {':', {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}},
    {'=', {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
    {'>', {0x08,0x04,0x02,0x01,0x02,0x04,0x08}},
    {'<', {0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
    {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {'*', {0x00,0x0A,0x04,0x1F,0x04,0x0A,0x00}},
    {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
    {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
    {'%', {0x19,0x1A,0x02,0x04,0x08,0x0B,0x13}},
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
};

static const unsigned char *am_glyph(char ch)
{
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    for (size_t i = 0; i < sizeof AM_GLYPHS / sizeof AM_GLYPHS[0]; i++)
        if (AM_GLYPHS[i].ch == ch) return AM_GLYPHS[i].rows;
    return AM_GLYPHS[sizeof AM_GLYPHS / sizeof AM_GLYPHS[0] - 1].rows;
}

/* ------------------------------------------------------------ drawing --- */

static void am_px(uint32_t *fb, int stride, int x, int y, uint32_t c)
{
    if (x < 0 || x >= AM_FRAME_W || y < 0 || y >= AM_FRAME_H) return;
    fb[(long)y * stride + x] = c;
}

static void am_rect(uint32_t *fb, int stride, int x, int y, int w, int h,
                    uint32_t c)
{
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            am_px(fb, stride, x + i, y + j, c);
}

static uint32_t am_blend(uint32_t dst, uint32_t src, int a)
{
    int ia = 255 - a;
    int r = (((src >> 16) & 0xff) * a + ((dst >> 16) & 0xff) * ia) / 255;
    int g = (((src >> 8) & 0xff) * a + ((dst >> 8) & 0xff) * ia) / 255;
    int b = ((src & 0xff) * a + (dst & 0xff) * ia) / 255;
    return 0xFF000000u | (uint32_t)(r << 16) | (uint32_t)(g << 8) | (uint32_t)b;
}

static void am_blend_rect(uint32_t *fb, int stride, int x, int y, int w,
                          int h, uint32_t c, int a)
{
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int px = x + i, py = y + j;
            if (px < 0 || px >= AM_FRAME_W || py < 0 || py >= AM_FRAME_H)
                continue;
            uint32_t *p = &fb[(long)py * stride + px];
            *p = am_blend(*p, c, a);
        }
}

static void am_frame_rect(uint32_t *fb, int stride, int x, int y, int w,
                          int h, int t, uint32_t c)
{
    am_rect(fb, stride, x, y, w, t, c);
    am_rect(fb, stride, x, y + h - t, w, t, c);
    am_rect(fb, stride, x, y, t, h, c);
    am_rect(fb, stride, x + w - t, y, t, h, c);
}

static int am_isqrt(int v)
{
    int s = 0;
    while ((s + 1) * (s + 1) <= v) s++;
    return s;
}

/* Rounded-rectangle fill. Straight edges are full rows; only the corner
 * bands pay the per-pixel test. */
static void am_rrect(uint32_t *fb, int stride, int x, int y, int w, int h,
                     int r, uint32_t c)
{
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r <= 0) { am_rect(fb, stride, x, y, w, h, c); return; }
    int rr = r * r;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= AM_FRAME_H) continue;
        int dj = (j < r) ? (r - j) : (j >= h - r ? j - (h - r) : 0);
        int inset = dj ? r - am_isqrt(rr - dj * dj) : 0;
        int x0 = x + inset, x1 = x + w - inset;
        if (x1 <= x0) continue;
        uint32_t *row = &fb[(long)py * stride];
        for (int i = x0; i < x1; i++)
            if (i >= 0 && i < AM_FRAME_W) row[i] = c;
    }
}

static void am_rrect_blend(uint32_t *fb, int stride, int x, int y, int w,
                           int h, int r, uint32_t c, int a)
{
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r <= 0) { am_blend_rect(fb, stride, x, y, w, h, c, a); return; }
    int rr = r * r;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= AM_FRAME_H) continue;
        int dj = (j < r) ? (r - j) : (j >= h - r ? j - (h - r) : 0);
        int inset = dj ? r - am_isqrt(rr - dj * dj) : 0;
        int x0 = x + inset, x1 = x + w - inset;
        if (x1 <= x0) continue;
        uint32_t *row = &fb[(long)py * stride];
        for (int i = x0; i < x1; i++) {
            if (i < 0 || i >= AM_FRAME_W) continue;
            row[i] = am_blend(row[i], c, a);
        }
    }
}

/* Text with optional letter spacing (sp = extra pixels between glyphs). */
static void am_text_x(uint32_t *fb, int stride, int x, int y, const char *s,
                      int scale, uint32_t c, int sp)
{
    for (int k = 0; s[k]; k++) {
        const unsigned char *g = am_glyph(s[k]);
        int ox = x + k * (6 * scale + sp);
        for (int r = 0; r < 7; r++) {
            unsigned char row = g[r];
            for (int col = 0; col < 5; col++)
                if (row & (1u << (4 - col)))
                    am_rect(fb, stride, ox + col * scale, y + r * scale,
                            scale, scale, c);
        }
    }
}

static void am_text(uint32_t *fb, int stride, int x, int y, const char *s,
                    int scale, uint32_t c)
{
    am_text_x(fb, stride, x, y, s, scale, c, 0);
}

static int am_text_w(const char *s, int scale)
{
    return (int)strlen(s) * 6 * scale;
}

/* ------------------------------------------------------------ images ---- */

typedef struct { int w, h; uint32_t *px; } am_image_t;

int am_ppm_load(const char *path, am_image_t *img)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char magic[3] = {0};
    int w = 0, h = 0, maxv = 0;
    if (fscanf(f, "%2s", magic) != 1 || strcmp(magic, "P6") != 0) {
        fclose(f);
        return -1;
    }
    if (fscanf(f, "%d %d %d", &w, &h, &maxv) != 3 || maxv != 255 ||
        w <= 0 || h <= 0) {
        fclose(f);
        return -1;
    }
    fgetc(f);
    size_t n = (size_t)w * (size_t)h;
    unsigned char *rgb = malloc(n * 3);
    uint32_t *px = malloc(n * sizeof(uint32_t));
    if (!rgb || !px) {
        free(rgb); free(px); fclose(f);
        return -1;
    }
    if (fread(rgb, 1, n * 3, f) != n * 3) {
        free(rgb); free(px); fclose(f);
        return -1;
    }
    fclose(f);
    for (size_t i = 0; i < n; i++)
        px[i] = 0xFF000000u | ((uint32_t)rgb[i*3] << 16) |
                ((uint32_t)rgb[i*3+1] << 8) | rgb[i*3+2];
    free(rgb);
    img->w = w; img->h = h; img->px = px;
    return 0;
}

void am_image_free(am_image_t *img)
{
    free(img->px);
    img->px = NULL;
    img->w = img->h = 0;
}

static void am_image_blit(uint32_t *fb, int stride, const am_image_t *img,
                          int x, int y, int w, int h, int alpha)
{
    if (!img || !img->px || img->w <= 0 || img->h <= 0) return;
    for (int j = 0; j < h; j++) {
        int sy = j * img->h / h;
        for (int i = 0; i < w; i++) {
            int sx = i * img->w / w;
            uint32_t c = img->px[(long)sy * img->w + sx];
            int px = x + i, py = y + j;
            if (px < 0 || px >= AM_FRAME_W || py < 0 || py >= AM_FRAME_H)
                continue;
            uint32_t *p = &fb[(long)py * stride + px];
            *p = am_blend(*p, c, alpha);
        }
    }
}

/* --------------------------------------------------- background cache --- */

/* The gradient (+ optional theme image) is built once per theme/geometry and
 * memcpy'd into the canvas each frame; per-frame per-pixel blending of a
 * full-screen gradient would drop the redraw rate. */
static uint32_t *g_bgpx;
static int g_bgw, g_bgh, g_bg_valid;

static void am_bg_cache_free(void)
{
    free(g_bgpx);
    g_bgpx = NULL;
    g_bgw = g_bgh = 0;
    g_bg_valid = 0;
}

static void am_bg_cache_invalidate(void) { g_bg_valid = 0; }

static void am_bg_cache_build(const am_theme_t *t, const am_image_t *bg)
{
    int w = t->panel.w, h = t->panel.h;
    am_bg_cache_free();
    g_bgpx = malloc((size_t)w * (size_t)h * 4);
    if (!g_bgpx) return;   /* am_draw falls back to a flat fill */
    g_bgw = w; g_bgh = h;
    int denom = h > 1 ? h - 1 : 1;
    for (int j = 0; j < h; j++) {
        uint32_t c = am_blend(t->ground, t->ground2, j * 255 / denom);
        /* faint accent glow into the top fifth */
        int glow_h = h / 5;
        if (j < glow_h)
            c = am_blend(c, t->accent, 8 + 22 * (glow_h - j) / glow_h);
        /* shade the footer band so the status line reads cleanly */
        int shade_h = h / 6;
        if (j >= h - shade_h)
            c = am_blend(c, 0xFF000000u, 70 * (j - (h - shade_h)) / shade_h);
        uint32_t *row = g_bgpx + (long)j * w;
        for (int i = 0; i < w; i++) row[i] = c;
    }
    if (bg && bg->px)
        am_image_blit(g_bgpx, w, bg, 0, 0, w, h,
                      am_clampi(t->bg_alpha, 40, 255));
    g_bg_valid = 1;
}/* ------------------------------------------------------------ settings -- */

void am_settings_defaults(am_settings_t *s)
{
    memset(s, 0, sizeof *s);
    s->mode = 0;
    s->band = 3;              /* F */
    s->channel = 0;
    s->freq_mhz = AM_BAND_FREQ[3][0];
    s->fine_tune = 99;
    s->standard = 0;
    s->scan_bands = 0;
    s->banner = 1;
    s->signal_readout = 2;
    s->without_signal = 0;
    s->menu_side = 0;
    s->startup = 0;
    s->theme_idx = 0;
    snprintf(s->theme, sizeof s->theme, "%s", AM_DEFAULT_THEME);
    s->dvr_source = 0;
    s->dvr_log = 1;
    s->debug = 0;
    s->dpad_swap = 1;         /* the G3 remote reports L/R reversed */
    s->brightness = 0;
    s->screen_bright = 100;
    s->contrast = 100;
    s->saturation = 100;
    s->aspect = 0;
    s->mirror = 0;
    s->flip = 0;
    s->antenna = 0;
    s->route = 0;
    s->gain = 0;
    s->preset_slot = 0;
    s->dvr_quality = 6;
    s->sounds = 0;
    snprintf(s->bg_home, sizeof s->bg_home, "stock");
    snprintf(s->bg_idle, sizeof s->bg_idle, "stock");
}

int am_bg_name_ok(const char *name);

/* Match "key=" only at the start of a line (leading blanks allowed), so a
 * key like "link" never matches inside "air_link". */
static const char *am_find_key(const char *text, const char *key)
{
    size_t klen = strlen(key);
    const char *p = text;
    while (*p) {
        const char *ls = p;
        while (*ls == ' ' || *ls == '\t') ls++;
        if (!strncmp(ls, key, klen) && ls[klen] == '=')
            return ls + klen + 1;
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    return NULL;
}

static int am_get_int(const char *text, const char *key, int *out)
{
    const char *p = am_find_key(text, key);
    if (!p) return -1;
    *out = atoi(p);
    return 0;
}

static int am_get_str(const char *text, const char *key, char *out, size_t n)
{
    const char *p = am_find_key(text, key);
    if (!p) return -1;
    size_t i = 0;
    while (*p && *p != '\n' && *p != '\r' && i + 1 < n) out[i++] = *p++;
    out[i] = 0;
    return 0;
}

void am_settings_parse(const char *text, am_settings_t *s)
{
    am_settings_defaults(s);
    char v[64];
    am_get_int(text, "mode", &s->mode);
    if (am_get_str(text, "band", v, sizeof v) == 0) {
        for (int i = 0; i < 11; i++)
            if (!strcmp(v, AM_BANDS[i])) { s->band = i; break; }
    }
    am_get_int(text, "channel", &s->channel);
    am_get_int(text, "freq_mhz", &s->freq_mhz);
    if (am_get_str(text, "fine_tune", v, sizeof v) == 0)
        s->fine_tune = !strcmp(v, "auto") ? 99 : atoi(v);
    if (am_get_str(text, "standard", v, sizeof v) == 0) {
        if (!strcmp(v, "ntsc")) s->standard = 1;
        else if (!strcmp(v, "pal")) s->standard = 2;
        else if (!strcmp(v, "auto")) s->standard = 0;
        else s->standard = atoi(v);
    }
    am_get_int(text, "scan_bands", &s->scan_bands);
    am_get_int(text, "banner", &s->banner);
    am_get_int(text, "signal_readout", &s->signal_readout);
    am_get_int(text, "without_signal", &s->without_signal);
    am_get_int(text, "menu_side", &s->menu_side);
    am_get_int(text, "startup", &s->startup);
    am_get_int(text, "theme_idx", &s->theme_idx);
    am_get_str(text, "theme", s->theme, sizeof s->theme);
    am_get_int(text, "dvr_source", &s->dvr_source);
    am_get_int(text, "dvr_log", &s->dvr_log);
    am_get_int(text, "debug", &s->debug);
    am_get_int(text, "dpad_swap", &s->dpad_swap);
    am_get_int(text, "brightness", &s->brightness);
    am_get_int(text, "screen_bright", &s->screen_bright);
    am_get_int(text, "contrast", &s->contrast);
    am_get_int(text, "saturation", &s->saturation);
    am_get_int(text, "aspect", &s->aspect);
    am_get_int(text, "mirror", &s->mirror);
    am_get_int(text, "flip", &s->flip);
    am_get_int(text, "antenna", &s->antenna);
    am_get_int(text, "route", &s->route);
    am_get_int(text, "gain", &s->gain);
    am_get_int(text, "preset_slot", &s->preset_slot);
    am_get_int(text, "dvr_quality", &s->dvr_quality);
    am_get_int(text, "sounds", &s->sounds);
    if (am_get_str(text, "bg_home", s->bg_home, sizeof s->bg_home) != 0)
        snprintf(s->bg_home, sizeof s->bg_home, "stock");
    if (am_get_str(text, "bg_idle", s->bg_idle, sizeof s->bg_idle) != 0)
        snprintf(s->bg_idle, sizeof s->bg_idle, "stock");
    s->mode = am_clampi(s->mode, 0, 1);
    s->band = am_clampi(s->band, 0, 10);
    s->channel = am_clampi(s->channel, 0, 7);
    s->freq_mhz = am_clampi(s->freq_mhz, 4900, 6000);
    s->fine_tune = (s->fine_tune == 99) ? 99 : am_clampi(s->fine_tune, -3, 3);
    s->standard = am_clampi(s->standard, 0, 2);
    s->scan_bands = am_clampi(s->scan_bands, 0, 1);
    s->banner = am_clampi(s->banner, 0, 2);
    s->signal_readout = am_clampi(s->signal_readout, 0, 2);
    s->without_signal = am_clampi(s->without_signal, 0, 2);
    s->menu_side = am_clampi(s->menu_side, 0, 1);
    s->startup = am_clampi(s->startup, 0, 1);
    s->theme_idx = am_clampi(s->theme_idx, 0, 15);
    s->dvr_source = am_clampi(s->dvr_source, 0, 1);
    s->dvr_log = am_clampi(s->dvr_log, 0, 2);
    s->debug = am_clampi(s->debug, 0, 1);
    s->dpad_swap = am_clampi(s->dpad_swap, 0, 1);
    s->brightness = am_clampi(s->brightness, -100, 100);
    s->screen_bright = am_clampi(s->screen_bright, 0, 100);
    s->contrast = am_clampi(s->contrast, 0, 300);
    s->saturation = am_clampi(s->saturation, 0, 400);
    s->aspect = am_clampi(s->aspect, 0, 2);
    s->mirror = am_clampi(s->mirror, 0, 1);
    s->flip = am_clampi(s->flip, 0, 1);
    s->antenna = am_clampi(s->antenna, 0, 8);
    s->route = am_clampi(s->route, 0, 4);
    s->gain = am_clampi(s->gain, 0, 10);
    s->preset_slot = am_clampi(s->preset_slot, 0, 2);
    /* Only 4/6/8 are valid; snap a hand-edited value to the nearest. */
    s->dvr_quality = s->dvr_quality >= 7 ? 8 :
                     (s->dvr_quality >= 5 ? 6 : 4);
    s->sounds = am_clampi(s->sounds, 0, 2);
    if (!am_bg_name_ok(s->bg_home))
        snprintf(s->bg_home, sizeof s->bg_home, "stock");
    if (!am_bg_name_ok(s->bg_idle))
        snprintf(s->bg_idle, sizeof s->bg_idle, "stock");
}

/* A background choice is a bare file name inside AM_BG_DIR, or "stock". */
int am_bg_name_ok(const char *name)
{
    if (!name || !*name) return 0;
    if (!strcmp(name, "stock")) return 1;
    if (strchr(name, '/') || strstr(name, "..")) return 0;
    return strlen(name) < 64;
}

int am_settings_format(char *out, size_t n, const am_settings_t *s)
{
    char fine[16];
    if (s->fine_tune == 99) snprintf(fine, sizeof fine, "auto");
    else snprintf(fine, sizeof fine, "%d", s->fine_tune);
    return snprintf(out, n,
        "mode=%d\nband=%s\nchannel=%d\nfreq_mhz=%d\nfine_tune=%s\n"
        "standard=%d\nscan_bands=%d\nbanner=%d\nsignal_readout=%d\n"
        "without_signal=%d\nmenu_side=%d\nstartup=%d\ntheme=%s\ntheme_idx=%d\n"
        "dvr_source=%d\ndvr_log=%d\ndebug=%d\ndpad_swap=%d\nbrightness=%d\n"
        "screen_bright=%d\ncontrast=%d\n"
        "saturation=%d\naspect=%d\nmirror=%d\nflip=%d\nantenna=%d\nroute=%d\ngain=%d\n"
        "preset_slot=%d\ndvr_quality=%d\nsounds=%d\nbg_home=%s\nbg_idle=%s\n",
        s->mode, AM_BANDS[s->band], s->channel, s->freq_mhz, fine,
        s->standard, s->scan_bands, s->banner, s->signal_readout,
        s->without_signal, s->menu_side, s->startup, s->theme, s->theme_idx,
        s->dvr_source, s->dvr_log, s->debug, s->dpad_swap, s->brightness,
        s->screen_bright,
        s->contrast, s->saturation, s->aspect, s->mirror, s->flip,
        s->antenna, s->route, s->gain,
        s->preset_slot, s->dvr_quality, s->sounds, s->bg_home, s->bg_idle);
}

void am_status_defaults(am_status_t *st)
{
    memset(st, 0, sizeof *st);
    st->signal_db = -90;
    snprintf(st->die, sizeof st->die, "-");
    snprintf(st->air_model, sizeof st->air_model, "-");
    snprintf(st->air_sw, sizeof st->air_sw, "-");
    snprintf(st->air_hw, sizeof st->air_hw, "-");
    snprintf(st->scan_mask, sizeof st->scan_mask, "0");
}

void am_status_parse(const char *text, am_status_t *st)
{
    /* Merge into the last known good status. A backend that truncates and
     * rewrites analog.status can be read mid-write; resetting to defaults
     * would briefly clear "armed" and defeat the interlock. */
    am_status_t n = *st;
    int any = 0;
    if (am_get_int(text, "link", &n.link) == 0) any = 1;
    if (am_get_int(text, "armed", &n.armed) == 0) any = 1;
    if (am_get_int(text, "signal_db", &n.signal_db) == 0) any = 1;
    if (am_get_int(text, "temp_c", &n.temp_c) == 0) any = 1;
    if (am_get_int(text, "frames", &n.frames) == 0) any = 1;
    if (am_get_int(text, "uptime_s", &n.uptime_s) == 0) any = 1;
    if (am_get_int(text, "recording", &n.recording) == 0) any = 1;
    if (am_get_str(text, "die", n.die, sizeof n.die) == 0) any = 1;
    if (am_get_str(text, "air_model", n.air_model, sizeof n.air_model) == 0) any = 1;
    if (am_get_str(text, "air_sw", n.air_sw, sizeof n.air_sw) == 0) any = 1;
    if (am_get_str(text, "air_hw", n.air_hw, sizeof n.air_hw) == 0) any = 1;
    if (am_get_str(text, "scan_mask", n.scan_mask, sizeof n.scan_mask) == 0) any = 1;
    if (!any) return;   /* empty or unreadable: keep the previous values */
    n.signal_db = am_clampi(n.signal_db, -120, 0);
    *st = n;
}

/* --------------------------------------------------------------- mods --- */

/* The loader publishes every .so + marker state in mods.available and the
 * loaded set (so/name/version) in mods.list. The MODS page toggles the
 * enabled/<so> markers; the running process keeps its loaded set until the
 * UI is restarted, hence the explicit prompt. */
#define AM_MODS_MAX 16
typedef struct {
    char so[64];
    char name[64];
    char ver[32];
    int enabled;
    int loaded;
} am_mod_t;

static am_mod_t g_mods[AM_MODS_MAX];
static int g_mods_count;        /* available mods */
static int g_mods_loaded;       /* loaded in this session */
static char g_mods_names[96];   /* loaded names, footer fits the panel */
static int g_mods_restart;      /* a marker was toggled */

static void am_mod_label(const char *so, char *out, size_t n)
{
    const char *p = so;
    if (!strncmp(p, "mod_", 4)) p += 4;
    size_t len = strlen(p);
    if (len > 3 && !strcmp(p + len - 3, ".so")) len -= 3;
    size_t j = 0;
    for (size_t i = 0; i < len && j + 1 < n; i++)
        out[j++] = p[i] == '_' ? ' ' : p[i];
    out[j] = 0;
}

static int am_mod_find(const char *so)
{
    for (int i = 0; i < g_mods_count; i++)
        if (!strcmp(g_mods[i].so, so)) return i;
    return -1;
}

static int am_mod_add(const char *so, int enabled)
{
    if (g_mods_count >= AM_MODS_MAX) return -1;
    int i = g_mods_count++;
    memset(&g_mods[i], 0, sizeof g_mods[i]);
    snprintf(g_mods[i].so, sizeof g_mods[i].so, "%s", so);
    snprintf(g_mods[i].name, sizeof g_mods[i].name, "%s",
             so[0] ? so : "?");
    if (so[0]) am_mod_label(so, g_mods[i].name, sizeof g_mods[i].name);
    g_mods[i].enabled = enabled;
    return i;
}

static void am_mods_footer(void)
{
    size_t used = 0;
    g_mods_names[0] = 0;
    for (int i = 0; i < g_mods_count; i++) {
        if (!g_mods[i].loaded) continue;
        if (used >= sizeof g_mods_names - 1) break;
        int n = snprintf(g_mods_names + used, sizeof g_mods_names - used,
                         "%s%s", used ? ", " : "", g_mods[i].name);
        if (n > 0) used += (size_t)n;
    }
}

static void __attribute__((unused)) am_seed_mods(void)
{
    g_mods_count = 0;
    g_mods_loaded = 0;
    g_mods_restart = 0;
    g_mods_names[0] = 0;

    FILE *fa = fopen(AM_MODS_AVAIL, "r");
    if (fa) {
        char line[160];
        while (fgets(line, sizeof line, fa)) {
            char so[64];
            int en = 1;
            if (sscanf(line, "%63s %d", so, &en) != 2) continue;
            am_mod_add(so, en ? 1 : 0);
        }
        fclose(fa);
    }

    FILE *fl = fopen(AM_MODS_FILE, "r");
    if (fl) {
        char line[160];
        while (fgets(line, sizeof line, fl)) {
            char a[64] = {0}, b[64] = {0}, c[64] = {0};
            int k = sscanf(line, "%63s %63s %63s", a, b, c);
            if (k < 2) continue;
            const char *so = k == 3 ? a : "";
            const char *name = k == 3 ? b : a;
            const char *ver = k == 3 ? c : b;
            int i = so[0] ? am_mod_find(so) : -1;
            if (i < 0 && !so[0]) {
                for (int j = 0; j < g_mods_count; j++)
                    if (!strcmp(g_mods[j].name, name)) { i = j; break; }
            }
            if (i < 0) i = am_mod_add(so[0] ? so : "", 1);
            if (i < 0) continue;
            snprintf(g_mods[i].name, sizeof g_mods[i].name, "%s", name);
            snprintf(g_mods[i].ver, sizeof g_mods[i].ver, "%s", ver);
            g_mods[i].loaded = 1;
            g_mods_loaded++;
        }
        fclose(fl);
    }
    am_mods_footer();
}

static int am_mod_toggle(int idx)
{
    if (idx < 0 || idx >= g_mods_count) return -1;
    const char *so = g_mods[idx].so;
    if (!so[0]) return -1;
    /* The page cannot disable its own mod: after a restart it would not be
     * there to re-enable it. */
    if (strstr(so, "analog_menu") || strstr(so, "opengoggles") ||
        !strcmp(g_mods[idx].name, "opengoggles") ||
        !strcmp(g_mods[idx].name, "analog-menu"))
        return -2;

    char path[256];
    if (g_mods[idx].enabled) {
        /* Switching one off: materialize the implicit "all enabled" state
         * into markers first, otherwise creating enabled/ would disable
         * every other mod too. */
        mkdir(AM_ENABLED_DIR, 0755);
        for (int i = 0; i < g_mods_count; i++) {
            if (i == idx || !g_mods[i].enabled || !g_mods[i].so[0]) continue;
            snprintf(path, sizeof path, "%s/%s", AM_ENABLED_DIR,
                     g_mods[i].so);
            int fd = open(path, O_WRONLY | O_CREAT, 0644);
            if (fd >= 0) close(fd);
        }
        snprintf(path, sizeof path, "%s/%s", AM_ENABLED_DIR, so);
        unlink(path);
        g_mods[idx].enabled = 0;
    } else {
        mkdir(AM_ENABLED_DIR, 0755);
        snprintf(path, sizeof path, "%s/%s", AM_ENABLED_DIR, so);
        int fd = open(path, O_WRONLY | O_CREAT, 0644);
        if (fd < 0) return -1;
        close(fd);
        g_mods[idx].enabled = 1;
    }
    g_mods_restart = 1;
    return 0;
}

/* ------------------------------------------------------------- themes --- */

/* Filled by am_scan_themes() in the runtime block; the theme picker page and
 * the THEME row read it, so the arrays live outside the host-test guard. */
static int g_theme_count;
static char g_theme_names[16][64];
static char g_theme_labels[16][64];/* --------------------------------------------------------------- rows --- */

enum {
    R_THEME, R_MENU_SIDE, R_BRIGHT, R_SOUNDS, R_BACKGROUND, R_SCREENSAVER,
    R_DEBUG, R_SCREEN, R_DPAD,
    R_DVR_SOURCE, R_DVR_QUALITY, R_DVR_LOG, R_DVR_RECORD, R_DVR_GALLERY,
    R_STARTUP, R_ABOUT, R_BACKEND, R_MODS, R_STATS, R_DIAG, R_SCREENSHOT,
    R_MODE, R_BAND, R_CHANNEL, R_FREQ, R_FINE, R_SEARCH, R_SEARCH_BANDS,
    R_STANDARD,
    R_CONTRAST, R_SAT, R_ASPECT, R_MIRROR, R_FLIP, R_PRESET_SLOT,
    R_PRESET_SAVE, R_PRESET_LOAD, R_RESET,
    R_ANTENNA, R_ROUTE, R_GAIN, R_BANNER, R_SIGNAL_READOUT, R_WITHOUT,
    R_SIGNAL_DETAILS,
    R_BACK_DIGITAL,
    R_AIR_VIDEO, R_AIR_BITRATE, R_AIR_ANTIFLICKER, R_AIR_ROTATE,
    R_AIR_BIND, R_AIR_CHANNEL, R_AIR_TXPOWER, R_AIR_MCS,
    R_AIR_MODEL, R_AIR_SW, R_AIR_LINK
};

/* kind: 0 enum, 1 action, 2 info */
typedef struct { const char *label; const char *help; int kind; } am_rowdesc_t;

static am_rowdesc_t am_row_desc(int id)
{
    switch (id) {
    case R_THEME: return (am_rowdesc_t){"THEME", "Pick a colour palette; applies live.", 1};
    case R_MENU_SIDE: return (am_rowdesc_t){"MENU SIDE", "Legacy setting, unused by the fullscreen UI.", 2};
    case R_BRIGHT: return (am_rowdesc_t){"PANEL DIM", "Menu brightness, -100 to 100.", 0};
    case R_SOUNDS: return (am_rowdesc_t){"SOUNDS", "OFF, UI (keep warnings) or ALL. Applies live.", 0};
    case R_BACKGROUND: return (am_rowdesc_t){"BACKGROUND", "Home picture from " AM_BG_DIR ". Applies at next UI start.", 0};
    case R_SCREENSAVER: return (am_rowdesc_t){"SCREENSAVER", "Idle picture from " AM_BG_DIR ". Applies on the next cycle.", 0};
    case R_DEBUG: return (am_rowdesc_t){"DEBUG INFO", "Show a diagnostic line in the footer.", 0};
    case R_SCREEN: return (am_rowdesc_t){"SCREEN", "Hardware backlight 0-100 (100 = stock). Read-only if sysfs is denied.", 0};
    case R_DPAD: return (am_rowdesc_t){"D-PAD L/R", "Swap the left/right key direction if the menu feels reversed.", 0};
    case R_DVR_SOURCE: return (am_rowdesc_t){"DVR SOURCE", "Record the screen with HUD or the clean FPV stream.", 0};
    case R_DVR_QUALITY: return (am_rowdesc_t){"DVR QUALITY", "Recording bitrate (4, 6 or 8 Mbit/s).", 0};
    case R_DVR_LOG: return (am_rowdesc_t){"RECEPTION LOG", "Write a CSV per field next to recordings.", 0};
    case R_DVR_RECORD: return (am_rowdesc_t){"RECORD", "Start or stop a recording (backend).", 1};
    case R_DVR_GALLERY: return (am_rowdesc_t){"GALLERY", "Open the recording gallery (backend).", 1};
    case R_STARTUP: return (am_rowdesc_t){"START-UP", "Start in digital always, or remember the last mode.", 0};
    case R_ABOUT: return (am_rowdesc_t){"ABOUT", "OpenGoggles " AM_VERSION " — analog suite for DJI Goggles 3. MIT.", 2};
    case R_BACKEND: return (am_rowdesc_t){"BACKEND", "Status of the SDR backend (die, link, signal).", 2};
    case R_MODS: return (am_rowdesc_t){"MODS", "Show the loaded mods and versions.", 1};
    case R_STATS: return (am_rowdesc_t){"STATS", "Open the live stats page.", 1};
    case R_DIAG: return (am_rowdesc_t){"DIAGNOSTIC CAPTURE", "Save 1 s of raw SDR data + state for a bug report.", 1};
    case R_SCREENSHOT: return (am_rowdesc_t){"SCREENSHOT", "Save this frame to /data/local/tmp/odji/analog-shot.ppm.", 1};
    case R_MODE: return (am_rowdesc_t){"MODE", "Switch DIGITAL <-> ANALOG. Refused while armed.", 0};
    case R_BAND: return (am_rowdesc_t){"BAND", "Analog band A,B,E,F,R,L,D,U,O,H,X.", 0};
    case R_CHANNEL: return (am_rowdesc_t){"CHANNEL", "Channel 1-8 in the band.", 0};
    case R_FREQ: return (am_rowdesc_t){"FREQUENCY", "Any frequency 4900-6000 MHz, 1 MHz steps.", 0};
    case R_FINE: return (am_rowdesc_t){"FINE TUNE", "AUTO follows a drifting transmitter, or +/-3 MHz.", 0};
    case R_SEARCH: return (am_rowdesc_t){"AUTO SEARCH", "Scan the band and list channels with a picture.", 1};
    case R_SEARCH_BANDS: return (am_rowdesc_t){"SEARCH BANDS", "ALL 88 channels or COMMON 48.", 0};
    case R_STANDARD: return (am_rowdesc_t){"STANDARD", "AUTO detects NTSC/PAL; set it by hand if the picture rolls.", 0};
    case R_CONTRAST: return (am_rowdesc_t){"CONTRAST", "0-300 %.", 0};
    case R_SAT: return (am_rowdesc_t){"SATURATION", "0-400 %; 0 is black and white.", 0};
    case R_ASPECT: return (am_rowdesc_t){"ASPECT", "4:3, 16:9 or ZOOM.", 0};
    case R_MIRROR: return (am_rowdesc_t){"MIRROR", "Swap left and right.", 0};
    case R_FLIP: return (am_rowdesc_t){"FLIP", "Turn the picture upside down.", 0};
    case R_PRESET_SLOT: return (am_rowdesc_t){"PRESET SLOT", "Which of the three picture presets to save/load.", 0};
    case R_PRESET_SAVE: return (am_rowdesc_t){"SAVE PRESET", "Keep the picture settings in the chosen slot.", 1};
    case R_PRESET_LOAD: return (am_rowdesc_t){"LOAD PRESET", "Restore the picture settings from the slot.", 1};
    case R_RESET: return (am_rowdesc_t){"RESET PICTURE", "Put the picture settings back to defaults.", 1};
    case R_ANTENNA: return (am_rowdesc_t){"ANTENNA", "AUTO scans all chains; ANT2/ANT3/RX0/RX1 fix one (RX0/RX1 = G3); MIMO captures both; DIV picks the stronger per frame.", 0};
    case R_ROUTE: return (am_rowdesc_t){"DEMOD ROUTE", "HOST16 = raw I/Q to E3T, HOST8 = int8 I/Q, AP8 = on-AP FM-S8, RAW = capture only.", 0};
    case R_GAIN: return (am_rowdesc_t){"GAIN", "AUTO, or 1-10 for very close transmitters.", 0};
    case R_BANNER: return (am_rowdesc_t){"BANNER", "OFF, BRIEF (4 s after a change) or ALWAYS.", 0};
    case R_SIGNAL_READOUT: return (am_rowdesc_t){"SIGNAL READOUT", "Bars, dB (C/N), or both.", 0};
    case R_WITHOUT: return (am_rowdesc_t){"NO SIGNAL", "STATIC, BLACK or the live SPECTRUM view.", 0};
    case R_SIGNAL_DETAILS: return (am_rowdesc_t){"SIGNAL DETAILS", "Show level, lock, antenna use and drops.", 1};
    case R_BACK_DIGITAL: return (am_rowdesc_t){"BACK TO DIGITAL", "Leave analog mode and restore the stock path.", 1};
    case R_AIR_VIDEO: return (am_rowdesc_t){"VIDEO MODE", "Air unit video mode (read-only here).", 2};
    case R_AIR_BITRATE: return (am_rowdesc_t){"MAX BITRATE", "Air unit bitrate (read-only here).", 2};
    case R_AIR_ANTIFLICKER: return (am_rowdesc_t){"ANTI-FLICKER", "Air unit 50/60 Hz setting (read-only here).", 2};
    case R_AIR_ROTATE: return (am_rowdesc_t){"ROTATE", "Air unit rotation (read-only here).", 2};
    case R_AIR_BIND: return (am_rowdesc_t){"BIND", "Bind the air unit (refused while linked).", 1};
    case R_AIR_CHANNEL: return (am_rowdesc_t){"CHANNEL PAGE", "Open the analog channel grid.", 1};
    case R_AIR_TXPOWER: return (am_rowdesc_t){"TX POWER", "Air unit power (read-only here).", 2};
    case R_AIR_MCS: return (am_rowdesc_t){"MAX MCS", "Air unit MCS (read-only here).", 2};
    case R_AIR_MODEL: return (am_rowdesc_t){"MODEL", "Air unit model from the status file.", 2};
    case R_AIR_SW: return (am_rowdesc_t){"SW VERSION", "Air unit software version.", 2};
    case R_AIR_LINK: return (am_rowdesc_t){"LINK", "Link state from the status file.", 2};
    }
    return (am_rowdesc_t){"?", "", 2};
}

/* Four flat pages. Page 0 (CHANNELS) adds the hero grid above its rows. */
static const char *const AM_PAGE_NAMES[AM_NPAGE] = {
    "CHANNELS", "PICTURE", "RADIO", "SYSTEM"
};

static const int AM_PAGE0_ROWS[] = {
    R_SEARCH, R_SEARCH_BANDS, R_FREQ, -1
};
/* A5 cut: rows whose values are saved to analog.conf but never applied by
 * anything (menu, daemon, bringup) or with no backend implementation are
 * dead surface and are removed: PICTURE contrast/saturation/aspect/mirror/
 * flip (no consumer), RADIO fine tune (no consumer), SYSTEM DVR cluster
 * (display-only; no recorder backend in mod or daemon). */
static const int AM_PAGE1_ROWS[] = {
    R_BRIGHT, R_THEME,
    R_BACKGROUND, R_SCREENSAVER, R_SCREEN, R_PRESET_SLOT, R_PRESET_SAVE,
    R_PRESET_LOAD, R_RESET, -1
};
static const int AM_PAGE2_ROWS[] = {
    R_ANTENNA, R_ROUTE, R_GAIN, R_STANDARD, R_WITHOUT,
    R_SIGNAL_READOUT, R_BANNER, R_SIGNAL_DETAILS, -1
};
static const int AM_PAGE3_ROWS[] = {
    R_MODE, R_STARTUP, R_BACK_DIGITAL, R_SOUNDS, R_DPAD, R_DEBUG,
    R_MODS, R_STATS, R_DIAG, R_SCREENSHOT, R_ABOUT, R_BACKEND, -1
};

static int am_tab_count(int page)
{
    (void)page;
    return AM_NPAGE;
}
static const int *am_tab_rows(int page, int tab, int *count)
{
    (void)tab;
    const int *rows;
    switch (page) {
    case 0: rows = AM_PAGE0_ROWS; break;
    case 1: rows = AM_PAGE1_ROWS; break;
    case 2: rows = AM_PAGE2_ROWS; break;
    default: rows = AM_PAGE3_ROWS; break;
    }
    int n = 0;
    while (rows[n] >= 0) n++;
    *count = n;
    return rows;
}
static const char *am_tab_name(int page)
{
    return AM_PAGE_NAMES[am_clampi(page, 0, AM_NPAGE - 1)];
}

static int am_row_value(int id, const am_settings_t *s, const am_status_t *st,
                        char *buf, size_t n)
{
    switch (id) {
    case R_THEME:
        snprintf(buf, n, "%s", s->theme_label[0] ? s->theme_label
                              : (s->theme[0] ? s->theme : "OPENGOGGLES"));
        return 0;
    case R_MENU_SIDE: snprintf(buf, n, "%s", s->menu_side ? "RIGHT" : "LEFT"); return 0;
    case R_BRIGHT: snprintf(buf, n, "%d", s->brightness); return 0;
    case R_SOUNDS: {
        const char *v[] = {"OFF", "UI", "ALL"};
        snprintf(buf, n, "%s", v[s->sounds]);
        return 0;
    }
    case R_BACKGROUND:
        snprintf(buf, n, "%s", strcmp(s->bg_home, "stock") ? s->bg_home : "STOCK");
        return 0;
    case R_SCREENSAVER:
        snprintf(buf, n, "%s", strcmp(s->bg_idle, "stock") ? s->bg_idle : "STOCK");
        return 0;
    case R_DEBUG: snprintf(buf, n, "%s", s->debug ? "ON" : "OFF"); return 0;
    case R_SCREEN:
        if (access(AM_SCREEN_SYSFS, W_OK) != 0)
            snprintf(buf, n, "READ ONLY");
        else
            snprintf(buf, n, "%d", s->screen_bright);
        return 0;
    case R_DPAD: snprintf(buf, n, "%s", s->dpad_swap ? "SWAPPED" : "NORMAL"); return 0;
    case R_DVR_SOURCE: snprintf(buf, n, "%s", s->dvr_source ? "FPV" : "SCREEN"); return 0;
    case R_DVR_QUALITY: snprintf(buf, n, "%d MBIT/S", s->dvr_quality); return 0;
    case R_DVR_LOG: {
        const char *v[] = {"OFF", "WITH DVR", "ALWAYS"};
        snprintf(buf, n, "%s", v[s->dvr_log]);
        return 0;
    }
    case R_DVR_RECORD: snprintf(buf, n, "%s", st->recording ? "STOP" : "START"); return 0;
    case R_DVR_GALLERY: snprintf(buf, n, "OPEN"); return 0;
    case R_STARTUP: snprintf(buf, n, "%s", s->startup ? "REMEMBER" : "ALWAYS DIGITAL"); return 0;
    case R_ABOUT: snprintf(buf, n, "OPENGOGGLES %s", AM_VERSION); return 0;
    case R_BACKEND: {
        int sok = access(AM_STATUS, R_OK) == 0;
        int cok = access(AM_CMD_FILE, W_OK) == 0;
        snprintf(buf, n, "%s  DIE %s",
                 sok ? (cok ? "READY" : "NO CMD") : "NO STATUS", st->die);
        return 2;
    }
    case R_MODS: snprintf(buf, n, "%d LOADED", g_mods_loaded); return 0;
    case R_STATS: snprintf(buf, n, "SHOW"); return 0;
    case R_DIAG: snprintf(buf, n, "CAPTURE"); return 0;
    case R_SCREENSHOT: snprintf(buf, n, "DUMP"); return 0;
    case R_MODE: snprintf(buf, n, "%s", s->mode ? "ANALOG" : "DIGITAL"); return 0;
    case R_BAND: snprintf(buf, n, "%s", AM_BANDS[s->band]); return 0;
    case R_CHANNEL: snprintf(buf, n, "%d", s->channel + 1); return 0;
    case R_FREQ: snprintf(buf, n, "%d MHZ", s->freq_mhz); return 0;
    case R_FINE:
        if (s->fine_tune == 99) snprintf(buf, n, "AUTO");
        else snprintf(buf, n, "%+d MHZ", s->fine_tune);
        return 0;
    case R_SEARCH: snprintf(buf, n, "RUN"); return 0;
    case R_SEARCH_BANDS: snprintf(buf, n, "%s", s->scan_bands ? "COMMON 48" : "ALL 88"); return 0;
    case R_STANDARD: {
        const char *v[] = {"AUTO", "NTSC", "PAL"};
        snprintf(buf, n, "%s", v[s->standard]);
        return 0;
    }
    case R_CONTRAST: snprintf(buf, n, "%d %%", s->contrast); return 0;
    case R_SAT: snprintf(buf, n, "%d %%", s->saturation); return 0;
    case R_ASPECT: {
        const char *v[] = {"4:3", "16:9", "ZOOM"};
        snprintf(buf, n, "%s", v[s->aspect]);
        return 0;
    }
    case R_MIRROR: snprintf(buf, n, "%s", s->mirror ? "ON" : "OFF"); return 0;
    case R_FLIP: snprintf(buf, n, "%s", s->flip ? "ON" : "OFF"); return 0;
    case R_PRESET_SLOT: snprintf(buf, n, "%d", s->preset_slot + 1); return 0;
    case R_PRESET_SAVE: snprintf(buf, n, "SAVE"); return 0;
    case R_PRESET_LOAD: snprintf(buf, n, "LOAD"); return 0;
    case R_RESET: snprintf(buf, n, "RESET"); return 0;
    case R_ANTENNA: {
        const char *v[] = {"AUTO", "ANT2", "ANT3", "RX0", "RX1", "MIMO", "DIV", "MIMO01", "COMBINE"};
        snprintf(buf, n, "%s", v[s->antenna]);
        return 0;
    }
    case R_ROUTE: {
        const char *v[] = {"HOST16", "HOST8", "AP8", "RAW", "HOST16R"};
        snprintf(buf, n, "%s", v[s->route]);
        return 0;
    }
    case R_GAIN:
        if (s->gain == 0) snprintf(buf, n, "AUTO");
        else snprintf(buf, n, "%d", s->gain);
        return 0;
    case R_BANNER: {
        const char *v[] = {"OFF", "BRIEF", "ALWAYS"};
        snprintf(buf, n, "%s", v[s->banner]);
        return 0;
    }
    case R_SIGNAL_READOUT: {
        const char *v[] = {"BARS", "DB", "BARS+DB"};
        snprintf(buf, n, "%s", v[s->signal_readout]);
        return 0;
    }
    case R_WITHOUT: {
        const char *v[] = {"STATIC", "BLACK", "SPECTRUM"};
        snprintf(buf, n, "%s", v[s->without_signal]);
        return 0;
    }
    case R_SIGNAL_DETAILS: snprintf(buf, n, "SHOW"); return 0;
    case R_BACK_DIGITAL: snprintf(buf, n, "SWITCH"); return 0;
    case R_AIR_VIDEO: snprintf(buf, n, "1080P60"); return 0;
    case R_AIR_BITRATE: snprintf(buf, n, "AUTO"); return 0;
    case R_AIR_ANTIFLICKER: snprintf(buf, n, "OFF"); return 0;
    case R_AIR_ROTATE: snprintf(buf, n, "0"); return 0;
    case R_AIR_BIND: snprintf(buf, n, st->link ? "LINKED" : "BIND"); return 0;
    case R_AIR_CHANNEL: snprintf(buf, n, "OPEN"); return 0;
    case R_AIR_TXPOWER: snprintf(buf, n, "25 MW"); return 0;
    case R_AIR_MCS: snprintf(buf, n, "AUTO"); return 0;
    case R_AIR_MODEL: snprintf(buf, n, "%s", st->air_model); return 0;
    case R_AIR_SW: snprintf(buf, n, "%s", st->air_sw); return 0;
    case R_AIR_LINK: snprintf(buf, n, "%s", st->link ? "LINKED" : "NO LINK"); return 0;
    }
    snprintf(buf, n, "-");
    return 0;
}/* -------------------------------------------------------------- layout -- */

typedef struct {
    int x, y, w, h;
    int margin, gap;
    int hdr_h;
    int pill_y, pill_h;
    int body_y;
    int foot_y, foot_h;
    int band_y, band_h, cell_w;
    int cell_y, cell_h;
    int freq_y, freq_h;
    int list_y;
} am_layout_t;

static am_rect_t am_effective_panel(const am_theme_t *t,
                                    const am_settings_t *s)
{
    am_rect_t r = t->panel;
    /* A moddable theme may declare any panel; clamp here so a 1920-wide panel
     * (or a bad y) can never blit outside the frame. */
    r.w = am_clampi(r.w, 320, AM_FRAME_W);
    r.h = am_clampi(r.h, 200, AM_FRAME_H);
    r.x = s->menu_side ? AM_FRAME_W - r.w - 60 : 60;
    r.x = am_clampi(r.x, 0, AM_FRAME_W - r.w);
    r.y = am_clampi(r.y, 0, AM_FRAME_H - r.h);
    return r;
}

static int am_same_rect(const am_rect_t *a, const am_rect_t *b)
{
    return a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h;
}

static am_layout_t am_layout(const am_theme_t *t)
{
    am_layout_t L;
    int x = t->panel.x, y = t->panel.y, w = t->panel.w, h = t->panel.h;
    L.x = x; L.y = y; L.w = w; L.h = h;
    L.margin = am_clampi(w / 28, 24, 72);
    L.gap = am_clampi(w / 110, 8, 20);
    L.hdr_h = am_clampi(h / 9, 70, 140);
    L.pill_y = y + L.hdr_h + am_clampi(h / 60, 8, 20);
    L.pill_h = am_clampi(h / 18, 36, 52);
    L.body_y = L.pill_y + L.pill_h + am_clampi(h / 45, 10, 24);
    L.foot_h = am_clampi(h / 8, 80, 150);
    L.foot_y = y + h - L.foot_h;
    int avail = L.foot_y - L.body_y;
    L.band_y = L.body_y;
    L.band_h = am_clampi(avail * 55 / 1000, 40, 56);
    L.cell_y = L.band_y + L.band_h + am_clampi(h / 54, 8, 20);
    L.cell_h = am_clampi(avail * 30 / 100, 100, 190);
    L.freq_y = L.cell_y + L.cell_h + am_clampi(h / 44, 10, 26);
    L.freq_h = am_clampi(h / 13, 44, 84);
    L.list_y = L.freq_y + L.freq_h + am_clampi(h / 40, 10, 28);
    int avail_w = w - 2 * L.margin;
    L.cell_w = (avail_w - 7 * L.gap) / 8;
    return L;
}

static int am_row_h(const am_layout_t *L, int y0, int count)
{
    int vis = count < 8 ? count : 8;
    if (vis <= 0) vis = 1;
    return am_clampi((L->foot_y - y0 - 8) / vis, 44, 88);
}

static void am_row_rect(const am_layout_t *L, int i, int rh, int y0,
                        am_rect_t *out)
{
    out->x = L->x + L->margin;
    out->y = y0 + i * rh;
    out->w = L->w - 2 * L->margin;
    out->h = rh - 10;
}

static void am_page_pill_rect(const am_layout_t *L, int i, am_rect_t *out)
{
    int avail = L->w - 2 * L->margin;
    int pw = (avail - (AM_NPAGE - 1) * L->gap) / AM_NPAGE;
    out->x = L->x + L->margin + i * (pw + L->gap);
    out->y = L->pill_y;
    out->w = pw;
    out->h = L->pill_h;
}

static void am_hero_band_rect(const am_layout_t *L, int b, am_rect_t *out)
{
    int avail = L->w - 2 * L->margin;
    int bw = (avail - 10 * L->gap) / 11;
    out->x = L->x + L->margin + b * (bw + L->gap);
    out->y = L->band_y;
    out->w = bw;
    out->h = L->band_h;
}

static void am_hero_cell_rect(const am_layout_t *L, int c, am_rect_t *out)
{
    out->x = L->x + L->margin + c * (L->cell_w + L->gap);
    out->y = L->cell_y;
    out->w = L->cell_w;
    out->h = L->cell_h;
}

/* --------------------------------------------------------------- draw --- */

static void am_draw_bars_h(uint32_t *fb, int stride, int x, int y_base,
                           int db, uint32_t c, uint32_t dim)
{
    int level = (db + 90) * 8 / 60; /* -90..-30 -> 0..8 */
    level = am_clampi(level, 0, 8);
    for (int i = 0; i < 8; i++) {
        int h = 8 + i * 2;
        am_rect(fb, stride, x + i * 9, y_base - h, 6, h,
                i < level ? c : dim);
    }
}

static void am_draw_header(uint32_t *fb, int stride, const am_theme_t *t,
                           const am_settings_t *s, const am_status_t *st,
                           const am_layout_t *L)
{
    int x = L->x, w = L->w;
    int ty = L->y + am_clampi(L->hdr_h / 4, 10, 34);
    /* wordmark: OPEN (accent) GOGGLES (text) */
    int tx = x + L->margin;
    am_text_x(fb, stride, tx, ty, "OPEN", 3, t->accent, 2);
    int ox = tx + am_text_w("OPEN", 3) + 3 * 2 + 16;
    am_text_x(fb, stride, ox, ty, "GOGGLES", 3, t->text, 2);
    /* version chip after the wordmark */
    char vb[32];
    snprintf(vb, sizeof vb, "V%s", AM_VERSION);
    int vwx = ox + am_text_w("GOGGLES", 3) + 3 * 2 + 14;
    if (vwx + am_text_w(vb, 1) + 20 < x + w - 640) {
        am_rrect_blend(fb, stride, vwx, ty + 4, am_text_w(vb, 1) + 20, 22,
                       11, t->card, 150);
        am_text(fb, stride, vwx + 10, ty + 8, vb, 1, t->quiet);
    }
    /* right cluster, right to left */
    int cx = x + w - L->margin;
    int cy = ty;
    int sc2 = 2;
    int minx = x + am_clampi(w / 2, 320, 700);
    /* link dot */
    uint32_t dot = st->link ? t->accent : t->quiet;
    am_rrect(fb, stride, cx - 14, cy + 8, 14, 14, 7, dot);
    cx -= 14 + 20;
    /* mode chip */
    const char *mode = s->mode ? "ANALOG" : "DIGITAL";
    uint32_t mcol = s->mode ? t->accent : t->data;
    int mw = am_text_w(mode, sc2) + 28;
    if (cx - mw > minx) {
        am_rrect_blend(fb, stride, cx - mw, cy, mw, 34, 17, mcol, 60);
        am_text(fb, stride, cx - mw + 14, cy + 10, mode, sc2, t->text);
        cx -= mw + 20;
    }
    /* frequency */
    char fbuf[32];
    snprintf(fbuf, sizeof fbuf, "%d MHz", s->freq_mhz);
    int fw = am_text_w(fbuf, sc2);
    if (cx - fw > minx) {
        am_text(fb, stride, cx - fw, cy + 10, fbuf, sc2, t->text);
        cx -= fw + 20;
    }
    /* band + channel */
    char bbuf[16];
    snprintf(bbuf, sizeof bbuf, "%s%d", AM_BANDS[s->band], s->channel + 1);
    int bw2 = am_text_w(bbuf, sc2);
    if (cx - bw2 > minx) {
        am_text(fb, stride, cx - bw2, cy + 10, bbuf, sc2, t->data);
        cx -= bw2 + 20;
    }
    /* RSSI bars + dB */
    int bars_w = 8 * 9;
    if (cx - bars_w - 44 > minx) {
        am_draw_bars_h(fb, stride, cx - bars_w, cy + 30,
                       s->mode ? st->signal_db : -90,
                       s->mode ? t->accent : t->quiet, t->line);
        cx -= bars_w + 12;
        char dbuf[16];
        snprintf(dbuf, sizeof dbuf, "%d", st->signal_db);
        int dw = am_text_w(dbuf, 1);
        if (s->mode && cx - dw > minx) {
            am_text(fb, stride, cx - dw, cy + 20, dbuf, 1, t->quiet);
            cx -= dw + 14;
        }
    }
    /* temperature */
    char tbuf[16];
    snprintf(tbuf, sizeof tbuf, "%d C", st->temp_c);
    int tw = am_text_w(tbuf, 1);
    if (cx - tw > minx)
        am_text(fb, stride, cx - tw, cy + 20, tbuf, 1, t->quiet);
}

static void am_draw_pills(uint32_t *fb, int stride, const am_theme_t *t,
                          const am_ui_t *ui, const am_layout_t *L)
{
    /* The tab zone sits above the band strip (page 0 only). When it holds
     * focus the whole row lights up and gets an underline, same focus
     * language as the band strip, so UP-from-bands reads as "tabs now". */
    int tabs_act = (ui->blade == 0 && ui->row[0] == AM_ZONE_TABS);
    for (int i = 0; i < AM_NPAGE; i++) {
        am_rect_t r;
        am_page_pill_rect(L, i, &r);
        int act = (i == ui->blade);
        int rad = r.h / 2;
        if (act) {
            am_rrect(fb, stride, r.x, r.y, r.w, r.h, rad, t->accent);
            am_rrect(fb, stride, r.x + 3, r.y + 3, r.w - 6, r.h - 6,
                     rad > 3 ? rad - 3 : 0,
                     am_blend(t->ground, t->accent, 72));
        } else {
            am_rrect_blend(fb, stride, r.x, r.y, r.w, r.h, rad, t->card,
                           tabs_act ? 160 : 110);
        }
        const char *nm = AM_PAGE_NAMES[i];
        am_text(fb, stride, r.x + (r.w - am_text_w(nm, 2)) / 2,
                r.y + (r.h - 14) / 2, nm, 2,
                act ? t->text : (tabs_act ? t->data : t->quiet));
    }
    if (tabs_act)
        am_blend_rect(fb, stride, L->x + L->margin,
                      L->pill_y + L->pill_h + 8,
                      L->w - 2 * L->margin, 3, t->accent, 120);
}

static int am_scan_found(const am_status_t *st, int band, int ch)
{
    int idx = band * 8 + ch;
    int byte = idx / 8, bit = idx % 8;
    const char *p = st->scan_mask;
    if ((int)strlen(p) < 2 * (byte + 1)) return 0;
    char b[3] = { p[byte * 2], p[byte * 2 + 1], 0 };
    unsigned v = (unsigned)strtoul(b, NULL, 16);
    return (int)((v >> bit) & 1u);
}

static void am_draw_hero_bands(uint32_t *fb, int stride, const am_theme_t *t,
                               const am_settings_t *s, const am_ui_t *ui,
                               const am_layout_t *L)
{
    int zone_act = (ui->row[0] == AM_ZONE_BAND);
    for (int b = 0; b < 11; b++) {
        am_rect_t r;
        am_hero_band_rect(L, b, &r);
        int act = (b == s->band);
        int rad = r.h / 2;
        if (act) {
            am_rrect(fb, stride, r.x, r.y, r.w, r.h, rad, t->accent);
            am_rrect(fb, stride, r.x + 2, r.y + 2, r.w - 4, r.h - 4,
                     rad > 2 ? rad - 2 : 0,
                     am_blend(t->ground, t->accent, 64));
        } else {
            am_rrect_blend(fb, stride, r.x, r.y, r.w, r.h, rad, t->card,
                           zone_act ? 170 : 110);
        }
        am_text(fb, stride, r.x + (r.w - am_text_w(AM_BANDS[b], 2)) / 2,
                r.y + (r.h - 14) / 2, AM_BANDS[b], 2,
                act ? t->text : (zone_act ? t->data : t->quiet));
    }
    if (zone_act) {
        /* underline the whole strip so the zone reads as focused */
        am_blend_rect(fb, stride, L->x + L->margin,
                      L->band_y + L->band_h + 4,
                      L->w - 2 * L->margin, 3, t->accent, 120);
    }
}

static void am_draw_hero_cells(uint32_t *fb, int stride, const am_theme_t *t,
                               const am_settings_t *s, const am_status_t *st,
                               const am_ui_t *ui, const am_layout_t *L)
{
    int zone_act = (ui->row[0] == AM_ZONE_GRID);
    for (int c = 0; c < 8; c++) {
        am_rect_t r;
        am_hero_cell_rect(L, c, &r);
        int sel = zone_act && c == s->channel;
        int found = am_scan_found(st, s->band, c);
        int rad = am_clampi(r.h / 8, 10, 20);
        if (sel) {
            am_rrect(fb, stride, r.x, r.y, r.w, r.h, rad, t->accent);
            am_rrect(fb, stride, r.x + 3, r.y + 3, r.w - 6, r.h - 6,
                     rad > 3 ? rad - 3 : 0,
                     am_blend(t->ground, t->accent, 48));
            /* top accent lip so the selected card reads as a pressed key */
            am_blend_rect(fb, stride, r.x + rad, r.y + 8, r.w - 2 * rad, 3,
                          t->text, 100);
        } else {
            am_rrect_blend(fb, stride, r.x, r.y, r.w, r.h, rad, t->card,
                           zone_act ? 150 : 95);
            /* faint top lip highlight: cards read as physical keys */
            am_blend_rect(fb, stride, r.x + rad, r.y + 8, r.w - 2 * rad, 2,
                          t->text, 24);
        }
        char num[4];
        snprintf(num, sizeof num, "%d", c + 1);
        am_text(fb, stride, r.x + (r.w - am_text_w(num, 4)) / 2,
                r.y + am_clampi(r.h / 3, 20, 64), num, 4,
                sel ? t->text : t->data);
        char fq[16];
        snprintf(fq, sizeof fq, "%d", AM_BAND_FREQ[s->band][c]);
        am_text(fb, stride, r.x + (r.w - am_text_w(fq, 2)) / 2,
                r.y + r.h - am_clampi(r.h / 5, 26, 44), fq, 2,
                sel ? t->text : t->quiet);
        if (found) {
            am_rrect_blend(fb, stride, r.x + r.w - 28, r.y + 8, 20, 20, 10,
                           t->accent, 70);
            am_rrect(fb, stride, r.x + r.w - 24, r.y + 12, 12, 12, 6,
                     t->accent);
        }
    }
}

static void am_draw_hero_freq(uint32_t *fb, int stride, const am_theme_t *t,
                              const am_settings_t *s, const am_ui_t *ui,
                              const am_layout_t *L)
{
    (void)ui;
    int bx = L->x + L->margin;
    char big[24];
    snprintf(big, sizeof big, "%d", s->freq_mhz);
    int bh = 5 * 7; /* scale-5 glyph height */
    int by = L->freq_y + (L->freq_h - bh) / 2;
    am_text(fb, stride, bx, by, big, 5, t->text);
    am_text(fb, stride, bx + am_text_w(big, 5) + 14, by + 21, "MHz", 2,
            t->quiet);
    /* right chips: FINE / CH / BAND */
    int cx = L->x + L->w - L->margin;
    int cyh = 40;
    int cy = L->freq_y + (L->freq_h - cyh) / 2;
    char finev[16];
    if (s->fine_tune != 99) snprintf(finev, sizeof finev, "%+d", s->fine_tune);
    else finev[0] = 0;
    char chbuf[16];
    snprintf(chbuf, sizeof chbuf, "CH %d", s->channel + 1);
    char bandbuf[16];
    snprintf(bandbuf, sizeof bandbuf, "BAND %s", AM_BANDS[s->band]);
    const char *txt[3] = { s->fine_tune == 99 ? "FINE AUTO" : "FINE",
                           chbuf, bandbuf };
    const char *val[3] = { finev, NULL, NULL };
    for (int i = 0; i < 3; i++) {
        int tw = am_text_w(txt[i], 2);
        int vw = (val[i] && val[i][0]) ? am_text_w(val[i], 2) + 12 : 0;
        int cw = tw + vw + 32;
        cx -= cw + 14;
        if (cx < bx + am_text_w(big, 5) + 100) break;
        am_rrect_blend(fb, stride, cx, cy, cw, cyh, 12, t->card, 130);
        am_text(fb, stride, cx + 16, cy + (cyh - 14) / 2, txt[i], 2, t->quiet);
        if (vw)
            am_text(fb, stride, cx + 16 + tw + 12, cy + (cyh - 14) / 2,
                    val[i], 2, t->warn);
    }
}

static void am_draw_rows(uint32_t *fb, int stride, const am_theme_t *t,
                         const am_settings_t *s, const am_status_t *st,
                         const am_ui_t *ui, const am_layout_t *L,
                         int page, int y0)
{
    int count = 0;
    const int *rows = am_tab_rows(page, 0, &count);
    if (count <= 0) return;
    int sel = ui->row[page];
    int valid = sel >= 0;
    int ssel = valid ? am_clampi(sel, 0, count - 1) : -1;
    int vis = count < 8 ? count : 8;
    int first = (valid && ssel > vis - 1) ? ssel - vis + 1 : 0;
    int rh = am_row_h(L, y0, count);
    for (int i = first; i < count && i < first + vis; i++) {
        int id = rows[i];
        am_rowdesc_t d = am_row_desc(id);
        int srow = valid && i == ssel;
        am_rect_t r;
        am_row_rect(L, i - first, rh, y0, &r);
        int rad = am_clampi(r.h / 4, 8, 16);
        if (srow) {
            am_rrect_blend(fb, stride, r.x, r.y, r.w, r.h, rad, t->accent, 40);
            am_rrect(fb, stride, r.x, r.y + 8, 6, r.h - 16, 3, t->accent);
        } else {
            am_rrect_blend(fb, stride, r.x, r.y, r.w, r.h, rad, t->card, 60);
        }
        am_text(fb, stride, r.x + 26, r.y + (r.h - 14) / 2, d.label, 2,
                srow ? t->text : t->quiet);
        char val[64];
        am_row_value(id, s, st, val, sizeof val);
        int vw = am_text_w(val, 2);
        int chev = srow && d.kind == 0 && !ui->editing;
        int vrx = r.x + r.w - 26;
        if (chev) {
            vrx -= 26;
            am_text(fb, stride, r.x + r.w - 34, r.y + (r.h - 14) / 2, ">", 2,
                    t->quiet);
        }
        am_text(fb, stride, vrx - vw, r.y + (r.h - 14) / 2, val, 2,
                srow ? t->accent : t->data);
        if (chev)
            am_text(fb, stride, vrx - vw - 26, r.y + (r.h - 14) / 2, "<", 2,
                    t->quiet);
        if (ui->pending && srow)
            am_text(fb, stride, r.x + r.w - 18, r.y + 4, "*", 2, t->warn);
    }
    /* scrollbar */
    if (count > vis) {
        int tx = L->x + L->w - L->margin / 2;
        int ty = y0;
        int th = vis * rh - 10;
        am_rrect(fb, stride, tx, ty, 4, th, 2, t->line);
        int thumb = th * vis / count;
        if (thumb < 24) thumb = 24;
        if (thumb > th) thumb = th;
        int max_first = count - vis;
        int pos = max_first > 0 ? (th - thumb) * first / max_first : 0;
        am_rrect(fb, stride, tx, ty + pos, 4, thumb, 2, t->accent);
    }
}

static unsigned long g_frames;   /* UI frames composited by this mod */
static long g_start_ms;           /* monotonic start, for the UI uptime */
static long am_now_ms(void);

static void am_draw_stats(uint32_t *fb, int stride, const am_theme_t *t,
                          const am_settings_t *s, const am_status_t *st,
                          const am_layout_t *L)
{
    int x = L->x, w = L->w;
    int ry = L->body_y;
    char buf[128];
    am_text(fb, stride, x + L->margin, ry, "LIVE STATS", 3, t->text);
    ry += 64;
    const char *labels[] = {"LINK", "SIGNAL", "DIE", "TEMP", "FRAMES",
                            "UPTIME", "MODE", "DVR"};
    int rh = am_clampi((L->foot_y - ry - 110) / 8, 40, 64);
    for (int i = 0; i < 8; i++) {
        switch (i) {
        case 0: snprintf(buf, sizeof buf, "%s", st->link ? "UP" : "-"); break;
        case 1:
            if (st->link) snprintf(buf, sizeof buf, "%d DB", st->signal_db);
            else snprintf(buf, sizeof buf, "NO LINK");
            break;
        case 2: snprintf(buf, sizeof buf, "%s", st->die); break;
        case 3: snprintf(buf, sizeof buf, "%d C", st->temp_c); break;
        /* The SDR backend reports its own counters; when it is not running
         * (or has not written analog.status yet) show the live UI numbers
         * instead of a misleading 0. */
        case 4:
            snprintf(buf, sizeof buf, "%lu",
                     st->frames > 0 ? (unsigned long)st->frames : g_frames);
            break;
        case 5: {
            long up = st->uptime_s > 0 ? st->uptime_s
                                       : (am_now_ms() - g_start_ms) / 1000;
            snprintf(buf, sizeof buf, "%ld S", up > 0 ? up : 0);
            break;
        }
        case 6: snprintf(buf, sizeof buf, "%s", s->mode ? "ANALOG" : "DIGITAL"); break;
        default: snprintf(buf, sizeof buf, "%s", st->recording ? "REC" : "OFF"); break;
        }
        am_rrect_blend(fb, stride, x + L->margin, ry, w - 2 * L->margin,
                       rh - 8, 10, t->card, 55);
        am_text(fb, stride, x + L->margin + 24, ry + (rh - 8 - 14) / 2,
                labels[i], 2, t->quiet);
        am_text(fb, stride, x + w - L->margin - 24 - am_text_w(buf, 2),
                ry + (rh - 8 - 14) / 2, buf, 2, t->data);
        ry += rh;
    }
    /* stage pills */
    ry += 16;
    const char *stages[] = {"RF", "DFE", "DEMOD", "DECODE", "DISPLAY"};
    const char *state[5];
    state[0] = st->link ? "RX" : "-";
    state[1] = st->signal_db > -90 ? "OK" : "-";
    state[2] = st->frames > 0 ? "OK" : "-";
    state[3] = st->frames > 0 ? "OK" : "-";
    state[4] = "OK";
    int avail = w - 2 * L->margin;
    int pw = (avail - 4 * L->gap) / 5;
    for (int i = 0; i < 5; i++) {
        int px = x + L->margin + i * (pw + L->gap);
        am_rrect_blend(fb, stride, px, ry, pw, 64, 12, t->card, 90);
        am_text(fb, stride, px + (pw - am_text_w(stages[i], 2)) / 2, ry + 10,
                stages[i], 2, t->data);
        am_text(fb, stride, px + (pw - am_text_w(state[i], 2)) / 2, ry + 36,
                state[i], 2,
                state[i][0] == '-' ? t->quiet : t->accent);
    }
}

static void am_draw_mods_page(uint32_t *fb, int stride, const am_theme_t *t,
                              const am_ui_t *ui, const am_layout_t *L)
{
    int x = L->x, w = L->w;
    int ry = L->body_y;
    am_text(fb, stride, x + L->margin, ry, "MODS", 3, t->text);
    const char *hint = g_mods_restart ? "RESTART UI TO APPLY"
                                      : "OK TOGGLE";
    am_text(fb, stride, x + w - L->margin - am_text_w(hint, 1), ry + 12, hint,
            1, g_mods_restart ? t->accent : t->quiet);
    ry += 64;
    if (g_mods_count == 0) {
        am_text(fb, stride, x + L->margin + 16, ry, "NO MODS AVAILABLE", 2,
                t->quiet);
        return;
    }
    int sel = am_clampi(ui->mods_sel, 0, g_mods_count - 1);
    int vis = g_mods_count < 10 ? g_mods_count : 10;
    int first = sel > vis - 1 ? sel - vis + 1 : 0;
    int rh = am_row_h(L, ry, g_mods_count);
    if (rh < 44) rh = 44;
    for (int i = first; i < g_mods_count && i < first + vis; i++) {
        int srow = i == sel;
        am_rect_t r = {x + L->margin, ry + (i - first) * rh,
                       w - 2 * L->margin, rh - 10};
        int rad = am_clampi(r.h / 4, 8, 16);
        if (srow) {
            am_rrect_blend(fb, stride, r.x, r.y, r.w, r.h, rad, t->accent, 40);
            am_rrect(fb, stride, r.x, r.y + 8, 6, r.h - 16, 3, t->accent);
        } else {
            am_rrect_blend(fb, stride, r.x, r.y, r.w, r.h, rad, t->card, 60);
        }
        const char *on = g_mods[i].enabled ? "ON" : "OFF";
        int ow = am_text_w(on, 2) + 24;
        am_rrect_blend(fb, stride, r.x + 20, r.y + (r.h - 30) / 2, ow, 30, 8,
                       g_mods[i].enabled ? t->accent : t->line,
                       g_mods[i].enabled ? 90 : 130);
        am_text(fb, stride, r.x + 32, r.y + (r.h - 14) / 2, on, 2,
                g_mods[i].enabled ? t->text : t->quiet);
        am_text(fb, stride, r.x + 44 + ow, r.y + (r.h - 14) / 2,
                g_mods[i].name, 2, srow ? t->text : t->data);
        if (g_mods[i].ver[0]) {
            int vw = am_text_w(g_mods[i].ver, 1);
            am_text(fb, stride, r.x + r.w - 24 - vw, r.y + (r.h - 7) / 2,
                    g_mods[i].ver, 1, t->quiet);
        }
        if (g_mods[i].enabled && !g_mods[i].loaded)
            am_text(fb, stride, r.x + r.w - 150, r.y + (r.h - 7) / 2,
                    "PENDING", 1, t->quiet);
    }
}

static void am_draw_themes_page(uint32_t *fb, int stride, const am_theme_t *t,
                                const am_settings_t *s, const am_ui_t *ui,
                                const am_layout_t *L)
{
    int x = L->x, w = L->w;
    int ry = L->body_y;
    am_text(fb, stride, x + L->margin, ry, "THEMES", 3, t->text);
    am_text(fb, stride,
            x + w - L->margin - am_text_w("OK APPLY  BACK CLOSE", 1),
            ry + 12, "OK APPLY  BACK CLOSE", 1, t->quiet);
    ry += 64;
    if (g_theme_count == 0) {
        am_text(fb, stride, x + L->margin + 16, ry, "NO THEMES", 2, t->quiet);
        return;
    }
    int sel = am_clampi(ui->theme_sel, 0, g_theme_count - 1);
    int vis = g_theme_count < 10 ? g_theme_count : 10;
    int first = sel > vis - 1 ? sel - vis + 1 : 0;
    int rh = am_row_h(L, ry, g_theme_count);
    if (rh < 44) rh = 44;
    for (int i = first; i < g_theme_count && i < first + vis; i++) {
        int srow = i == sel;
        am_rect_t r = {x + L->margin, ry + (i - first) * rh,
                       w - 2 * L->margin, rh - 10};
        int rad = am_clampi(r.h / 4, 8, 16);
        if (srow) {
            am_rrect_blend(fb, stride, r.x, r.y, r.w, r.h, rad, t->accent, 40);
            am_rrect(fb, stride, r.x, r.y + 8, 6, r.h - 16, 3, t->accent);
        } else {
            am_rrect_blend(fb, stride, r.x, r.y, r.w, r.h, rad, t->card, 60);
        }
        const char *label = g_theme_labels[i][0] ? g_theme_labels[i]
                                                : g_theme_names[i];
        am_text(fb, stride, r.x + 26, r.y + (r.h - 14) / 2, label, 2,
                srow ? t->text : t->data);
        if (i == s->theme_idx) {
            const char *act = "ACTIVE";
            int aw = am_text_w(act, 2) + 24;
            am_rrect_blend(fb, stride, r.x + r.w - 24 - aw,
                           r.y + (r.h - 30) / 2, aw, 30, 8, t->accent, 90);
            am_text(fb, stride, r.x + r.w - 12 - aw, r.y + (r.h - 14) / 2,
                    act, 2, t->text);
        }
    }
}

static void am_draw_footer(uint32_t *fb, int stride, const am_theme_t *t,
                           const am_settings_t *s, const am_status_t *st,
                           const am_ui_t *ui, const am_layout_t *L,
                           long now_ms)
{
    int fy = L->foot_y;
    int x = L->x, w = L->w;
    char line[192];
    /* separator */
    am_blend_rect(fb, stride, x + L->margin, fy - 8, w - 2 * L->margin, 2,
                  t->line, 160);
    int shown = 0;
    if (ui->toast[0] && now_ms < ui->toast_until) {
        int tw = am_text_w(ui->toast, 2) + 40;
        am_rrect_blend(fb, stride, x + L->margin, fy + 8, tw, 42, 12,
                       t->accent, 64);
        am_text(fb, stride, x + L->margin + 20, fy + 19, ui->toast, 2,
                t->text);
        shown = 1;
    }
    if (!shown && ui->trial) {
        long left = (ui->trial_deadline - now_ms) / 1000;
        snprintf(line, sizeof line,
                 "TRIAL: KEEP WITH OK, ELSE REVERT IN %ld S", left > 0 ? left : 0);
        am_text(fb, stride, x + L->margin, fy + 16, line, 2, t->warn);
        shown = 1;
    }
    if (!shown && ui->pending && ui->row[ui->blade] >= 0) {
        int count = 0;
        const int *rr = am_tab_rows(ui->blade, 0, &count);
        int id = rr[am_clampi(ui->row[ui->blade], 0, count - 1)];
        char ov[64], nv[64];
        am_row_value(id, &ui->backup, st, ov, sizeof ov);
        am_row_value(id, s, st, nv, sizeof nv);
        snprintf(line, sizeof line,
                 "PENDING: %s -> %s. OK SENDS IT, BACK UNDOES", ov, nv);
        am_text(fb, stride, x + L->margin, fy + 16, line, 2, t->warn);
        shown = 1;
    }
    if (!shown) {
        /* context hint */
        if (ui->editing)
            snprintf(line, sizeof line, "L/R CHANGE   OK APPLY   BACK CANCEL");
        else if (ui->stats || ui->mods_page || ui->theme_page)
            snprintf(line, sizeof line,
                     "UP/DOWN SELECT   OK TOGGLE   BACK CLOSE");
        else if (ui->blade == 0 && ui->row[0] == AM_ZONE_TABS)
            snprintf(line, sizeof line, "L/R TAB   DOWN BANDS");
        else if (ui->blade == 0 && ui->row[0] == AM_ZONE_BAND)
            snprintf(line, sizeof line, "L/R BAND   DOWN CHANNELS");
        else if (ui->blade == 0 && ui->row[0] == AM_ZONE_GRID)
            snprintf(line, sizeof line,
                     ui->scan_running ? "SEARCHING...   BACK CLOSE"
                                      : "L/R CHANNEL   UP BAND   DOWN ROWS");
        else if (ui->row[ui->blade] < 0)
            snprintf(line, sizeof line, "L/R PAGE   DOWN ROWS   OK OPEN");
        else
            snprintf(line, sizeof line,
                     "UP/DOWN ROW   L/R PAGE   OK OPEN   BACK CLOSE");
        am_text(fb, stride, x + L->margin, fy + 16, line, 2, t->quiet);
    }
    /* status line */
    char stl[160];
    if (!s->mode)
        snprintf(stl, sizeof stl,
                 "DIGITAL MODE - STOCK LINK - PICK A CHANNEL TO ENTER ANALOG");
    else if (!st->link)
        snprintf(stl, sizeof stl, "NO LINK - DIE %s - %d C", st->die,
                 st->temp_c);
    else
        snprintf(stl, sizeof stl,
                 "LINK UP - SIGNAL %d DB - DIE %s - %d C - FRAMES %d",
                 st->signal_db, st->die, st->temp_c, st->frames);
    am_text(fb, stride, x + L->margin, fy + 56, stl, 1, t->quiet);
    /* brand right + REC */
    char br[48];
    snprintf(br, sizeof br, "OPENGOGGLES %s", AM_VERSION);
    int brw = am_text_w(br, 1);
    am_text(fb, stride, x + w - L->margin - brw, fy + 56, br, 1, t->quiet);
    if (st->recording) {
        int rw = am_text_w("REC", 1) + 16;
        am_rrect_blend(fb, stride, x + w - L->margin - brw - rw - 14,
                       fy + 50, rw, 20, 6, t->warn, 110);
        am_text(fb, stride, x + w - L->margin - brw - rw - 6, fy + 53, "REC",
                1, t->text);
    }
    /* debug line */
    if (s->debug) {
        char dg[160];
        snprintf(dg, sizeof dg,
                 "theme=%s mode=%d band=%s ch=%d dpad=%s mods=%d",
                 t->name, s->mode, AM_BANDS[s->band], s->channel + 1,
                 s->dpad_swap ? "SWAP" : "NORM", g_mods_loaded);
        am_text(fb, stride, x + L->margin, fy + 78, dg, 1, t->quiet);
    }
}

static void am_draw(uint32_t *fb, int stride, const am_theme_t *t,
                    const am_settings_t *s, const am_status_t *st,
                    const am_ui_t *ui, const am_image_t *bg, long now_ms)
{
    am_theme_t th = *t;
    th.panel = am_effective_panel(t, s);
    t = &th;
    am_layout_t L = am_layout(t);

    /* background: cached gradient (+ theme image), flat fallback */
    if (!g_bg_valid || g_bgw != L.w || g_bgh != L.h)
        am_bg_cache_build(t, bg);
    if (g_bg_valid && g_bgpx) {
        for (int j = 0; j < L.h; j++)
            memcpy(fb + (long)(L.y + j) * stride + L.x,
                   g_bgpx + (long)j * g_bgw, (size_t)g_bgw * 4);
    } else {
        am_rect(fb, stride, L.x, L.y, L.w, L.h, t->ground);
    }

    am_draw_header(fb, stride, t, s, st, &L);
    /* glow line under the header */
    am_blend_rect(fb, stride, L.x + L.margin, L.y + L.hdr_h - 10,
                  L.w - 2 * L.margin, 2, t->accent, 110);
    am_draw_pills(fb, stride, t, ui, &L);

    if (ui->stats) {
        am_draw_stats(fb, stride, t, s, st, &L);
    } else if (ui->mods_page) {
        am_draw_mods_page(fb, stride, t, ui, &L);
    } else if (ui->theme_page) {
        am_draw_themes_page(fb, stride, t, s, ui, &L);
    } else if (ui->blade == 0) {
        am_draw_hero_bands(fb, stride, t, s, ui, &L);
        am_draw_hero_cells(fb, stride, t, s, st, ui, &L);
        am_draw_hero_freq(fb, stride, t, s, ui, &L);
        am_draw_rows(fb, stride, t, s, st, ui, &L, 0, L.list_y);
    } else {
        am_draw_rows(fb, stride, t, s, st, ui, &L, ui->blade, L.body_y);
    }

    am_draw_footer(fb, stride, t, s, st, ui, &L, now_ms);
}/* --------------------------------------------------------------- input -- */

static void am_toast(am_ui_t *ui, const char *msg)
{
    snprintf(ui->toast, sizeof ui->toast, "%s", msg);
    ui->toast_until = (long)(time(NULL) * 1000) + 2500;
}

/* ------------------------------------------------ background choices --- */
static char g_bg_home_names[AM_BG_MAX][64];
static int  g_bg_home_count;
static char g_bg_idle_names[AM_BG_MAX][64];
static int  g_bg_idle_count;

/* Cycle a 64-byte name through <names> and the implicit "stock" entry. */
static void am_cycle_bg(char *cur, char names[][64], int count, int dir)
{
    int idx = -1;
    for (int i = 0; i < count; i++)
        if (!strcmp(cur, names[i])) { idx = i; break; }
    int total = count + 1;
    idx = (idx + dir + total) % total;
    if (idx < 0 || idx >= count) snprintf(cur, 64, "stock");
    else snprintf(cur, 64, "%s", names[idx]);
}

static int am_change(int id, am_settings_t *s, int dir, int theme_count)
{
    switch (id) {
    case R_THEME:
        if (theme_count > 0) {
            s->theme_idx = (s->theme_idx + dir + theme_count) % theme_count;
            s->theme[0] = 0; /* resolved by the runtime after reload */
        }
        return 1;
    case R_SOUNDS: s->sounds = (s->sounds + dir + 3) % 3; return 1;
    case R_BACKGROUND: am_cycle_bg(s->bg_home, g_bg_home_names,
                                   g_bg_home_count, dir); return 1;
    case R_SCREENSAVER: am_cycle_bg(s->bg_idle, g_bg_idle_names,
                                    g_bg_idle_count, dir); return 1;
    case R_MENU_SIDE: s->menu_side ^= 1; return 1;
    case R_DPAD: s->dpad_swap ^= 1; return 1;
    case R_BRIGHT: s->brightness = am_clampi(s->brightness + dir * 5, -100, 100); return 1;
    case R_DEBUG: s->debug ^= 1; return 1;
    case R_SCREEN: s->screen_bright = am_clampi(s->screen_bright + dir * 5, 0, 100); return 1;
    case R_DVR_SOURCE: s->dvr_source ^= 1; return 1;
    case R_DVR_QUALITY: {
        int v[] = {4, 6, 8};
        int i = 0;
        while (i < 2 && v[i] != s->dvr_quality) i++;
        i = (i + dir + 3) % 3;
        s->dvr_quality = v[i];
        return 1;
    }
    case R_DVR_LOG: s->dvr_log = (s->dvr_log + dir + 3) % 3; return 1;
    case R_STARTUP: s->startup ^= 1; return 1;
    case R_MODE: s->mode ^= 1; return 1;
    case R_BAND: s->band = (s->band + dir + 11) % 11; s->freq_mhz = AM_BAND_FREQ[s->band][s->channel]; return 1;
    case R_CHANNEL: s->channel = (s->channel + dir + 8) % 8; s->freq_mhz = AM_BAND_FREQ[s->band][s->channel]; return 1;
    case R_FREQ: s->freq_mhz = am_clampi(s->freq_mhz + dir, 4900, 6000); return 1;
    case R_FINE:
        if (s->fine_tune == 99) s->fine_tune = dir > 0 ? -3 : 3;
        else {
            s->fine_tune += dir;
            if (s->fine_tune > 3) s->fine_tune = 99;
            if (s->fine_tune < -3) s->fine_tune = 99;
        }
        return 1;
    case R_SEARCH_BANDS: s->scan_bands ^= 1; return 1;
    case R_STANDARD: s->standard = (s->standard + dir + 3) % 3; return 1;
    case R_CONTRAST: s->contrast = am_clampi(s->contrast + dir * 10, 0, 300); return 1;
    case R_SAT: s->saturation = am_clampi(s->saturation + dir * 10, 0, 400); return 1;
    case R_ASPECT: s->aspect = (s->aspect + dir + 3) % 3; return 1;
    case R_MIRROR: s->mirror ^= 1; return 1;
    case R_FLIP: s->flip ^= 1; return 1;
    case R_PRESET_SLOT: s->preset_slot = (s->preset_slot + dir + 3) % 3; return 1;
    case R_ANTENNA: s->antenna = (s->antenna + dir + 9) % 9; return 1;
    case R_ROUTE: s->route = (s->route + dir + 5) % 5; return 1;
    case R_GAIN:
        if (s->gain == 0) s->gain = dir > 0 ? 1 : 10;
        else {
            s->gain += dir;
            if (s->gain > 10) s->gain = 0;
            if (s->gain < 0) s->gain = 0;
        }
        return 1;
    case R_BANNER: s->banner = (s->banner + dir + 3) % 3; return 1;
    case R_SIGNAL_READOUT: s->signal_readout = (s->signal_readout + dir + 3) % 3; return 1;
    case R_WITHOUT: s->without_signal = (s->without_signal + dir + 3) % 3; return 1;
    case R_AIR_BITRATE: return 1;
    case R_AIR_ANTIFLICKER: return 1;
    case R_AIR_ROTATE: return 1;
    case R_AIR_MCS: return 1;
    }
    return 0;
}

static int am_is_backend_row(int id)
{
    switch (id) {
    case R_MODE: case R_BAND: case R_CHANNEL: case R_FREQ: case R_FINE:
    case R_STANDARD: case R_ANTENNA: case R_ROUTE: case R_GAIN:
    case R_WITHOUT:
        return 1;
    default:
        return 0;
    }
}

/* Instant tuning: left/right on the CHANNELS hero is the channel knob.
 * Tuning is also how analog mode is entered from digital. */
static int am_tune_band(am_ui_t *ui, am_settings_t *s, am_status_t *st, int d)
{
    if (st->armed) { am_toast(ui, "REFUSED: ARMED"); return 0; }
    if (!s->mode) {
        if (st->link) { am_toast(ui, "DIGITAL LINK UP - SYSTEM > MODE"); return 0; }
        s->mode = 1;
    }
    s->band = (s->band + d + 11) % 11;
    s->channel = 0;
    s->freq_mhz = AM_BAND_FREQ[s->band][s->channel];
    ui->dirty = 1;
    ui->backend_dirty = 1;
    return 3;
}

static int am_tune_channel(am_ui_t *ui, am_settings_t *s, am_status_t *st, int d)
{
    if (st->armed) { am_toast(ui, "REFUSED: ARMED"); return 0; }
    if (!s->mode) {
        if (st->link) { am_toast(ui, "DIGITAL LINK UP - SYSTEM > MODE"); return 0; }
        s->mode = 1;
    }
    s->channel = (s->channel + d + 8) % 8;
    s->freq_mhz = AM_BAND_FREQ[s->band][s->channel];
    ui->dirty = 1;
    ui->backend_dirty = 1;
    return 3;
}

/* Returns: 0 continue, 1 close, 2 theme changed, 3 apply/save */
int am_input(am_ui_t *ui, am_settings_t *s, am_status_t *st, int key,
             long now_ms, int theme_count)
{
    ui->action[0] = 0;
    if (ui->scan_running && now_ms > ui->scan_start + 8000)
        ui->scan_running = 0;
    /* trial expiry */
    if (ui->trial && now_ms >= ui->trial_deadline) {
        s->mode = ui->trial_prev;
        ui->trial = 0;
        am_toast(ui, "TRIAL REVERTED");
        ui->dirty = 1;
        ui->backend_dirty = 1;
        return 3;
    }
    /* The trial banner promises "KEEP WITH OK". Accept the risky mode change
     * when OK is pressed on the MODE row (SYSTEM page). */
    if (ui->trial && key == 28 && !ui->editing && !ui->pending &&
        ui->blade == 3 && ui->row[3] >= 0) {
        int n = 0;
        const int *rr = am_tab_rows(3, 0, &n);
        if (rr[am_clampi(ui->row[3], 0, n - 1)] == R_MODE) {
            ui->trial = 0;
            ui->dirty = 1;
            am_toast(ui, "TRIAL KEPT");
            return 0;
        }
    }
    if (key == 158) { /* back */
        if (ui->stats) { ui->stats = 0; return 0; }
        if (ui->mods_page) { ui->mods_page = 0; return 0; }
        if (ui->theme_page) { ui->theme_page = 0; return 0; }
        if (ui->editing) {
            int was_theme = 0;
            int c2 = 0;
            const int *rr = am_tab_rows(ui->blade, 0, &c2);
            if (rr && c2 > 0 && ui->row[ui->blade] >= 0)
                was_theme = rr[am_clampi(ui->row[ui->blade], 0, c2 - 1)] ==
                            R_THEME;
            *s = ui->backup;
            ui->editing = 0;
            ui->pending = 0;
            ui->trial = 0;
            ui->bg_dirty = 0;
            ui->snd_dirty = 0;
            /* Theme previews are live; reload the snapshot so BACK really
             * undoes the visual change too. */
            return was_theme ? 2 : 0;
        }
        if (ui->pending) {
            *s = ui->backup;
            ui->pending = 0;
            ui->bg_dirty = 0;
            ui->snd_dirty = 0;
            return 0;
        }
        if (ui->trial) {
            s->mode = ui->trial_prev;
            ui->trial = 0;
            am_toast(ui, "TRIAL REVERTED");
            ui->dirty = 1;
            ui->backend_dirty = 1;
            return 3;
        }
        return 1;
    }
    if (ui->stats) return 0;
    if (ui->mods_page) {
        if (g_mods_count > 0) {
            if (key == 103)
                ui->mods_sel = (ui->mods_sel + 1) % g_mods_count;
            else if (key == 108)
                ui->mods_sel = (ui->mods_sel + g_mods_count - 1) % g_mods_count;
            else if (key == 28) {
                int r = am_mod_toggle(ui->mods_sel);
                if (r == -2) am_toast(ui, "CANNOT DISABLE SELF");
                else if (r == 0) am_toast(ui, "RESTART UI TO APPLY");
                else am_toast(ui, "TOGGLE FAILED");
            }
        }
        return 0;
    }
    if (ui->theme_page) {
        if (theme_count > 0) {
            int sel = am_clampi(ui->theme_sel, 0, theme_count - 1);
            if (key == 103) ui->theme_sel = (sel + 1) % theme_count;
            else if (key == 108)
                ui->theme_sel = (sel + theme_count - 1) % theme_count;
            else if (key == 28) {
                s->theme_idx = sel;
                if (g_theme_names[sel][0])
                    snprintf(s->theme, sizeof s->theme, "%s",
                             g_theme_names[sel]);
                ui->theme_page = 0;
                ui->theme_dirty = 1;
                am_toast(ui, "THEME APPLIED");
                return 3;   /* save conf; am_handle_result reloads it */
            }
        }
        return 0;
    }

    int page = ui->blade;
    int count = 0;
    const int *rows = am_tab_rows(page, 0, &count);

    /* CHANNELS hero zones: band strip, then the channel grid. */
    if (page == 0 && !ui->editing && !ui->pending) {
        int zone = ui->row[0];
        if (zone == AM_ZONE_TABS) {
            /* Top of the menu: L/R hops tabs (staying in the tab zone when
             * we return to CHANNELS), DOWN re-enters the band strip. UP is
             * the top of the menu and does nothing. */
            if (key == 106 || key == 105) {
                int d = (key == 106) ? 1 : -1;
                ui->blade = (ui->blade + d + AM_NPAGE) % AM_NPAGE;
                ui->row[ui->blade] = (ui->blade == 0) ? AM_ZONE_TABS : -1;
                return 0;
            }
            if (key == 108 || key == 28) { ui->row[0] = AM_ZONE_BAND; return 0; }
            return 0;
        }
        if (zone == AM_ZONE_BAND) {
            if (key == 106) return am_tune_band(ui, s, st, 1);
            if (key == 105) return am_tune_band(ui, s, st, -1);
            if (key == 108) { ui->row[0] = AM_ZONE_GRID; return 0; }
            if (key == 103) { ui->row[0] = AM_ZONE_TABS; return 0; }
            return 0;
        }
        if (zone == AM_ZONE_GRID) {
            if (key == 106) return am_tune_channel(ui, s, st, 1);
            if (key == 105) return am_tune_channel(ui, s, st, -1);
            if (key == 108) { ui->row[0] = 0; return 0; }
            if (key == 103) { ui->row[0] = AM_ZONE_BAND; return 0; }
            if (key == 28) { ui->dirty = 1; ui->backend_dirty = 1; return 3; }
            return 0;
        }
        /* row[0] >= 0: fall through to the shared row handling */
    }

    if (ui->row[page] < 0) {
        if (key == 105 || key == 106) {
            int d = (key == 106) ? 1 : -1;
            ui->blade = (ui->blade + d + AM_NPAGE) % AM_NPAGE;
            ui->row[ui->blade] = (ui->blade == 0) ? AM_ZONE_GRID : -1;
            return 0;
        }
        if (key == 103 || key == 28) { ui->row[page] = 0; return 0; }
        return 0;
    }

    int sel = am_clampi(ui->row[page], 0, count - 1);
    int id = rows[sel];

    if (ui->editing) {
        if (key == 28) { /* apply */
            if (ui->pending && am_is_backend_row(id))
                ui->backend_dirty = 1;
            if (id == R_MODE && s->mode != ui->trial_prev) {
                if (st->armed) {
                    s->mode = ui->trial_prev;
                    ui->editing = 0;
                    ui->pending = 0;
                    ui->trial = 0;
                    am_toast(ui, "REFUSED: ARMED");
                    return 0;
                }
                ui->trial = 1;
                ui->trial_deadline = now_ms + AM_TRIAL_MS;
            } else if (id == R_MODE) {
                ui->trial = 0; /* toggled back to the starting mode */
            }
            if (id == R_SCREEN) ui->screen_dirty = 1;
            if (id == R_BRIGHT) am_bg_cache_invalidate();
            ui->editing = 0;
            ui->pending = 0;
            ui->dirty = 1;
            return 3;
        }
        if (key == 105 || key == 106) {
            int before = s->mode;
            am_change(id, s, key == 106 ? 1 : -1, theme_count);
            if (id == R_MODE) {
                if (st->armed) {
                    s->mode = before;
                    ui->editing = 0;
                    ui->pending = 0;
                    ui->trial = 0;
                    am_toast(ui, "REFUSED: ARMED");
                    return 0;
                } else if (!ui->trial) {
                    ui->trial_prev = before;
                    ui->trial = 1;
                    ui->trial_deadline = now_ms + AM_TRIAL_MS;
                } else if (s->mode == ui->trial_prev) {
                    ui->trial = 0; /* toggled back; nothing to trial */
                }
            }
            if (am_is_backend_row(id)) ui->backend_dirty = 1;
            if (id == R_BACKGROUND || id == R_SCREENSAVER) ui->bg_dirty = 1;
            if (id == R_SOUNDS) ui->snd_dirty = 1;
            if (id == R_BRIGHT) am_bg_cache_invalidate();
            ui->pending = 1;
            return (id == R_THEME) ? 2 : 0;
        }
        if (key == 158) { ui->editing = 0; ui->pending = 0; return 0; }
        return 0;
    }

    /* Row up/down must match the zone handler's convention and the draw
     * order (am_row_rect puts row 0 at the TOP): UP moves toward row 0,
     * DOWN toward the last row. The old code had these inverted (UP did
     * (sel+1)%count, DOWN did sel-1), so up scrolled the selection DOWN and
     * wrapped — the user could never reach the top. On page 0 the first row
     * sits directly below the channel-grid zone, so UP from row 0 hands off
     * to AM_ZONE_GRID (the zone handler then owns BAND/GRID). Pages 1-3 have
     * no zone above the list, so UP from row 0 wraps to the last row instead
     * of going to -1 (which would oscillate with the -1 -> row0 entry). */
    if (key == 103) {  /* UP */
        if (sel == 0) {
            ui->row[page] = (page == 0) ? AM_ZONE_GRID : (count - 1);
        } else {
            ui->row[page] = sel - 1;
        }
        return 0;
    }
    if (key == 108) {  /* DOWN */
        ui->row[page] = (sel + 1) % count;
        return 0;
    }
    if (key == 105 || key == 106) {
        int d = (key == 106) ? 1 : -1;
        ui->blade = (ui->blade + d + AM_NPAGE) % AM_NPAGE;
        ui->row[ui->blade] = (ui->blade == 0) ? AM_ZONE_GRID : -1;
        return 0;
    }
    if (key == 28) { /* OK */
        am_rowdesc_t d = am_row_desc(id);
        if (id == R_SCREEN && access(AM_SCREEN_SYSFS, W_OK) != 0) {
            am_toast(ui, "READ ONLY");
            return 0;
        }
        /* MODE is a direct switch, not an edit/trial flow: the user reported
         * the old trial flow as "back to the first screen instead of
         * switching". Toggling here hands the display to the stock UI when
         * going digital (menu closes; long-press BACK reopens it). */
        if (id == R_MODE) {
            if (st->armed) { am_toast(ui, "REFUSED: ARMED"); return 0; }
            s->mode ^= 1;
            ui->dirty = 1;
            ui->backend_dirty = 1;
            snprintf(ui->action, sizeof ui->action, "set-mode %s",
                     s->mode ? "analog" : "digital");
            am_toast(ui, s->mode ? "ANALOG MODE" : "DIGITAL MODE");
            if (!s->mode) unlink(AM_FLAG_ON);
            return 3;
        }
        if (d.kind == 0) { ui->backup = *s; ui->editing = 1; ui->pending = 0; return 0; }
        if (d.kind == 2) { am_toast(ui, "READ ONLY"); return 0; }
        switch (id) {
        case R_THEME:
            ui->theme_page = 1;
            ui->theme_sel = s->theme_idx;
            return 0;
        case R_STATS: ui->stats = 1; return 0;
        case R_MODS:
            ui->mods_page = 1;
            ui->mods_sel = 0;
            return 0;
        case R_DIAG:
            snprintf(ui->action, sizeof ui->action, "capture");
            am_toast(ui, "CAPTURE QUEUED");
            return 3;
        case R_SCREENSHOT: {
            int fd = open(AM_FLAG_SHOT, O_WRONLY | O_CREAT, 0644);
            if (fd >= 0) close(fd);
            return 0;   /* the dump worker toasts FRAME SAVED afterwards */
        }
        case R_SEARCH:
            ui->scan_running = 1;
            ui->scan_start = now_ms;
            snprintf(ui->action, sizeof ui->action, "search %s",
                     s->scan_bands ? "common" : "all");
            am_toast(ui, "SEARCH RUNNING");
            return 3;
        case R_PRESET_SAVE:
            snprintf(ui->action, sizeof ui->action, "save-preset %d",
                     s->preset_slot + 1);
            am_toast(ui, "PRESET SAVED");
            return 3;
        case R_PRESET_LOAD:
            snprintf(ui->action, sizeof ui->action, "load-preset %d",
                     s->preset_slot + 1);
            am_toast(ui, "PRESET LOADED");
            return 3;
        case R_RESET:
            s->brightness = 0; s->contrast = 100; s->saturation = 100;
            s->aspect = 0; s->mirror = 0; s->flip = 0;
            snprintf(ui->action, sizeof ui->action, "reset-picture");
            am_toast(ui, "PICTURE RESET");
            return 3;
        case R_SIGNAL_DETAILS: ui->stats = 1; return 0;
        case R_DVR_RECORD:
            snprintf(ui->action, sizeof ui->action, "record-toggle");
            am_toast(ui, "RECORD TOGGLE");
            return 3;
        case R_DVR_GALLERY:
            snprintf(ui->action, sizeof ui->action, "open-gallery");
            am_toast(ui, "OPEN GALLERY");
            return 3;
        case R_BACK_DIGITAL:
            if (st->armed) { am_toast(ui, "REFUSED: ARMED"); return 0; }
            s->mode = 0;
            ui->dirty = 1;
            snprintf(ui->action, sizeof ui->action, "set-mode digital");
            am_toast(ui, "BACK TO DIGITAL");
            unlink(AM_FLAG_ON);   /* hand the display to the stock UI */
            return 3;
        }
    }
    return 0;
}

/* ------------------------------------------------------------- touch --- */

enum { AM_HIT_NONE = 0, AM_HIT_PAGE, AM_HIT_BAND, AM_HIT_CELL,
       AM_HIT_ROW, AM_HIT_BACK };

typedef struct { int kind, index, sub; } am_hit_t;

static int am_in_rect(int px, int py, const am_rect_t *r)
{
    return px >= r->x && px < r->x + r->w &&
           py >= r->y && py < r->y + r->h;
}

static int am_touch_map(int raw, int min, int max, int frame)
{
    if (max <= min) return am_clampi(raw, 0, frame - 1);
    long v = (long)(raw - min) * (frame - 1) / (max - min);
    return am_clampi((int)v, 0, frame - 1);
}

/* px/py are frame coordinates; t must already carry the effective panel. */
static am_hit_t am_hit_test(const am_theme_t *t, const am_ui_t *ui,
                            int px, int py)
{
    am_hit_t h = {AM_HIT_NONE, 0, 0};
    am_layout_t L = am_layout(t);
    if (px < L.x || px >= L.x + L.w || py < L.y || py >= L.y + L.h) return h;
    /* The footer is a back/close target (rows end well above it). */
    if (py >= L.foot_y) { h.kind = AM_HIT_BACK; return h; }
    if (ui->stats) return h;
    if (ui->mods_page || ui->theme_page) {
        int count = ui->mods_page ? g_mods_count : g_theme_count;
        if (count <= 0) return h;
        int sel = am_clampi(ui->mods_page ? ui->mods_sel : ui->theme_sel,
                            0, count - 1);
        int vis = count < 10 ? count : 10;
        int first = sel > vis - 1 ? sel - vis + 1 : 0;
        int ry = L.body_y + 64;
        int rh = am_row_h(&L, ry, count);
        if (rh < 44) rh = 44;
        for (int i = first; i < count && i < first + vis; i++) {
            am_rect_t r = {L.x + L.margin, ry + (i - first) * rh,
                           L.w - 2 * L.margin, rh - 10};
            if (am_in_rect(px, py, &r)) {
                h.kind = AM_HIT_ROW;
                h.index = i;
                return h;
            }
        }
        return h;
    }
    /* page pills */
    for (int i = 0; i < AM_NPAGE; i++) {
        am_rect_t r;
        am_page_pill_rect(&L, i, &r);
        if (am_in_rect(px, py, &r)) {
            h.kind = AM_HIT_PAGE;
            h.index = i;
            return h;
        }
    }
    if (ui->blade == 0) {
        for (int b = 0; b < 11; b++) {
            am_rect_t r;
            am_hero_band_rect(&L, b, &r);
            if (am_in_rect(px, py, &r)) {
                h.kind = AM_HIT_BAND;
                h.index = b;
                return h;
            }
        }
        for (int c = 0; c < 8; c++) {
            am_rect_t r;
            am_hero_cell_rect(&L, c, &r);
            if (am_in_rect(px, py, &r)) {
                h.kind = AM_HIT_CELL;
                h.index = c;
                return h;
            }
        }
    }
    int count = 0;
    am_tab_rows(ui->blade, 0, &count);
    int sel = ui->row[ui->blade];
    int valid = sel >= 0;
    int ssel = valid ? am_clampi(sel, 0, count - 1) : -1;
    int vis = count < 8 ? count : 8;
    int first = (valid && ssel > vis - 1) ? ssel - vis + 1 : 0;
    int y0 = (ui->blade == 0) ? L.list_y : L.body_y;
    int rh = am_row_h(&L, y0, count);
    for (int i = first; i < count && i < first + vis; i++) {
        am_rect_t r;
        am_row_rect(&L, i - first, rh, y0, &r);
        if (am_in_rect(px, py, &r)) {
            h.kind = AM_HIT_ROW;
            h.index = i;
            return h;
        }
    }
    return h;
}

/* Two-step taps: the first tap selects, a second tap on the same target
 * activates. That makes a stray tap unable to switch mode or tune. */
static int am_touch_input(am_ui_t *ui, am_settings_t *s, am_status_t *st,
                          const am_hit_t *h, long now_ms, int theme_count)
{
    /* Never let a page/band/cell tap throw away a pending edit. */
    if ((ui->editing || ui->pending) &&
        (h->kind == AM_HIT_PAGE || h->kind == AM_HIT_BAND ||
         h->kind == AM_HIT_CELL))
        return 0;
    switch (h->kind) {
    case AM_HIT_PAGE:
        if (h->index != ui->blade) {
            ui->blade = h->index;
            ui->row[ui->blade] = (ui->blade == 0) ? AM_ZONE_GRID : -1;
        }
        return 0;
    case AM_HIT_BAND: {
        if (h->index == s->band) return 0;
        if (st->armed) { am_toast(ui, "REFUSED: ARMED"); return 0; }
        if (!s->mode) {
            if (st->link) { am_toast(ui, "DIGITAL LINK UP - SYSTEM > MODE"); return 0; }
            s->mode = 1;
        }
        s->band = h->index;
        s->channel = 0;
        s->freq_mhz = AM_BAND_FREQ[s->band][s->channel];
        ui->row[0] = AM_ZONE_BAND;
        ui->dirty = 1;
        ui->backend_dirty = 1;
        return 3;
    }
    case AM_HIT_CELL: {
        if (h->index == s->channel) return 0;
        if (st->armed) { am_toast(ui, "REFUSED: ARMED"); return 0; }
        if (!s->mode) {
            if (st->link) { am_toast(ui, "DIGITAL LINK UP - SYSTEM > MODE"); return 0; }
            s->mode = 1;
        }
        s->channel = h->index;
        s->freq_mhz = AM_BAND_FREQ[s->band][s->channel];
        ui->row[0] = AM_ZONE_GRID;
        ui->dirty = 1;
        ui->backend_dirty = 1;
        return 3;
    }
    case AM_HIT_ROW:
        if (ui->mods_page) {
            if (ui->mods_sel != h->index) { ui->mods_sel = h->index; return 0; }
            return am_input(ui, s, st, 28, now_ms, theme_count);
        }
        if (ui->theme_page) {
            if (ui->theme_sel != h->index) {
                ui->theme_sel = h->index;
                return 0;
            }
            return am_input(ui, s, st, 28, now_ms, theme_count);
        }
        if (ui->editing || ui->pending) {
            /* only the row being edited may be activated */
            if (ui->row[ui->blade] != h->index) return 0;
            return am_input(ui, s, st, 28, now_ms, theme_count);
        }
        if (ui->row[ui->blade] != h->index) {
            ui->row[ui->blade] = h->index;
            return 0;
        }
        return am_input(ui, s, st, 28, now_ms, theme_count);
    case AM_HIT_BACK:
        return am_input(ui, s, st, 158, now_ms, theme_count);
    default:
        return 0;
    }
}

/* Pure backup/blit helpers, separated from the globals so the host test can
 * exercise the exact pixel-restore path the device uses. */
static void am_capture_rects(const unsigned long *surf, int nsurf, int *have,
                             uint32_t **backup, const am_rect_t *p)
{
    for (int i = 0; i < nsurf; i++) {
        if (have[i]) continue;
        uint32_t *nb = realloc(backup[i], (size_t)p->w * p->h * 4);
        if (!nb) continue;
        backup[i] = nb;
        uint32_t *fb = (uint32_t *)surf[i];
        for (int j = 0; j < p->h; j++)
            memcpy(backup[i] + (long)j * p->w,
                   fb + (long)(p->y + j) * AM_FRAME_W + p->x,
                   (size_t)p->w * 4);
        have[i] = 1;
    }
}

static void am_restore_rects(const unsigned long *surf, int nsurf, int *have,
                             uint32_t **backup, const am_rect_t *p)
{
    for (int i = 0; i < nsurf; i++) {
        if (!have[i]) continue;
        uint32_t *fb = (uint32_t *)surf[i];
        for (int j = 0; j < p->h; j++)
            memcpy(fb + (long)(p->y + j) * AM_FRAME_W + p->x,
                   backup[i] + (long)j * p->w, (size_t)p->w * 4);
        have[i] = 0;
    }
}

static void am_blit_rect(uint32_t *canvas, const unsigned long *surf, int nsurf,
                         const int *have, const am_rect_t *p)
{
    size_t row = (size_t)p->w * sizeof(uint32_t);
    for (int i = 0; i < nsurf; i++) {
        if (!have[i]) continue;
        uint32_t *fb = (uint32_t *)surf[i];
        for (int j = 0; j < p->h; j++)
            memcpy(fb + (long)(p->y + j) * AM_FRAME_W + p->x,
                   canvas + (long)(p->y + j) * AM_FRAME_W + p->x, row);
    }
}

int am_maps_find(const char *text, unsigned long *out, int max)
{
    const unsigned long want =
        (unsigned long)AM_FRAME_W * AM_FRAME_H * 4;
    int count = 0;
    const char *p = text;
    while (p && *p && count < max) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[1024];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = 0;
        char *dash = strchr(line, '-');
        if (dash) {
            unsigned long start = strtoul(line, NULL, 16);
            unsigned long end = strtoul(dash + 1, NULL, 16);
            /* Only the live 1920x1080 ARGB surfaces may be written to. Any
             * other dmabuf (video frames, smaller buffers) would be corrupted
             * by a full-frame blit. */
            if (start && end > start && (end - start) == want &&
                strstr(line, "dmabuf")) {
                int dup = 0;
                for (int i = 0; i < count; i++)
                    if (out[i] == start) { dup = 1; break; }
                if (!dup) out[count++] = start;
            }
        }
        p = nl ? nl + 1 : NULL;
    }
    return count;
}

/* Monotonic milliseconds; also available to the host test because STATS
 * falls back to the UI's own uptime when the backend writes none. */
static long am_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#ifndef ODJI_ANALOG_TEST

#include <pthread.h>
#include <dlfcn.h>
#include <dirent.h>
#include <strings.h>
#include <linux/input.h>
#include <sys/ioctl.h>

static volatile int g_run;
static pthread_t g_thread;
static unsigned long g_surf[AM_MAX_SURF];
static int g_nsurf;
static uint32_t *g_backup[AM_MAX_SURF];
static int g_have[AM_MAX_SURF];
static uint32_t *g_canvas;
static am_theme_t g_theme;
static am_settings_t g_set;
static am_status_t g_st;
static am_ui_t g_ui;
static am_image_t g_bg;
static volatile int g_on;
static int g_pre_push_registered;
static int (*g_repush)(void);
static long g_last_render, g_last_repush, g_last_scan, g_last_theme;
static long g_last_status;
static long g_last_keycmd;
static am_rect_t g_panel;      /* geometry the backups were captured from */
static int g_panel_valid;
static time_t g_theme_mtime;

static void am_log(const char *fmt, ...)
{
    va_list ap;
    FILE *f = fopen(AM_LOG_FILE, "a");
    if (!f) return;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static int am_read_file(const char *path, char *buf, size_t n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t got = fread(buf, 1, n - 1, f);
    fclose(f);
    buf[got] = 0;
    return (int)got;
}

/* Write-then-rename: a kill mid-write must never leave a truncated file. */
static void am_write_text_atomic(const char *path, const char *text)
{
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    int ok = fputs(text, f) >= 0 && fflush(f) == 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok) { unlink(tmp); return; }
    if (rename(tmp, path) != 0) unlink(tmp);
}

static void am_write_conf(void)
{
    char buf[1024];
    am_settings_format(buf, sizeof buf, &g_set);
    am_write_text_atomic(AM_CONF_FILE, buf);
}

/* Hardware backlight: 100% is the stock 1453 level, 0% is a visible 300 (never
 * a black screen). The write is best-effort; the row is READ ONLY when the
 * sysfs node is not writable in the current SELinux domain. */
static void am_apply_screen(void)
{
    int pct = am_clampi(g_set.screen_bright, 0, 100);
    int val = AM_SCREEN_MIN + (AM_SCREEN_STOCK - AM_SCREEN_MIN) * pct / 100;
    int fd = open(AM_SCREEN_SYSFS, O_WRONLY);
    if (fd < 0) {
        am_log("screen: write denied (%s)", AM_SCREEN_SYSFS);
        return;
    }
    char b[16];
    int n = snprintf(b, sizeof b, "%d", val);
    if (write(fd, b, (size_t)n) != n)
        am_log("screen: write failed (%d)", val);
    else
        am_log("screen: brightness=%d (%d%%)", val, pct);
    close(fd);
}

/* The sounds mod reads this file on every buzzer call; no restart needed. */
static void am_write_sounds_mode(void)
{
    static const char *const mode[] = {"off\n", "ui\n", "all\n"};
    am_write_text_atomic(AM_SND_MODE, mode[g_set.sounds]);
}

/* The background mod reads bg.conf when the UI opens a picture. */
static void am_write_bg_conf(void)
{
    char home[128], idle[128], buf[320];
    if (!strcmp(g_set.bg_home, "stock"))
        snprintf(home, sizeof home, "stock");
    else
        snprintf(home, sizeof home, "%s/%s", AM_BG_DIR, g_set.bg_home);
    if (!strcmp(g_set.bg_idle, "stock"))
        snprintf(idle, sizeof idle, "stock");
    else
        snprintf(idle, sizeof idle, "%s/%s", AM_BG_DIR, g_set.bg_idle);
    snprintf(buf, sizeof buf, "home=%s\nidle=%s\n", home, idle);
    am_write_text_atomic(AM_BG_CONF, buf);
}

static int am_cmp_name(const void *a, const void *b);

static const char *am_path_base(const char *p)
{
    const char *base = p;
    for (; p && *p; p++)
        if (*p == '/') base = p + 1;
    return base;
}

/* Reflect what the background mod is actually serving, including its
 * "drop bg/home.jpg in place" default, so the menu never shows a stale name. */
static void am_seed_bg(void)
{
    char buf[512], v[256];
    int have = am_read_file(AM_BG_CONF, buf, sizeof buf) > 0;
    if (have && am_get_str(buf, "home", v, sizeof v) == 0) {
        const char *base = am_path_base(v);
        snprintf(g_set.bg_home, sizeof g_set.bg_home, "%s",
                 !strcmp(v, "stock") ? "stock" :
                 (am_bg_name_ok(base) ? base : "stock"));
    } else {
        snprintf(g_set.bg_home, sizeof g_set.bg_home, "%s",
                 access(AM_BG_DIR "/home.jpg", R_OK) == 0 ? "home.jpg" : "stock");
    }
    if (have && am_get_str(buf, "idle", v, sizeof v) == 0) {
        const char *base = am_path_base(v);
        snprintf(g_set.bg_idle, sizeof g_set.bg_idle, "%s",
                 !strcmp(v, "stock") ? "stock" :
                 (am_bg_name_ok(base) ? base : "stock"));
    } else {
        snprintf(g_set.bg_idle, sizeof g_set.bg_idle, "%s",
                 access(AM_BG_DIR "/idle.jpg", R_OK) == 0 ? "idle.jpg" : "stock");
    }
}

/* Reflect the live buzzer policy, so a mode set from the host is not shown
 * as OFF until the row is touched. */
static void am_seed_sounds(void)
{
    char buf[32];
    if (am_read_file(AM_SND_MODE, buf, sizeof buf) <= 0) return;
    if (!strncmp(buf, "all", 3) || buf[0] == '2') g_set.sounds = 2;
    else if (!strncmp(buf, "ui", 2) || buf[0] == '1') g_set.sounds = 1;
    else if (!strncmp(buf, "off", 3) || buf[0] == '0') g_set.sounds = 0;
}

static int am_is_jpeg_name(const char *name)
{
    size_t len = strlen(name);
    if (len < 5) return 0;
    const char *ext = name + len - 4;
    return !strcasecmp(ext, ".jpg") ||
           (len >= 5 && !strcasecmp(name + len - 5, ".jpeg"));
}

/* List home and idle candidates in AM_BG_DIR; "idle*" belongs to the saver. */
static void am_scan_bg(void)
{
    g_bg_home_count = 0;
    g_bg_idle_count = 0;
    DIR *d = opendir(AM_BG_DIR);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.' || !am_is_jpeg_name(e->d_name)) continue;
            if (!strncmp(e->d_name, "idle", 4)) {
                if (g_bg_idle_count < AM_BG_MAX)
                    snprintf(g_bg_idle_names[g_bg_idle_count++],
                             sizeof g_bg_idle_names[0], "%s", e->d_name);
            } else if (g_bg_home_count < AM_BG_MAX) {
                snprintf(g_bg_home_names[g_bg_home_count++],
                         sizeof g_bg_home_names[0], "%s", e->d_name);
            }
        }
        closedir(d);
    }
    qsort(g_bg_home_names, (size_t)g_bg_home_count,
          sizeof g_bg_home_names[0], am_cmp_name);
    qsort(g_bg_idle_names, (size_t)g_bg_idle_count,
          sizeof g_bg_idle_names[0], am_cmp_name);
}

static void am_append_cmd(const char *fmt, ...)
{
    /* Bound the command queue: a backend that stops consuming must not let
     * analog.cmd grow without limit. Rotate once past 64 KiB. */
    struct stat st;
    if (stat(AM_CMD_FILE, &st) == 0 && st.st_size > 64 * 1024) {
        char old[256];
        snprintf(old, sizeof old, "%s.1", AM_CMD_FILE);
        rename(AM_CMD_FILE, old);
    }
    FILE *f = fopen(AM_CMD_FILE, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static void am_apply_actions(void)
{
    if (g_set.mode)
        am_append_cmd("set-mode analog band %s ch %d freq %d",
                      AM_BANDS[g_set.band], g_set.channel + 1, g_set.freq_mhz);
    else
        am_append_cmd("set-mode digital");
    am_append_cmd("set-standard %d", g_set.standard);
    am_append_cmd("set-antenna %d", g_set.antenna);
    am_append_cmd("set-route %d", g_set.route);
    am_append_cmd("set-gain %d", g_set.gain);
    /* No-signal view: menu STATIC/BLACK/SPECTRUM -> daemon set-nosig
     * 1/2/0 (0 = live spectrum, 1 = animated static, 2 = black). */
    am_append_cmd("set-nosig %d",
                  g_set.without_signal == 0 ? 1 :
                  (g_set.without_signal == 1 ? 2 : 0));
}

static void am_load_theme(int idx)
{
    char path[256], json[8192];
    snprintf(path, sizeof path, "%s/%s/theme.json", AM_THEME_DIR,
             g_theme_names[idx]);
    if (am_read_file(path, json, sizeof json) < 0) {
        am_log("theme missing: %s", path);
        am_theme_defaults(&g_theme);
        snprintf(g_set.theme_label, sizeof g_set.theme_label, "%s",
                 g_theme.name);
        am_bg_cache_invalidate();
        return;
    }
    am_theme_parse(json, &g_theme);
    snprintf(g_set.theme_label, sizeof g_set.theme_label, "%s", g_theme.name);
    snprintf(g_set.theme, sizeof g_set.theme, "%s", g_theme_names[idx]);
    g_set.theme_idx = idx;
    am_image_free(&g_bg);
    if (g_theme.bg_image[0]) {
        char ip[256];
        snprintf(ip, sizeof ip, "%s/%s/%s", AM_THEME_DIR,
                 g_theme_names[idx], g_theme.bg_image);
        if (am_ppm_load(ip, &g_bg) != 0) am_log("bg load failed: %s", ip);
    }
    struct stat st;
    g_theme_mtime = stat(path, &st) == 0 ? st.st_mtime : 0;
    am_bg_cache_invalidate();
    am_log("theme: %s (%s)", g_theme.name, g_theme_names[idx]);
}

static int am_cmp_name(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

static void am_theme_label_from_file(const char *slug, char *out, size_t n)
{
    out[0] = 0;
    char path[256], json[8192];
    snprintf(path, sizeof path, "%s/%s/theme.json", AM_THEME_DIR, slug);
    if (am_read_file(path, json, sizeof json) <= 0) return;
    char *p = strstr(json, "\"name\"");
    if (!p) return;
    p = strchr(p, ':');
    if (!p) return;
    p = strchr(p, '"');
    if (!p) return;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < n) out[i++] = *p++;
    out[i] = 0;
}

static void am_scan_themes(void)
{
    g_theme_count = 0;
    DIR *d = opendir(AM_THEME_DIR);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && g_theme_count < 16) {
            if (e->d_name[0] == '.') continue;
            char p[256];
            snprintf(p, sizeof p, "%s/%s/theme.json", AM_THEME_DIR, e->d_name);
            if (access(p, F_OK) == 0)
                snprintf(g_theme_names[g_theme_count++],
                         sizeof g_theme_names[0], "%s", e->d_name);
        }
        closedir(d);
    }
    if (g_theme_count == 0) {
        snprintf(g_theme_names[0], sizeof g_theme_names[0], "%s",
                 AM_DEFAULT_THEME);
        g_theme_count = 1;
    }
    qsort(g_theme_names, (size_t)g_theme_count, sizeof g_theme_names[0],
          am_cmp_name);
    for (int i = 0; i < g_theme_count; i++)
        am_theme_label_from_file(g_theme_names[i], g_theme_labels[i],
                                 sizeof g_theme_labels[i]);
    int idx = -1;
    for (int i = 0; i < g_theme_count; i++)
        if (!strcmp(g_theme_names[i], g_set.theme)) { idx = i; break; }
    if (idx < 0) {
        idx = 0;
        snprintf(g_set.theme, sizeof g_set.theme, "%s", g_theme_names[0]);
    }
    g_set.theme_idx = idx;
}

static void am_handle_result(int r)
{
    if (r == 1) {
        unlink(AM_FLAG_ON);
        am_log("back -> close");
    } else if (r == 2) {
        am_scan_themes();
        am_load_theme(g_set.theme_idx);
    } else if (r == 3) {
        am_write_conf();
        if (g_ui.theme_dirty) {
            am_scan_themes();
            am_load_theme(g_set.theme_idx);
            g_ui.theme_dirty = 0;
        }
        if (g_ui.screen_dirty) {
            am_apply_screen();
            g_ui.screen_dirty = 0;
        }
        if (g_ui.snd_dirty) {
            am_write_sounds_mode();
            g_ui.snd_dirty = 0;
        }
        if (g_ui.bg_dirty) {
            am_write_bg_conf();
            g_ui.bg_dirty = 0;
        }
        if (g_ui.action[0]) {
            am_append_cmd("%s", g_ui.action);
            g_ui.action[0] = 0;
        }
        if (g_ui.backend_dirty) {
            am_apply_actions();
            g_ui.backend_dirty = 0;
        }
        am_log("apply: page=%d row=%d mode=%d theme=%s sounds=%d "
               "bg=%s/%s", g_ui.blade, g_ui.row[g_ui.blade], g_set.mode,
               g_theme.name, g_set.sounds, g_set.bg_home, g_set.bg_idle);
    }
}

static int am_scan_maps(void)
{
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    size_t cap = 1 << 20, off = 0;
    char *buf = malloc(cap);
    if (!buf) { fclose(f); return 0; }
    for (;;) {
        if (off + 65536 > cap) {
            char *nb = realloc(buf, cap * 2);
            if (!nb) break;
            buf = nb;
            cap *= 2;
        }
        size_t got = fread(buf + off, 1, 65536, f);
        off += got;
        if (got < 65536) break;
    }
    fclose(f);
    buf[off < cap ? off : cap - 1] = 0;
    g_nsurf = am_maps_find(buf, g_surf, AM_MAX_SURF);
    free(buf);
    return g_nsurf;
}

static void am_drop_backups(void)
{
    for (int i = 0; i < AM_MAX_SURF; i++) {
        free(g_backup[i]);
        g_backup[i] = NULL;
        g_have[i] = 0;
    }
    g_panel_valid = 0;
}

static void am_blit(void)
{
    if (!g_canvas || !g_on || g_nsurf <= 0 || !g_panel_valid) return;
    am_blit_rect(g_canvas, g_surf, g_nsurf, g_have, &g_panel);
}

/* One-shot diagnostic frame dump. Called right after the worker's panel draw,
 * so the PPM has the current panel; the live surface is not read because the
 * stock UI can draw into it concurrently (visible tearing). */
static void am_shot_if_requested(void)
{
    if (access(AM_FLAG_SHOT, F_OK) != 0) return;
    if (!g_canvas) return;   /* keep the flag until the canvas exists */
    unlink(AM_FLAG_SHOT);
    /* Dump the offscreen canvas, not the live dmabuf: the stock UI draws the
     * background into the surface concurrently, so a surface read can tear. */
    const uint32_t *src = g_canvas;
    FILE *f = fopen(AM_SHOT_FILE, "wb");
    if (!f) { am_log("shot: open failed"); return; }
    fprintf(f, "P6\n%d %d\n255\n", AM_FRAME_W, AM_FRAME_H);
    for (int y = 0; y < AM_FRAME_H; y++) {
        const uint32_t *row = src + (long)y * AM_FRAME_W;
        for (int x = 0; x < AM_FRAME_W; x++) {
            uint32_t v = row[x];
            unsigned char rgb[3] = {
                (unsigned char)((v >> 16) & 0xff),
                (unsigned char)((v >> 8) & 0xff),
                (unsigned char)(v & 0xff)
            };
            fwrite(rgb, 1, sizeof rgb, f);
        }
    }
    fclose(f);
    am_log("shot: wrote %s", AM_SHOT_FILE);
    /* Feedback on the next frame: the dump itself stays free of the toast. */
    am_toast(&g_ui, "FRAME SAVED");
}

static void am_pre_push(void)
{
    am_blit();
}

static int am_register_pre_push(void)
{
    typedef void (*set_fn)(void (*)(void));
    set_fn set = (set_fn)dlsym(RTLD_DEFAULT,
                                "odji_display_hook_set_pre_push");
    if (!set) return -1;
    set(am_pre_push);
    g_repush = (int (*)(void))dlsym(RTLD_DEFAULT,
                                    "odji_display_hook_repush");
    g_pre_push_registered = 1;
    am_log("pre-push hook registered");
    return 0;
}

/* Put the stock pixels back for the geometry the backups came from. */
static void am_restore_all(const am_rect_t *p)
{
    am_restore_rects(g_surf, g_nsurf, g_have, g_backup, p);
}

/* Snapshot the pixels under the panel once per surface. */
static void am_capture_all(const am_rect_t *p)
{
    am_capture_rects(g_surf, g_nsurf, g_have, g_backup, p);
}

/* Mirror the panel state to input-guard. While overlay-on exists the stock
 * EW entry points return early, so the stock menu does not react to the same
 * 5-way/touch events the panel reads. The flag is harmless when input-guard
 * is not loaded. */
static void am_overlay_flag(int on)
{
    if (on) {
        int fd = open(AM_FLAG_OVERLAY, O_WRONLY | O_CREAT, 0644);
        if (fd >= 0) close(fd);
    } else {
        unlink(AM_FLAG_OVERLAY);
    }
}

static void am_paint(int on, int was_on)
{
    if (on != was_on) {
        am_overlay_flag(on);
        am_log(on ? "overlay-on" : "overlay-off");
    }
    am_rect_t p = am_effective_panel(&g_theme, &g_set);
    if (on && g_nsurf > 0) {
        long now = am_now_ms();
        /* The panel can move while it is open. Restore the old area first,
         * otherwise the previous position is left painted. */
        if (g_panel_valid && !am_same_rect(&g_panel, &p)) {
            am_restore_all(&g_panel);
            g_panel_valid = 0;
            g_last_render = 0; /* redraw at the new position at once */
            am_bg_cache_invalidate();
        }
        if (!g_panel_valid) {
            g_panel = p;
            g_panel_valid = 1;
        }
        am_capture_all(&g_panel);
        if (g_canvas && now - g_last_render >= 50) {
            am_draw(g_canvas, AM_FRAME_W, &g_theme, &g_set, &g_st, &g_ui,
                    &g_bg, now);
            g_last_render = now;
        }
        if (g_canvas) {
            am_blit();
            g_frames++;
        }
        am_shot_if_requested();
        if (g_repush && now - g_last_repush >= 33) {
            g_repush();
            g_last_repush = now;
        }
    } else if (!on && was_on) {
        if (g_panel_valid) {
            am_restore_all(&g_panel);
            g_panel_valid = 0;
        }
        am_log("restored");
    }
}

static void *am_worker(void *arg)
{
    (void)arg;
    am_log("worker start");
    int was_on = 0, fd0 = -1, fd3 = -1;
    int fdt = -1;
    int axmin = 0, axmax = 0, aymin = 0, aymax = 0;
    int tx = 0, ty = 0, touching = 0;
    long last_tap = 0;
    while (g_run) {
        long ms = am_now_ms();
        if (ms - g_last_scan > 2000) {
            g_nsurf = am_scan_maps();
            g_last_scan = ms;
            if (!g_pre_push_registered) am_register_pre_push();
        }
        int on = access(AM_FLAG_ON, F_OK) == 0;
        g_on = on;
        if (on && !was_on) {
            char buf[2048];
            if (am_read_file(AM_CONF_FILE, buf, sizeof buf) > 0)
                am_settings_parse(buf, &g_set);
            if (am_read_file(AM_STATUS, buf, sizeof buf) > 0)
                am_status_parse(buf, &g_st);
            am_scan_themes();
            am_load_theme(g_set.theme_idx);
            am_scan_bg();
            am_seed_bg();
            am_seed_sounds();
            am_seed_mods();
            g_ui.dirty = 0;
            g_ui.bg_dirty = 0;
            g_ui.snd_dirty = 0;
            g_ui.theme_dirty = 0;
            g_ui.screen_dirty = 0;
            am_log("on: theme=%s mode=%d sounds=%d bg=%s/%s", g_theme.name,
                   g_set.mode, g_set.sounds, g_set.bg_home, g_set.bg_idle);
        }
        if (on && ms - g_last_status > 1000) {
            char sbuf[2048];
            if (am_read_file(AM_STATUS, sbuf, sizeof sbuf) > 0)
                am_status_parse(sbuf, &g_st);
            g_last_status = ms;
        }
        /* Automation/test channel: "key <code>" lines (e.g. from adb shell
         * echo) go through the same dpad_swap + logging path as real keys.
         * The file is truncated after being consumed. */
        if (on && ms - g_last_keycmd > 150) {
            g_last_keycmd = ms;
            char kbuf[512];
            if (am_read_file(AM_KEYCMD, kbuf, sizeof kbuf) > 0) {
                int any = 0;
                char *ln = kbuf;
                while (*ln) {
                    char *nl = strchr(ln, '\n');
                    if (nl) *nl = 0;
                    while (*ln == ' ' || *ln == '\t') ln++;
                    if (!strncmp(ln, "key ", 4)) ln += 4;
                    int code = atoi(ln);
                    if (code) {
                        any = 1;
                        int kc = code;
                        if (g_set.dpad_swap && (kc == 105 || kc == 106))
                            kc = (kc == 105) ? 106 : 105;
                        am_log("keycmd raw=%d use=%d", code, kc);
                        int r = am_input(&g_ui, &g_set, &g_st, kc, ms,
                                         g_theme_count);
                        am_handle_result(r);
                    }
                    if (!nl) break;
                    ln = nl + 1;
                }
                if (any) am_write_text_atomic(AM_KEYCMD, "");
            }
        }
        if (on && ms - g_last_theme > 2000) {
            g_last_theme = ms;
            char p[256];
            snprintf(p, sizeof p, "%s/%s/theme.json", AM_THEME_DIR,
                     g_theme_names[g_set.theme_idx]);
            struct stat stt;
            if (stat(p, &stt) == 0 && stt.st_mtime != g_theme_mtime)
                am_load_theme(g_set.theme_idx);
        }
        if (on && g_ui.toast[0] && ms > g_ui.toast_until)
            g_ui.toast[0] = 0;
        if (on && g_ui.trial && ms >= g_ui.trial_deadline) {
            g_set.mode = g_ui.trial_prev;
            g_ui.trial = 0;
            g_ui.editing = 0;
            g_ui.pending = 0;
            am_write_conf();
            am_apply_actions();
            am_toast(&g_ui, "TRIAL REVERTED");
            am_log("trial expired");
        }
        if (on && g_ui.scan_running && ms > g_ui.scan_start + 8000)
            g_ui.scan_running = 0;
        am_paint(on, was_on);

        if (on) {
            if (fd0 < 0) fd0 = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
            if (fd3 < 0) fd3 = open("/dev/input/event3", O_RDONLY | O_NONBLOCK);
            for (int k = 0; k < 2; k++) {
                int f = k ? fd3 : fd0;
                if (f < 0) continue;
                struct {
                    long sec, usec;
                    unsigned short type, code;
                    int value;
                } ev;
                while (syscall(SYS_read, f, &ev, sizeof ev) ==
                       (ssize_t)sizeof ev) {
                    if (ev.type != 1) continue;
                    /* value 1 = press, value 2 = kernel autorepeat. Repeats
                     * make long frequency/brightness edits usable; never let
                     * a repeat hit OK or BACK. */
                    if (ev.value == 2 &&
                        !(ev.code == 103 || ev.code == 105 ||
                          ev.code == 106 || ev.code == 108))
                        continue;
                    if (ev.value != 1 && ev.value != 2) continue;
                    /* Always log the raw code: the G3 remote's L/R direction
                     * is verified from this log, and dpad_swap normalizes
                     * the two reversed codes before the menu sees them. */
                    int code = ev.code;
                    if (g_set.dpad_swap &&
                        (code == 105 || code == 106))
                        code = (code == 105) ? 106 : 105;
                    am_log("key raw=%d use=%d", ev.code, code);
                    int r = am_input(&g_ui, &g_set, &g_st, code, ms,
                                     g_theme_count);
                    am_handle_result(r);
                }
            }
            /* Opt-in touch: only read event1 while analog-touch exists. A tap
             * selects; a second tap on the same target activates. */
            if (access(AM_FLAG_TOUCH, F_OK) == 0) {
                if (fdt < 0) {
                    fdt = open("/dev/input/event1", O_RDONLY | O_NONBLOCK);
                    if (fdt >= 0) {
                        struct input_absinfo ai;
                        if (ioctl(fdt, EVIOCGABS(ABS_MT_POSITION_X), &ai) == 0 ||
                            ioctl(fdt, EVIOCGABS(ABS_X), &ai) == 0) {
                            axmin = ai.minimum;
                            axmax = ai.maximum;
                        }
                        if (ioctl(fdt, EVIOCGABS(ABS_MT_POSITION_Y), &ai) == 0 ||
                            ioctl(fdt, EVIOCGABS(ABS_Y), &ai) == 0) {
                            aymin = ai.minimum;
                            aymax = ai.maximum;
                        }
                        am_log("touch: x %d..%d y %d..%d", axmin, axmax,
                               aymin, aymax);
                    }
                }
                if (fdt >= 0) {
                    struct input_event ev;
                    int tap = 0;
                    while (read(fdt, &ev, sizeof ev) == (ssize_t)sizeof ev) {
                        if (ev.type == EV_ABS) {
                            if (ev.code == ABS_MT_POSITION_X ||
                                ev.code == ABS_X)
                                tx = ev.value;
                            else if (ev.code == ABS_MT_POSITION_Y ||
                                     ev.code == ABS_Y)
                                ty = ev.value;
                            else if (ev.code == ABS_MT_TRACKING_ID) {
                                if (ev.value >= 0) touching = 1;
                                else if (touching) tap = 1;
                            }
                        } else if (ev.type == EV_KEY &&
                                   ev.code == BTN_TOUCH) {
                            if (ev.value) touching = 1;
                            else if (touching) tap = 1;
                        }
                        if (tap) {
                            tap = 0;
                            touching = 0;
                            if (ms - last_tap >= 200) {
                                last_tap = ms;
                                int fx = am_touch_map(tx, axmin, axmax,
                                                      AM_FRAME_W);
                                int fy = am_touch_map(ty, aymin, aymax,
                                                      AM_FRAME_H);
                                am_theme_t th = g_theme;
                                th.panel = am_effective_panel(&g_theme, &g_set);
                                am_hit_t hit = am_hit_test(&th, &g_ui, fx, fy);
                                if (hit.kind != AM_HIT_NONE) {
                                    int r = am_touch_input(
                                        &g_ui, &g_set, &g_st, &hit, ms,
                                        g_theme_count);
                                    am_handle_result(r);
                                }
                            }
                        }
                    }
                }
            } else if (fdt >= 0) {
                close(fdt);
                fdt = -1;
            }
        }
        if (!on) {
            /* Close the input fds with the panel: a new open starts with an
             * empty evdev queue, so keys pressed while the panel was hidden
             * cannot replay into it on the next open (bump safety). */
            if (fd0 >= 0) { close(fd0); fd0 = -1; }
            if (fd3 >= 0) { close(fd3); fd3 = -1; }
            if (fdt >= 0) { close(fdt); fdt = -1; }
        }
        /* Transition state: without this the "on" block re-reads the conf and
         * reloads the theme every 10 ms, and clears the pending bg/sounds
         * flags before OK can write them. */
        was_on = on;
        struct timespec ts = {0, 10 * 1000 * 1000};
        nanosleep(&ts, NULL);
    }
    return NULL;
}

static int am_start(void)
{
    if (g_run) return 0;
    g_run = 1;
    /* A stale flag from a crashed panel would mute stock input forever. The
     * worker recreates it on the first open iteration if analog-on is set. */
    unlink(AM_FLAG_OVERLAY);
    g_start_ms = am_now_ms();
    g_canvas = calloc((size_t)AM_FRAME_W * AM_FRAME_H, sizeof(uint32_t));
    if (!g_canvas) am_log("canvas alloc failed");
    am_theme_defaults(&g_theme);
    am_settings_defaults(&g_set);
    am_status_defaults(&g_st);
    for (int i = 0; i < AM_NPAGE; i++) g_ui.row[i] = -1;
    g_ui.row[0] = AM_ZONE_GRID;
    char buf[2048];
    if (am_read_file(AM_CONF_FILE, buf, sizeof buf) > 0)
        am_settings_parse(buf, &g_set);
    am_scan_themes();
    am_load_theme(g_set.theme_idx);
    g_nsurf = am_scan_maps();
    am_log("init: themes=%d surfaces=%d", g_theme_count, g_nsurf);
    am_register_pre_push();
    if (pthread_create(&g_thread, NULL, am_worker, NULL) != 0) {
        am_log("pthread_create failed");
        g_run = 0;
        return 1;
    }
    return 0;
}

static void am_stop(void)
{
    if (!g_run) return;
    g_run = 0;
    pthread_join(g_thread, NULL);
    am_drop_backups();
    am_image_free(&g_bg);
    am_bg_cache_free();
    am_log("exit");
}

static int mod_init(void) { return am_start(); }
static void mod_exit(void) { am_stop(); }
static int mod_register_menu(const char *label, odji_menu_cb cb, void *ud)
{
    (void)cb; (void)ud;
    am_log("menu register requested (%s)", label ? label : "?");
    return 0;
}
static const odji_mod_t MOD = {
    .name = "opengoggles",
    .version = AM_VERSION,
    .api_version = ODJI_MOD_API_VERSION,
    .init = mod_init,
    .exit = mod_exit,
    .register_menu = mod_register_menu,
};
ODJI_MOD_API_EXPORT const odji_mod_t *odji_mod_entry(void) { return &MOD; }
__attribute__((constructor)) static void am_ctor(void)
{
    const char *a = getenv("ODJI_ANALOG_AUTOSTART");
    if (a && a[0] == '1') am_start();
}
ODJI_MOD_API_EXPORT int natartos_mod_init(void *(*loader_dlsym)(void *,
                                                               const char *))
{
    (void)loader_dlsym;
    return am_start();
}

#endif /* !ODJI_ANALOG_TEST */