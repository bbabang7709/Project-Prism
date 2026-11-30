/*
 * PRISM - a terminal 3D optics puzzle
 *
 * Entry point: read the options and the rooms, then either run a test / screenshot mode (app/devmode.c)
 * or open the terminal and run the 30 fps event loop. What happens on each key and each tick
 * (menu, game, editor) is app/session.c.
 *
 *   app       options, test modes, sessions (menu / solo / host / join / editor)
 *   world     level files, blocks and objects
 *   optics    light simulation (reflection, splitting, dispersion, refraction, filters, crystals)
 *   renderer  voxel ray casting and SDF objects, glowing beams, outlines (multithreaded)
 *   game      players, cameras, aiming, take/place/turn, puzzle checks / hud: screen info / menu: start menu
 *   net       two-player co-op (TCP)
 *   platform  terminal output, input parsing, clock, mouse-helper bridge
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include "app/devmode.h"
#include "app/options.h"
#include "app/session.h"
#include "game/game.h"
#include "game/hud.h"
#include "game/verify.h"
#include "net/net.h"
#include "platform/bridge.h"
#include "platform/clock.h"
#include "platform/input.h"
#include "platform/terminal.h"
#include "renderer/renderer.h"
#include "world/watch.h"
#include "world/world.h"

#define FPS 30

static int is_terminal(void)
{
    if (isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) return 1;
    fprintf(stderr, "prism: run this in a terminal\n");
    return 0;
}

/* options that only set something up (display, camera) */
static void apply_view_options(const Options *o)
{
    if (o->halfblock) hud_set_quad(0);
    if (o->full_res) hud_set_autores(0);                  /* no dynamic resolution (benchmarks) */
    if (o->has_cam) {
        g_cam.yaw = g_cam.yaw_target = o->cam_yaw;
        g_cam.pitch = o->cam_pitch;
    }
    if (o->has_dist) g_cam.dist = o->cam_dist;
}

/* read the rooms and build the first one; a joiner gets its room from the host instead. 0 on failure */
static int load_first_room(const Options *o)
{
    if (o->join) {
        char err[256];
        if (!is_terminal()) return 0;
        if (!session_load_levels()) return 0;             /* rooms to use after returning to the menu */
        if (net_join(o->join, err, sizeof err) < 0) {
            fprintf(stderr, "prism: %s\n", err);
            return 0;
        }
        return 1;
    }
    if (!session_load_levels()) return 0;
    /* --level n means room number n (the number in its file name) in every mode */
    int idx = -1;
    for (int i = 0; i < g_nlevels; i++)
        if (world_room_number(i) == o->level) idx = i;
    if (idx < 0) {
        fprintf(stderr, "prism: 방 %d이 없습니다 (방 번호는 %d~%d)\n", o->level,
                world_room_number(0), world_room_number(g_nlevels - 1));
        return 0;
    }
    if (!o->host_port && !options_devmode(o)) {           /* solo skips two-player rooms */
        if (g_levels[idx].coop) {
            fprintf(stderr, "prism: 방 %d은 2인용 방입니다 (둘이서 하려면 --host --level %d)\n", o->level, o->level);
            return 0;
        }
        int k = 0;
        for (int i = 0; i < idx; i++) k += !g_levels[i].coop;
        world_drop_coop();
        idx = k;
    }
    game_init(idx);
    return 1;
}

/* the game tick timer; without it the loop would wait forever, so failing is fatal. -1 on failure */
static int open_tick_timer(void)
{
    int fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
    struct itimerspec its = { { 0, 1000000000L / FPS }, { 0, 1000000000L / FPS } };
    if (fd >= 0 && timerfd_settime(fd, 0, &its, NULL) == 0) return fd;
    if (fd >= 0) close(fd);
    return -1;
}

/*
 * One poll waits for everything: the keyboard, the tick timer, the level folder (inotify),
 * the pipe of the editor's solver process and up to two sockets. Input and files are handled as they arrive;
 * the screen is drawn on each tick.
 */
