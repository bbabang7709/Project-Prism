/*
 * Solving a room in a child process (the level editor's V key).
 *
 * The search tries up to 8^8 mirror settings, which takes seconds. The child works on its own copy of the room
 * (fork copies memory), so the editor keeps drawing and reading keys meanwhile. The child sends one VerifyResult
 * through a pipe; the event loop polls the pipe's read end (verify_fd) next to the keyboard and the timer.
 * A child that takes too long or is no longer wanted is killed. Every child is waited for, so none stays a zombie.
 */
#ifndef PRISM_GAME_VERIFY_H
#define PRISM_GAME_VERIFY_H

#include "common/config.h"

#define VERIFY_LIMIT_S 30               /* a search taking longer is given up */

enum { VERIFY_SOLVABLE, VERIFY_STARTS_SOLVED, VERIFY_NO_SOLUTION };

/* fixed size and smaller than PIPE_BUF: the child sends it with a single write */
typedef struct {
    int answer;                         /* VERIFY_SOLVABLE, ... */
    int n;                              /* mirrors in the solution */
    struct { int x, z, rot; } mirror[MAXOBJ];
} VerifyResult;

enum { VERIFY_IDLE, VERIFY_RUNNING, VERIFY_DONE, VERIFY_FAILED, VERIFY_TIMEOUT };

/* solve the current room right here (the caller's world changes) */
void verify_solve(VerifyResult *r);

/* solve the current room, as it is now, in a child process. -1 if the child cannot be made */
int verify_start(void);
int verify_fd(void);                    /* for poll: the pipe's read end, -1 while no child runs */
void verify_events(void);               /* the pipe is readable or closed: receive the result */
/* how the search is going; *r is filled in for VERIFY_DONE. Each ending is reported once, then VERIFY_IDLE */
int verify_status(VerifyResult *r);
int verify_active(void);                /* a child is running, or its ending has not been reported yet */
int verify_seconds(void);               /* how long the child has been running */
void verify_cancel(void);               /* kill the child if one is running, and forget any result */

#endif
