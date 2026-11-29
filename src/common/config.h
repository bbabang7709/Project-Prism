/*
 * Shared constants: room size, buffer sizes, thread count, player body size.
 * Array sizes and index rules are the same as in the original prototype (prism.c).
 *
 * World coordinates: x goes east, z goes south, y goes up; one cell is 1 x 1 x 1.
 * Voxel row y = 0 is the floor, so the top of the floor (where people stand) is at y = 1.
 */
#ifndef PRISM_COMMON_CONFIG_H
#define PRISM_COMMON_CONFIG_H

/* room */
#define ROOM_W 16                       /* cells east-west */
#define ROOM_D 12                       /* cells north-south */
#define ROOM_H 4                        /* voxel rows: floor, two rows a person tall, wall top */
#define BEAM_Y 1.55f                    /* height of the (low) light beams */
#define LAYER_DY 1.0f                   /* high beams run this much higher: over low walls, objects and heads */

/* sizes */
#define MAXOBJ 32                       /* objects in one room */
#define MAXSEG 512                      /* beam segments the optics may produce */
#define MAX_W 320                       /* terminal cells, at most */
#define MAX_H 100
#define PIX_W 720                       /* pixel buffer: the terminal (MAX_W x MAX_H*2) and screenshots (720x420) */
#define PIX_H 420
#define MAX_THREADS 8                   /* render worker threads */

#define PI 3.14159265f

/* player */
#define PLAYER_R 0.22f                  /* body radius */
#define EYE_Y 2.35f                     /* eye height */

#endif
