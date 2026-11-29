/*
 * devmode.c - test and screenshot modes.
 */
#include "app/devmode.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "game/game.h"
#include "game/hud.h"
#include "game/solve.h"
#include "platform/clock.h"
#include "platform/terminal.h"
#include "renderer/renderer.h"
#include "world/world.h"

#define ICON_W 160                      /* --icon image size */
#define ICON_H 140

/* put player 0 where the options say, solve, ask for a hint; print the state with --check */
static void prepare_room(const Options *o)
{
    Player *p0 = &g_pl[0];
    p0->fp = o->fp;
    if (o->fp) {
        p0->x = o->fp_x;
        p0->z = o->fp_z;
        p0->yaw = o->fp_yaw;
        p0->pitch = o->fp_pitch;
    }
    if (o->check) game_print_state("start");
    if (o->solve) {
        game_solve_setup();                               /* apply the level's stand and move lines */
        int ok = game_solve();
        if (o->check) game_print_state(ok ? "solved" : "no solution found");
    }
    game_find_target(0);
    if (o->guide_ticks >= 0) {                            /* show the hint guide walking toward its target */
        game_action(0, ACT_HINT);
        for (int t = 0; t < o->guide_ticks; t++) game_tick(1.0f / 30);
        if (o->check) printf("hint: %s\n", p0->msg);
    }
    if (o->select >= 0 && o->select < g_world.nobj) p0->tobj = o->select;
}

/* the carried-object window's 3D icon of one object, alone */
static void shot_icon(const Options *o)
{
    for (int y = 0; y < ICON_H; y++)
        for (int x = 0; x < ICON_W; x++) g_pix[y][x] = 0;
    const Player *p0 = &g_pl[0];
    renderer_icon(&g_world, o->icon, 0, 0, ICON_W, ICON_H, 1, p0->fp ? p0->yaw : g_cam.yaw);
    renderer_write_png(o->shot, ICON_W, ICON_H, 1);
    printf("wrote %s (icon of object %d)\n", o->shot, o->icon);
}

/* what a terminal of cols x rows cells shows: the cells' block characters drawn as pixels */
static void shot_terminal(const Options *o)
{
    g_cols = o->term_cols;
    g_rows = o->term_rows;
    int W, H;
    View view;
    game_view(&view);
    hud_frame_size(&W, &H, &view.paspect);
    renderer_draw(&view, W, H, 0);
    hud_blit(256);

    /* pixels per cell in the image: even, at most 8, fits PIX_H */
    int cell_w = PIX_W / g_cols;
    if (cell_w > 8) cell_w = 8;
    cell_w &= ~1;
    while (cell_w > 2 && cell_w * 2 * g_rows > PIX_H) cell_w -= 2;
    hud_rasterize(cell_w, cell_w * 2);
    renderer_write_png(o->shot, g_cols * cell_w, g_rows * cell_w * 2, 1);
    printf("wrote %s (%dx%d cells, %s)\n", o->shot, g_cols, g_rows, hud_quad() ? "2x2 quadrant" : "half block");
}

/* time n more frames of the same view */
static void bench(const View *view, int W, int H, int n, int nthreads)
{
    double sum = 0, best = 1e9;
    for (int k = 0; k < n; k++) {
        int64_t t0 = now_us();
        renderer_draw(view, W, H, 0);
        double ms = (double)(now_us() - t0) / 1000.0;
        sum += ms;
        if (ms < best) best = ms;
    }
    printf("bench: %d frames of %dx%d px, average %.2f ms, best %.2f ms, %d threads\n",
           n, W, H, sum / n, best, nthreads);
}

static int ends_with(const char *s, const char *tail)
{
    size_t ls = strlen(s), lt = strlen(tail);
    return ls > lt && !strcmp(s + ls - lt, tail);
}

/* the rendered view at its own pixel size (720 x 420 unless --size), with a crosshair in first person */
static void shot_view(const Options *o, int nthreads)
{
    int W = o->shot_w, H = o->shot_h;
    View view;
    game_view(&view);
    int64_t t0 = now_us();
    renderer_draw(&view, W, H, 0);
    double ms = (double)(now_us() - t0) / 1000.0;
    if (o->bench > 0) bench(&view, W, H, o->bench, nthreads);

    if (g_pl[0].fp) {
        int arm = W / 120 > 2 ? W / 120 : 2;
        for (int k = -arm; k <= arm; k++) {
            g_pix[H / 2][W / 2 + k] = 0xE8E8E8;
            g_pix[H / 2 + k][W / 2] = 0xE8E8E8;
        }
    }
    if (ends_with(o->shot, ".png")) renderer_write_png(o->shot, W, H, 1);
    else renderer_write_ppm(o->shot, W, H, 1);
    printf("wrote %s (%dx%d px, %.1f ms with %d threads)\n", o->shot, W, H, ms, nthreads);
}

int devmode_run(const Options *o, int nthreads)
{
    prepare_room(o);
    if (o->shot && o->icon >= 0) shot_icon(o);
    else if (o->shot && o->term_cols) shot_terminal(o);
    else if (o->shot) shot_view(o, nthreads);
    return 0;
}
