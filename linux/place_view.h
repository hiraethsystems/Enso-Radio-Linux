/* The Stations Here window: every station at one place on the globe, with
 * a filter. A click plays a station. It opens when a dot is clicked, and
 * while open it follows the place the crosshair rests on. */
#ifndef ENSO_PLACE_VIEW_H
#define ENSO_PLACE_VIEW_H

#include "data.h"
#include "ui.h"

typedef struct {
    void (*play)(int si);
    /* The station chosen last, or -1, and whether it is on (connecting
     * and reconnecting included). */
    int (*playing)(void);
    int (*active)(void);
    /* Opens a station's website, or with open = 0 only says if it has one. */
    int (*website)(int si, int open);
} placeview_hooks;

void placeview_init(app_data *d, const placeview_hooks *hooks);
void placeview_free(void);
/* After the library is reloaded (indices change). */
void placeview_library_changed(void);

/* Lists a place and opens the window. */
void placeview_show(int place);
/* Lists a place if the window is open. */
void placeview_follow(int place);

extern ui_window *placeview_window;

#endif
