/*
 * verify.c - the child process that solves the editor's room: fork, pipe, waitpid, kill.
 */
#define _GNU_SOURCE
#include "game/verify.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include "game/game.h"
#include "game/solve.h"
#include "platform/clock.h"
#include "world/world.h"

_Static_assert(sizeof(VerifyResult) <= PIPE_BUF, "the result must fit in one atomic pipe write");

static int s_status = VERIFY_IDLE;
static pid_t s_pid = -1;                /* running child, -1 = none */
static int s_fd = -1;                   /* read end of its pipe */
static int64_t s_started;               /* when it was started (ms) */
static VerifyResult s_result;           /* being received, then the result */
static size_t s_got;                    /* bytes of s_result received */

void verify_solve(VerifyResult *r)
{
    memset(r, 0, sizeof *r);
    game_simulate();
    if (g_play.solved) {                                  /* before the setup: the room as a player first sees it */
        r->answer = VERIFY_STARTS_SOLVED;
        return;
    }
    game_solve_setup();                                   /* rooms solved only with someone standing or objects moved */
    game_simulate();
    /* with the objects moved, the file's angles may already be the answer */
    if (!g_play.solved && !game_solve()) {
        r->answer = VERIFY_NO_SOLUTION;
        return;
    }
    r->answer = VERIFY_SOLVABLE;
    for (int i = 0; i < g_world.nobj; i++) {
        const Obj *o = &g_world.obj[i];
        if (o->kind != O_MIRROR && o->kind != O_SPLIT) continue;
        r->mirror[r->n].x = o->x;
        r->mirror[r->n].z = o->z;
        r->mirror[r->n].rot = o->rot;
        r->n++;
    }
}

/* ---------- the child ---------- */

/* The child has only the thread that called fork: the render threads do not exist here, and a lock another thread
 * held stays locked for ever. So it only computes and writes to the pipe: no terminal, stdio, malloc or bridge.
 * It ends with _exit, so nothing of the parent's is flushed or restored a second time */
static _Noreturn void child_main(int fd, pid_t parent)
{
    /* The game's handlers only set a flag nobody reads here: let these signals end the child.
     * (sigaction with SIG_DFL cannot fail for them) */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = SIG_DFL;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    /* if the game dies without cleaning up, die too instead of holding its sockets open; it may already be gone */
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) < 0 || getppid() != parent) _exit(1);

    VerifyResult r;
    verify_solve(&r);
    ssize_t n;
    do n = write(fd, &r, sizeof r);
    while (n < 0 && errno == EINTR);
    _exit(n == (ssize_t)sizeof r ? 0 : 1);
}

/* ---------- the parent ---------- */

/* wait for the child to end, closing our end of the pipe. 1 if it ended normally with exit code 0 */
static int reap(void)
{
    int status = 0;
    pid_t r;
    close(s_fd);
    s_fd = -1;
    do r = waitpid(s_pid, &status, 0);
    while (r < 0 && errno == EINTR);
    s_pid = -1;
    return r > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void kill_child(void)
{
    if (s_pid <= 0) return;
    kill(s_pid, SIGKILL);                                 /* not waited for yet, so the pid is still this child's */
    reap();
}

int verify_start(void)
{
    int fd[2];
    verify_cancel();
    if (pipe2(fd, O_CLOEXEC) < 0) return -1;
    /* only the read end: the child's write may block */
    int flags = fcntl(fd[0], F_GETFL);
    if (flags < 0 || fcntl(fd[0], F_SETFL, flags | O_NONBLOCK) < 0) {
        close(fd[0]);
        close(fd[1]);
        return -1;
    }
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        close(fd[0]);
        close(fd[1]);
        return -1;
    }
    if (pid == 0) {
        close(fd[0]);
        child_main(fd[1], parent);
    }
    close(fd[1]);                                         /* the child's is the only one: its death shows as EOF */
    s_pid = pid;
    s_fd = fd[0];
    s_started = now_ms();
    s_got = 0;
    s_status = VERIFY_RUNNING;
    return 0;
}

int verify_fd(void) { return s_fd; }

int verify_active(void) { return s_status != VERIFY_IDLE; }

int verify_seconds(void) { return s_status == VERIFY_RUNNING ? (int)((now_ms() - s_started) / 1000) : 0; }

/* values from the pipe are used as counts and cell numbers: check them like anything else read from outside */
static int result_valid(const VerifyResult *r)
{
    return r->answer >= VERIFY_SOLVABLE && r->answer <= VERIFY_NO_SOLUTION && r->n >= 0 && r->n <= MAXOBJ;
}

void verify_events(void)
{
    while (s_fd >= 0 && s_got < sizeof s_result) {
        ssize_t n = read(s_fd, (char *)&s_result + s_got, sizeof s_result - s_got);
        if (n > 0) {
            s_got += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;                                       /* nothing yet */
        } else {                                          /* closed without a result (the child died), or an error */
            kill_child();
            s_status = VERIFY_FAILED;
            return;
        }
    }
    if (s_fd < 0) return;                                 /* no child: cancelled in this same wake-up */
    s_status = reap() && result_valid(&s_result) ? VERIFY_DONE : VERIFY_FAILED;
}

int verify_status(VerifyResult *r)
{
    if (s_status == VERIFY_RUNNING && now_ms() - s_started >= VERIFY_LIMIT_S * 1000) {
        kill_child();
        s_status = VERIFY_TIMEOUT;
    }
    int status = s_status;
    if (status == VERIFY_DONE) *r = s_result;
    if (status != VERIFY_RUNNING) s_status = VERIFY_IDLE;
    return status;
}

void verify_cancel(void)
{
    kill_child();
    s_status = VERIFY_IDLE;
}
