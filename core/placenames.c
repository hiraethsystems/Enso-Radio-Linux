/* See placenames.h. */
#include "placenames.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "strmap.h"
#include "text.h"

void placenames_init(placenames *p)
{
    memset(p, 0, sizeof(*p));
}

void placenames_free(placenames *p)
{
    int i;
    for (i = 0; i < p->n; i++)
        free(p->items[i].name);
    free(p->items);
    placenames_init(p);
}

double placename_zoom(double km_per_px)
{
    return log(156.543 / km_per_px) / log(2.0);
}

/* Cities of 5 million from zoom 4.2; about 4 times smaller for each
 * level closer. */
double placename_town_zoom(double population, int capital)
{
    double z;
    if (population < 300)
        population = 300; /* often 0 in GeoNames: not known */
    if (capital)
        population *= 4;
    z = 4.2 + log10(5e6 / population) / 0.62;
    return z < 4.0 ? 4.0 : z;
}

static placename *add(placenames *p, const char *name, size_t len)
{
    placename *e;
    if (p->n == p->cap) {
        int cap = p->cap ? p->cap * 2 : 1024;
        placename *ni = realloc(p->items, sizeof(*ni) * (size_t)cap);
        if (!ni)
            return NULL;
        p->items = ni;
        p->cap = cap;
    }
    e = &p->items[p->n];
    memset(e, 0, sizeof(*e));
    e->name = text_ndup(name, len);
    if (!e->name)
        return NULL;
    e->place = -1;
    p->n++;
    return e;
}

static int by_zoom(const void *a, const void *b)
{
    const placename *x = a, *y = b;
    int c;
    if (x->min_zoom != y->min_zoom)
        return x->min_zoom < y->min_zoom ? -1 : 1;
    c = strcmp(x->name, y->name);
    if (c)
        return c;
    return x->town_lat < y->town_lat ? -1 : x->town_lat > y->town_lat;
}

/* "C|name|lat|lon|min zoom|max zoom" or "T|name|lat|lon|population|capital" */
int placenames_parse(placenames *p, const char *buf, size_t len)
{
    line_iter it;
    const char *line;
    size_t n;

    line_iter_init(&it, buf, len);
    while (line_iter_next(&it, &line, &n)) {
        char tail[96];
        const char *bar;
        double v[4];
        placename *e;
        int i;
        char *q, *end;

        if (n < 3 || (line[0] != 'C' && line[0] != 'T') || line[1] != '|')
            continue;
        bar = memchr(line + 2, '|', n - 2);
        if (!bar || bar == line + 2 || (size_t)(line + n - bar) > sizeof(tail))
            continue;
        memcpy(tail, bar + 1, (size_t)(line + n - bar - 1));
        tail[line + n - bar - 1] = '\0';
        for (i = 0, q = tail; i < 4; i++) {
            v[i] = strtod(q, &end);
            if (end == q || *end != (i < 3 ? '|' : '\0'))
                break;
            q = end + 1;
        }
        if (i < 4 || !(v[0] >= -90 && v[0] <= 90) || !(v[1] >= -180 && v[1] <= 180))
            continue;
        e = add(p, line + 2, (size_t)(bar - line - 2));
        if (!e)
            return -1;
        e->lat = e->town_lat = v[0];
        e->lon = e->town_lon = v[1];
        e->country = line[0] == 'C';
        e->min_zoom = (float)(e->country ? v[2] : placename_town_zoom(v[2], v[3] != 0));
        e->max_zoom = e->country ? (float)v[3] : 99.0f;
    }
    if (p->n)
        qsort(p->items, (size_t)p->n, sizeof(*p->items), by_zoom);
    return p->n;
}

int placenames_set_library(placenames *p, const library *lib)
{
    strmap names; /* folded name -> the first place with it */
    int *next, *town, i, kept = 0, n_towns, rc = -1;

    for (i = 0; i < p->n; i++) {
        placename *e = &p->items[i];
        if (e->from_library) {
            free(e->name);
            continue;
        }
        e->lat = e->town_lat;
        e->lon = e->town_lon;
        e->place = -1;
        p->items[kept++] = *e;
    }
    p->n = n_towns = kept;

    strmap_init(&names);
    next = malloc(sizeof(int) * ((size_t)lib->n_places + 1)); /* same name, or -1 */
    town = malloc(sizeof(int) * ((size_t)lib->n_places + 1)); /* its name here, or -1 */
    if (!next || !town)
        goto out;
    for (i = 0; i < lib->n_places; i++) {
        char *key;
        next[i] = town[i] = -1;
        if (lib->places[i].country_wide)
            continue;
        key = text_fold(lib->places[i].name);
        if (!key)
            goto out;
        if (strmap_get(&names, key, &next[i]) == 0)
            next[i] = -1;
        if (strmap_put(&names, key, i) != 0) {
            free(key);
            goto out;
        }
        free(key);
    }
    /* Biggest towns first, so a village doesn't take a city's dot. */
    for (i = 0; i < n_towns; i++) {
        placename *e = &p->items[i];
        double best = PLACENAME_JOIN_KM;
        int pl, at = -1;
        char *key;
        if (e->country)
            continue;
        key = text_fold(e->name);
        if (!key)
            goto out;
        if (!strmap_get(&names, key, &pl))
            pl = -1;
        free(key);
        for (; pl >= 0; pl = next[pl]) {
            double d;
            if (town[pl] >= 0)
                continue;
            d = geo_distance_km(e->town_lat, e->town_lon, lib->places[pl].lat,
                                lib->places[pl].lon);
            if (d < best) {
                best = d;
                at = pl;
            }
        }
        if (at >= 0) {
            town[at] = i;
            e->place = at;
            e->lat = lib->places[at].lat;
            e->lon = lib->places[at].lon;
        }
    }
    /* Places GeoNames doesn't have by that name. */
    for (i = 0; i < lib->n_places; i++) {
        const place *pl = &lib->places[i];
        placename *e;
        /* A name starting with a digit is a pair of coordinates. */
        if (town[i] >= 0 || pl->country_wide || !pl->name[0] ||
            (pl->name[0] >= '0' && pl->name[0] <= '9') || pl->name[0] == '-')
            continue;
        e = add(p, pl->name, strlen(pl->name));
        if (!e)
            goto out;
        e->lat = e->town_lat = pl->lat;
        e->lon = e->town_lon = pl->lon;
        e->min_zoom = (float)placename_town_zoom(2000.0 + 500.0 * pl->n_stations, 0);
        e->max_zoom = 99.0f;
        e->place = i;
        e->from_library = 1;
    }
    rc = 0;
out:
    if (p->n)
        qsort(p->items, (size_t)p->n, sizeof(*p->items), by_zoom);
    strmap_free(&names);
    free(next);
    free(town);
    return rc;
}
