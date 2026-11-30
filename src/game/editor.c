#include "game/editor.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "game/game.h"
#include "game/hud.h"
#include "game/solve.h"
#include "game/ui.h"
#include "game/verify.h"
#include "optics/optics.h"
#include "platform/input.h"
#include "platform/terminal.h"
#include "renderer/renderer.h"

/* tools: the same characters as level maps; only '@' and '2' are not map characters (start, player 2 start) */
static const struct { char c; const char *name; } TOOLS[] = {
    { '#', "벽" }, { '|', "기둥" }, { 'g', "유리 블록" }, { 'D', "문" }, { '_', "발판" }, { '=', "창살" },
    { 'E', "광원" }, { 'P', "프리즘" }, { 'M', "거울" }, { 'S', "반투명 거울" },
    { 'b', "파랑 필터" }, { 'r', "빨강 필터" },
    { 'R', "빨강 수정" }, { 'G', "초록 수정" }, { 'B', "파랑 수정" }, { 'Y', "노랑 수정" },
    { 'C', "청록 수정" }, { 'V', "자홍 수정" }, { 'W', "흰 수정" },
    { 'O', "감지기" }, { 'T', "순간이동 고리" }, { 'K', "상자" }, { 'h', "전달 창구" },
    { 'w', "낮은 벽" }, { 'U', "빛 승강기" },
    { '@', "시작 위치" }, { '2', "2번 시작 위치 (나뉜 2인용 방)" },
};
#define NTOOL ((int)(sizeof TOOLS / sizeof TOOLS[0]))
static const char OBJ_CHARS[] = "EPMSbrRGBYCVWOTKU";   /* must match world.c */

static Level s_lv;                      /* room being edited */
static char s_file[64];                 /* file name to save as */
static int s_cx = 1, s_cz = 1;          /* cursor cell */
static int s_tool = 8;                  /* selected tool (mirror at first) */
static int s_dirty;                     /* there are unsaved changes */
static int s_quit_armed;                /* ESC pressed once (confirm leaving without saving) */
static int s_naming;                    /* typing a name */
static char s_old_name[64];
static char s_msg[200];

static void msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_msg, sizeof s_msg, fmt, ap);
    va_end(ap);
}

static const char *cell_name(char c)
{
    if (c == '.') return "바닥";
    for (int i = 0; i < NTOOL; i++)
        if (TOOLS[i].c == c) return TOOLS[i].name;
    return "?";
}

/* rebuild the world from the room being edited and compute the light (nobody in the room) */
static void apply(void)
{
    g_levels[0] = s_lv;
    g_nlevels = 1;
    g_cur_level = 0;
    load_level();
    for (int i = 0; i < MAXPLAYER; i++) g_pl[i].on = 0;
    game_simulate();
}

static void changed(void)
{
    s_dirty = 1;
    s_quit_armed = 0;
    if (verify_active()) {                                /* the answer would be for the room before this change */
        verify_cancel();
        msg("방이 바뀌어 풀이 확인을 취소했어요 (V로 다시 확인)");
    }
    apply();
}

void editor_open(const Level *src)
{
    if (src) {
        s_lv = *src;
        snprintf(s_file, sizeof s_file, "%s", src->file);
    } else {                                              /* new room: an empty walled room with a door on the right */
        memset(&s_lv, 0, sizeof s_lv);
        snprintf(s_lv.name, sizeof s_lv.name, "새 방");
        for (int z = 0; z < ROOM_D; z++)
            for (int x = 0; x < ROOM_W; x++)
                s_lv.map[z][x] = (x == 0 || z == 0 || x == ROOM_W - 1 || z == ROOM_D - 1) ? '#' : '.';
        s_lv.map[5][ROOM_W - 1] = s_lv.map[6][ROOM_W - 1] = 'D';
        s_lv.sx = 2; s_lv.sz = 6; s_lv.face = 'E';
        s_file[0] = 0;
    }
    if (!s_file[0]) world_new_file_name(s_file, sizeof s_file);
    s_cx = s_lv.sx; s_cz = s_lv.sz;
    s_dirty = s_quit_armed = s_naming = 0;
    apply();
    msg("방향키로 칸을 고르고 Enter로 놓으세요. V: 풀이 확인, T: 시험 플레이, S: 저장");
}

