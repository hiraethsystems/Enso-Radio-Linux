/* The names of countries and towns over the globe. Drawn with the
 * interface's text, in its logical pixels, on top of the globe. */
#ifndef ENSO_MAPLABELS_H
#define ENSO_MAPLABELS_H

#include "draw.h"
#include "earth.h"
#include "library.h"

/* Reads earth-names.txt. Returns 0, or -1 (logged): no names. */
int maplabels_init(const char *path);
void maplabels_shutdown(void);
/* Call after the library changes: towns with stations are named at their
 * dots. */
void maplabels_set_library(const library *lib);
/* Draws the names that fit in `g`, whose size in real pixels is px_w x
 * px_h. `focus` is a place that gets its name first (under the crosshair),
 * or -1. */
void maplabels_draw(const earth_camera *cam, rect g, int px_w, int px_h, int focus);

#endif
