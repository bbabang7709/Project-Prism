/*
 * Test and screenshot modes (--check, --solve, --guide, --shot, --term-shot, --bench, --icon):
 * work on the room game_init built, print or save the result, and return. No terminal, no game loop.
 * make test runs the program this way.
 */
#ifndef PRISM_APP_DEVMODE_H
#define PRISM_APP_DEVMODE_H

#include "app/options.h"

/* nthreads: render threads started (printed with the timings). Returns the exit code */
int devmode_run(const Options *o, int nthreads);

#endif
