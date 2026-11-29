#define _GNU_SOURCE
#include "platform/input.h"

#include <string.h>
#include <unistd.h>
#include "platform/clock.h"

static InputHandlers g_h;
static uint8_t g_kdown[256];
static int64_t g_ktap[256], g_now;
static int g_win32;
static unsigned char g_in[4096];
static int g_in_len;
static int64_t g_esc_since;

void input_init(const InputHandlers *h) { g_h = *h; }
void input_set_time(int64_t now) { g_now = now; }
int input_held(int vk) { return g_kdown[vk] || g_ktap[vk] > g_now; }
int input_win32(void) { return g_win32; }

int input_esc_expired(void)
{
    if (!(g_in_len == 1 && g_in[0] == 27 && g_esc_since && g_now - g_esc_since > 60)) return 0;
    g_in_len = 0;                                        /* the lone ESC byte is used up */
    g_esc_since = 0;
    return 1;
}

static void key_event(int vk, int down)
{
    vk &= 255;
    if (down) {
        if (!g_kdown[vk]) g_h.press(vk);
        g_kdown[vk] = 1;
    } else {
        g_kdown[vk] = 0;
    }
}

/* for terminals that never report releases: fake "held" from key repeat */
static void key_tap(int vk)
{
    int was = g_ktap[vk] > g_now, walk = vk == 'W' || vk == 'A' || vk == 'S' || vk == 'D';
    if (!was || !walk) g_h.press(vk);                   /* only walking keys are "held"; others act on every press */
    g_ktap[vk] = g_now + (was ? 90 : 200);
}

static void text(int c) { if (g_h.text && c >= 32 && c != 127) g_h.text(c); }

/* collect UTF-8 bytes (Hangul etc.) from a plain terminal into one Unicode character */
static void utf8_byte(int c)
{
    static int cp, need;
    if (c < 0x80) { need = 0; return; }
    if ((c & 0xC0) == 0x80) {                           /* continuation byte */
        if (!need) return;
        cp = cp << 6 | (c & 0x3F);
        if (--need == 0) text(cp);
        return;
    }
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; need = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; need = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; need = 3; }
    else need = 0;
}

static void plain_char(int c)
{
    if (c >= 0x80) { utf8_byte(c); return; }
    utf8_byte(c);
    text(c);                                            /* the character for text fields */
    if (c == 3) g_h.quit();
    else if (c == '\r' || c == '\n') key_tap(VK_ENTER);
    else if (c == 127 || c == 8) key_tap(VK_BACK);
    else if (c >= 'a' && c <= 'z') key_tap(c - 32);
    else if (c >= 'A' && c <= 'Z') {
        /* a plain terminal never reports Shift alone: Shift+W arrives as 'W', so treat it as running */
        if (c == 'W' || c == 'A' || c == 'S' || c == 'D') key_tap(VK_SHIFT);
        key_tap(c);
    }
    else if (c == ' ') key_tap(VK_SPACE);
    else if (c == '\t') key_tap(VK_TAB);
    else if (c == '+' || c == '=') key_tap(VK_PLUS);
    else if (c == '-' || c == '_') key_tap(VK_MINUS);
}

static void csi(const unsigned char *p, int n, char fin)
{
    int prm[8] = { 0, 0, 0, 0, 0, 1, 0, 0 }, np = 0, priv = 0, any = 0;
    if (n > 0 && p[0] == '<') { priv = 1; p++; n--; }
    for (int i = 0; i < n && np < 8; i++) {
        if (p[i] == ';') { np++; any = 0; continue; }
        if (p[i] >= '0' && p[i] <= '9') {
            if (!any) prm[np] = 0;
            if (prm[np] < 1000000) prm[np] = prm[np] * 10 + (p[i] - '0');   /* a broken sequence's huge number */
            any = 1;
        }
    }
    if (fin == '_') {                                    /* win32-input-mode: Vk;Sc;Uc;Kd;Cs;Rc */
        g_win32 = 1;
        if (prm[0] == 'C' && prm[3] && (prm[4] & 0x0C)) g_h.quit();
        if (prm[3] && prm[2] >= 32) text(prm[2]);   /* a Unicode character (key repeat counts as text too) */
        if (prm[0] > 0) key_event(prm[0], prm[3]);
    } else if (priv && fin == 'M') {                     /* mouse: left click = take/place, wheel = rotate */
        if (prm[0] == 0) g_h.click();
        else if (prm[0] == 64) g_h.wheel(-1);
        else if (prm[0] == 65) g_h.wheel(1);
    } else if (fin >= 'A' && fin <= 'D' && !priv) {
        static const int vk[4] = { VK_UP, VK_DOWN, VK_RIGHT, VK_LEFT };
        key_tap(vk[fin - 'A']);
    } else if (fin == 'O' && n == 0) {                   /* the window lost focus: treat every key as released */
        memset(g_kdown, 0, sizeof g_kdown);
    }
}

void input_read(void)
{
    ssize_t n = read(STDIN_FILENO, g_in + g_in_len, sizeof g_in - (size_t)g_in_len);
    if (n > 0) g_in_len += (int)n;
    int i = 0;
    while (i < g_in_len) {
        unsigned char c = g_in[i];
        if (c != 27) { plain_char(c); i++; continue; }
        if (i + 1 >= g_in_len) { if (!g_esc_since) g_esc_since = now_ms(); break; }
        g_esc_since = 0;
        if (g_in[i + 1] != '[') { i++; continue; }
        int j = i + 2;
        while (j < g_in_len && !(g_in[j] >= 0x40 && g_in[j] <= 0x7E)) j++;
        if (j >= g_in_len) { if (g_in_len - i > 64) i = g_in_len; break; }
        csi(g_in + i + 2, j - (i + 2), (char)g_in[j]);
        i = j + 1;
    }
    memmove(g_in, g_in + i, (size_t)(g_in_len - i));
    g_in_len -= i;
}
