/* GoTV Dev GIF Pack Generator — pure C11, zero external dependencies.
 * Reads tools/gifs-design.conf and emits animated GIF89a files into data/gifs/
 * plus the matching shortcut table in data/gifs.txt.
 *
 * Build & run: make gifs
 */
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define MAX_GIFS   64
#define MAX_SIZE   256
#define MAX_FRAMES 32
#define PAL_SIZE   64
#define PAL_BITS   6

typedef struct {
    uint8_t r, g, b;
} Rgb;

typedef struct {
    char id[64];
    char shortcuts[256];
    char title[32];
    char subtitle[32];
    char anim[32];
    Rgb  bg;
    Rgb  accent;
    Rgb  text;
} GifSpec;

/* Fixed 16-color semantic palette slots per GIF (indices 0..15, padded to 64). */
enum {
    C_BG = 0,
    C_CARD = 1,
    C_BORDER = 2,
    C_ACCENT = 3,
    C_ACCENT_HI = 4,
    C_ACCENT_LO = 5,
    C_TEXT = 6,
    C_SUBTEXT = 7,
    C_SHADOW = 8,
    C_WHITE = 9,
    C_DARK = 10,
    C_GOLD = 11,
    C_RED = 12,
    C_GREEN = 13,
    C_CYAN = 14,
    C_PINK = 15
};

/* ── Minimal 5x7 uppercase bitmap font ─────────────────────────────────── */
typedef struct {
    char ch;
    uint8_t rows[7]; /* 5 bits per row, MSB at bit 4 */
} Glyph5x7;

static const Glyph5x7 FONT_5X7[] = {
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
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
    {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
    {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x0E,0x10,0x1E,0x11,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x01,0x0E}},
    {'!', {0x04,0x04,0x04,0x04,0x04,0x00,0x04}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {':', {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
    {'?', {0x0E,0x11,0x01,0x06,0x04,0x00,0x04}},
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}}
};

static const uint8_t *find_glyph(char c) {
    char u = (char)toupper((unsigned char)c);
    for (size_t i = 0; i < sizeof(FONT_5X7) / sizeof(FONT_5X7[0]); i++) {
        if (FONT_5X7[i].ch == u) return FONT_5X7[i].rows;
    }
    return FONT_5X7[sizeof(FONT_5X7) / sizeof(FONT_5X7[0]) - 1].rows;
}

/* ── Canvas drawing primitives ─────────────────────────────────────────── */
typedef struct {
    int w, h;
    uint8_t px[MAX_SIZE * MAX_SIZE];
} Canvas;

static inline void put_px(Canvas *c, int x, int y, uint8_t col) {
    if (x >= 0 && y >= 0 && x < c->w && y < c->h)
        c->px[y * c->w + x] = col;
}

static void fill_rect(Canvas *c, int x, int y, int w, int h, uint8_t col) {
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            put_px(c, xx, yy, col);
}

static void fill_round_rect(Canvas *c, int x, int y, int w, int h, int r, uint8_t col) {
    int r2 = r * r;
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) {
            int dx = 0, dy = 0;
            if (xx < x + r) dx = (x + r) - xx;
            else if (xx >= x + w - r) dx = xx - (x + w - r - 1);
            if (yy < y + r) dy = (y + r) - yy;
            else if (yy >= y + h - r) dy = yy - (y + h - r - 1);
            if (dx * dx + dy * dy <= r2) put_px(c, xx, yy, col);
        }
    }
}

static void fill_circle(Canvas *c, int cx, int cy, int r, uint8_t col) {
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r2)
                put_px(c, cx + dx, cy + dy, col);
}

static void stroke_circle(Canvas *c, int cx, int cy, int r, int thick, uint8_t col) {
    int ro2 = r * r;
    int ri = r - thick;
    int ri2 = ri > 0 ? ri * ri : 0;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= ro2 && d2 >= ri2)
                put_px(c, cx + dx, cy + dy, col);
        }
    }
}

static void draw_thick_line(Canvas *c, int x0, int y0, int x1, int y1, int r, uint8_t col) {
    int dx = x1 - x0, dy = y1 - y0;
    int steps = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
    if (steps == 0) { fill_circle(c, x0, y0, r, col); return; }
    for (int i = 0; i <= steps; i++) {
        int x = x0 + dx * i / steps;
        int y = y0 + dy * i / steps;
        fill_circle(c, x, y, r, col);
    }
}

