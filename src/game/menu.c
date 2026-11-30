#include "game/menu.h"

#include <stdio.h>
#include <string.h>
#include "game/progress.h"
#include "platform/input.h"
#include "platform/terminal.h"
#include "game/ui.h"
#include "world/world.h"

enum { IT_SOLO, IT_HOST, IT_JOIN, IT_EDIT, IT_HELP, IT_QUIT, NITEM };

static int s_sel;                       /* selected item */
static int s_solo[MAXLEVEL], s_nsolo;   /* rooms playable solo (g_levels indices) */
static int s_room_solo, s_room_host;    /* chosen start room: index into s_solo, g_levels index */
static int s_room_edit;                 /* room to edit: g_levels index, s_nall = new room */
static char s_names[MAXLEVEL][64];
static int s_coop[MAXLEVEL], s_nall;
static int s_best[MAXLEVEL];            /* fewest moves per room (-1 if unsolved) */
static int s_opened;                    /* first time the menu opens (start at the first unsolved room) */
static char s_addr[64];                 /* address to join */
static int s_editing;                   /* typing the address */
static char s_msg[160];

void menu_message(const char *msg) { snprintf(s_msg, sizeof s_msg, "%s", msg ? msg : ""); }

void menu_open(const char *msg)
{
    s_nall = g_nlevels;
    s_nsolo = 0;
    for (int i = 0; i < g_nlevels; i++) {
        memcpy(s_names[i], g_levels[i].name, sizeof s_names[i]);
        s_names[i][sizeof s_names[i] - 1] = 0;
        s_coop[i] = g_levels[i].coop;
        s_best[i] = progress_best(g_levels[i].file);
        if (!g_levels[i].coop) s_solo[s_nsolo++] = i;
    }
    if (!s_opened) {                                      /* continue: solo starts at the first unsolved room */
        s_opened = 1;
        for (int k = 0; k < s_nsolo; k++)
            if (s_best[s_solo[k]] < 0) { s_room_solo = k; break; }
    }
    if (s_room_solo >= s_nsolo) s_room_solo = 0;
    if (s_room_host >= s_nall) s_room_host = 0;
    if (s_room_edit > s_nall) s_room_edit = s_nall;
    s_editing = 0;
    menu_message(msg);
}

MenuChoice menu_key(int vk)
{
    MenuChoice c = { MENU_NONE, 0, NULL };
    if (s_editing) {
        if (vk == VK_BACK) { size_t n = strlen(s_addr); if (n) s_addr[n - 1] = 0; }
        else if (vk == VK_ESC) s_editing = 0;
        else if (vk == VK_ENTER) {
            s_editing = 0;
            if (s_addr[0]) { c.what = MENU_JOIN; c.addr = s_addr; }
        }
        return c;
    }
    switch (vk) {
    case VK_UP: s_sel = (s_sel + NITEM - 1) % NITEM; s_msg[0] = 0; break;
    case VK_DOWN: s_sel = (s_sel + 1) % NITEM; s_msg[0] = 0; break;
    case VK_LEFT:
    case VK_RIGHT: {
        int d = vk == VK_LEFT ? -1 : 1;
        if (s_sel == IT_SOLO && s_nsolo) s_room_solo = (s_room_solo + d + s_nsolo) % s_nsolo;
        if (s_sel == IT_HOST && s_nall) s_room_host = (s_room_host + d + s_nall) % s_nall;
        if (s_sel == IT_EDIT) s_room_edit = (s_room_edit + d + s_nall + 1) % (s_nall + 1);
        break;
    }
    case VK_ENTER:
        if (s_sel == IT_SOLO && s_nsolo) { c.what = MENU_SOLO; c.level = s_room_solo; }
        else if (s_sel == IT_SOLO) menu_message("혼자 할 수 있는 방이 없어요");
        else if (s_sel == IT_HOST) { c.what = MENU_HOST; c.level = s_room_host; }
        else if (s_sel == IT_EDIT) { c.what = MENU_EDIT; c.level = s_room_edit < s_nall ? s_room_edit : -1; }
        else if (s_sel == IT_JOIN) { s_editing = 1; s_msg[0] = 0; }
        else if (s_sel == IT_QUIT) c.what = MENU_QUIT;
        break;                                            /* controls: already shown beside the list */
    case VK_ESC: c.what = MENU_QUIT; break;
    }
    return c;
}

void menu_text(int ch)
{
    if (!s_editing || ch == ' ' || ch > 126) return;     /* addresses are ASCII only */
    size_t n = strlen(s_addr);
    if (n + 1 < sizeof s_addr) { s_addr[n] = (char)ch; s_addr[n + 1] = 0; }
}

/* ---------- drawing ---------- */

#define PANEL_H 12                      /* rows of the item list and of the panel beside it */