void editor_resume(void)
{
    apply();
    msg("시험 플레이에서 돌아왔어요");
}

const Level *editor_level(void) { return &s_lv; }

/* ---------- editing ---------- */

/* turn screen up/down/left/right into a cell step for the current camera angle */
static void move_cursor(int up, int right)
{
    float fx = sinf(g_cam.yaw), fz = cosf(g_cam.yaw), rx = cosf(g_cam.yaw), rz = -sinf(g_cam.yaw);
    float vx = fx * (float)up + rx * (float)right, vz = fz * (float)up + rz * (float)right;
    if (fabsf(vx) >= fabsf(vz)) s_cx += vx > 0 ? 1 : -1;
    else s_cz += vz > 0 ? 1 : -1;
    s_cx = s_cx < 0 ? 0 : s_cx >= ROOM_W ? ROOM_W - 1 : s_cx;
    s_cz = s_cz < 0 ? 0 : s_cz >= ROOM_D ? ROOM_D - 1 : s_cz;
}

static int count_objects(void)
{
    int n = 0;
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++) n += strchr(OBJ_CHARS, s_lv.map[z][x]) != NULL;
    return n;
}

static void place(void)
{
    char c = TOOLS[s_tool].c, *cell = &s_lv.map[s_cz][s_cx];
    int border = s_cx == 0 || s_cz == 0 || s_cx == ROOM_W - 1 || s_cz == ROOM_D - 1;
    if (c == '@') {
        if (*cell != '.') { msg("시작 위치는 빈 바닥에만 둘 수 있어요"); return; }
        s_lv.sx = s_cx; s_lv.sz = s_cz;
        msg("시작 위치를 (%d, %d)로 옮겼어요", s_cx, s_cz);
        changed();
        return;
    }
    if (c == '2') {                                       /* placing it again on the same cell removes it */
        if (s_lv.has_start2 && s_lv.sx2 == s_cx && s_lv.sz2 == s_cz) {
            s_lv.has_start2 = 0;
            msg("2번 시작 위치를 없앴어요 (2번 플레이어는 1번 옆에서 시작)");
        } else if (*cell != '.' || (s_cx == s_lv.sx && s_cz == s_lv.sz)) {
            msg("2번 시작 위치는 1번 시작 위치가 아닌 빈 바닥에만 둘 수 있어요");
            return;
        } else {
            s_lv.has_start2 = 1; s_lv.sx2 = s_cx; s_lv.sz2 = s_cz;
            if (!s_lv.face2) s_lv.face2 = 'W';
            s_lv.coop = 1;                                /* a player-2 start makes it a two-player room */
            msg("2번 시작 위치를 (%d, %d)로 옮겼어요. 2인용 방이 됩니다", s_cx, s_cz);
        }
        changed();
        return;
    }
    if (border && c != '#' && c != 'D') { msg("테두리에는 벽과 문만 놓을 수 있어요"); return; }
    if (s_cx == s_lv.sx && s_cz == s_lv.sz) { msg("시작 위치예요. 시작 위치를 먼저 옮기세요"); return; }
    if (s_lv.has_start2 && s_cx == s_lv.sx2 && s_cz == s_lv.sz2) { msg("2번 시작 위치예요. 먼저 옮기세요"); return; }
    if (*cell == c) return;
    if (c == 'T') {                                       /* at most one pair of portals */
        int n = 0;
        for (int z = 0; z < ROOM_D; z++)
            for (int x = 0; x < ROOM_W; x++) n += s_lv.map[z][x] == 'T';
        if (n >= 2) { msg("순간이동 고리는 한 쌍(2개)까지 놓을 수 있어요"); return; }
    }
    if (strchr(OBJ_CHARS, c) && !strchr(OBJ_CHARS, *cell) && count_objects() >= MAXOBJ) {
        msg("물체는 %d개까지 놓을 수 있어요", MAXOBJ);
        return;
    }
    *cell = c;
    s_lv.rot[s_cz][s_cx] = 0;
    s_lv.chan[s_cz][s_cx] = 0;
    msg("(%d, %d)에 %s", s_cx, s_cz, TOOLS[s_tool].name);
    changed();
}

