/* The Globe window. See globe_view.h. */
#include "globe_view.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "earth.h"
#include "fs.h"
/* core/globe.h's dwell timer: a place plays once it has stayed under the
 * crosshair for a moment. */
#include "globe.h"
#include "log.h"
#include "maplabels.h"
#include "place_view.h"
#include "tilenet.h"

#define DWELL_S 0.8
#define PANEL_H 56
#define ONLINE_UNSET (-1)
#define PICK_PX 22     /* logical px around the crosshair */
#define ALT_HOME 12000.0

static app_data *D;
static int online = ONLINE_UNSET; /* downloaded imagery; UNSET: off, never chosen */
static int keep_mb = 1024;        /* disk space for it */
static globeview_hooks H;
static earth_camera cam;
static double alt_target;
static int flying;
static double fly_lat, fly_lon;
static double vlat, vlon;   /* coasting, degrees per second */
static int dragging, drag_moved, drag_hit;
static double grab_lat, grab_lon;
static int press_x, press_y;
static uint64_t last_ms;
static globe_dwell dwell;
static int candidate = -1, auto_tune = 1, started;
static int show_lines = 1, show_names = 1;
static int px_w, px_h; /* the globe's size in real pixels, last frame */

static void underlay(int w, int h, void *ud);

static const char HELD_TIP[] = "A station is held: pick another from a list";

static double wrap_lon(double lon)
{
    while (lon >= 180.0)
        lon -= 360.0;
    while (lon < -180.0)
        lon += 360.0;
    return lon;
}

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void globeview_init(app_data *d, const globeview_hooks *hooks, const char *assets)
{
    char pack[1100], lines[1100], names[1100], cache[1100];
    snprintf(pack, sizeof(pack), "%searth-day.pack", assets);
    snprintf(lines, sizeof(lines), "%searth-lines.pack", assets);
    snprintf(names, sizeof(names), "%searth-names.txt", assets);
    snprintf(cache, sizeof(cache), "%scache/imagery/", PATHS.data);
    D = d;
    H = *hooks;
    cam.lat = config_get_int(&d->cfg, "globe", "lat_x100", 5200, -8500, 8500) / 100.0;
    cam.lon = config_get_int(&d->cfg, "globe", "lon_x100", -300, -18000, 18000) / 100.0;
    cam.alt = config_get_int(&d->cfg, "globe", "alt_km", 7000, (int)GLOBE_ALT_MIN,
                             (int)GLOBE_ALT_MAX);
    alt_target = cam.alt;
    auto_tune = config_get_int(&d->cfg, "globe", "auto_tune", 1, 0, 1);
    show_lines = config_get_int(&d->cfg, "globe", "lines", 1, 0, 1);
    show_names = config_get_int(&d->cfg, "globe", "names", 1, 0, 1);
    globe_dwell_init(&dwell);
    online = config_get_int(&d->cfg, "globe", "online_imagery", ONLINE_UNSET, ONLINE_UNSET, 1);
    if (earth_init(pack, lines, cache) != 0)
        LOG("globe: could not start the renderer");
    keep_mb = config_get_int(&d->cfg, "globe", "imagery_mb", 1024, 100, 100000);
    tilenet_set_limit_mb(keep_mb);
    earth_set_online(online == 1);
    earth_show_lines(show_lines);
    earth_set_places(&d->lib);
    maplabels_init(names);
    maplabels_set_library(&d->lib);
}

void globeview_save_settings(void)
{
    config_set_int(&D->cfg, "globe", "lat_x100", (int)lround(cam.lat * 100));
    config_set_int(&D->cfg, "globe", "lon_x100", (int)lround(cam.lon * 100));
    config_set_int(&D->cfg, "globe", "alt_km", (int)lround(cam.alt));
    config_set_int(&D->cfg, "globe", "auto_tune", auto_tune);
    config_set_int(&D->cfg, "globe", "lines", show_lines);
    config_set_int(&D->cfg, "globe", "names", show_names);
    config_set_int(&D->cfg, "globe", "online_imagery", online);
    config_set_int(&D->cfg, "globe", "imagery_mb", keep_mb);
}

