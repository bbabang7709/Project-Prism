/*
 * What this terminal is doing: the start menu, a game (solo, host or join), the level editor,
 * or a test play started from the editor. Starts and ends those sessions, turns keys into
 * actions for the current one, and draws it once per tick.
 *
 * The event loop in main.c only waits (poll) and calls in here; menu.c and editor.c only
 * return what was chosen, and the session acts on it.
 */
#ifndef PRISM_APP_SESSION_H
#define PRISM_APP_SESSION_H

#include <stdint.h>
#include "app/options.h"

/* remember the level folder and the hosting port from the options */
void session_configure(const Options *o);

/* read the level files (the --levels folder, or ./levels, then next to the executable, then the built-in room).
 * On a broken level file print why and return 0 */
int session_load_levels(void);

/* hand the key, click, wheel and text callbacks to the input module */
void session_input_init(void);

/* the terminal is ready: show the first screen (the menu, or the game started by --level / --host / --join) */
void session_begin(const Options *o);

/* after reading input and files: ESC pressed alone, level files to reload, mouse look */
void session_update(int64_t now);

/* after handling the network: if the host was lost, back to the menu showing why */
void session_check_connection(void);

/* one 30 fps tick: advance and draw the current screen */
void session_frame(int fps);

#endif