static void erase(void)
{
    int border = s_cx == 0 || s_cz == 0 || s_cx == ROOM_W - 1 || s_cz == ROOM_D - 1;
    char want = border ? '#' : '.';
    if (s_lv.map[s_cz][s_cx] == want) return;
    s_lv.map[s_cz][s_cx] = want;
    s_lv.rot[s_cz][s_cx] = 0;
    s_lv.chan[s_cz][s_cx] = 0;
    msg("(%d, %d)를 %s", s_cx, s_cz, border ? "벽으로 되돌렸어요" : "지웠어요");
    changed();
}

static void rotate(int d)
{
    char c = s_lv.map[s_cz][s_cx];
    if (c != 'M' && c != 'S' && c != 'E') { msg("돌릴 수 있는 것은 거울, 반투명 거울, 광원이에요"); return; }
    s_lv.rot[s_cz][s_cx] = (signed char)((s_lv.rot[s_cz][s_cx] + d + 8) % 8);
    msg("%s 각도 %d (%s)", cell_name(c), s_lv.rot[s_cz][s_cx], c == 'E' ? "45도 단위" : "22.5도 단위");
    changed();
}

/* cycle the link number of a plate, gate or sensor 0 -> 1 -> 2 -> 3 -> 0; only equal numbers are linked */
static void cycle_link(void)
{
    char c = s_lv.map[s_cz][s_cx];
    if (!strchr("_=O", c) || !c) { msg("연결 번호는 발판, 창살, 감지기에만 붙일 수 있어요"); return; }
    s_lv.chan[s_cz][s_cx] = (signed char)((s_lv.chan[s_cz][s_cx] + 1) % 4);
    static const char *COL[4] = { "기본", "주황", "분홍", "하늘" };
    int link = s_lv.chan[s_cz][s_cx];
    msg("%s 연결 번호 %d (%s). 창살은 같은 번호의 발판·감지기가 모두 켜져야 열려요", cell_name(c), link, COL[link]);
    changed();
}

static void show_answer(const VerifyResult *r)
{
    if (r->answer == VERIFY_STARTS_SOLVED) {
        msg("처음부터 풀려 있어요. 거울 각도를 바꿔 풀리지 않은 상태로 시작하게 하세요");
    } else if (r->answer == VERIFY_NO_SOLUTION) {
        msg("거울 각도만으로는 풀 수 없어요 (물체를 옮겨야 풀리거나, 풀 수 없는 방)");
    } else {
        char sol[160] = "";
        size_t n = 0;
        for (int i = 0; i < r->n && n < sizeof sol - 24; i++)
            n += (size_t)snprintf(sol + n, sizeof sol - n, " (%d,%d)→%d",
                                  r->mirror[i].x, r->mirror[i].z, r->mirror[i].rot);
        msg("풀 수 있어요! 정답 각도:%s", sol);
    }
}

/* no child process could be made: solve right here, unless that would freeze the editor for long.
 * The search tries 8^k mirror settings; estimate its time from the last light calculation */