void globeview_shutdown(void)
{
    globeview_save_settings();
    maplabels_shutdown();
    earth_shutdown();
}

void globeview_library_changed(void)
{
    earth_set_places(&D->lib);
    maplabels_set_library(&D->lib);
    globe_dwell_init(&dwell);
    candidate = -1;
}

int globeview_auto_tune(void)
{
    return auto_tune;
}

void globeview_set_auto_tune(int on)
{
    auto_tune = on;
}

int globeview_lines(void)
{
    return show_lines;
}

void globeview_set_lines(int on)
{
    show_lines = on;
    earth_show_lines(on);
}

int globeview_names(void)
{
    return show_names;
}

void globeview_set_names(int on)
{
    show_names = on;
}

void globeview_focus_place(int pl)
{
    if (pl < 0 || pl >= D->lib.n_places)
        return;
    flying = 1;
    fly_lat = D->lib.places[pl].lat;
    fly_lon = D->lib.places[pl].lon;
    vlat = vlon = 0;
    if (alt_target > 3000)
        alt_target = 3000;
    globe_dwell_force(&dwell, pl);
}

static int playing_place(void)
{
    int si = H.playing();
    return si >= 0 ? D->lib.stations.items[si].place : -1;
}

/* Plays a place: keeps the station if it is already one of the place's,
 * else the first. */
static void tune(int pl)
{
    if (pl < 0 || pl >= D->lib.n_places || !D->lib.places[pl].n_stations)
        return;
    if (playing_place() == pl)
        return;
    H.play(D->lib.places[pl].stations[0]);
}

/* The user picked a place (a click on its dot, or Enter): plays it, and
 * lists its stations if there is a choice. With a station held, only
 * lists them. */
static void pick(int pl)
{
    if (pl < 0)
        return;
    if (H.held()) {
        placeview_show(pl);
        return;
    }
    if (playing_place() == pl && !H.active())
        H.play(H.playing()); /* stopped or failed here: start it again */
    else
        tune(pl);
    if (D->lib.places[pl].n_stations > 1)
        placeview_show(pl);
    else
        placeview_follow(pl);
}

void globeview_list_place(void)
{
    int pl = candidate >= 0 ? candidate : playing_place();
    if (pl >= 0)
        placeview_show(pl);
    else
        ui_window_show(placeview_window);
}

static void step_station(int pl, int dir)
{
    const place *p;
    int si = H.playing(), k, cur = -1;
    if (pl < 0)
        return;
    p = &D->lib.places[pl];
    for (k = 0; k < p->n_stations; k++)
        if (p->stations[k] == si)
            cur = k;
    k = cur < 0 ? 0 : (cur + dir + p->n_stations) % p->n_stations;
    H.play(p->stations[k]);
    globe_dwell_force(&dwell, pl);
}

/* The crosshair has rested on a place. */
static void browse(int pl)
{
    if (!H.held())
        tune(pl);
    placeview_follow(pl);
}

/* Moves the camera so the grabbed point is under the pixel again. */
static void follow_grab(double sx, double sy)
{
    int i;
    for (i = 0; i < 4; i++) {
        double la, lo;
        if (!earth_unproject(&cam, px_w, px_h, sx, sy, &la, &lo))
            return;
        cam.lat = clampd(cam.lat + (grab_lat - la), -85.0, 85.0);
        cam.lon = wrap_lon(cam.lon + wrap_lon(grab_lon - lo));
    }
}