static void draw_text_centered(Canvas *c, int cy, const char *str, int scale, uint8_t col, uint8_t shadow) {
    int len = (int)strlen(str);
    if (len <= 0) return;
    int adv = 6 * scale;
    int total_w = len * adv - scale;
    int sx = (c->w - total_w) / 2;
    int sy = cy - (7 * scale) / 2;
    for (int i = 0; i < len; i++) {
        const uint8_t *g = find_glyph(str[i]);
        for (int row = 0; row < 7; row++) {
            for (int col_bit = 0; col_bit < 5; col_bit++) {
                if (g[row] & (1u << (4 - col_bit))) {
                    int px = sx + i * adv + col_bit * scale;
                    int py = sy + row * scale;
                    if (shadow != col)
                        fill_rect(c, px + 1, py + 1, scale, scale, shadow);
                    fill_rect(c, px, py, scale, scale, col);
                }
            }
        }
    }
}

/* ── Color helpers ─────────────────────────────────────────────────────── */
static uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static Rgb mix_rgb(Rgb a, Rgb b, double t) {
    Rgb o;
    o.r = clamp_u8((int)(a.r + (b.r - a.r) * t));
    o.g = clamp_u8((int)(a.g + (b.g - a.g) * t));
    o.b = clamp_u8((int)(a.b + (b.b - a.b) * t));
    return o;
}

static Rgb parse_hex_color(const char *s, Rgb fallback) {
    if (!s) return fallback;
    while (*s && (*s == '#' || isspace((unsigned char)*s))) s++;
    unsigned int v = 0;
    if (strlen(s) < 6 || sscanf(s, "%6x", &v) != 1) return fallback;
    Rgb r = { (uint8_t)((v >> 16) & 0xFF), (uint8_t)((v >> 8) & 0xFF), (uint8_t)(v & 0xFF) };
    return r;
}

static void build_palette(const GifSpec *sp, Rgb pal[PAL_SIZE]) {
    memset(pal, 0, sizeof(Rgb) * PAL_SIZE);
    Rgb white = {255, 255, 255};
    Rgb black = {8, 10, 14};
    pal[C_BG]        = sp->bg;
    pal[C_CARD]      = mix_rgb(sp->bg, white, 0.08);
    pal[C_BORDER]    = mix_rgb(sp->accent, sp->bg, 0.45);
    pal[C_ACCENT]    = sp->accent;
    pal[C_ACCENT_HI] = mix_rgb(sp->accent, white, 0.42);
    pal[C_ACCENT_LO] = mix_rgb(sp->accent, sp->bg, 0.65);
    pal[C_TEXT]      = sp->text;
    pal[C_SUBTEXT]   = mix_rgb(sp->text, sp->accent, 0.35);
    pal[C_SHADOW]    = mix_rgb(sp->bg, black, 0.55);
    pal[C_WHITE]     = white;
    pal[C_DARK]      = black;
    pal[C_GOLD]      = (Rgb){250, 204, 21};
    pal[C_RED]       = (Rgb){248, 113, 113};
    pal[C_GREEN]     = (Rgb){74, 222, 128};
    pal[C_CYAN]      = (Rgb){56, 189, 248};
    pal[C_PINK]      = (Rgb){244, 114, 182};
}

