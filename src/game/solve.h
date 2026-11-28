/*
 * Solving a room and hints.
 *
 * The solver tries every angle of the turnable mirrors (8 per mirror). Objects are not moved by the solver:
 * a level file's "move" lines say where they go, and "stand" lines where someone must stand (solve_setup).
 * A hint solves the room from its starting state, compares that with now, and names one next step.
 */
#ifndef PRISM_GAME_SOLVE_H
#define PRISM_GAME_SOLVE_H

#define SOLVE_MAX_MIRRORS 8             /* game_solve turns at most this many mirrors (8^8 settings) */

void game_solve_setup(void);            /* before solving, apply the level's stand (someone standing) and move (objects moved) lines */
int game_solve(void);                   /* try every mirror angle; 1 if the room is solved (it is left in that state) */
void solve_hint(int p);                 /* tell player p one next step, and mark the object and the cell (ACT_HINT) */

#endif