static void motion(double dt)
{
    /* Zoom eases in log space, so each step feels the same at any height. */
    double k = 1.0 - exp(-dt * 10.0);
    cam.alt = exp(log(cam.alt) + (log(alt_target) - log(cam.alt)) * k);
    if (fabs(cam.alt - alt_target) < 0.01)
        cam.alt = alt_target;
    if (flying) {
        double r = 1.0 - exp(-dt * 6.0), dl = wrap_lon(fly_lon - cam.lon);
        cam.lat += (fly_lat - cam.lat) * r;
        cam.lon = wrap_lon(cam.lon + dl * r);
        if (fabs(fly_lat - cam.lat) < 1e-4 && fabs(dl) < 1e-4)
            flying = 0;
    } else if (!dragging && (vlat != 0 || vlon != 0)) {
        double stop = earth_deg_per_px(&cam, px_h ? px_h : 600) * 3.0;
        cam.lat = clampd(cam.lat + vlat * dt, -85.0, 85.0);
        cam.lon = wrap_lon(cam.lon + vlon * dt);
        vlat *= exp(-dt * 3.0);
        vlon *= exp(-dt * 3.0);
        if (fabs(vlat) < stop && fabs(vlon) < stop)
            vlat = vlon = 0;
    }
}

static void input(rect g, float s, unsigned id, double dt)
{
    int over = ui_hover(g.x, g.y, g.w, g.h);
    double sx = (UI.mx - g.x) * s, sy = (UI.my - g.y) * s;
    double dpp = earth_deg_per_px(&cam, px_h ? px_h : 600);

    if (over && UI.pressed[0]) {
        UI.focus = id;
        UI.active = id;
        dragging = 1;
        drag_moved = 0;
        flying = 0;
        vlat = vlon = 0;
        press_x = UI.mx;
        press_y = UI.my;
        drag_hit = earth_unproject(&cam, px_w, px_h, sx, sy, &grab_lat, &grab_lon);
        if (UI.dbl && drag_hit) {
            /* Double-click: fly there and zoom in. */
            flying = 1;
            fly_lat = grab_lat;
            fly_lon = grab_lon;
            alt_target = fmax(alt_target * 0.4, GLOBE_ALT_MIN);
            dragging = 0;
        }
    }
    if (dragging && UI.down[0]) {
        double old_lat = cam.lat, old_lon = cam.lon;
        if (abs(UI.mx - press_x) + abs(UI.my - press_y) > 2)
            drag_moved = 1;
        if (drag_hit) {
            follow_grab(sx, sy);
        } else {
            /* Grabbed the sky: turn by the mouse movement instead. */
            cam.lat = clampd(cam.lat + UI.mdy * s * dpp, -85.0, 85.0);
            cam.lon = wrap_lon(cam.lon - UI.mdx * s * dpp / fmax(cos(cam.lat * 0.01745), 0.2));
        }
        if (dt > 0) {
            /* Smoothed velocity for coasting after release. */
            double nl = (cam.lat - old_lat) / dt, no = wrap_lon(cam.lon - old_lon) / dt;
            vlat = vlat * 0.6 + nl * 0.4;
            vlon = vlon * 0.6 + no * 0.4;
        }
        UI.cursor = SDL_SYSTEM_CURSOR_MOVE;
    } else if (dragging) {
        dragging = 0;
        if (!drag_moved) {
            /* A click on a dot turns to it and plays it. */
            int p = earth_pick(&cam, px_w, px_h, sx, sy, 10 * s);
            vlat = vlon = 0;
            if (p >= 0) {
                globeview_focus_place(p);
                pick(p);
            }
        }
    }
    if (over && UI.wheel) {
        alt_target = clampd(alt_target * pow(0.8, UI.wheel), GLOBE_ALT_MIN, GLOBE_ALT_MAX);
        UI.wheel = 0;
    }

    /* Keyboard, when the globe has the focus. */
    if (UI.focus == id && UI.scope_has_focus && UI.key) {
        double step = dpp * 60.0;
        int used = 1;
        switch (UI.key) {
        case SDLK_LEFT: flying = 0; cam.lon = wrap_lon(cam.lon - step / fmax(cos(cam.lat * 0.01745), 0.2)); break;
        case SDLK_RIGHT: flying = 0; cam.lon = wrap_lon(cam.lon + step / fmax(cos(cam.lat * 0.01745), 0.2)); break;
        case SDLK_UP: flying = 0; cam.lat = clampd(cam.lat + step, -85.0, 85.0); break;
        case SDLK_DOWN: flying = 0; cam.lat = clampd(cam.lat - step, -85.0, 85.0); break;
        case SDLK_PAGEUP:
        case SDLK_EQUALS:
        case SDLK_KP_PLUS: alt_target = fmax(alt_target * 0.6, GLOBE_ALT_MIN); break;
        case SDLK_PAGEDOWN:
        case SDLK_MINUS:
        case SDLK_KP_MINUS: alt_target = fmin(alt_target / 0.6, GLOBE_ALT_MAX); break;
        case SDLK_HOME: alt_target = ALT_HOME; break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (candidate >= 0) {
                pick(candidate);
                globe_dwell_force(&dwell, candidate);
            }
            break;
        default: used = 0; break;
        }
        if (used)
            UI.key = 0;
    }
}