/* ── Frame renderer ────────────────────────────────────────────────────── */
static void render_frame(Canvas *c, const GifSpec *sp, int frame, int nframes) {
    double phase = (double)frame / (double)nframes;
    double wave  = sin(phase * 2.0 * M_PI);
    int w = c->w, h = c->h;

    memset(c->px, C_BG, (size_t)(w * h));
    /* Outer card with subtle pulsing border */
    fill_round_rect(c, 4, 4, w - 8, h - 8, 16, (wave > 0.0) ? C_ACCENT : C_BORDER);
    fill_round_rect(c, 7, 7, w - 14, h - 14, 13, C_CARD);

    int cx = w / 2;
    int cy = (int)(h * 0.36);

    if (strcmp(sp->anim, "check") == 0) {
        int r = 22 + (int)(2.0 * wave);
        fill_circle(c, cx, cy, r + 4, C_ACCENT_LO);
        fill_circle(c, cx, cy, r, C_ACCENT);
        draw_thick_line(c, cx - 10, cy + 1, cx - 3, cy + 8, 3, C_WHITE);
        draw_thick_line(c, cx - 3, cy + 8, cx + 11, cy - 8, 3, C_WHITE);
    } else if (strcmp(sp->anim, "rocket") == 0) {
        int dy = (int)(-5.0 * wave);
        /* Exhaust flame */
        fill_circle(c, cx, cy + 17 + dy, 6 + (frame % 2) * 2, C_GOLD);
        fill_circle(c, cx, cy + 21 + dy, 4, C_RED);
        /* Body */
        fill_round_rect(c, cx - 9, cy - 15 + dy, 18, 28, 8, C_WHITE);
        fill_circle(c, cx, cy - 15 + dy, 8, C_ACCENT);
        fill_circle(c, cx, cy - 3 + dy, 4, C_CYAN);
        /* Fins */
        draw_thick_line(c, cx - 9, cy + 6 + dy, cx - 16, cy + 14 + dy, 3, C_ACCENT);
        draw_thick_line(c, cx + 9, cy + 6 + dy, cx + 16, cy + 14 + dy, 3, C_ACCENT);
    } else if (strcmp(sp->anim, "bug") == 0) {
        int jiggle = (frame % 2 == 0) ? -2 : 2;
        fill_circle(c, cx, cy - 14, 7, C_ACCENT_HI);
        fill_round_rect(c, cx - 13, cy - 10, 26, 26, 12, C_ACCENT);
        fill_rect(c, cx - 1, cy - 8, 2, 22, C_DARK);
        for (int k = -1; k <= 1; k++) {
            int ly = cy + k * 7;
            draw_thick_line(c, cx - 12, ly, cx - 22, ly + jiggle * (k == 0 ? -1 : 1), 2, C_ACCENT_HI);
            draw_thick_line(c, cx + 12, ly, cx + 22, ly - jiggle * (k == 0 ? -1 : 1), 2, C_ACCENT_HI);
        }
    } else if (strcmp(sp->anim, "flame") == 0) {
        int sway = (int)(3.0 * wave);
        fill_circle(c, cx, cy + 8, 18, C_ACCENT);
        fill_circle(c, cx + sway, cy - 6, 13, C_ACCENT);
        fill_circle(c, cx - sway / 2, cy - 16, 7, C_ACCENT_HI);
        fill_circle(c, cx, cy + 9, 10, C_GOLD);
        fill_circle(c, cx - sway / 2, cy, 6, C_WHITE);
    } else if (strcmp(sp->anim, "coffee") == 0) {
        /* Mug */
        fill_round_rect(c, cx - 16, cy - 4, 28, 22, 5, C_WHITE);
        fill_rect(c, cx - 13, cy - 1, 22, 5, C_ACCENT);
        stroke_circle(c, cx + 14, cy + 7, 7, 3, C_WHITE);
        /* Rising steam */
        for (int s = -1; s <= 1; s++) {
            int sx = cx - 2 + s * 8 + (int)(2.0 * sin((phase + s * 0.3) * 2.0 * M_PI));
            int sy = cy - 11 - ((frame + (s + 1) * 4) % 10);
            fill_circle(c, sx, sy, 2, C_ACCENT_HI);
        }
    } else if (strcmp(sp->anim, "progress") == 0) {
        int bw = w - 34, bx = 17, by = cy - 7, bh = 16;
        fill_round_rect(c, bx, by, bw, bh, 7, C_ACCENT_LO);
        int fill_w = 14 + (int)((bw - 18) * ((double)(frame + 1) / (double)nframes));
        fill_round_rect(c, bx + 2, by + 2, fill_w, bh - 4, 5, C_ACCENT);
        fill_circle(c, bx + fill_w - 2, by + bh / 2, 4, C_ACCENT_HI);
    } else if (strcmp(sp->anim, "merge") == 0) {
        int dot_y = cy + 12 - (int)(22.0 * phase);
        draw_thick_line(c, cx - 12, cy - 14, cx - 12, cy + 14, 2, C_ACCENT_HI);
        draw_thick_line(c, cx + 12, cy + 12, cx - 12, cy - 6, 2, C_ACCENT);
        fill_circle(c, cx - 12, cy - 14, 6, C_ACCENT);
        fill_circle(c, cx - 12, cy + 14, 6, C_ACCENT);
        fill_circle(c, cx + 12, cy + 12, 6, C_ACCENT_HI);
        fill_circle(c, cx - 12, dot_y, 3, C_WHITE);
    } else if (strcmp(sp->anim, "party") == 0) {
        static const uint8_t cols[4] = {C_GOLD, C_CYAN, C_GREEN, C_PINK};
        for (int p = 0; p < 8; p++) {
            double ang = (p * M_PI / 4.0) + phase * 2.0 * M_PI;
            int rad = 10 + ((frame * 2 + p * 3) % 16);
            int px = cx + (int)(cos(ang) * rad);
            int py = cy + (int)(sin(ang) * rad);
            fill_circle(c, px, py, 3, cols[p % 4]);
        }
        fill_circle(c, cx, cy, 8 + (frame % 2), C_ACCENT);
        fill_circle(c, cx, cy, 4, C_GOLD);
    } else if (strcmp(sp->anim, "eyes") == 0) {
        int look = (int)(5.0 * wave);
        fill_circle(c, cx - 15, cy, 12, C_WHITE);
        fill_circle(c, cx + 15, cy, 12, C_WHITE);
        fill_circle(c, cx - 15 + look, cy, 5, C_DARK);
        fill_circle(c, cx + 15 + look, cy, 5, C_DARK);
        fill_circle(c, cx - 16 + look, cy - 2, 2, C_CYAN);
        fill_circle(c, cx + 14 + look, cy - 2, 2, C_CYAN);
    } else { /* spinner */
        for (int i = 0; i < 8; i++) {
            double ang = i * (M_PI / 4.0);
            int px = cx + (int)(cos(ang) * 16.0);
            int py = cy + (int)(sin(ang) * 16.0);
            int dist = (i - (frame * 8 / nframes) + 8) % 8;
            uint8_t col = (dist == 0) ? C_WHITE : (dist <= 2 ? C_ACCENT_HI : C_ACCENT_LO);
            fill_circle(c, px, py, (dist == 0) ? 5 : 3, col);
        }
    }

    /* Title & Subtitle */
    int title_scale = (strlen(sp->title) <= 5) ? 3 : 2;
    draw_text_centered(c, (int)(h * 0.72), sp->title, title_scale, C_TEXT, C_SHADOW);
    if (sp->subtitle[0])
        draw_text_centered(c, (int)(h * 0.87), sp->subtitle, 1, C_SUBTEXT, C_SHADOW);
}

