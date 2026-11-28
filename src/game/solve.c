/*
 * solve.c - solving a room, and hints.
 */
#include "game/solve.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "game/game.h"
#include "world/world.h"

void game_solve_setup(void)
{
    const Level *lv = &g_levels[g_cur_level];
    /* rooms solved only while someone stands on a given cell (two-player rooms, plate rooms) */
    if (lv->has_stand) {
        g_pl[1].on = 1;
        g_pl[1].x = (float)lv->stand_x + 0.5f;
        g_pl[1].z = (float)lv->stand_z + 0.5f;
    }
    if (lv->has_stand2) {                                 /* rooms where two people must stand */
        g_pl[0].on = 1;
        g_pl[0].x = (float)lv->stand2_x + 0.5f;
        g_pl[0].z = (float)lv->stand2_z + 0.5f;
    }
    /* rooms solved only after moving objects (boxes onto plates or into beams) */
    for (int i = 0; i < lv->nmove; i++) {
        const signed char *m = lv->move[i];
        int from_x = m[0], from_z = m[1], to_x = m[2], to_z = m[3];
        int oi = g_objat[from_z][from_x];
        if (!oi || g_objat[to_z][to_x]) continue;
        g_objat[from_z][from_x] = 0;
        g_obj[oi - 1].x = to_x;
        g_obj[oi - 1].z = to_z;
        g_objat[to_z][to_x] = oi;
    }
}

/* every combination of angles of the first SOLVE_MAX_MIRRORS turnable mirrors, as a base-8 counter */
int game_solve(void)
{
    int mirror[SOLVE_MAX_MIRRORS], n = 0;
    for (int i = 0; i < g_nobj && n < SOLVE_MAX_MIRRORS; i++)   /* more mirrors keep their file angle */
        if (g_obj[i].movable && (g_obj[i].kind == O_MIRROR || g_obj[i].kind == O_SPLIT)) mirror[n++] = i;
    long total = 1;
    for (int i = 0; i < n; i++) total *= 8;
    for (long c = 0; c < total; c++) {
        long v = c;
        for (int i = 0; i < n; i++) {
            g_obj[mirror[i]].rot = (int)(v % 8);
            v /= 8;
        }
        game_simulate();
        if (g_solved) return 1;
    }
    return 0;
}

/* ---------- hints ---------- */

/* where every object is in the solution */
typedef struct {
    int found;                          /* the solver found one */
    int x[MAXOBJ], z[MAXOBJ], rot[MAXOBJ];
} Solution;

/* Solve from the starting state with nobody in the room (only the stand cells), then put everything back:
 * objects, blocks and players are as they were */
static Solution solve_from_start(void)
{
    static Obj obj[MAXOBJ];
    static int objat[ROOM_D][ROOM_W];
    static uint8_t blk[ROOM_H][ROOM_D][ROOM_W];
    static Player pl[MAXPLAYER];
    int nobj = g_nobj;
    memcpy(obj, g_obj, sizeof obj);
    memcpy(objat, g_objat, sizeof objat);
    memcpy(blk, g_blk, sizeof blk);
    memcpy(pl, g_pl, sizeof pl);

    load_level();
    for (int i = 0; i < MAXPLAYER; i++) g_pl[i].on = 0;
    game_solve_setup();
    Solution s;
    s.found = game_solve();
    for (int i = 0; i < g_nobj; i++) {
        s.x[i] = g_obj[i].x;
        s.z[i] = g_obj[i].z;
        s.rot[i] = g_obj[i].rot;
    }

    g_nobj = nobj;
    memcpy(g_obj, obj, sizeof obj);
    memcpy(g_objat, objat, sizeof objat);
    memcpy(g_blk, blk, sizeof blk);
    memcpy(g_pl, pl, sizeof pl);
    game_simulate();
    return s;
}

/* show player p a hint for 8 seconds: the message, and the object (obj) and cell (x, z) to mark (-1 = none) */
static void set_hint(int p, int obj, int x, int z, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
static void set_hint(int p, int obj, int x, int z, const char *fmt, ...)
{
    char text[sizeof g_pl[0].msg];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    game_message(p, "%s", text);
    Player *pl = &g_pl[p];
    pl->msg_t = pl->hint_t = 240;
    pl->hint_obj = obj;
    pl->hint_x = x;
    pl->hint_z = z;
}

/* an object that is not where the solution has it (and nobody else is carrying it): move it */
static int hint_move(int p, const Solution *s)
{
    for (int i = 0; i < g_nobj; i++) {
        const Obj *o = &g_obj[i];
        if (o->held || (o->x == s->x[i] && o->z == s->z[i])) continue;
        set_hint(p, i, s->x[i], s->z[i], "테두리 친 %s%s 노란 칸으로 옮기세요",
                 KIND_NAME[o->kind], kind_josa(o->kind, "을", "를"));
        return 1;
    }
    return 0;
}

/* a mirror at the wrong angle: turn it the short way (8 steps = 180 degrees) */
static int hint_turn(int p, const Solution *s)
{
    for (int i = 0; i < g_nobj; i++) {
        const Obj *o = &g_obj[i];
        if (o->held || (o->kind != O_MIRROR && o->kind != O_SPLIT)) continue;
        int d = ((s->rot[i] - o->rot) % 8 + 8) % 8;       /* steps with E */
        if (!d) continue;
        const char *name = KIND_NAME[o->kind], *j = kind_josa(o->kind, "을", "를");
        if (d > 4) set_hint(p, i, -1, -1, "테두리 친 %s%s Q로 %d번 돌리세요", name, j, 8 - d);
        else set_hint(p, i, -1, -1, "테두리 친 %s%s E로 %d번 돌리세요", name, j, d);
        return 1;
    }
    return 0;
}

/* rooms where someone must stand to block light or press a plate, and nobody (and nothing) is there */
static int hint_stand(int p)
{
    const Level *lv = &g_levels[g_cur_level];
    for (int k = 0; k < 2; k++) {
        int has = k ? lv->has_stand2 : lv->has_stand;
        int x = k ? lv->stand2_x : lv->stand_x, z = k ? lv->stand2_z : lv->stand_z;
        if (!has) continue;
        int taken = g_objat[z][x] != 0;
        for (int i = 0; i < MAXPLAYER; i++) taken |= g_pl[i].on && game_body_on_cell(&g_pl[i], x, z);
        if (taken) continue;
        const char *what = lv->coop ? "한 사람이 노란 칸에 서 있어야 해요" : "노란 칸에 서 있거나 물체를 올려 두세요";
        set_hint(p, -1, x, z, "%s", what);
        return 1;
    }
    return 0;
}

void solve_hint(int p)
{
    Solution s = solve_from_start();
    const Player *me = &g_pl[p];
    if (g_solved) {
        set_hint(p, -1, -1, -1, "문이 열려 있어요. 문으로 걸어 나가세요");
        return;
    }
    if (!s.found) {
        set_hint(p, -1, -1, -1, "이 방은 힌트를 찾지 못했어요");
        return;
    }
    if (me->carry >= 0) {                                 /* where to put what you carry */
        int c = me->carry;
        int kind = g_obj[c].kind;
        set_hint(p, -1, s.x[c], s.z[c], "들고 있는 %s%s 노란 칸에 내려놓으세요",
                 KIND_NAME[kind], kind_josa(kind, "을", "를"));
        return;
    }
    if (hint_move(p, &s) || hint_turn(p, &s) || hint_stand(p)) return;
    set_hint(p, -1, -1, -1, "물체는 제자리예요. 빛을 가리고 있지 않은지 확인해 보세요");
}
