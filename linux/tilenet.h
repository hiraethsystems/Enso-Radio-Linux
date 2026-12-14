/*
 * Downloads close-up imagery for the globe (EOxCloudless 2016, from EOX's
 * public tile server) and keeps it in the data folder, cache/imagery/.
 * Nothing is downloaded until tilenet_enable(1), and then only the tiles
 * asked for. After a failure it leaves the server alone for a while.
 */
#ifndef ENSO_TILENET_H
#define ENSO_TILENET_H

#include "webtile.h"

#define TILENET_MAX_LEVEL 12 /* about 10 m a pixel, all the source has */

/* Called on the download thread with a tile, or NULL if it couldn't be
 * had. The data is only valid during the call. */
typedef void (*tilenet_fn)(int level, int x, int y, const webtile *t);

void tilenet_init(const char *dir, tilenet_fn done);
void tilenet_shutdown(void);
void tilenet_enable(int on);

/* The most disk space for kept tiles; what hasn't been looked at for
 * longest goes first. */
void tilenet_set_limit_mb(int mb);
/* What is kept now, in bytes; -1 until it has been added up. Calling this
 * adds it up the first time, without downloading anything. */
long long tilenet_kept_bytes(void);
/* Deletes every kept tile. */
void tilenet_clear(void);

/* A tile kept from before: 1 with a *buf that `t` points into (free it with
 * SDL_free), or 0. Any thread. */
int tilenet_kept(int level, int x, int y, unsigned char **buf, webtile *t);
/* Deletes a kept tile that turned out not to decode. */
void tilenet_forget(int level, int x, int y);
/* Queues a download; `done` is always called for it in the end, unless
 * it's dropped. Coarse tiles go first, then those nearest the middle of
 * the view; one that is dropped again at once (while zooming past) is never
 * started. Any thread. */
void tilenet_request(int level, int x, int y);
void tilenet_look_at(double lat, double lon);
/* Drops queued (not started) requests that `keep` returns 0 for, without
 * calling `done`. `keep` must not call back into this. */
void tilenet_drop(int (*keep)(int level, int x, int y));

/* 1 while the server is being left alone after a failure. */
int tilenet_failing(void);

#endif