/* ── Pure-C GIF89a LZW encoder ─────────────────────────────────────────── */
typedef struct {
    FILE *fp;
    uint8_t block[255];
    int block_len;
    uint32_t bit_buf;
    int bit_cnt;
} LzwWriter;

static void lzw_flush_block(LzwWriter *w) {
    if (w->block_len > 0) {
        fputc(w->block_len, w->fp);
        fwrite(w->block, 1, (size_t)w->block_len, w->fp);
        w->block_len = 0;
    }
}

static void lzw_emit(LzwWriter *w, int code, int bits) {
    w->bit_buf |= ((uint32_t)code << w->bit_cnt);
    w->bit_cnt += bits;
    while (w->bit_cnt >= 8) {
        w->block[w->block_len++] = (uint8_t)(w->bit_buf & 0xFF);
        w->bit_buf >>= 8;
        w->bit_cnt -= 8;
        if (w->block_len == 255) lzw_flush_block(w);
    }
}

static void write_lzw_frame(FILE *fp, const uint8_t *px, int npix) {
    enum { CLEAR = 64, EOI = 65, MAX_CODE = 4096 };
    static int16_t child[MAX_CODE][PAL_SIZE];

    fputc(PAL_BITS, fp); /* LZW minimum code size = 6 */
    LzwWriter w;
    memset(&w, 0, sizeof(w));
    w.fp = fp;

    memset(child, -1, sizeof(child));
    int next_code = EOI + 1;
    int code_bits = PAL_BITS + 1;
    lzw_emit(&w, CLEAR, code_bits);

    int prefix = px[0] & (PAL_SIZE - 1);
    for (int i = 1; i < npix; i++) {
        int k = px[i] & (PAL_SIZE - 1);
        int next = child[prefix][k];
        if (next >= 0) {
            prefix = next;
        } else {
            lzw_emit(&w, prefix, code_bits);
            if (next_code < MAX_CODE) {
                child[prefix][k] = (int16_t)next_code++;
                if (next_code > (1 << code_bits) && code_bits < 12)
                    code_bits++;
            } else {
                lzw_emit(&w, CLEAR, code_bits);
                memset(child, -1, sizeof(child));
                next_code = EOI + 1;
                code_bits = PAL_BITS + 1;
            }
            prefix = k;
        }
    }
    lzw_emit(&w, prefix, code_bits);
    lzw_emit(&w, EOI, code_bits);
    if (w.bit_cnt > 0) {
        w.block[w.block_len++] = (uint8_t)(w.bit_buf & 0xFF);
        w.bit_cnt = 0;
    }
    lzw_flush_block(&w);
    fputc(0x00, fp); /* Block terminator */
}