static void verify_here(int k)
{
    double est = (double)(g_sim_us > 0 ? g_sim_us : 1) / 1e6;
    for (int i = 0; i < k; i++) est *= 8;
    if (est > 5) {
        msg("확인용 프로세스를 만들지 못했어요. 여기서 풀면 약 %.0f초 멈추므로 하지 않았어요", est);
        return;
    }
    VerifyResult r;
    verify_solve(&r);
    apply();
    show_answer(&r);
}

/* V: try every mirror angle, in a child process. The answer arrives in editor_tick */
static void verify(void)
{
    char err[160];
    if (verify_active()) return;                          /* already running */
    if (world_check_level(&s_lv, err, sizeof err) < 0) { msg("%s", err); return; }
    int k = 0;
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++) k += s_lv.map[z][x] == 'M' || s_lv.map[z][x] == 'S';
    if (k > SOLVE_MAX_MIRRORS) {
        msg("거울이 %d개라 모든 각도를 시험할 수 없어요 (%d개까지)", k, SOLVE_MAX_MIRRORS);
        return;
    }
    apply();
    s_msg[0] = 0;
    if (verify_start() < 0) verify_here(k);
}

void editor_tick(void)
{
    VerifyResult r;
    switch (verify_status(&r)) {
    case VERIFY_DONE:
        show_answer(&r);
        break;
    case VERIFY_TIMEOUT:
        msg("%d초 안에 다 시험하지 못해 멈췄어요. 거울 수를 줄여 보세요", VERIFY_LIMIT_S);
        break;
    case VERIFY_FAILED:
        msg("풀이 확인 프로세스가 결과 없이 끝났어요. V로 다시 해 보세요");
        break;
    }
}

static void save(void)
{
    char err[200];
    if (world_save_level(&s_lv, s_file, err, sizeof err) < 0) { msg("저장하지 못했어요: %s", err); return; }
    snprintf(s_lv.file, sizeof s_lv.file, "%s", s_file);
    s_dirty = s_quit_armed = 0;
    msg("저장했어요: %s/%s", g_level_dir, s_file);
}

/* delete the last UTF-8 character of the name */
static void name_backspace(void)
{
    size_t n = strlen(s_lv.name);
    while (n > 0 && (s_lv.name[n - 1] & 0xC0) == 0x80) n--;
    if (n > 0) n--;
    s_lv.name[n] = 0;
}

int editor_key(int vk)
{
    if (s_naming) {
        if (vk == VK_ENTER) {
            s_naming = 0;
            s_dirty = 1;
            msg("이름: %s", s_lv.name);
        } else if (vk == VK_BACK) {
            name_backspace();
        } else if (vk == VK_ESC) {                        /* put the old name back */
            s_naming = 0;
            snprintf(s_lv.name, sizeof s_lv.name, "%s", s_old_name);
            msg("이름 바꾸기를 취소했어요");
        }
        return EDIT_NONE;
    }
    if (vk != VK_ESC) s_quit_armed = 0;
    switch (vk) {
    case VK_UP: move_cursor(1, 0); break;
    case VK_DOWN: move_cursor(-1, 0); break;
    case VK_LEFT: move_cursor(0, -1); break;
    case VK_RIGHT: move_cursor(0, 1); break;
    case VK_TAB: s_tool = (s_tool + 1) % NTOOL; break;
    case VK_ENTER: case 'F': place(); break;
    case VK_BACK: case 'X': erase(); break;
    case 'Q': rotate(-1); break;
    case 'E': rotate(1); break;
    case VK_PLUS: g_cam.dist = fmaxf(10, g_cam.dist - 1.5f); break;
    case VK_MINUS: g_cam.dist = fminf(30, g_cam.dist + 1.5f); break;
    case 'N':
        s_naming = 1;
        snprintf(s_old_name, sizeof s_old_name, "%s", s_lv.name);
        s_lv.name[0] = 0;                                 /* type a new one (ESC restores the old name) */
        msg("새 이름을 입력하고 Enter (한글 가능, ESC 취소)");
        break;
    case 'V': verify(); break;
    case 'L': cycle_link(); break;
    case 'S': save(); break;
    case 'T': {
        char err[160];
        if (world_check_level(&s_lv, err, sizeof err) < 0) { msg("시험 플레이 전에: %s", err); break; }
        return EDIT_TEST;
    }
    case VK_ESC:
        if (verify_active()) {                            /* the first ESC only stops the search */
            verify_cancel();
            msg("풀이 확인을 취소했어요");
            break;
        }
        if (s_dirty && !s_quit_armed) {
            s_quit_armed = 1;
            msg("저장하지 않은 변경이 있어요. 그냥 나가려면 ESC를 한 번 더, 저장하려면 S");
            break;
        }
        return EDIT_QUIT;
    }
    return EDIT_NONE;
}

