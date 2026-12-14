/* The globe's map lines: coasts, borders, lakes and rivers, from
 * earth-lines.pack (tools/make_map.py). Drawn by earth.c over the imagery,
 * as smooth lines a fixed number of pixels wide at any height. */
#ifndef ENSO_MAPLINES_H
#define ENSO_MAPLINES_H

/* Needs a current GL context. Returns 0, or -1 (logged): no lines. */
int maplines_init(const char *path);
void maplines_shutdown(void);

typedef struct {
    const float *vp;     /* camera-relative view-projection, column-major */
    double cam[3];       /* km from the Earth's centre */
    int w, h;            /* viewport, px */
    double km_per_px;    /* at the centre of the view */
    float scale;         /* interface size: 1.0 is 100% */
    /* Whether any of a lat/lon box (north, south, west, east) can be on
     * screen. */
    int (*visible)(double n, double s, double w, double e);
} maplines_view;

void maplines_draw(const maplines_view *v);

#endif
