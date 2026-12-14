/* See maplabels.h. */
#include "maplabels.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "placenames.h"
#include "text.h"
#include "ui.h"

#define NAMES_MAX_BYTES (16u * 1024 * 1024)
#define MAX_CANDIDATES 600
#define MAX_LABELS 90
#define STICKY_ZOOM 0.6f /* a name already shown keeps its spot this much longer */
#define FOOT 20          /* kept clear at the bottom, for the credits */
#define PAD 3            /* logical px kept free around a name */

typedef struct {
    float *v; /* unit vectors, 3 per name */
    unsigned char *shown;
    int *of_place; /* library place -> its name, or -1 */
    int n_places;
} name_state;

static placenames names;
static name_state st;

typedef struct {
    int i;
    float rank;
    int x, y; /* logical px, on screen */
    int focus;
} candidate_label;

static void forget_state(void)
{
    free(st.v);
    free(st.shown);
    free(st.of_place);
    memset(&st, 0, sizeof(st));
}

/* The names' positions as unit vectors, the way earth.c has them. */
static void make_state(int n_places)
{
    int i;
    forget_state();
    st.of_place = malloc(sizeof(int) * ((size_t)n_places + 1));
    st.v = malloc(sizeof(float) * 3 * ((size_t)names.n + 1));
    st.shown = calloc((size_t)names.n + 1, 1);
    if (!st.v || !st.shown || !st.of_place) {
        forget_state();
        return;
    }
    st.n_places = n_places;
    for (i = 0; i < n_places; i++)
        st.of_place[i] = -1;
    for (i = 0; i < names.n; i++) {
        double la = names.items[i].lat * 0.017453292519943295;
        double lo = names.items[i].lon * 0.017453292519943295;
        st.v[i * 3] = (float)(cos(la) * sin(lo));
        st.v[i * 3 + 1] = (float)sin(la);
        st.v[i * 3 + 2] = (float)(cos(la) * cos(lo));
        if (names.items[i].place >= 0 && names.items[i].place < n_places)
            st.of_place[names.items[i].place] = i;
    }
}

int maplabels_init(const char *path)
{
    size_t len = 0;
    read_status rs;
    char *buf = read_file(path, NAMES_MAX_BYTES, &len, &rs);
    placenames_init(&names);
    if (!buf) {
        LOG("globe: no place names at %s", path);
        return -1;
    }
    if (placenames_parse(&names, buf, len) < 0)
        LOG("globe: out of memory reading the place names");
    free(buf);
    LOG("globe: %d place names", names.n);
    make_state(0);
    return 0;
}

void maplabels_shutdown(void)
{
    forget_state();
    placenames_free(&names);
}

void maplabels_set_library(const library *lib)
{
    if (!names.n)
        return;
    if (placenames_set_library(&names, lib) != 0)
        LOG("globe: out of memory matching place names");
    make_state(lib->n_places);
}

static int by_rank(const void *a, const void *b)
{
    const candidate_label *x = a, *y = b;
    if (x->rank != y->rank)
        return x->rank < y->rank ? -1 : 1;
    return (x->i > y->i) - (x->i < y->i);
}

static int overlaps(const rect *a, const rect *b)
{
    return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}

