/*
 * ui.c - panels, shading, chips, key caps and the title, drawn into the terminal cell buffer.
 */
#include "game/ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "platform/terminal.h"

void ui_fill(int x0, int y0, int w, int h, uint32_t bg)
{
    for (int y = y0; y < y0 + h && y < g_rows; y++)
        for (int x = x0; x < x0 + w && x < g_cols; x++)
            if (x >= 0 && y >= 0) g_back[y][x] = (VCell){ UI_TEXT, bg, " ", 0 };
}

/* a + (b - a) * k / 256, per channel */
static uint32_t mix(uint32_t a, uint32_t b, int k)
{
    uint32_t out = 0;
    for (int s = 0; s < 24; s += 8) {
        int ca = (int)(a >> s & 255), cb = (int)(b >> s & 255);
        out |= (uint32_t)(ca + (cb - ca) * k / 256) << s;
    }
    return out;
}

void ui_shade(int x0, int y0, int w, int h, int amount)
{
    for (int y = y0; y < y0 + h && y < g_rows; y++)
        for (int x = x0; x < x0 + w && x < g_cols; x++)
            if (x >= 0 && y >= 0) {
                VCell *v = &g_back[y][x];
                v->fg = mix(v->fg, 0x06080B, amount);
                v->bg = mix(v->bg, 0x06080B, amount);
            }
}

/* the colour a cell shows overall: a block character mixes its two colours, anything else shows its background */
static uint32_t cell_colour(int x, int y)
{
    const VCell *v = &g_back[y][x];
    if ((unsigned char)v->ch[0] == 0xE2 && (unsigned char)v->ch[1] == 0x96) return mix(v->fg, v->bg, 128);
    return v->bg;
}

static int text_keep_bg(int x, int y, uint32_t fg, const char *s)
{
    uint32_t keep[256];
    for (int i = 0; i < 256; i++) {
        int on_screen = x + i >= 0 && x + i < g_cols && y >= 0 && y < g_rows;
        keep[i] = on_screen ? cell_colour(x + i, y) : 0;
    }
    int w = term_text(x, y, fg, 0, "%s", s);
    for (int i = 0; i < w && i < 256; i++)
        if (x + i >= 0 && x + i < g_cols && y >= 0 && y < g_rows) g_back[y][x + i].bg = keep[i];
    return w;
}

int ui_text(int x, int y, uint32_t fg, uint32_t bg, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return bg == UI_CLEAR ? text_keep_bg(x, y, fg, buf) : term_text(x, y, fg, bg, "%s", buf);
}

int ui_text_clip(int x, int y, uint32_t fg, uint32_t bg, int maxw, const char *s)
{
    char buf[512];
    size_t n = 0;
    int w = 0;
    for (const char *p = s; *p && n + 5 < sizeof buf;) {
        int l = 1;
        while (p[l] && ((unsigned char)p[l] & 0xC0) == 0x80) l++;   /* one UTF-8 character */
        char one[8] = { 0 };
        memcpy(one, p, (size_t)(l < 7 ? l : 7));
        int cw = term_str_w(one);
        if (w + cw > maxw) break;
        memcpy(buf + n, p, (size_t)l);
        n += (size_t)l;
        w += cw;
        p += l;
    }
    buf[n] = 0;
    return ui_text(x, y, fg, bg, "%s", buf);
}

static void put(int x, int y, uint32_t fg, uint32_t bg, const char *ch)
{
    if (x < 0 || y < 0 || x >= g_cols || y >= g_rows) return;
    VCell *v = &g_back[y][x];
    if (bg == UI_CLEAR) bg = cell_colour(x, y);
    memset(v->ch, 0, sizeof v->ch);
    memcpy(v->ch, ch, strlen(ch) < sizeof v->ch ? strlen(ch) : sizeof v->ch - 1);
    v->fg = fg;
    v->bg = bg;
    v->wide = 0;
}

void ui_frame(int x, int y, int w, int h, uint32_t fg, uint32_t bg, const char *title)
{
    if (w < 2 || h < 2) return;
    ui_fill(x, y, w, h, bg);
    ui_border(x, y, w, h, fg, bg, title);
}