/* A 9x-style crosshair, with the dwell progress as an amber ring. */
static void crosshair(int cx, int cy, double progress)
{
    int i;
    /* Over the imagery: black and white whatever the look. */
    draw_rect(cx - 11, cy - 1, 8, 3, COL(0, 0, 0));
    draw_rect(cx + 4, cy - 1, 8, 3, COL(0, 0, 0));
    draw_rect(cx - 1, cy - 11, 3, 8, COL(0, 0, 0));
    draw_rect(cx - 1, cy + 4, 3, 8, COL(0, 0, 0));
    draw_rect(cx - 10, cy, 6, 1, COL(0xFF, 0xFF, 0xFF));
    draw_rect(cx + 5, cy, 6, 1, COL(0xFF, 0xFF, 0xFF));
    draw_rect(cx, cy - 10, 1, 6, COL(0xFF, 0xFF, 0xFF));
    draw_rect(cx, cy + 5, 1, 6, COL(0xFF, 0xFF, 0xFF));
    if (progress > 0 && progress < 1) {
        int n = (int)(64 * progress);
        for (i = 0; i < n; i++) {
            double a = i / 64.0 * 6.283185 - 1.570796;
            int x = cx + (int)lround(cos(a) * 14), y = cy + (int)lround(sin(a) * 14);
            draw_rect(x, y, 2, 2, COL(0xF2, 0xA5, 0x41));
        }
    }
}

/* ---- downloaded imagery ---- */

int globeview_online(void)
{
    return online == 1;
}

void globeview_set_online(int on)
{
    online = on != 0;
    earth_set_online(online);
}

int globeview_keep_mb(void)
{
    return keep_mb;
}

void globeview_set_keep_mb(int mb)
{
    keep_mb = mb;
    tilenet_set_limit_mb(mb);
}

/* Text over the globe, with a dark shadow so it reads on any imagery. */
static void overlay_text(int x, int y, const char *s)
{
    draw_text(x + 1, y + 1, UI_FONT, 0, COLA(0, 0, 0, 0xC0), s);
    draw_text(x, y, UI_FONT, 0, COL(0xFF, 0xFF, 0xFF), s);
}

