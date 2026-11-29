/*
 * Command-line options, read once at startup into one struct (nothing is applied while reading).
 */
#ifndef PRISM_APP_OPTIONS_H
#define PRISM_APP_OPTIONS_H

typedef struct {
    /* playing */
    int host_port;                      /* --host [port] (0 = not hosting) */
    const char *join;                   /* --join addr[:port] */
    const char *level_dir;              /* --levels dir (NULL = ./levels, then next to the executable) */
    int level;                          /* --level n, from 1 */
    int level_set;                      /* --level was given (start playing without the menu) */
    int halfblock;                      /* --halfblock: 1x2 pixels per cell */
    int full_res;                       /* --full-res: no dynamic resolution */

    /* test and screenshot modes (development) */
    int check;                          /* --check: print the room state */
    int solve;                          /* --solve: solve the room first */
    int select;                         /* --select n: aim at object n (-1 = none) */
    int guide_ticks;                    /* --guide n: ask for a hint, then run n ticks (-1 = no) */
    const char *shot;                   /* --shot / --term-shot file */
    int has_cam, has_dist;              /* --shot file yaw pitch [dist] */
    float cam_yaw, cam_pitch, cam_dist;
    int shot_w, shot_h;                 /* --size w h */
    int fp;                             /* --fp x z yaw pitch: first-person view from there */
    float fp_x, fp_z, fp_yaw, fp_pitch;
    int term_cols, term_rows;           /* --term-shot file cols rows (0 = not a terminal preview) */
    int bench;                          /* --bench n: time n more frames */
    int icon;                           /* --icon n: object n's carried-object icon (-1 = no) */
} Options;

/* read argv into o. On a bad option print why (or the usage) to stderr and return -1 */
int options_parse(int argc, char **argv, Options *o);

/* a test or screenshot mode: no terminal, no game loop */
static inline int options_devmode(const Options *o) { return o->check || o->shot; }

#endif