/* a scrolling list of rooms in the side panel.
 * idx[k] = g_levels index of row k (-1 = "new room"), sel = selected row */
static void draw_rooms(int x, int y, int w, int rows, const int *idx, int n, int sel, int coop_tag)
{
    int first = sel - rows / 2;
    if (first > n - rows) first = n - rows;
    if (first < 0) first = 0;
    for (int r = 0; r < rows && first + r < n; r++) {
        int k = first + r, lv = idx[k], on = k == sel;
        uint32_t bg = on ? UI_PANEL_HI : UI_BG;
        ui_fill(x, y + r, w, 1, bg);
        if (on) ui_text(x, y + r, UI_ACCENT, bg, "▌");
        if (lv < 0) { ui_text(x + 2, y + r, on ? UI_TEXT : UI_DIM, bg, "+ 새 방 만들기"); continue; }
        ui_text(x + 2, y + r, on ? UI_ACCENT : UI_FAINT, bg, "%02d", world_room_number(lv));
        char right[32] = "";
        uint32_t rc = UI_DIM;
        if (coop_tag && s_coop[lv]) { snprintf(right, sizeof right, "2인"); rc = UI_COOP; }
        else if (s_best[lv] >= 0) { snprintf(right, sizeof right, "✓ %d번", s_best[lv]); rc = on ? UI_GOLD : UI_DIM; }
        int rw = term_str_w(right);
        ui_text_clip(x + 6, y + r, on ? UI_TEXT : UI_DIM, bg, w - 8 - rw, s_names[lv]);
        if (rw) ui_text(x + w - 1 - rw, y + r, rc, bg, "%s", right);
    }
    if (first > 0) ui_text(x + w - 1, y - 1, UI_FAINT, UI_BG, "▲");
    if (first + rows < n) ui_text(x + w - 1, y + rows, UI_FAINT, UI_BG, "▼");
}

static void draw_controls(int x, int y, int w)
{
    static const char *ROWS[][2] = {
        { "W A S D", "걷기 · Shift 달리기" },
        { "Space", "점프" },
        { "방향키", "시선 · 내려다보기에서 카메라" },
        { "F  클릭", "들기 / 내려놓기" },
        { "Q E  휠", "거울을 22.5°씩 돌리기" },
        { "Tab  + -", "시점 바꾸기 · 확대/축소" },
        { "Z  R", "되돌리기 / 처음 상태로" },
        { "I", "힌트 (안내자가 길을 알려 줌)" },
        { "V", "마우스 시선 (Windows 도우미)" },
        { "H G P", "도움말 줄 · 화면 방식 · 성능" },
    };
    int n = (int)(sizeof ROWS / sizeof ROWS[0]);
    for (int i = 0; i < n && i < PANEL_H; i++) {
        ui_text(x, y + i, UI_TEXT, UI_BG, "%s", ROWS[i][0]);
        ui_text_clip(x + 11, y + i, UI_DIM, UI_BG, w - 11, ROWS[i][1]);
    }
}