static void put_u16_le(FILE *fp, uint16_t v) {
    fputc((int)(v & 0xFF), fp);
    fputc((int)((v >> 8) & 0xFF), fp);
}

static int write_animated_gif(const char *path, const GifSpec *sp, int size, int nframes, int delay_cs) {
    FILE *fp = fopen(path, "wb");
    if (!fp) { perror(path); return 1; }

    Rgb pal[PAL_SIZE];
    build_palette(sp, pal);

    /* Header + Logical Screen Descriptor */
    fwrite("GIF89a", 1, 6, fp);
    put_u16_le(fp, (uint16_t)size);
    put_u16_le(fp, (uint16_t)size);
    fputc(0x80 | ((PAL_BITS - 1) << 4) | (PAL_BITS - 1), fp); /* GCT flag + 64 colors */
    fputc(0x00, fp); /* bg index */
    fputc(0x00, fp); /* aspect */

    /* Global Color Table (64 * 3 bytes) */
    for (int i = 0; i < PAL_SIZE; i++) {
        fputc(pal[i].r, fp);
        fputc(pal[i].g, fp);
        fputc(pal[i].b, fp);
    }

    /* NETSCAPE2.0 infinite loop extension */
    static const uint8_t netscape[] = {
        0x21, 0xFF, 0x0B,
        'N','E','T','S','C','A','P','E','2','.','0',
        0x03, 0x01, 0x00, 0x00, 0x00
    };
    fwrite(netscape, 1, sizeof(netscape), fp);

    Canvas cv;
    cv.w = size;
    cv.h = size;
    for (int f = 0; f < nframes; f++) {
        render_frame(&cv, sp, f, nframes);
        /* Graphic Control Extension */
        fputc(0x21, fp); fputc(0xF9, fp); fputc(0x04, fp);
        fputc(0x04, fp); /* dispose: none */
        put_u16_le(fp, (uint16_t)delay_cs);
        fputc(0x00, fp); /* transparent index unused */
        fputc(0x00, fp);

        /* Image Descriptor */
        fputc(0x2C, fp);
        put_u16_le(fp, 0); put_u16_le(fp, 0);
        put_u16_le(fp, (uint16_t)size);
        put_u16_le(fp, (uint16_t)size);
        fputc(0x00, fp); /* no local color table */

        write_lzw_frame(fp, cv.px, size * size);
    }

    fputc(0x3B, fp); /* Trailer */
    fclose(fp);
    return 0;
}

/* ── Config parser (tools/gifs-design.conf) ────────────────────────────── */
static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