/* Light text with a dark outline, so it reads on snow and sea alike. */
static void outlined(int x, int y, int bold, unsigned col, const char *s)
{
    static const int off[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
    int k;
    for (k = 0; k < 4; k++)
        draw_text(x + off[k][0], y + off[k][1], UI_FONT, bold, COLA(0, 0, 0, 0xA0), s);
    draw_text(x, y, UI_FONT, bold, col, s);
}

void maplabels_draw(const earth_camera *cam, rect g, int px_w, int px_h, int focus)
{
    static candidate_label cand[MAX_CANDIDATES];
    static int last[MAX_LABELS], n_last;
    rect used[MAX_LABELS];
    double s = draw_scale(), la = cam->lat * 0.017453292519943295;
    double lo = cam->lon * 0.017453292519943295;
    float cx = (float)(cos(la) * sin(lo)), cy = (float)sin(la), cz = (float)(cos(la) * cos(lo));
    /* Inside the horizon, less a margin: names at the very edge of the
     * disc would be squashed together. */
    float cos_max = (float)(EARTH_R / (EARTH_R + cam->alt));
    double zoom;
    int i, k, n = 0, n_used = 0, now[MAX_LABELS], upto, hi, focus_name;

    if (!st.v || g.w < 1 || g.h < 1)
        return;
    cos_max += (1.0f - cos_max) * 0.12f;
    {
        /* And inside the view's corners, when those are closer (the same
         * sum as earth_render's). */
        double km_px = earth_deg_per_px(cam, px_h) * 111.195;
        double corner = atan(sqrt((double)px_w * px_w + (double)px_h * px_h) / 2 * km_px / cam->alt);
        double out = (EARTH_R + cam->alt) / EARTH_R * sin(corner);
        if (out < 1.0)
            cos_max = fmaxf(cos_max, (float)cos(asin(out) - corner + 0.0005));
        zoom = placename_zoom(km_px * s);
    }

    /* The names are sorted by zoom level: how many are in at this one. */
    for (upto = 0, hi = names.n; upto < hi;) {
        int mid = upto + (hi - upto) / 2;
        if (names.items[mid].min_zoom <= zoom)
            upto = mid + 1;
        else
            hi = mid;
    }
    /* The focused place (k = -1) is in at any zoom. The far-away test
     * comes first and reads only st.v: there are 160,000 towns. */
    focus_name = focus >= 0 && focus < st.n_places ? st.of_place[focus] : -1;
    for (k = focus_name >= 0 ? -1 : 0; k < upto && n < MAX_CANDIDATES; k++) {
        const placename *e;
        double sx, sy;
        int is_focus = k < 0;
        i = is_focus ? focus_name : k;
        if (!is_focus && i == focus_name)
            continue;
        if (st.v[i * 3] * cx + st.v[i * 3 + 1] * cy + st.v[i * 3 + 2] * cz < cos_max)
            continue;
        e = &names.items[i];
        if (e->max_zoom < zoom)
            continue;
        if (!earth_project(cam, px_w, px_h, e->lat, e->lon, &sx, &sy) || sx < 0 || sy < 0 ||
            sx >= px_w || sy >= px_h)
            continue;
        cand[n].i = i;
        cand[n].focus = is_focus;
        cand[n].rank = is_focus ? -10.0f : e->min_zoom - (st.shown[i] ? STICKY_ZOOM : 0.0f);
        cand[n].x = g.x + (int)floor(sx / s + 0.5);
        cand[n].y = g.y + (int)floor(sy / s + 0.5);
        n++;
    }
    qsort(cand, (size_t)n, sizeof(cand[0]), by_rank);

    draw_clip_push(g.x, g.y, g.w, g.h);
    for (k = 0; k < n && n_used < MAX_LABELS; k++) {
        const placename *e = &names.items[cand[k].i];
        int w = draw_text_width(UI_FONT, e->country, e->name), j;
        int x = e->country ? cand[k].x - w / 2 
                           : cand[k].x + (cand[k].focus ? 14 : 7); /* clear of the ring */
        int y = cand[k].y + 4;
        rect box = { x - PAD, y - 10 - PAD, w + 2 * PAD, 13 + 2 * PAD };
        if (box.y + box.h > g.y + g.h - FOOT)
            continue;
        for (j = 0; j < n_used; j++)
            if (overlaps(&box, &used[j]))
                break;
        if (j < n_used)
            continue;
        used[n_used] = box;
        now[n_used++] = cand[k].i;
        if (!e->country && e->place < 0) {
            /* A town without stations: a small mark instead of a dot. */
            draw_rect(cand[k].x - 1, cand[k].y - 1, 3, 3, COLA(0, 0, 0, 0xA0));
            draw_rect(cand[k].x, cand[k].y, 1, 1, COL(0xFF, 0xFF, 0xFF));
        }
        outlined(x, y, e->country, e->country ? COL(0xFF, 0xE0, 0x90) : COL(0xFF, 0xFF, 0xFF),
                 e->name);
    }
    draw_clip_pop();

    /* (names can have shrunk since: `last` is only used within bounds) */
    for (k = 0; k < n_last; k++)
        if (last[k] < names.n)
            st.shown[last[k]] = 0;
    for (k = 0; k < n_used; k++)
        st.shown[now[k]] = 1;
    memcpy(last, now, sizeof(int) * (size_t)n_used);
    n_last = n_used;
}
