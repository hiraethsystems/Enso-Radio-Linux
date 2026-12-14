/* The Globe window: the globe with a crosshair that tunes to the place
 * under it, mouse and keyboard controls, and a 9x panel below with the
 * place and its stations. */
#ifndef ENSO_GLOBE_VIEW_H_DESKTOP
#define ENSO_GLOBE_VIEW_H_DESKTOP

#include "data.h"
#include "ui.h"

typedef struct {
    void (*play)(int si);
    int (*playing)(void);
    /* Something is on (connecting and reconnecting included), and the user
     * wants to keep it while browsing: the globe then never changes the
     * station, it only lists places. */
    int (*active)(void);
    int (*held)(void);
    void (*toggle_hold)(void);
    /* Opens a station's website, or with open = 0 only says if it has one. */
    int (*website)(int si, int open);
} globeview_hooks;

/* Needs a current GL context. `assets` is the folder (ending in a
 * separator) with earth-day.pack, earth-lines.pack and earth-names.txt. */
void globeview_init(app_data *d, const globeview_hooks *hooks, const char *assets);
void globeview_shutdown(void);
void globeview_library_changed(void);
/* Turns the globe to a place (smoothly), counting it as tuned. */
void globeview_focus_place(int place);
/* Opens the list of stations at the place under the crosshair, or else at
 * the one playing. */
void globeview_list_place(void);
/* Sharper imagery, downloaded for close views (off until the user turns it
 * on), and the disk space it may take. */
int globeview_online(void);
void globeview_set_online(int on);
int globeview_keep_mb(void);
void globeview_set_keep_mb(int mb);
/* Puts the globe's settings in the config (not yet on disk). */
void globeview_save_settings(void);
/* Window contents. */
void globeview_draw(ui_window *w, rect client, void *ud);
/* Settings: auto-tune on/off, and the camera to save. */
int globeview_auto_tune(void);
void globeview_set_auto_tune(int on);
/* Map lines and place names over the imagery, on/off. */
int globeview_lines(void);
void globeview_set_lines(int on);
int globeview_names(void);
void globeview_set_names(int on);

#endif
