/* Tests for core/stick.c. */
#include <string.h>

#include "stick.h"
#include "test.h"

static stick_span area_now;

static stick_span to(stick_axis *a, stick_span w, int pos, int size, const stick_rules *r, int on)
{
    stick_span area = { pos, size };
    w = stick_update(a, w, area_now, area, r, on);
    area_now = area;
    return w;
}

#define IS(w, p, s) CHECK((w).pos == (p) && (w).size == (s))

void run_stick_tests(void)
{
    stick_rules r = { 100, 1, 0, 0, { 0, 0 } };
    stick_axis a;
    stick_span w;
    int i;

    /* Near the start: stays, shrinks when there is no room, comes back. */
    memset(&a, 0, sizeof(a));
    area_now = (stick_span){ 0, 1000 };
    w = (stick_span){ 10, 300 };
    w = to(&a, w, 0, 1000, &r, 1);
    IS(w, 10, 300);
    w = to(&a, w, 0, 2000, &r, 1);
    IS(w, 10, 300);
    w = to(&a, w, 0, 200, &r, 1);
    IS(w, 10, 190);
    w = to(&a, w, 0, 50, &r, 1); /* not below its minimum; its start stays visible */
    IS(w, 0, 100);
    w = to(&a, w, 0, 1000, &r, 1);
    IS(w, 10, 300);

    /* The user drags it to the other side: it sticks there. */
    w.pos = 680;
    w = to(&a, w, 0, 1000, &r, 1);
    IS(w, 680, 300);
    w = to(&a, w, 0, 1600, &r, 1);
    IS(w, 1280, 300);
    for (i = 1600; i >= 200; i -= 7)
        w = to(&a, w, 0, i, &r, 1);
    w = to(&a, w, 0, 1000, &r, 1);
    IS(w, 680, 300);
    /* The area itself moves (the toolbar is hidden). */
    w = to(&a, w, 31, 1000, &r, 1);
    IS(w, 711, 300);
    w = to(&a, w, 0, 1000, &r, 1);
    IS(w, 680, 300);

    /* Dragged and the area changed at once: measured in the old area. */
    w.pos = 690;
    w = to(&a, w, 0, 1100, &r, 1);
    IS(w, 790, 300);

    /* Put partly outside on purpose: stays that way. */
    memset(&a, 0, sizeof(a));
    w = (stick_span){ 900, 300 };
    area_now = (stick_span){ 0, 1000 };
    w = to(&a, w, 0, 1000, &r, 1);
    w = to(&a, w, 0, 800, &r, 1);
    IS(w, 700, 300);

    /* From one half to the other, and most of the area: stretches. */
    memset(&a, 0, sizeof(a));
    w = (stick_span){ 200, 700 };
    area_now = (stick_span){ 0, 1000 };
    w = to(&a, w, 0, 1000, &r, 1);
    w = to(&a, w, 0, 1500, &r, 1);
    IS(w, 200, 1200);
    w = to(&a, w, 0, 1000, &r, 1);
    IS(w, 200, 700);

    /* A dialog keeps its place in the middle and its size. */
    {
        stick_rules d = { 100, 0, 1, 0, { 0, 0 } };
        memset(&a, 0, sizeof(a));
        w = (stick_span){ 400, 200 };
        area_now = (stick_span){ 0, 1000 };
        w = to(&a, w, 0, 1000, &d, 1);
        w = to(&a, w, 0, 600, &d, 1);
        IS(w, 200, 200);
        w = to(&a, w, 0, 150, &d, 1);
        IS(w, 0, 200);
    }

    /* Home: followed until the user moves the window. */
    r.has_home = 1;
    r.home = (stick_span){ 5, 50 };
    memset(&a, 0, sizeof(a));
    w = (stick_span){ 1, 2 };
    w = to(&a, w, 0, 1000, &r, 1);
    IS(w, 5, 50);
    r.home.size = 70;
    w = to(&a, w, 0, 1100, &r, 1);
    IS(w, 5, 70);
    w.size = 200;
    w = to(&a, w, 0, 1100, &r, 1);
    IS(w, 5, 200);

    /* Off: nothing moves; on again: sticks from where it is now. */
    w = to(&a, w, 0, 2000, &r, 0);
    IS(w, 5, 200);
    w.pos = 1700;
    w = to(&a, w, 0, 2000, &r, 0);
    w = to(&a, w, 0, 1900, &r, 0);
    IS(w, 1700, 200);
    w = to(&a, w, 0, 1900, &r, 1);
    IS(w, 1700, 200);
    w = to(&a, w, 0, 1800, &r, 1);
    IS(w, 1600, 200);
}