void editor_text(int ch)
{
    if (s_naming) {                                       /* append a Unicode character as UTF-8 */
        char u[5] = { 0 };
        if (ch < 0x80) {
            u[0] = (char)ch;
        } else if (ch < 0x800) {
            u[0] = (char)(0xC0 | ch >> 6);
            u[1] = (char)(0x80 | (ch & 0x3F));
        } else if (ch < 0x10000) {
            u[0] = (char)(0xE0 | ch >> 12);
            u[1] = (char)(0x80 | (ch >> 6 & 0x3F));
            u[2] = (char)(0x80 | (ch & 0x3F));
        } else {
            return;
        }
        if (strlen(s_lv.name) + strlen(u) < 48) strcat(s_lv.name, u);
        return;
    }
    if (ch == ']') s_tool = (s_tool + 1) % NTOOL;
    else if (ch == '[') s_tool = (s_tool + NTOOL - 1) % NTOOL;
    else if (ch == ',') g_cam.yaw_target -= PI / 4;
    else if (ch == '.') g_cam.yaw_target += PI / 4;
}

/* ---------- drawing ---------- */

void editor_draw(int frame)
{
    if (g_cols < 80 || g_rows < 24) { ui_too_small(); term_present(); return; }
    g_cam.yaw += (g_cam.yaw_target - g_cam.yaw) * 0.25f;
    int W, H;
    View v;
    memset(&v, 0, sizeof v);
    hud_frame_size(&W, &H, &v.paspect);
    v.cam_yaw = g_cam.yaw; v.cam_pitch = g_cam.pitch; v.cam_dist = g_cam.dist;
    v.tx = s_cx; v.tz = s_cz;                             /* mark the cursor cell */
    v.sel_obj = g_world.objat[s_cz][s_cx] - 1;                  /* yellow outline on the object at the cursor */
    v.seg = g_seg;
    v.nseg = g_nseg;
    v.world = &g_world;
    /* show people on the start cells (player 2's start in player 2's colour) */
    static Body start[2];
    start[0] = (Body){ (float)s_lv.sx + 0.5f, (float)s_lv.sz + 0.5f, 0, 0 };
    start[1] = (Body){ (float)s_lv.sx2 + 0.5f, (float)s_lv.sz2 + 0.5f, 1, 0 };
    v.bodies = start; v.nbody = s_lv.has_start2 ? 2 : 1;
    renderer_draw(&v, W, H, frame);
    hud_blit(256);

    int total, lit = optics_count_lit(&g_world, &total);
    /* top: what is being edited; second row: tools previous < [current] > next, and what is in the cursor cell */
    ui_shade(0, 0, g_cols, 2, 225);
    int x = 2 + ui_text(2, 0, UI_ACCENT, UI_CLEAR, "방 만들기") + 3;
    x += ui_text(x, 0, UI_TEXT, UI_CLEAR, "%s", s_lv.name);
    if (s_dirty) x += ui_text(x, 0, UI_GOLD, UI_CLEAR, " ●");
    x += ui_text(x, 0, UI_FAINT, UI_CLEAR, "   %s/%s", g_level_dir, s_file);
    const char *state = g_play.solved ? " · 풀린 상태" : "";
    ui_text(x + 3, 0, g_play.solved ? UI_OK : UI_DIM, UI_CLEAR, "수정 %d/%d%s", lit, total, state);

    int p = (s_tool + NTOOL - 1) % NTOOL, n = (s_tool + 1) % NTOOL;
    x = 2 + ui_text(2, 1, UI_FAINT, UI_CLEAR, "도구   %s ◀ ", TOOLS[p].name);
    x += ui_text(x, 1, 0x0C0E12, UI_ACCENT, " %s ", TOOLS[s_tool].name);
    ui_text(x, 1, UI_FAINT, UI_CLEAR, " ▶ %s", TOOLS[n].name);
    char c = s_lv.map[s_cz][s_cx], info[96];
    char link[24] = "";
    int chan = s_lv.chan[s_cz][s_cx];
    if (c && strchr("_=O", c) && chan) snprintf(link, sizeof link, " · 연결 %d", chan);
    snprintf(info, sizeof info, "커서 (%d, %d): %s%s%s%s", s_cx, s_cz, cell_name(c), link,
             s_cx == s_lv.sx && s_cz == s_lv.sz ? " · 시작 위치" : "",
             s_lv.has_start2 && s_cx == s_lv.sx2 && s_cz == s_lv.sz2 ? " · 2번 시작 위치" : "");
    size_t used = strlen(info);
    if (c == 'M' || c == 'S' || c == 'E') snprintf(info + used, sizeof info - used, " · 각도 %d", s_lv.rot[s_cz][s_cx]);
    ui_text(g_cols - 2 - term_str_w(info), 1, UI_TEXT, UI_CLEAR, "%s", info);

    if (s_naming) {                                       /* name input box */
        int bw = 50, bx = g_cols / 2 - bw / 2, by = g_rows / 2 - 3;
        ui_fill(bx, by, bw, 6, UI_PANEL);
        ui_text(bx + 2, by + 1, UI_DIM, UI_PANEL, "방 이름");
        ui_frame(bx + 2, by + 2, bw - 4, 3, UI_ACCENT, UI_BG, NULL);
        int w = ui_text_clip(bx + 4, by + 3, UI_TEXT, UI_BG, bw - 9, s_lv.name);
        if ((frame / 8) % 2) ui_text(bx + 4 + w, by + 3, UI_ACCENT, UI_BG, "▏");
    }
    if (s_msg[0]) {
        int mw = term_str_w(s_msg) + 4, mx = g_cols / 2 - mw / 2;
        ui_shade(mx, g_rows - 3, mw, 1, 225);
        ui_text(mx + 2, g_rows - 3, UI_GOLD, UI_CLEAR, "%s", s_msg);
    }
    if (verify_active()) {                                /* above the message line: both can be on screen */
        static const char *SPIN[] = { "◐", "◓", "◑", "◒" };
        char wait[96];
        snprintf(wait, sizeof wait, "%s 풀이 확인 중… %d/%d초 (ESC: 취소)",
                 SPIN[frame / 6 % 4], verify_seconds(), VERIFY_LIMIT_S);
        int ww = term_str_w(wait) + 4, wx = g_cols / 2 - ww / 2;
        ui_shade(wx, g_rows - 4, ww, 1, 225);
        ui_text(wx + 2, g_rows - 4, UI_ACCENT, UI_CLEAR, "%s", wait);
    }
    static const char *K[] = {
        "방향키", "커서", "Tab [ ]", "도구", "Enter F", "놓기", "X", "지우기", "Q E", "돌리기", "ESC", "나가기",
        "S", "저장", "T", "시험", "V", "풀이 확인", "L", "연결", "N", "이름", ", .", "카메라",
    };
    ui_shade(0, g_rows - 1, g_cols, 1, 225);
    ui_keys(2, g_rows - 1, UI_CLEAR, K, 12);
    term_present();
}
