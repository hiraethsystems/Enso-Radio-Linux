/* See stick.h. */
#include "stick.h"

static void put(stick_axis *a, stick_span now, stick_span area, const stick_rules *r)
{
    a->before = now.pos - area.pos;
    a->size = now.size;
    a->after = area.size - a->before - now.size;
    a->area = area.size;
    if (r->centre)
        a->side = STICK_CENTRE;
    else if (r->resizable && a->before * 2 < area.size && a->after * 2 < area.size &&
             now.size * 2 >= area.size)
        a->side = STICK_BOTH;
    else
        a->side = a->before <= a->after ? STICK_START : STICK_END;
}

static stick_span place(const stick_axis *a, stick_span area, const stick_rules *r)
{
    stick_span s;
    int gap = a->side == STICK_END ? a->after : a->before, room;

    s.size = a->size;
    if (a->side == STICK_BOTH) {
        s.size = area.size - a->before - a->after;
    } else if (r->resizable) {
        /* Never grown, but shrunk to fit if it did before. */
        room = area.size - (gap > 0 ? gap : 0);
        if (s.size > room && a->before >= 0 && a->after >= 0)
            s.size = room;
    }
    if (s.size < r->min_size && s.size < a->size)
        s.size = r->min_size < a->size ? r->min_size : a->size;

    switch (a->side) {
    case STICK_END:
        s.pos = area.pos + area.size - a->after - s.size;
        break;
    case STICK_CENTRE:
        s.pos = area.pos + a->before + (area.size - a->area) / 2;
        break;
    default:
        s.pos = area.pos + a->before;
        break;
    }
    /* Keep the near end (and the title bar's) inside, unless the user put
     * it outside. */
    if (a->after >= 0 && s.pos + s.size > area.pos + area.size)
        s.pos = area.pos + area.size - s.size;
    if (a->before >= 0 && s.pos < area.pos)
        s.pos = area.pos;
    return s;
}

stick_span stick_update(stick_axis *a, stick_span now, stick_span old_area, stick_span area,
                        const stick_rules *r, int on)
{
    if (!a->set || now.pos != a->last_pos || now.size != a->last_size) {
        if (a->set)
            a->moved = 1;
        put(a, now, old_area, r);
        a->set = 1;
    }
    if (!on)
        put(a, now, area, r);
    else if (r->has_home && !a->moved)
        now = r->home;
    else
        now = place(a, area, r); /* where it was put, if the area is as it was then */
    a->last_pos = now.pos;
    a->last_size = now.size;
    return now;
}
