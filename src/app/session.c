/*
 * session.c - menu, game and editor sessions, and the keys that drive them.
 */
#define _GNU_SOURCE
#include "app/session.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "game/editor.h"
#include "game/game.h"
#include "game/hud.h"
#include "game/menu.h"
#include "game/progress.h"
#include "game/tutorial.h"
#include "game/verify.h"
#include "net/net.h"
#include "platform/bridge.h"
#include "platform/input.h"
#include "platform/terminal.h"
#include "world/watch.h"
#include "world/world.h"

#define MOUSE_SENS 0.0022f              /* view angle per mouse count (radians) */

enum { SCREEN_MENU, SCREEN_PLAY, SCREEN_EDIT };

static int s_screen = SCREEN_PLAY;
static int s_testing;                   /* test play from the editor (ESC goes back to the editor) */
static int s_look = 1;                  /* V: mouse look (while the mouse-lock helper is connected) */
static const char *s_level_dir;         /* --levels */
static int s_port = NET_PORT;           /* port used when hosting from the menu */
static int s_frame;

void session_configure(const Options *o)
{
    s_level_dir = o->level_dir;
    if (o->host_port) s_port = o->host_port;
}

/* ---------- level files ---------- */

/* the levels folder next to the executable (for running from another folder); 0 if not found */
static int load_levels_beside_exe(char *err, size_t errlen)
{
    char exe[512];
    ssize_t len = readlink("/proc/self/exe", exe, sizeof exe - 16);
    if (len <= 0) return 0;
    exe[len] = 0;
    char *slash = strrchr(exe, '/');
    if (!slash) return 0;
    strcpy(slash, "/levels");
    return world_load_levels(exe, err, errlen);
}

int session_load_levels(void)
{
    char err[512];
    int n;
    if (s_level_dir) {
        n = world_load_levels(s_level_dir, err, sizeof err);
        if (n == 0) snprintf(err, sizeof err, "%s: 방 파일(.lvl)이 없습니다", s_level_dir);
    } else {
        n = world_load_levels("levels", err, sizeof err);
        if (n == 0) n = load_levels_beside_exe(err, sizeof err);
        if (n == 0) {
            world_use_builtin();
            n = 1;
        }
    }
    if (n <= 0) {
        fprintf(stderr, "prism: %s\n", err);
        return 0;
    }
    return 1;
}

/* read the rooms again for a new session; solo play leaves out two-player rooms */
static void prepare_levels(int solo)
{
    session_load_levels();                                /* checked once at startup, so this does not fail */
    watch_loaded();                                       /* hot reload compares against this */
    if (solo) world_drop_coop();
}

/* the first message of a game, unless the room starts with an introduction card or the tutorial */
static void greet(const char *msg)
{
    if (!g_room_intro && !g_levels[g_cur_level].tutorial) game_message(g_me, "%s", msg);
}

/* ---------- starting and ending sessions ---------- */

static void go_menu(const char *msg)
{
    s_testing = 0;
    net_close();
    game_reset();
    prepare_levels(0);
    game_init(0);
    progress_load();                                      /* show solved rooms in the menu */
    menu_open(msg);
    s_screen = SCREEN_MENU;
}

static void start_solo(int level)
{
    game_reset();
    prepare_levels(1);
    g_play.record = 1;                                         /* record solved rooms in the progress file */
    game_init(level < g_nlevels ? level : 0);
    game_find_target(g_me);
    greet("거울을 들고, 놓고, 돌려서 모든 수정에 맞는 색의 빛을 보내세요");
    s_screen = SCREEN_PLAY;
}

static void start_host(int level)
{
    char err[256];
    game_reset();
    prepare_levels(0);
    g_play.record = 1;
    game_init(level < g_nlevels ? level : 0);
    if (net_host(s_port, err, sizeof err) < 0) {
        go_menu(err);
        return;
    }
    game_find_target(g_me);
    greet("다른 터미널에서 ./prism --join 주소 로 참가할 수 있어요");
    s_screen = SCREEN_PLAY;
}

static void start_join(const char *addr)
{
    char err[256], what[300];
    snprintf(what, sizeof what, "%s에 접속하는 중...", addr);
    menu_message(what);
    menu_draw(s_frame);                                   /* screen shown while waiting (up to 5 s) */
    game_reset();
    if (net_join(addr, err, sizeof err) < 0) {
        go_menu(err);
        return;
    }
    s_screen = SCREEN_PLAY;
}

/* open the level editor on room level (-1 = new room) */
static void start_edit(int level)
{
    game_reset();
    prepare_levels(0);
    int exists = level >= 0 && level < g_nlevels;
    Level src;
    if (exists) src = g_levels[level];
    editor_open(exists ? &src : NULL);
    s_screen = SCREEN_EDIT;
}

