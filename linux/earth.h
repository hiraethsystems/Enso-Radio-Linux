/*
 * The globe: a perspective view of the Earth from a camera above
 * (lat, lon), looking straight down, at an altitude in km. Imagery comes
 * from a tile pyramid (tools/make_earth.py) streamed from disk on worker
 * threads; the place dots and the atmosphere are drawn on top. Everything
 * here is in real pixels of the globe's viewport.
 */
#ifndef ENSO_EARTH_H
#define ENSO_EARTH_H

#include "library.h"

#define EARTH_R 6371.0     /* km */
#define GLOBE_ALT_MIN 8.0  /* km */
#define GLOBE_ALT_MAX 60000.0

typedef struct {
    double lat, lon; /* the point straight below, degrees */
    double alt;      /* km above the surface */
} earth_camera;

/* Opens the imagery pack (may be missing: the globe is then plain blue)
 * and the map lines (may be missing too), and starts the loader threads.
 * Downloaded imagery is kept in cache_dir (ends in a separator).
 * Needs a current GL context. */
int earth_init(const char *pack_path, const char *lines_path, const char *cache_dir);
void earth_shutdown(void);
/* Coasts, borders, lakes and rivers drawn over the imagery, or not. */
void earth_show_lines(int on);
/* Downloads sharper imagery than the pack's for close views, or not (off at
 * the start). Without it the pack's imagery is stretched. */
void earth_set_online(int on);
/* For the last frame drawn: 1 if sharper imagery than the pack's would have
 * helped; 1 if some was shown. */
int earth_wants_online(void);
int earth_shows_online(void);
/* Takes the places' positions (call again after the library changes). */
void earth_set_places(const library *lib);

/* Once a frame on the main thread: uploads tiles the loaders finished. */
void earth_update(void);
/* Draws into the current viewport (px_w x px_h). `dot_scale` scales the
 * place dots with the interface size. candidate/playing: places to mark,
 * or -1. */
void earth_render(const earth_camera *cam, int px_w, int px_h, float dot_scale, int candidate,
                  int playing);

/* Pixel (x right, y down, from the viewport's top left) to the point on
 * the Earth under it. Returns 1 if the ray hits. */
int earth_unproject(const earth_camera *cam, int px_w, int px_h, double sx, double sy,
                    double *lat, double *lon);
/* The other way: returns 1 if the point is on the visible side. */
int earth_project(const earth_camera *cam, int px_w, int px_h, double lat, double lon,
                  double *sx, double *sy);
/* The visible place nearest the pixel within max_px, or -1. */
int earth_pick(const earth_camera *cam, int px_w, int px_h, double sx, double sy, double max_px);

/* Degrees of latitude per pixel at the centre of the view. */
double earth_deg_per_px(const earth_camera *cam, int px_h);

/* Imagery statistics for the log and About: tiles cached, loading, and
 * the deepest level in the pack. */
void earth_stats(int *cached, int *loading, int *max_level);

#endif
