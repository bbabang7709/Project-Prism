/*
 * UI helpers shared by the HUD, the start menu and the editor: panels, translucent shading,
 * chips and key caps drawn into the terminal cell buffer (g_back), plus one colour palette
 * so every screen looks the same.
 *
 * Style: flat dark surfaces, one accent colour, few frames. Over the 3D view the panels are
 * translucent: the cells under them are darkened (ui_shade) and text keeps each cell's colour
 * as its background (bg = UI_CLEAR), so the scene shows through around the letters.
 */
#ifndef PRISM_GAME_UI_H
#define PRISM_GAME_UI_H

#include <stdint.h>

/* palette */
#define UI_BG       0x0C0E12u           /* menu background */
#define UI_BAR      0x12151Bu           /* solid bars */
#define UI_PANEL    0x161A21u           /* solid panels */
#define UI_PANEL_HI 0x222833u           /* selected row */
#define UI_LINE     0x2C3340u           /* dividers and thin frames */
#define UI_KEY      0x2F3644u           /* key cap background */
#define UI_TEXT     0xE4E8EFu
#define UI_DIM      0x8C94A3u
#define UI_FAINT    0x4F5767u
#define UI_ACCENT   0x7CC6FFu           /* the one accent: selection, focus, values */
#define UI_GOLD     0xFFCF70u           /* hints and records */
#define UI_OK       0x6FD99Bu           /* solved, open */
#define UI_WARN     0xFF9F6Au           /* errors */
#define UI_COOP     0xB7A4FFu           /* two-player tag */
#define UI_CLEAR    0xFF000000u         /* as a background: keep each cell's own colour (text over the scene) */

void ui_fill(int x, int y, int w, int h, uint32_t bg);
/* darken the cells (x, y, w x h) by amount/256 toward a near-black: a translucent panel over the scene */
void ui_shade(int x, int y, int w, int h, int amount);
/* term_text that also takes bg = UI_CLEAR; returns the width used */
int ui_text(int x, int y, uint32_t fg, uint32_t bg, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
/* like ui_text but never wider than maxw cells (cut at a whole character) */
int ui_text_clip(int x, int y, uint32_t fg, uint32_t bg, int maxw, const char *s);
/* a panel with a rounded frame in colour fg; title (may be NULL) sits in the top border */
void ui_frame(int x, int y, int w, int h, uint32_t fg, uint32_t bg, const char *title);
/* only the frame cells (the inside is left as it is) */
void ui_border(int x, int y, int w, int h, uint32_t fg, uint32_t bg, const char *title);
void ui_hline(int x, int y, int w, uint32_t fg, uint32_t bg);
/* " text " on its own background; returns the width used */
int ui_chip(int x, int y, uint32_t fg, uint32_t bg, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
/* key caps: pairs of { key, label } drawn as [key] label  [key] label ...; pairs that do not fit are left out.
 * returns the width used */
int ui_keys(int x, int y, uint32_t bg, const char *const *pairs, int npairs);
/* width ui_keys would use */
int ui_keys_w(const char *const *pairs, int npairs);
void ui_center(int y, uint32_t fg, uint32_t bg, const char *s);
/* a thin meter: filled part in fg, the rest faint (w cells) */
void ui_meter(int x, int y, int w, float frac, uint32_t fg, uint32_t bg);
/* the whole screen: "window too small" notice */
void ui_too_small(void);

/* the PRISM title in block letters (UI_LOGO_W x UI_LOGO_H cells) */
#define UI_LOGO_W 29
#define UI_LOGO_H 4
void ui_logo(int x, int y, uint32_t bg);

#endif