/* play the editor's room solo as it is */
static void start_test(void)
{
    Level lv = *editor_level();
    game_reset();
    g_levels[0] = lv;
    g_nlevels = 1;
    game_init(0);
    game_find_target(g_me);
    game_message(g_me, "시험 플레이: ESC를 누르면 에디터로 돌아가요");
    s_testing = 1;
    s_screen = SCREEN_PLAY;
}

static void back_to_editor(void)
{
    s_testing = 0;
    for (int i = 0; i < MAXPLAYER; i++) g_pl[i].on = 0;
    editor_resume();
    s_screen = SCREEN_EDIT;
}

void session_begin(const Options *o)
{
    if (net_mode() == NET_HOST) {
        greet("다른 터미널에서 ./prism --join 주소 로 참가할 수 있어요");
    } else if (net_mode() == NET_OFF && o->level_set) {
        game_find_target(g_me);
        greet("거울을 들고, 놓고, 돌려서 모든 수정에 맞는 색의 빛을 보내세요");
    } else if (net_mode() == NET_OFF) {
        go_menu(NULL);                                    /* no options: the start menu */
    }
}

void session_check_connection(void)
{
    if (!net_lost()) return;
    char why[160];
    snprintf(why, sizeof why, "%s", net_lost());
    go_menu(why);
}

/* ---------- level hot reload ---------- */

/* the room to show after a reload: the same file if it is still there, else the same number */
static int room_after_reload(const char *file, int old_cur)
{
    for (int i = 0; i < g_nlevels; i++)
        if (file[0] && !strcmp(g_levels[i].file, file)) return i;
    return old_cur < g_nlevels ? old_cur : g_nlevels - 1;
}

/* The level files changed on disk (world/watch.c): reload them. On a parse error keep the old rooms and show the error.
 * Only while playing solo or hosting; the editor and joiners pick changes up on their next start. */
static void reload_levels(void)
{
    static Level old[MAXLEVEL];
    char err[512], file[64];
    int old_n = g_nlevels, old_cur = g_cur_level;
    watch_loaded();
    if (s_screen != SCREEN_PLAY || s_testing || net_mode() == NET_CLIENT) return;

    memcpy(old, g_levels, sizeof old);
    snprintf(file, sizeof file, "%s", g_levels[g_cur_level].file);
    int n = world_load_levels(g_level_dir, err, sizeof err);
    if (n <= 0) {
        memcpy(g_levels, old, sizeof old);
        g_nlevels = old_n;
        if (n == 0) snprintf(err, sizeof err, "%s: 방 파일(.lvl)이 없습니다", g_level_dir);
        game_message(g_me, "방 파일 오류, 이전 방을 그대로 써요: %.200s", err);
        return;
    }
    if (net_mode() == NET_OFF) world_drop_coop();

    int idx = room_after_reload(file, old_cur);
    if (memcmp(&old[old_cur], &g_levels[idx], sizeof(Level)) == 0) {   /* another file changed: keep playing */
        g_cur_level = idx;
        game_message(g_me, "방 목록을 다시 읽었어요 (%d개)", g_nlevels);
        return;
    }
    for (int i = 0; i < MAXPLAYER; i++) {
        g_pl[i].carry = -1;
        g_pl[i].hint_t = 0;
    }
    game_init(idx);                                       /* rebuild the room from the new file */
    game_find_target(g_me);
    if (net_mode() == NET_HOST) net_level_changed();
    game_message(-1, "방 파일이 바뀌어 다시 만들었어요: %s", g_levels[idx].name);
}

/* ---------- keys ---------- */

/* this terminal player's action: a joiner sends it to the host, solo and host handle it here */
static void do_action(int act)
{
    if (net_mode() == NET_CLIENT) net_send_action(act);
    else game_action(g_me, act);
}

static void menu_press(int vk)
{
    MenuChoice c = menu_key(vk);
    switch (c.what) {
    case MENU_SOLO: start_solo(c.level); break;
    case MENU_HOST: start_host(c.level); break;
    case MENU_JOIN: start_join(c.addr); break;
    case MENU_EDIT: start_edit(c.level); break;
    case MENU_QUIT: g_quit = 1; break;
    }
}

static void editor_press(int vk)
{
    int r = editor_key(vk);
    if (r != EDIT_NONE) verify_cancel();                  /* leaving the editor: no child keeps running */
    if (r == EDIT_QUIT) go_menu(NULL);
    else if (r == EDIT_TEST) start_test();
}