static void panel(rect r, unsigned id)
{
    int pl = candidate >= 0 ? candidate : playing_place(), si = H.playing();
    int x = r.x + 8, y = r.y + 6, right = r.x + r.w - 8;
    int held = H.held(), active = H.active();
    char line[700];

    draw_rect(r.x, r.y, r.w, r.h, UI_FACE);
    draw_rect(r.x, r.y, r.w, 1, UI_SHADOW);
    draw_rect(r.x, r.y + 1, r.w, 1, UI_HILIGHT);

    /* Zoom buttons on the right. */
    if (ui_tool_button(id ^ 0x21, ICON_ARROW_UP, right - 69, y + 8, 0, "Zoom in (Page Up)"))
        alt_target = fmax(alt_target * 0.5, GLOBE_ALT_MIN);
    if (ui_tool_button(id ^ 0x22, ICON_ARROW_DOWN, right - 46, y + 8, 0, "Zoom out (Page Down)"))
        alt_target = fmin(alt_target * 2.0, GLOBE_ALT_MAX);
    if (ui_tool_button(id ^ 0x23, ICON_GLOBE, right - 23, y + 8, 0, "Whole Earth (Home)"))
        alt_target = ALT_HOME;
    right -= 80;

    /* Under the arrows: what to do with the station that's playing. */
    {
        int bx = right - 98, by = y + 23, web = si >= 0 && H.website(si, 0);
        if (ui_tool_button_ex(id ^ 0x41, ICON_HOLD, bx, by, held, !active,
                              held ? "Let go of the station (Ctrl+H)"
                                   : "Hold this station while you browse others (Ctrl+H)"))
            H.toggle_hold();
        if (ui_tool_button_ex(id ^ 0x42, ICON_LOCATE, bx + 25, by, 0, playing_place() < 0,
                              "Back to the station playing (Ctrl+B)"))
            globeview_focus_place(playing_place());
        if (ui_tool_button_ex(id ^ 0x43, ICON_WEB, bx + 50, by, 0, !web,
                              web ? "Open the playing station's website"
                                  : "No website known for the station playing"))
            H.website(si, 1);
        if (ui_tool_button_ex(id ^ 0x44, ICON_LIST, bx + 75, by, placeview_window->open, pl < 0,
                              "Stations here")) {
            if (placeview_window->open)
                ui_window_close(placeview_window);
            else
                globeview_list_place();
        }
    }

    if (pl >= 0) {
        const place *p = &D->lib.places[pl];
        int k, idx = -1;
        for (k = 0; k < p->n_stations; k++)
            if (p->stations[k] == si)
                idx = k;
        ui_icon(ICON_TOWN, x, y, 0);
        draw_text_fit(x + 20, y + 12, right - x - 120, UI_FONT, 1, UI_TEXT, p->name);
        {
            int nw = draw_text_width(UI_FONT, 1, p->name);
            if (nw > right - x - 120)
                nw = right - x - 120;
            draw_text_fit(x + 26 + nw, y + 12, right - x - 126 - nw, UI_FONT, 0, UI_GRAYTEXT,
                          p->country);
        }
        /* Station n of N, with arrows to step through them. */
        if (p->n_stations > 1) {
            if (ui_tool_button_ex(id ^ 0x31, ICON_ARROW_LEFT, right - 96, y, 0, held,
                                  held ? HELD_TIP : "Previous station"))
                step_station(pl, -1);
            snprintf(line, sizeof(line), "%d / %d", idx >= 0 ? idx + 1 : 0, p->n_stations);
            draw_text(right - 73 + (50 - draw_text_width(UI_FONT, 0, line)) / 2, y + 15, UI_FONT,
                      0, UI_TEXT, line);
            if (ui_tool_button_ex(id ^ 0x32, ICON_ARROW_RIGHT, right - 23, y, 0, held,
                                  held ? HELD_TIP : "Next station"))
                step_station(pl, 1);
        } else {
            snprintf(line, sizeof(line), "1 station");
            draw_text(right - draw_text_width(UI_FONT, 0, line), y + 15, UI_FONT, 0, UI_GRAYTEXT,
                      line);
        }
        y += 22;
        if (si >= 0 && D->lib.stations.items[si].place == pl)
            snprintf(line, sizeof(line), "%s: %s", !active ? "Stopped" : held ? "Playing (held)" : "Playing",
                     D->lib.stations.items[si].name);
        else if (held)
            snprintf(line, sizeof(line), "%s", placeview_window->open
                                                 ? "Pick a station from the list to change to it"
                                                 : "Click the dot or press Enter to list its stations");
        else if (auto_tune)
            snprintf(line, sizeof(line), "Hold the crosshair here to listen, or press Enter");
        else
            snprintf(line, sizeof(line), "Press Enter or click the dot to listen");
        draw_text_fit(x + 20, y + 12, right - x - 126, UI_FONT, 0,
                      strncmp(line, "Playing", 7) == 0 ? (UI_FLAT ? UI_PAL.accent : COL(0, 0x60, 0)) : UI_GRAYTEXT,
                      line);
    } else {
        draw_text(x, y + 12, UI_FONT, 1, UI_TEXT, "Turn the globe to a place");
        draw_text_fit(x, y + 34, right - x - 106, UI_FONT, 0, UI_GRAYTEXT,
                      "Drag to turn, wheel to zoom, double-click to fly there.");
    }
}

