/*
 * Close-up imagery from a map tile server: addresses, what the server sent,
 * the file a tile is kept in, and when to try again after a failure.
 *
 * The globe's tiles are 512 px, in a pyramid of plain latitude and
 * longitude; the server's (WMTS, "WGS84") are 256 px on the same grid, so
 * one of ours is four of theirs, one level down. Parts are numbered
 * north-west, north-east, south-west, south-east.
 */
#ifndef ENSO_WEBTILE_H
#define ENSO_WEBTILE_H

#include <stddef.h>

#define WEBTILE_PARTS 4
#define WEBTILE_PART_MAX (1024 * 1024) /* no real part comes near this */

typedef enum {
    WEBTILE_BAD,   /* not a picture: an error page, or cut short */
    WEBTILE_JPEG,  /* imagery */
    WEBTILE_BLANK  /* the server has none here (it sends a tiny PNG) */
} webtile_kind;

typedef struct {
    const unsigned char *data[WEBTILE_PARTS];
    size_t size[WEBTILE_PARTS];
} webtile;

/* The address of one part of tile (level, x, y). Returns 0, or -1 if it
 * doesn't fit. */
int webtile_url(int level, int x, int y, int part, char *out, size_t n);

webtile_kind webtile_sniff(const unsigned char *data, size_t size);

/* The kept file: all four parts in one. Blank parts are stored empty.
 * pack returns a malloc'd buffer, or NULL; unpack points into `buf` and
 * returns 0, or -1 if the file is damaged. */
unsigned char *webtile_pack(const webtile *t, size_t *size);
int webtile_unpack(const unsigned char *buf, size_t size, webtile *t);

/* Which tile to download first: the smaller the sooner. Coarser levels go
 * first, and within a level those nearest (lat, lon), the middle of the
 * view. */
double webtile_order(int level, int x, int y, double lat, double lon);

/* Seconds to leave the server alone after the nth failure in a row
 * (1, 2, ...): 5, doubling up to 5 minutes. */
int webtile_backoff_s(int failures);

/* Pacing, as the server turns heavy users away: two views' worth of tiles
 * at once, then a few a second. */
#define WEBTILE_BURST 120
#define WEBTILE_PER_S 6

typedef struct {
    double tokens;
    unsigned long long last_ms;
    int started;
} webtile_pace;

/* 1 if a tile may be downloaded now, and counts it. */
int webtile_take(webtile_pace *p, unsigned long long now_ms);

#endif