void menu_draw(int frame)
{
    if (g_cols < 80 || g_rows < 24) { ui_too_small(); term_present(); return; }
    ui_fill(0, 0, g_cols, g_rows, UI_BG);

    int cw = g_cols - 8 < 104 ? g_cols - 8 : 104, x0 = (g_cols - cw) / 2;
    int lw = 24, rx = x0 + lw + 4, rw = x0 + cw - rx;    /* item list on the left, details on the right */
    int top = (g_rows - 1 - 21) / 2;
    if (top < 1) top = 1;

    /* title, and progress on the right */
    ui_logo(x0, top, UI_BG);
    int sx = ui_text(x0, top + 5, UI_TEXT, UI_BG, "빛의 신전");
    ui_text(x0 + sx, top + 5, UI_DIM, UI_BG, "   터미널 3D 광학 퍼즐");
    int solved = 0;
    for (int i = 0; i < s_nsolo; i++) solved += s_best[s_solo[i]] >= 0;
    if (s_nsolo && rw >= 20) {
        char v[32];
        snprintf(v, sizeof v, "%d / %d", solved, s_nsolo);
        int vx = x0 + cw - term_str_w(v);
        ui_text(vx - 6, top + 1, UI_DIM, UI_BG, "푼 방");
        ui_text(vx, top + 1, solved == s_nsolo ? UI_OK : UI_TEXT, UI_BG, "%s", v);
        uint32_t bar = solved == s_nsolo ? UI_OK : UI_ACCENT;
        ui_meter(x0 + cw - 18, top + 2, 18, (float)solved / (float)s_nsolo, bar, UI_BG);
    }

    /* items */
    static const char *LABEL[NITEM] = { "혼자 하기", "호스트로 시작", "참가하기", "방 만들기", "조작법", "끝내기" };
    int iy = top + 8;
    for (int i = 0; i < NITEM; i++) {
        int y = iy + i * 2, on = i == s_sel;
        if (on) {
            ui_fill(x0, y, lw, 1, UI_PANEL_HI);
            ui_text(x0, y, UI_ACCENT, UI_PANEL_HI, "▌");
        }
        int w = ui_text(x0 + 3, y, on ? UI_TEXT : UI_DIM, on ? UI_PANEL_HI : UI_BG, "%s", LABEL[i]);
        if (i == IT_HOST || i == IT_JOIN)
            ui_text(x0 + 4 + w, y, on ? UI_COOP : UI_FAINT, on ? UI_PANEL_HI : UI_BG, "2인");
    }
    for (int j = 0; j < PANEL_H - 1; j++) ui_text(rx - 2, iy + j, UI_LINE, UI_BG, "│");

    /* details of the selected item */
    static const char *DESC[NITEM] = {
        "혼자서 방을 차례로 풀어요",
        "다른 사람이 참가하면 둘이서 풀어요",
        "호스트의 주소로 접속해요",
        "방을 고치거나 새로 만들어요",
        "",
        "게임을 끝내요",
    };
    if (DESC[s_sel][0]) ui_text_clip(rx, iy, UI_DIM, UI_BG, rw, DESC[s_sel]);
    int ly = iy + 2, lrows = PANEL_H - 4;
    static int idx[MAXLEVEL + 1];
    if (s_sel == IT_SOLO && s_nsolo) {
        for (int k = 0; k < s_nsolo; k++) idx[k] = s_solo[k];
        draw_rooms(rx, ly, rw, lrows, idx, s_nsolo, s_room_solo, 0);
    } else if (s_sel == IT_HOST && s_nall) {
        for (int k = 0; k < s_nall; k++) idx[k] = k;
        draw_rooms(rx, ly, rw, lrows, idx, s_nall, s_room_host, 1);
    } else if (s_sel == IT_EDIT) {
        for (int k = 0; k < s_nall; k++) idx[k] = k;
        idx[s_nall] = -1;
        draw_rooms(rx, ly, rw, lrows, idx, s_nall + 1, s_room_edit, 0);
    } else if (s_sel == IT_JOIN) {
        int bw = rw < 40 ? rw : 40;
        ui_text(rx, ly, UI_DIM, UI_BG, "호스트 주소");
        ui_frame(rx, ly + 1, bw, 3, s_editing ? UI_ACCENT : UI_LINE, UI_PANEL, NULL);
        if (s_addr[0] || s_editing) {
            int w = ui_text_clip(rx + 2, ly + 2, UI_TEXT, UI_PANEL, bw - 5, s_addr);
            if (s_editing && (frame / 8) % 2) ui_text(rx + 2 + w, ly + 2, UI_ACCENT, UI_PANEL, "▏");
        } else {
            ui_text_clip(rx + 2, ly + 2, UI_FAINT, UI_PANEL, bw - 4, "예: 192.168.0.10");
        }
        const char *how = s_editing ? "Enter: 접속   ESC: 취소" : "Enter를 누르고 주소를 입력하세요";
        ui_text_clip(rx, ly + 5, UI_FAINT, UI_BG, rw, how);
        ui_text_clip(rx, ly + 6, UI_FAINT, UI_BG, rw, "포트를 바꿨다면 127.0.0.1:5462처럼 붙여요");
    } else if (s_sel == IT_HELP) {
        draw_controls(rx, iy, rw);
    }

    /* notice and key hints */
    if (s_msg[0]) ui_center(g_rows - 3, UI_GOLD, UI_BG, s_msg);
    term_bar(g_rows - 1, UI_BAR);
    static const char *KE[] = { "Enter", "접속", "Backspace", "지우기", "ESC", "취소" };
    static const char *KR[] = { "↑↓", "고르기", "←→", "방 바꾸기", "Enter", "시작", "ESC", "끝내기" };
    static const char *KM[] = { "↑↓", "고르기", "Enter", "선택", "ESC", "끝내기" };
    int kw;
    if (s_editing) kw = ui_keys(2, g_rows - 1, UI_BAR, KE, 3);
    else if (s_sel == IT_SOLO || s_sel == IT_HOST || s_sel == IT_EDIT) kw = ui_keys(2, g_rows - 1, UI_BAR, KR, 4);
    else kw = ui_keys(2, g_rows - 1, UI_BAR, KM, 3);
    /* screen resolution comes from the terminal's cell count */
    const char *tip = "더 선명하게: 창 최대화, Ctrl + -";
    int tw = term_str_w(tip);
    if (g_cols < 160 && 2 + kw + tw + 2 < g_cols) ui_text(g_cols - 2 - tw, g_rows - 1, UI_FAINT, UI_BAR, "%s", tip);
    term_present();
}
