/* Tests for core/placenames.c. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "placenames.h"
#include "test.h"

static const placename *find(const placenames *p, const char *name)
{
    int i;
    for (i = 0; i < p->n; i++)
        if (strcmp(p->items[i].name, name) == 0)
            return &p->items[i];
    return NULL;
}

static void add_station(station_list *l, const char *url, const char *country, const char *city,
                        double lat, double lon)
{
    station *s = station_list_add(l);
    station_set(&s->name, url);
    station_set(&s->url, url);
    station_set(&s->country, country);
    station_set(&s->city, city);
    s->lat = lat;
    s->lon = lon;
    s->has_coords = 1;
}

static const char TEXT[] =
    "# a comment\n"
    "C|Wales|52.35|-3.75|5.2|9.0\n"
    "T|Newport|51.5877|-2.9984|128060|0\n"
    "T|Cardiff|51.4800|-3.1800|447287|0\n"
    "T|Newport|41.4901|-71.3128|24672|0\n"
    "T|Paris|48.8534|2.3488|2138551|1\n"
    /* None of these parse. */
    "T|No numbers\n"
    "T||1|2|3|0\n"
    "T|Too few|1|2|3\n"
    "T|Too many|1|2|3|0|5\n"
    "T|Off the Earth|91|0|1000|0\n"
    "T|Not a number|nan|0|1000|0\n"
    "X|Other|1|2|3|0\n";

static void test_parse(void)
{
    placenames p;
    const placename *e;
    int i;

    placenames_init(&p);
    CHECK(placenames_parse(&p, TEXT, strlen(TEXT)) == 5);
    e = find(&p, "Wales");
    CHECK(e && e->country && fabs(e->min_zoom - 5.2) < 1e-5 && fabs(e->max_zoom - 9) < 1e-5);
    e = find(&p, "Paris");
    CHECK(e && !e->country && e->place == -1 && e->lat == 48.8534 && e->lon == 2.3488);
    /* Sorted: the capital first. */
    CHECK(e == &p.items[0]);
    for (i = 1; i < p.n; i++)
        CHECK(p.items[i - 1].min_zoom <= p.items[i].min_zoom);
    placenames_free(&p);
    CHECK(p.n == 0 && p.items == NULL);
}

static void test_zoom(void)
{
    CHECK(fabs(placename_zoom(156.543) - 0) < 1e-9);
    CHECK(fabs(placename_zoom(156.543 / 8) - 3) < 1e-9);
    CHECK(placename_town_zoom(5e6, 0) == 4.2);
    CHECK(placename_town_zoom(1e5, 1) < placename_town_zoom(1e5, 0));
    CHECK(placename_town_zoom(0, 0) == placename_town_zoom(300, 0));
    CHECK(placename_town_zoom(3e7, 1) == 4.0);
}

static void test_library(void)
{
    placenames p;
    station_list in;
    library lib, empty;
    load_report r;
    const placename *e;
    int round, i, newports = 0;

    report_init(&r);
    station_list_init(&in);
    library_init(&lib);
    library_init(&empty);
    /* 5 km from GeoNames' Cardiff, in different case. */
    add_station(&in, "http://a/1", "Wales", "CARDIFF", 51.52, -3.21);
    /* The Welsh Newport, not the American one. */
    add_station(&in, "http://a/2", "Wales", "Newport", 51.60, -3.00);
    add_station(&in, "http://a/3", "Wales", "Trefhedyn", 52.05, -4.47);
    add_station(&in, "http://a/4", "Wales", "Country-wide", 52.30, -3.70);
    CHECK(library_build(&lib, &in, &r) == 0);

    placenames_init(&p);
    placenames_parse(&p, TEXT, strlen(TEXT));
    /* Twice: matching again must not pile names up. */
    for (round = 0; round < 2; round++) {
        CHECK(placenames_set_library(&p, &lib) == 0);
        CHECK(p.n == 6);
        e = find(&p, "Cardiff");
        CHECK(e && e->place >= 0 && e->lat == 51.52 && e->town_lat == 51.48);
        e = find(&p, "Trefhedyn");
        CHECK(e && e->from_library && e->place >= 0);
        CHECK(find(&p, "Country-wide") == NULL);
    }
    for (i = 0; i < p.n; i++)
        if (strcmp(p.items[i].name, "Newport") == 0) {
            newports++;
            CHECK((p.items[i].place >= 0) == (p.items[i].town_lon > -10));
        }
    CHECK(newports == 2);
    /* An emptied library puts everything back. */
    CHECK(placenames_set_library(&p, &empty) == 0);
    CHECK(p.n == 5);
    e = find(&p, "Cardiff");
    CHECK(e && e->place == -1 && e->lat == 51.48);

    placenames_free(&p);
    library_free(&lib);
    library_free(&empty);
    station_list_free(&in);
    report_free(&r);
}

void run_placenames_tests(void)
{
    test_parse();
    test_zoom();
    test_library();
}
