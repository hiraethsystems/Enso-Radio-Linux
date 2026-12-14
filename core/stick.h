/*
 * Keeps the app's inner windows at their sides of the main window when that
 * changes size. One stick_axis per window and direction; the left-right and
 * top-bottom directions work the same way.
 *
 * A window the user hasn't moved or sized in a direction follows the app's
 * own layout ("home") there. One they have sticks to the side it is nearer,
 * or stretches with the main window if it reaches from one half to the other
 * and covers at least half of it. Positions are always worked out from where
 * the window was last put, not from the last frame, so making the main
 * window small and large again puts everything back.
 */
#ifndef ENSO_STICK_H
#define ENSO_STICK_H

typedef enum { STICK_START, STICK_END, STICK_BOTH, STICK_CENTRE } stick_side;

typedef struct {
    int set;             /* 0 until the first update */
    int moved;           /* the user has changed it: home no longer applies */
    stick_side side;
    int before, size, after; /* gaps to the two sides, and the size, when put there */
    int area;                /* the size of the area then */
    int last_pos, last_size; /* what the last update gave */
} stick_axis;

typedef struct {
    int pos, size;
} stick_span;

typedef struct {
    int min_size;
    int resizable;
    int centre;      /* a dialog: keeps its distance from the middle */
    int has_home;
    stick_span home; /* in the new area */
} stick_rules;

/* `now` is where the window is, put there while the area was `old_area`;
 * returns where it goes in `area`. With on = 0 it stays, and that becomes
 * the place it sticks to later. */
stick_span stick_update(stick_axis *a, stick_span now, stick_span old_area, stick_span area,
                        const stick_rules *rules, int on);

#endif