void ui_border(int x, int y, int w, int h, uint32_t fg, uint32_t bg, const char *title)
{
    if (w < 2 || h < 2) return;
    for (int i = 1; i < w - 1; i++) { put(x + i, y, fg, bg, "─"); put(x + i, y + h - 1, fg, bg, "─"); }
    for (int j = 1; j < h - 1; j++) { put(x, y + j, fg, bg, "│"); put(x + w - 1, y + j, fg, bg, "│"); }
    put(x, y, fg, bg, "╭"); put(x + w - 1, y, fg, bg, "╮");
    put(x, y + h - 1, fg, bg, "╰"); put(x + w - 1, y + h - 1, fg, bg, "╯");
    if (title && title[0]) ui_text(x + 2, y, UI_DIM, bg, " %s ", title);
}

void ui_hline(int x, int y, int w, uint32_t fg, uint32_t bg)
{
    for (int i = 0; i < w; i++) put(x + i, y, fg, bg, "─");
}

int ui_chip(int x, int y, uint32_t fg, uint32_t bg, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return ui_text(x, y, fg, bg, " %s ", buf);
}

static int pair_w(const char *const *pairs, int i)
{
    return term_str_w(pairs[2 * i]) + 2 + 1 + term_str_w(pairs[2 * i + 1]) + 2;
}

int ui_keys_w(const char *const *pairs, int n)
{
    int w = 0;
    for (int i = 0; i < n; i++) w += pair_w(pairs, i);
    return w;
}

int ui_keys(int x, int y, uint32_t bg, const char *const *pairs, int n)
{
    int x0 = x;
    for (int i = 0; i < n; i++) {
        if (x + pair_w(pairs, i) - 2 > g_cols) break;         /* a pair that does not fit is left out, not cut */
        x += ui_text(x, y, UI_TEXT, UI_KEY, " %s ", pairs[2 * i]);
        x += ui_text(x, y, UI_DIM, bg, " %s  ", pairs[2 * i + 1]);
    }
    return x - x0;
}

void ui_center(int y, uint32_t fg, uint32_t bg, const char *s)
{
    ui_text(g_cols / 2 - term_str_w(s) / 2, y, fg, bg, "%s", s);
}

void ui_meter(int x, int y, int w, float frac, uint32_t fg, uint32_t bg)
{
    int n = (int)(frac * (float)w + 0.5f);
    for (int i = 0; i < w; i++) put(x + i, y, i < n ? fg : UI_FAINT, bg, "━");
}

void ui_too_small(void)
{
    for (int r = 0; r < g_rows; r++) term_bar(r, UI_BG);
    term_text(2, 1, UI_TEXT, UI_BG, "창이 작아요");
    term_text(2, 2, UI_DIM, UI_BG, "80×24칸 이상이 필요해요 (지금 %d×%d)", g_cols, g_rows);
}

/* ---------- title ---------- */

/* 7 pixel rows per letter ('#' = on); I is one column wide, the others five */
static const char *const GLYPH[5][7] = {
    { "####.", "#...#", "#...#", "####.", "#....", "#....", "#...." },   /* P */
    { "####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#" },   /* R */
    { "#", "#", "#", "#", "#", "#", "#" },                                 /* I */
    { ".###.", "#...#", "#....", ".###.", "....#", "#...#", ".###." },   /* S */
    { "#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#" },   /* M */
};

/* light at the top, a little greyer at the bottom */
static uint32_t logo_row(int r) { return mix(0xF4F6FA, 0xA9B1BF, r * 256 / 6); }

void ui_logo(int x, int y, uint32_t bg)
{
    int cx = x;
    for (int L = 0; L < 5; L++) {
        int w = (int)strlen(GLYPH[L][0]);
        for (int c = 0; c < w; c++)
            for (int r = 0; r < 4; r++) {                     /* half blocks: pixel rows (0,1) (2,3) (4,5) (6,-) */
                int top = GLYPH[L][r * 2][c] == '#', bot = r * 2 + 1 < 7 && GLYPH[L][r * 2 + 1][c] == '#';
                if (top && bot) put(cx + c, y + r, logo_row(r * 2), logo_row(r * 2 + 1), "▀");
                else if (top) put(cx + c, y + r, logo_row(r * 2), bg, "▀");
                else if (bot) put(cx + c, y + r, logo_row(r * 2 + 1), bg, "▄");
                else put(cx + c, y + r, UI_TEXT, bg, " ");
            }
        cx += w + 2;
    }
}