static void toggle_mouse_look(void)
{
    if (!bridge_connected()) {                            /* nothing to toggle without the Windows mouse helper */
        game_message(g_me, "마우스 시선은 Windows에서 mouselock 도우미를 실행했을 때만 쓸 수 있어요");
        return;
    }
    s_look = !s_look;                                     /* the pointer lock follows (mouse_look_update) */
    if (s_look) game_message(g_me, "마우스 시선 켜짐: 마우스로 둘러봐요 (V로 끄기)");
    else game_message(g_me, "마우스 시선 꺼짐: 포인터가 풀렸어요 (V로 켜기)");
}

static void toggle_display_mode(void)
{
    hud_set_quad(!hud_quad());
    if (hud_quad()) game_message(g_me, "선명한 화면: 한 칸에 2×2 픽셀");
    else game_message(g_me, "반블록 화면: 한 칸에 1×2 픽셀 (블록 글자 이음매가 보이면)");
}

static void play_press(int vk)
{
    int leave = vk == VK_ESC || (g_play.cleared && vk == VK_ENTER);
    if (leave && s_testing) { back_to_editor(); return; }
    if (leave) { go_menu(NULL); return; }

    switch (vk) {
    case 'H': hud_toggle_help(); break;
    case 'P': hud_toggle_perf(); break;
    case 'V': toggle_mouse_look(); break;
    case 'G': toggle_display_mode(); break;
    case 'F': do_action(ACT_TAKE); break;
    case 'Q': do_action(ACT_ROT_LEFT); break;
    case 'E': do_action(ACT_ROT_RIGHT); break;
    case 'R': do_action(ACT_RESET); break;
    case 'Z': do_action(ACT_UNDO); break;
    case 'I': do_action(ACT_HINT); break;
    case VK_SPACE: do_action(ACT_JUMP); break;
    default: game_view_key(vk); break;                    /* Tab, arrows, + - */
    }
}

static void on_press(int vk)
{
    if (s_screen == SCREEN_MENU) menu_press(vk);
    else if (s_screen == SCREEN_EDIT) editor_press(vk);
    else play_press(vk);
}

static void on_click(void) { if (s_screen == SCREEN_PLAY) do_action(ACT_TAKE); }
static void on_wheel(int dir) { if (s_screen == SCREEN_PLAY) do_action(dir < 0 ? ACT_ROT_LEFT : ACT_ROT_RIGHT); }
static void on_quit(void) { g_quit = 1; }

static void on_text(int ch)
{
    if (s_screen == SCREEN_MENU) menu_text(ch);
    else if (s_screen == SCREEN_EDIT) editor_text(ch);
}

void session_input_init(void)
{
    input_init(&(InputHandlers){ on_press, on_click, on_wheel, on_quit, on_text });
}

/* ---------- mouse look ---------- */

/*
 * With the mouse-lock helper (tools/mouselock.c) connected, the mouse turns the view in first person.
 * The helper hides the pointer and pins it to the window centre on the game's L (lock), or frees it on U (unlock).
 * Outside first-person play (menu, editor, top-down) the pointer is left free.
 */
static void mouse_look_update(void)
{
    static int was_want = -1, was_conn = 0;
    int want = s_screen == SCREEN_PLAY && g_pl[g_me].fp && s_look;
    int conn = bridge_connected();
    /* tell the helper again when it (re)connects or the window comes to the front */
    if (want != was_want || conn != was_conn) {
        bridge_send(want ? 'L' : 'U');
        if (conn && !was_conn && s_screen == SCREEN_PLAY)
            game_message(g_me, "마우스 시선 연결됨: 마우스로 둘러봐요 (V로 끄기)");
        was_want = want;
        was_conn = conn;
    }
    int dx, dy;
    bridge_take_motion(&dx, &dy);
    g_look_local = want && conn;
    if (g_look_local && (dx || dy)) game_mouse_look(dx * MOUSE_SENS, dy * MOUSE_SENS);
}

/* ---------- each wake-up and each tick ---------- */

void session_update(int64_t now)
{
    if (input_esc_expired()) on_press(VK_ESC);            /* the ESC key alone (not the start of an escape sequence) */
    if (watch_due(now)) reload_levels();
    mouse_look_update();
}

void session_frame(int fps)
{
    if (s_screen == SCREEN_MENU) {
        menu_draw(s_frame++);
    } else if (s_screen == SCREEN_EDIT) {
        editor_tick();
        editor_draw(s_frame++);
    } else {
        if (net_mode() == NET_CLIENT) game_local_tick();
        else game_tick(1.0f / 30);
        net_after_tick();                                 /* host sends the state, joiner sends its keys */
        hud_draw(s_frame++, fps, net_status());
    }
}