static void event_loop(int timer_fd)
{
    enum { PF_STDIN, PF_TIMER, PF_WATCH, PF_VERIFY, PF_NET };
    struct pollfd pf[PF_NET + 2] = {
        [PF_STDIN] = { STDIN_FILENO, POLLIN, 0 },
        [PF_TIMER] = { timer_fd, POLLIN, 0 },
        [PF_WATCH] = { watch_start(), POLLIN, 0 },        /* fd -1 (no inotify) is ignored by poll */
    };
    int64_t fps_t0 = now_ms();
    int fps = 0, frames = 0;

    while (!g_quit) {
        if (g_resize) {
            g_resize = 0;
            term_get_size();
        }
        pf[PF_VERIFY] = (struct pollfd){ verify_fd(), POLLIN, 0 };   /* -1 (no child) is ignored too */
        int nnet = net_pollfds(pf + PF_NET, 2);
        if (poll(pf, (nfds_t)(PF_NET + nnet), -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        int64_t now = now_ms();
        input_set_time(now);
        if (pf[PF_STDIN].revents & POLLIN) input_read();         /* keys go to the session's callbacks */
        if (pf[PF_WATCH].revents & POLLIN) watch_events(now);    /* level files changed */
        /* a child that died shows as POLLHUP without POLLIN */
        if (pf[PF_VERIFY].revents) verify_events();
        session_update(now);                                     /* ESC alone, level reload, mouse look */
        net_handle(pf + PF_NET, nnet);                           /* accept connections, handle received messages */
        session_check_connection();

        if (!(pf[PF_TIMER].revents & POLLIN)) continue;
        uint64_t expirations;
        if (read(timer_fd, &expirations, sizeof expirations) != sizeof expirations) continue;
        session_frame(fps);
        frames++;
        if (now - fps_t0 >= 1000) {
            fps = (int)(frames * 1000 / (now - fps_t0));
            frames = 0;
            fps_t0 = now;
        }
    }
}

/* open the terminal, run the game until it ends, put everything back. Returns the exit code */
static int run_interactive(const Options *o)
{
    char err[256];
    if (!is_terminal()) {
        renderer_shutdown();
        net_close();
        return 1;
    }
    if (o->host_port && net_host(o->host_port, err, sizeof err) < 0) {
        fprintf(stderr, "prism: %s\n", err);
        renderer_shutdown();
        return 1;
    }
    session_input_init();
    term_install_signals();
    int timer_fd = open_tick_timer();
    if (timer_fd < 0) {
        perror("prism: timerfd");
        renderer_shutdown();
        net_close();
        return 1;
    }
    if (term_setup() < 0) {
        perror("prism: terminal");
        close(timer_fd);
        renderer_shutdown();
        net_close();
        return 1;
    }
    term_get_size();
    if (bridge_start() != 0)                              /* optional: the game works without the mouse helper */
        fprintf(stderr, "prism: 마우스 도우미 포트 %d를 쓸 수 없어요 (키보드 시선만 사용)\n", BRIDGE_PORT);
    input_set_time(now_ms());
    session_begin(o);

    event_loop(timer_fd);

    verify_cancel();                                      /* the editor's solver process, if it is running */
    bridge_stop();                                        /* tell the helper to free the pointer and quit */
    term_restore();
    net_close();
    renderer_shutdown();
    close(timer_fd);
    watch_stop();
    return 0;
}

int main(int argc, char **argv)
{
    Options opt;
    if (options_parse(argc, argv, &opt) < 0) return 1;
    apply_view_options(&opt);
    session_configure(&opt);
    if (!load_first_room(&opt)) return 1;

    int nthreads = renderer_init();
    if (options_devmode(&opt)) {
        int rc = devmode_run(&opt, nthreads);
        renderer_shutdown();
        return rc;
    }
    return run_interactive(&opt);
}