void globeview_draw(ui_window *w, rect c, void *ud)
{
    rect g = { c.x, c.y, c.w, c.h - PANEL_H };
    float s = draw_scale();
    unsigned id = ui_id("globe");
    uint64_t now = SDL_GetTicks();
    double dt = last_ms ? (now - last_ms) / 1000.0 : 0;
    char line[200];
    (void)w;
    (void)ud;
    if (dt > 0.1)
        dt = 0.1;
    last_ms = now;
    px_w = (int)((g.x + g.w) * s + 0.5f) - (int)(g.x * s + 0.5f);
    px_h = (int)((g.y + g.h) * s + 0.5f) - (int)(g.y * s + 0.5f);
    if (px_w < 1 || px_h < 1)
        return;

    input(g, s, id, dt);
    motion(dt);
    candidate = earth_pick(&cam, px_w, px_h, px_w / 2.0, px_h / 2.0, PICK_PX * s);
    if (!started) {
        /* Don't start playing just because the app opened over a place. */
        globe_dwell_force(&dwell, candidate);
        started = 1;
    }
    {
        int t = globe_dwell_update(&dwell, candidate, now / 1000.0, DWELL_S);
        if (t >= 0 && auto_tune && !dragging)
            browse(t);
    }
    draw_underlay(g.x, g.y, g.w, g.h, underlay, NULL);
    if (show_names)
        maplabels_draw(&cam, g, px_w, px_h, candidate);
    crosshair(g.x + g.w / 2, g.y + g.h / 2,
              auto_tune && candidate >= 0 && candidate != playing_place() &&
                      (!H.held() || placeview_window->open)
                  ? globe_dwell_progress(&dwell, now / 1000.0, DWELL_S) : 0);
    if (cam.alt >= 100)
        snprintf(line, sizeof(line), "Eye %s%.0f km", cam.alt >= 10000 ? "" : "", cam.alt);
    else
        snprintf(line, sizeof(line), "Eye %.1f km", cam.alt);
    overlay_text(g.x + g.w - 6 - draw_text_width(UI_FONT, 0, line), g.y + g.h - 6, line);
    overlay_text(g.x + 6, g.y + g.h - 6, show_names ? "Imagery: NASA Blue Marble. Map: Natural Earth, GeoNames"
                                                     : "Imagery: NASA Blue Marble");
    if (earth_shows_online()) {
        /* EOX's wording, on two lines where one is too long. */
        static const char by[] = "Close-up imagery: EOxCloudless https://cloudless.eox.at by EOX IT "
                                 "Services GmbH";
        static const char data[] = "(Contains modified Copernicus Sentinel data 2016 & 2017)";
        snprintf(line, sizeof(line), "%s %s", by, data);
        if (draw_text_width(UI_FONT, 0, line) < g.w - 12) {
            overlay_text(g.x + 6, g.y + g.h - 20, line);
        } else {
            overlay_text(g.x + 6, g.y + g.h - 34, by);
            overlay_text(g.x + 6, g.y + g.h - 20, data);
        }
    }
    if (online == 1 && earth_wants_online() && tilenet_failing())
        overlay_text(g.x + 6, g.y + 16, "Sharper images can't be downloaded at the moment");
    if (online == ONLINE_UNSET && earth_wants_online())
        overlay_text(g.x + 6, g.y + 16, "Sharper images can be downloaded: see File, Settings");

    panel((rect){ c.x, c.y + c.h - PANEL_H, c.w, PANEL_H }, id);
}

static void underlay(int w, int h, void *ud)
{
    (void)ud;
    /* Uploads happen here, in the globe's own pass, never in the middle
     * of the interface's drawing (they change the bound texture). */
    earth_update();
    earth_render(&cam, w, h, draw_scale(), candidate, playing_place());
}
