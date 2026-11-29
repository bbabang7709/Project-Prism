/*
 * options.c - command-line options.
 */
#include "app/options.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net/net.h"
#include "platform/terminal.h"
#include "renderer/renderer.h"

static void usage(const char *prog)
{
    int pad = (int)strlen(prog);
    fprintf(stderr,
            "usage: %s [--host [port] | --join addr[:port]] [--levels dir] [--level n] [--halfblock] [--full-res]\n"
            "       %*s [--check] [--solve] [--shot file.ppm|file.png [yaw pitch [dist]]] [--size w h]\n"
            "       %*s [--fp x z yaw pitch] [--select n] [--guide n] [--bench n] [--icon n]\n"
            "       %*s [--term-shot file.png cols rows]\n"
            "       옵션 없이 실행하면 시작 메뉴가 열립니다\n",
            prog, pad, "", pad, "", pad, "");
}

/* the argument after argv[i] is a value, not the next option */
static int is_value(int argc, char **argv, int i)
{
    return i + 1 < argc && argv[i + 1][0] != '-';
}

static int fail(const char *msg)
{
    fprintf(stderr, "prism: %s\n", msg);
    return -1;
}

int options_parse(int argc, char **argv, Options *o)
{
    *o = (Options){ .level = 1, .select = -1, .guide_ticks = -1, .icon = -1, .shot_w = PIX_W, .shot_h = PIX_H };

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int left = argc - 1 - i;                          /* arguments after this one */

        if (!strcmp(a, "--host")) {
            o->host_port = is_value(argc, argv, i) ? atoi(argv[++i]) : NET_PORT;
            if (o->host_port <= 0 || o->host_port > 65535) return fail("포트 번호가 잘못되었습니다");
        } else if (!strcmp(a, "--join") && left >= 1) {
            o->join = argv[++i];
        } else if (!strcmp(a, "--levels") && left >= 1) {
            o->level_dir = argv[++i];
        } else if (!strcmp(a, "--level") && left >= 1) {
            o->level = atoi(argv[++i]);
            o->level_set = 1;
        } else if (!strcmp(a, "--halfblock")) {
            o->halfblock = 1;
        } else if (!strcmp(a, "--full-res")) {
            o->full_res = 1;
        } else if (!strcmp(a, "--check")) {
            o->check = 1;
        } else if (!strcmp(a, "--solve")) {
            o->solve = 1;
        } else if (!strcmp(a, "--select") && left >= 1) {
            o->select = atoi(argv[++i]);
        } else if (!strcmp(a, "--guide") && left >= 1) {
            o->guide_ticks = atoi(argv[++i]);
        } else if (!strcmp(a, "--bench") && left >= 1) {
            o->bench = atoi(argv[++i]);
        } else if (!strcmp(a, "--icon") && left >= 1) {
            o->icon = atoi(argv[++i]);
        } else if (!strcmp(a, "--shot") && left >= 1) {
            o->shot = argv[++i];
            if (i + 2 < argc && argv[i + 1][0] != '-') {     /* camera angles for the top-down view */
                o->has_cam = 1;
                o->cam_yaw = strtof(argv[++i], NULL);
                o->cam_pitch = strtof(argv[++i], NULL);
            }
            if (is_value(argc, argv, i)) {
                o->has_dist = 1;
                o->cam_dist = strtof(argv[++i], NULL);
            }
        } else if (!strcmp(a, "--term-shot") && left >= 3) {
            o->shot = argv[++i];
            o->term_cols = atoi(argv[++i]);
            o->term_rows = atoi(argv[++i]);
            if (o->term_cols < 20 || o->term_rows < 10 || o->term_cols > MAX_W || o->term_rows > MAX_H) {
                fprintf(stderr, "prism: --term-shot 칸 수는 20x10 ~ %dx%d입니다\n", MAX_W, MAX_H);
                return -1;
            }
        } else if (!strcmp(a, "--size") && left >= 2) {
            o->shot_w = atoi(argv[++i]);
            o->shot_h = atoi(argv[++i]);
            if (o->shot_w < 16 || o->shot_h < 16 || o->shot_w > PIX_W || o->shot_h > PIX_H) {
                fprintf(stderr, "prism: --size는 16x16 ~ %dx%d입니다\n", PIX_W, PIX_H);
                return -1;
            }
        } else if (!strcmp(a, "--fp") && left >= 4) {
            o->fp = 1;
            o->fp_x = strtof(argv[++i], NULL);
            o->fp_z = strtof(argv[++i], NULL);
            o->fp_yaw = strtof(argv[++i], NULL);
            o->fp_pitch = strtof(argv[++i], NULL);
        } else {
            usage(argv[0]);
            return -1;
        }
    }

    if ((o->join || o->host_port) && options_devmode(o))
        return fail("--host/--join은 --check/--shot과 함께 쓸 수 없습니다");
    if (o->join && o->host_port) return fail("--host와 --join은 함께 쓸 수 없습니다");
    return 0;
}
