/*
 * The names on the globe: countries and towns, from earth-names.txt
 * (tools/make_map.py), joined up with the station library's places.
 *
 * Each name has a range of zoom levels it is shown at. Zoom counts as web
 * maps do: one more is twice as close, and 0 is 156.5 km per pixel.
 */
#ifndef ENSO_PLACENAMES_H
#define ENSO_PLACENAMES_H

#include <stddef.h>

#include "library.h"

/* A town and a place with the same name this close are the same town. */
#define PLACENAME_JOIN_KM 40.0

typedef struct {
    char *name;
    double lat, lon;   /* where the name goes: the place's dot if it has one */
    double town_lat, town_lon;
    float min_zoom, max_zoom;
    int country;       /* a country, not a town */
    int place;         /* the library place with this name, or -1 */
    int from_library;  /* made from a place the file doesn't have */
} placename;

typedef struct {
    placename *items; /* the most important (lowest min_zoom) first */
    int n, cap;
} placenames;

void placenames_init(placenames *p);
void placenames_free(placenames *p);
/* Reads the file's text. Lines that don't parse are skipped. Returns how
 * many names there are, or -1 if out of memory. */
int placenames_parse(placenames *p, const char *buf, size_t len);
/* Moves the towns that have stations onto their places' dots, and adds
 * the places that aren't in the file. Call again when the library changes.
 * Returns 0, or -1 if out of memory. */
int placenames_set_library(placenames *p, const library *lib);

/* The zoom level for a scale, and the first one a town is shown at. */
double placename_zoom(double km_per_px);
double placename_town_zoom(double population, int capital);

#endif
