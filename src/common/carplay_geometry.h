#ifndef CARPLAY_GEOMETRY_H
#define CARPLAY_GEOMETRY_H
/* Calibration safe areas in logical 1440x455 display coordinates.
 * All profiles use the same full-width view; only the safe area changes. */
#define CP_SMALL_VIEW_W 600
/* iOS rejects odd View Area origins/sizes; display height may remain 455. */
#define CP_VIEW_H 454
#define CP_FULL_SAFE_X 350
#define CP_FULL_SAFE_Y 75
#define CP_FULL_SAFE_W 740
#define CP_FULL_SAFE_H 300
#define CP_SMALL_SAFE_X 120
#define CP_SMALL_SAFE_Y 115
#define CP_SMALL_SAFE_W 350
#define CP_SMALL_SAFE_H 265
#define CP_CLASSIC_SAFE_X 525
#define CP_CLASSIC_SAFE_Y 75
#define CP_CLASSIC_SAFE_W 390
#define CP_CLASSIC_SAFE_H 300
#endif