int main(int argc, char **argv) {
    const char *conf_path = (argc > 1) ? argv[1] : "tools/gifs-design.conf";
    const char *out_dir   = (argc > 2) ? argv[2] : "data/gifs";
    const char *out_txt   = (argc > 3) ? argv[3] : "data/gifs.txt";

    FILE *fp = fopen(conf_path, "r");
    if (!fp) { perror(conf_path); return 1; }

    int size = 128, frames = 12, delay_cs = 8;
    GifSpec specs[MAX_GIFS];
    int nspecs = 0;
    GifSpec *cur = NULL;

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        char *s = trim(line);
        if (!*s || *s == '#') continue;
        if (*s == '[') {
            char *end = strchr(s, ']');
            if (!end || nspecs >= MAX_GIFS) continue;
            *end = '\0';
            cur = &specs[nspecs++];
            memset(cur, 0, sizeof(*cur));
            copy_str(cur->id, sizeof(cur->id), trim(s + 1));
            copy_str(cur->title, sizeof(cur->title), cur->id);
            copy_str(cur->anim, sizeof(cur->anim), "spinner");
            cur->bg     = (Rgb){18, 22, 32};
            cur->accent = (Rgb){56, 189, 248};
            cur->text   = (Rgb){255, 255, 255};
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = trim(s);
        char *v = trim(eq + 1);
        if (!cur) {
            if (strcmp(k, "size") == 0) size = atoi(v);
            else if (strcmp(k, "frames") == 0) frames = atoi(v);
            else if (strcmp(k, "delay_cs") == 0) delay_cs = atoi(v);
        } else {
            if (strcmp(k, "shortcuts") == 0) copy_str(cur->shortcuts, sizeof(cur->shortcuts), v);
            else if (strcmp(k, "title") == 0) copy_str(cur->title, sizeof(cur->title), v);
            else if (strcmp(k, "subtitle") == 0) copy_str(cur->subtitle, sizeof(cur->subtitle), v);
            else if (strcmp(k, "anim") == 0) copy_str(cur->anim, sizeof(cur->anim), v);
            else if (strcmp(k, "bg") == 0) cur->bg = parse_hex_color(v, cur->bg);
            else if (strcmp(k, "accent") == 0) cur->accent = parse_hex_color(v, cur->accent);
            else if (strcmp(k, "text") == 0) cur->text = parse_hex_color(v, cur->text);
        }
    }
    fclose(fp);

    if (size < 64) size = 64;
    if (size > MAX_SIZE) size = MAX_SIZE;
    if (frames < 2) frames = 2;
    if (frames > MAX_FRAMES) frames = MAX_FRAMES;
    if (delay_cs < 2) delay_cs = 2;

    mkdir(out_dir, 0755);

    FILE *tf = fopen(out_txt, "w");
    if (!tf) { perror(out_txt); return 1; }
    fprintf(tf, "# GoTV bundled Developer GIF shortcuts (generated from %s via `make gifs`)\n", conf_path);
    fprintf(tf, "# Users can customize or add their own *.gif files in gifs/\n");

    for (int i = 0; i < nspecs; i++) {
        char out_path[512];
        int pn = snprintf(out_path, sizeof(out_path), "%s/%.63s.gif", out_dir, specs[i].id);
        if (pn < 0 || (size_t)pn >= sizeof(out_path)) {
            fprintf(stderr, "path too long for %s\n", specs[i].id);
            fclose(tf);
            return 1;
        }
        if (write_animated_gif(out_path, &specs[i], size, frames, delay_cs) != 0) {
            fclose(tf);
            return 1;
        }
        char sc_buf[256];
        copy_str(sc_buf, sizeof(sc_buf), specs[i].shortcuts[0] ? specs[i].shortcuts : specs[i].id);
        char *p = sc_buf;
        while (*p) {
            char *comma = strchr(p, ',');
            if (comma) *comma = '\0';
            char *tok = trim(p);
            if (*tok) {
                if (tok[0] == ':' && tok[1] == ':')
                    fprintf(tf, "%s=%s.gif\n", tok, specs[i].id);
                else
                    fprintf(tf, "::%s=%s.gif\n", tok + (tok[0] == ':' ? 1 : 0), specs[i].id);
            }
            if (!comma) break;
            p = comma + 1;
        }
    }
    fclose(tf);
    printf("Generated %d animated GIFs (%dx%d, %d frames) -> %s & %s\n",
           nspecs, size, size, frames, out_dir, out_txt);
    return 0;
}
