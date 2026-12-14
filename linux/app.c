/*
 * The main window: menus, toolbar, status bar and the workspace with the
 * Stations, Now Playing and other child windows. The desktop draws the
 * title bar and border; the menu bar starts at the top of the window.
 */
#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "data.h"
#include "draw.h"
#include "font.h"
#include "fs.h"
#include "gallery.h"
#include "gl.h"
#include "globe_view.h"
#include "library_view.h"
#include "list_dialog.h"
#include "list_download.h"
#include "log.h"
#include "place_view.h"
#include "player.h"
#include "tilenet.h"
#include "track_info.h"
#include "ui.h"

#define PREBUFFER_BYTES (64 * 1024)
#define RECENT_SAVE_MS 5000 /* recent.txt is saved this long after a change */
#define STATUS_MS 5000

enum {
    CMD_NONE,
    CMD_PLAY, CMD_STOP, CMD_EXIT, CMD_FAV, CMD_PROPS, CMD_PLACE, CMD_RANDOM, CMD_FIND,
    CMD_ADD, CMD_RELOAD, CMD_OPEN_FOLDER, CMD_REPORT, CMD_WEBSITE, CMD_DOWNLOAD,
    CMD_TOOLBAR, CMD_STATUSBAR, CMD_SMOOTH, CMD_SCALE_AUTO, CMD_ZOOM_IN, CMD_ZOOM_OUT,
    CMD_CASCADE, CMD_TILE, CMD_SHOW_STATIONS, CMD_SHOW_PLAYER, CMD_GALLERY, CMD_ABOUT,
    CMD_SHOW_GLOBE, CMD_AUTO_TUNE, CMD_GLOBE_FILL, CMD_MAP_LINES, CMD_MAP_NAMES,
    CMD_HOLD, CMD_LOCATE, CMD_SHOW_PLACE, CMD_STICK, CMD_START_MAX, CMD_SETTINGS,
    CMD_LOOK_FIRST, /* CMD_LOOK_FIRST + a look_setting */
    CMD_LOOK_LAST = CMD_LOOK_FIRST + LOOK_SET_COUNT - 1,
    CMD_SCALE_FIRST /* CMD_SCALE_FIRST + i is SCALES[i]; keep last */
};

/* Interface sizes, in percent. */
static const int SCALES[] = { 100, 125, 150, 175, 200, 250, 300 };
#define N_SCALES ((int)(sizeof(SCALES) / sizeof(SCALES[0])))

static struct {
    SDL_Window *win;
    app_data d;
    int scale_setting; /* percent, 0 for automatic */
    int show_toolbar, show_status;
    int volume, muted;
    int quit;

    /* The interface scale, and pixels per SDL point, of the last frame. */
    float cur_scale, px_per_point;

    player_status st;
    int playing_si;        /* library station playing, or -1 */
    int hold;              /* keep it while browsing the globe */
    char playing_name[512];
    char playing_place[300];
    char playing_url[512];
    char url[512];         /* the Now Playing address box */
    char status_msg[300];
    uint64_t status_until;
    int recent_dirty;
    uint64_t recent_due;

    ui_window *w_stations, *w_player, *w_gallery, *w_about, *w_globe, *w_settings;

    SDL_Cursor *cursors[SDL_SYSTEM_CURSOR_COUNT];
    SDL_SystemCursor cursor_now;
    int text_input_on;
    uint64_t first_frame;
    int stick_windows;     /* windows keep to their sides when the app is resized */
    int start_maximized;
    char os_title[600];
} A;

static void command(int cmd);

/* ---- settings ---- */

static void load_settings(void)
{
    config *c = &A.d.cfg;
    A.scale_setting = config_get_int(c, "ui", "scale", 0, 0, 300);
    if (A.scale_setting > 0 && A.scale_setting <= 4)
        A.scale_setting *= 100; /* build 32 stored 1-3 */
    if (A.scale_setting && A.scale_setting < 100)
        A.scale_setting = 100;
    A.show_toolbar = config_get_int(c, "ui", "toolbar", 1, 0, 1);
    A.show_status = config_get_int(c, "ui", "status_bar", 1, 0, 1);
    A.stick_windows = config_get_int(c, "ui", "stick_windows", 1, 0, 1);
    A.start_maximized = config_get_int(c, "ui", "start_maximized", 1, 0, 1);
    A.volume = config_get_int(c, "player", "volume", 80, 0, 100);
    font_set_smooth(config_get_int(c, "ui", "smooth_fonts", 0, 0, 1));
    theme_set(theme_setting_from_name(config_get(c, "ui", "look")));
}

static void save_settings(void)
{
    config *c = &A.d.cfg;
    config_set_int(c, "ui", "scale", A.scale_setting);
    config_set_int(c, "ui", "toolbar", A.show_toolbar);
    config_set_int(c, "ui", "status_bar", A.show_status);
    config_set_int(c, "ui", "stick_windows", A.stick_windows);
    config_set_int(c, "ui", "start_maximized", A.start_maximized);
    config_set_int(c, "ui", "smooth_fonts", font_smooth());
    config_set(c, "ui", "look", theme_setting_name(theme_setting()));
    config_set_int(c, "player", "volume", A.volume);
    config_set_int(c, "ui", "globe_fills", A.w_globe->maximized);
    if (data_save_config(&A.d) != 0)
        LOG("config: could not save %s", PATHS.config);
}

/* ---- playing ---- */

static void status(const char *msg)
{
    snprintf(A.status_msg, sizeof(A.status_msg), "%s", msg);
    A.status_until = SDL_GetTicks() + STATUS_MS;
}

static void start_url(const char *name, const char *place, const char *url, int si)
{
    /* The arguments may point into A or the library; copy first. */
    char n[512], p[300], u[512];
    snprintf(n, sizeof(n), "%s", name);
    snprintf(p, sizeof(p), "%s", place);
    snprintf(u, sizeof(u), "%s", url);
    memcpy(A.playing_name, n, sizeof(n));
    memcpy(A.playing_place, p, sizeof(p));
    memcpy(A.playing_url, u, sizeof(u));
    memcpy(A.url, u, sizeof(u));
    A.playing_si = si;
    player_start(A.playing_url, PREBUFFER_BYTES);
    userlist_push_front(&A.d.recent, A.playing_url, RECENT_MAX);
    A.recent_dirty = 1;
    A.recent_due = SDL_GetTicks() + RECENT_SAVE_MS;
    libview_lists_changed();
}

static void play_station(int si)
{
    const station *s;
    char where[300] = "";
    if (si < 0 || si >= A.d.lib.stations.count)
        return;
    s = &A.d.lib.stations.items[si];
    if (s->place >= 0) {
        const place *p = &A.d.lib.places[s->place];
        snprintf(where, sizeof(where), "%s%s%s", p->name, p->country[0] ? ", " : "", p->country);
    } else {
        snprintf(where, sizeof(where), "Unplaced (%s)", s->source_file);
    }
    start_url(s->name, where, s->url, si);
}

/* An address typed into Now Playing: a library station if it is one. */
static void play_address(void)
{
    char u[512];
    int si;
    snprintf(u, sizeof(u), "%s", A.url);
    si = library_find_url(&A.d.lib, u);
    if (si >= 0)
        play_station(si);
    else if (u[0])
        start_url(u, "Not in your station list", u, -1);
}

/* From the Stations window or a menu: the globe turns to the place too.
 * (Tuning from the globe itself doesn't move it.) */
static void play_from_list(int si)
{
    play_station(si);
    if (si >= 0 && si < A.d.lib.stations.count && A.d.lib.stations.items[si].place >= 0)
        globeview_focus_place(A.d.lib.stations.items[si].place);
}

static int playing_station(void)
{
    return A.playing_si;
}

/* Something is on, or trying to be. */
static int player_active(void)
{
    return A.playing_name[0] && A.st.state != PLAYER_IDLE && A.st.state != PLAYER_STOPPING &&
           A.st.state != PLAYER_ERROR;
}

static int station_held(void)
{
    return A.hold;
}

/* Holding: the globe no longer changes the station; picking one from a
 * list still does, and that one is then held. Stop lets go. A station that
 * fails stays held, so browsing doesn't start another by surprise. */
static void toggle_hold(void)
{
    if (!A.hold && !player_active())
        return;
    A.hold = !A.hold;
    status(A.hold ? "Holding this station: browse the globe, and pick from a list to change it"
                  : "No longer holding the station");
}

static void stop_playing(void)
{
    A.hold = 0;
    player_stop();
}

/* Random Place: with a station held, only shows what is there. */
static void visit_station(int si)
{
    int pl = A.d.lib.stations.items[si].place;
    if (!A.hold) {
        play_from_list(si);
    } else if (pl >= 0) {
        globeview_focus_place(pl);
        placeview_show(pl);
    }
}

static void reload_library(void)
{
    char url[512];
    snprintf(url, sizeof(url), "%s", A.playing_url);
    data_reload_library(&A.d);
    /* Station indices changed: find the playing one again. */
    A.playing_si = url[0] ? library_find_url(&A.d.lib, url) : -1;
    libview_library_changed();
    placeview_library_changed();
    globeview_library_changed();
    {
        char msg[200];
        snprintf(msg, sizeof(msg), "Reloaded: %d stations, %d problem%s", A.d.lib.stations.count,
                 A.d.report.errors, A.d.report.errors == 1 ? "" : "s");
        status(msg);
    }
}

static const char *state_text(const player_status *st)
{
    static char buf[300];
    switch (st->state) {
    case PLAYER_IDLE: return "Stopped";
    case PLAYER_CONNECTING: return "Connecting...";
    case PLAYER_BUFFERING:
        snprintf(buf, sizeof(buf), "Buffering %u%%", st->prebuffer_pct);
        return buf;
    case PLAYER_PLAYING: return "Playing";
    case PLAYER_STOPPING: return "Stopping...";
    case PLAYER_ERROR: return "Error";
    case PLAYER_RECONNECTING:
        snprintf(buf, sizeof(buf), "Reconnecting in %u s (try %d of %d)", st->retry_in_s,
                 st->reconnect_attempt, st->reconnect_max);
        return buf;
    }
    return "";
}

/* ---- Now Playing ---- */

/* A station's website: "web:" in its notes, or for the station playing,
 * the address the stream sends (icy-url). Returns 1 if there is one. */
static int station_website(int si, char *url, size_t n)
{
    if (si >= 0 && si < A.d.lib.stations.count &&
        notes_web(A.d.lib.stations.items[si].notes, url, n))
        return 1;
    /* (both are -1 for an address that isn't in the station list) */
    if (si == A.playing_si && A.st.icy_url[0]) {
        snprintf(url, n, "%s", A.st.icy_url);
        return 1;
    }
    return 0;
}

static void open_website(const char *url)
{
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)
        return;
    LOG("app: opening %s", url);
    if (!SDL_OpenURL(url)) {
        char msg[300];
        snprintf(msg, sizeof(msg), "Could not open the website: %s", SDL_GetError());
        status(msg);
    }
}


static int website_hook(int si, int open)
{
    char web[512];
    if (!station_website(si, web, sizeof(web)))
        return 0;
    if (open)
        open_website(web);
    return 1;
}

static void player_window(ui_window *w, rect c, void *ud)
{
    const player_status *st = &A.st;
    int x = c.x + 10, y = c.y + 8, wide = c.w - 20, vol = A.volume, fav;
    char line[300];
    (void)w;
    (void)ud;

    fav = A.playing_si >= 0 &&
          userlist_index(&A.d.favs, A.d.lib.stations.items[A.playing_si].url) >= 0;
    draw_text_fit(x, y + 18, wide - 28, UI_FONT_BIG, 1, UI_TEXT,
                  A.playing_name[0] ? A.playing_name : "Nothing playing");
    if (A.playing_si >= 0 &&
        ui_tool_button(ui_id("np_fav"), ICON_STAR, x + wide - 23, y, fav,
                       fav ? "Remove from Favourites (Ctrl+D)" : "Add to Favourites (Ctrl+D)"))
        libview_toggle_favourite(A.playing_si);
    y += 26;
    if (A.playing_place[0]) {
        ui_icon(ICON_TOWN, x, y - 2, 0);
        if (A.playing_si >= 0 && A.d.lib.stations.items[A.playing_si].place >= 0 &&
            ui_hover(x, y - 2, wide, 16)) {
            UI.cursor = SDL_SYSTEM_CURSOR_POINTER;
            if (UI.pressed[0]) {
                libview_show_place(A.d.lib.stations.items[A.playing_si].place);
                ui_window_show(A.w_stations);
            }
        }
        draw_text_fit(x + 20, y + 10, wide - 20, UI_FONT, 0, UI_TEXT, A.playing_place);
        y += 18;
    }
    /* The song, then the artist. */
    draw_text_fit(x, y + 10, wide, UI_FONT, st->song[0] ? 1 : 0, UI_TEXT,
                  st->song[0] ? st->song : (st->icy_name[0] ? st->icy_name : " "));
    y += 18;
    if (st->artist[0])
        draw_text_fit(x, y + 10, wide, UI_FONT, 0, UI_GRAYTEXT, st->artist);
    y += 18;
    if (st->state == PLAYER_ERROR) {
        ui_text_wrap(x, y, wide, COL(0x80, 0, 0), st->error);
        y += 36;
    } else {
        snprintf(line, sizeof(line), "%s%s", state_text(st), A.hold ? " (held)" : "");
        ui_label(x, y, line);
        if (st->bitrate_kbps || st->codec[0]) {
            /* "HE-AAC, 64 kbps"; without a bitrate, "Opus, 48000 Hz". */
            if (st->bitrate_kbps)
                snprintf(line, sizeof(line), "%s%s%d kbps", st->codec, st->codec[0] ? ", " : "",
                         st->bitrate_kbps);
            else
                snprintf(line, sizeof(line), "%s, %ld Hz", st->codec, st->rate);
            draw_text(x + wide - draw_text_width(UI_FONT, 0, line), y + 10, UI_FONT, 0,
                      UI_GRAYTEXT, line);
        }
        y += 16;
        ui_progress(x, y, wide, 14, (int)st->fill_pct);
        y += 20;
    }

    if (ui_button_ex(ui_id("Play"), "&Play", x, y, 75, UI_BUTTON_H, 0, !A.url[0]))
        play_address();
    if (ui_button_ex(ui_id("Stop"), "&Stop", x + 81, y, 75, UI_BUTTON_H, 0,
                     st->state == PLAYER_IDLE || st->state == PLAYER_ERROR))
        stop_playing();
    ui_icon(A.muted ? ICON_SPEAKER_MUTE : ICON_SPEAKER, x + 166, y + 3, 0);
    if (ui_hover(x + 166, y + 3, 16, 16) && UI.pressed[0]) {
        A.muted = !A.muted;
        player_set_volume(A.muted ? 0 : A.volume);
    }
    if (ui_slider(ui_id("volume"), &vol, 0, 100, x + 186, y, wide - 186)) {
        A.volume = vol;
        A.muted = 0;
        player_set_volume(vol);
    }
    y += 29;
    {
        /* What to do with the station, a third of the width each. */
        char web[512];
        int bw = (wide - 12) / 3, has_web = station_website(A.playing_si, web, sizeof(web));
        int located = A.playing_si >= 0 && A.d.lib.stations.items[A.playing_si].place >= 0;
        if (ui_button_ex(ui_id("np_hold"), A.hold ? "Let Go" : "Hold", x, y, bw, UI_BUTTON_H, 0,
                         !A.hold && !player_active()))
            toggle_hold();
        if (ui_hover(x, y, bw, UI_BUTTON_H))
            ui_tooltip(ui_id("np_hold"), A.hold ? "Let the globe change the station again (Ctrl+H)"
                                                : "Keep this station on while you browse others "
                                                  "(Ctrl+H)");
        if (ui_button_ex(ui_id("np_show"), "Show on Globe", x + bw + 6, y, bw, UI_BUTTON_H, 0,
                         !located))
            command(CMD_LOCATE);
        if (ui_button_ex(ui_id("np_web"), "Website", x + 2 * (bw + 6), y, bw, UI_BUTTON_H, 0,
                         !has_web))
            open_website(web);
        if (ui_hover(x + 2 * (bw + 6), y, bw, UI_BUTTON_H))
            ui_tooltip(ui_id("np_web"), has_web ? web : "No website known for this station");
    }
    y += 32;
    ui_label(x, y + 4, "Address:");
    if (ui_edit(ui_id("url"), A.url, sizeof(A.url), x + 52, y, wide - 52) == 2)
        play_address();
}

static void about_window(ui_window *w, rect c, void *ud)
{
    char line[128];
    int x = c.x + 64;
    (void)ud;
    ui_icon(ICON_APP32, c.x + 16, c.y + 16, 0);
    draw_text(x, c.y + 30, UI_FONT_BIG, 1, UI_TEXT, "Ensō Radio");
    snprintf(line, sizeof(line), "Version %s (build %s) for Linux", ENSO_VERSION, ENSO_BUILD);
    ui_label(x, c.y + 40, line);
    ui_label(x, c.y + 56, "A radio player and explorer.");
    ui_label(x, c.y + 78, "By Aisling de Gr\xC3\xA1s");
    {
        /* The email address as a link: opens the desktop's mail program. */
        static const char email[] = "aisling@hiraeth.systems";
        unsigned col = UI_FLAT ? UI_PAL.accent : COL(0, 0, 0xFF);
        int ew = draw_text_width(UI_FONT, 0, email), ey = c.y + 94;
        draw_text(x, ey + 10, UI_FONT, 0, col, email);
        if (ui_hover(x, ey, ew, 16)) {
            draw_rect(x, ey + 12, ew, 1, col);
            UI.cursor = SDL_SYSTEM_CURSOR_POINTER;
            if (UI.pressed[0] && !SDL_OpenURL("mailto:aisling@hiraeth.systems"))
                LOG("app: could not open mailto: %s", SDL_GetError());
        }
    }
    ui_text_wrap(x, c.y + 120, c.w - x + c.x - 16, UI_TEXT,
                 "Licensed under the GNU GPL v3. The interface art is Ensō Radio's own, in "
                 "the style of Windows 9x; no Microsoft artwork, fonts or sounds are used. "
                 "Text in Liberation Sans and Noto (SIL Open Font License). The bundled "
                 "station list comes from Radio Browser, with town names there and on the "
                 "globe from GeoNames (CC BY 4.0). Globe imagery: NASA Blue Marble: Next "
                 "Generation (Reto Stöckli, NASA Earth Observatory). Close-up imagery, when "
                 "downloaded: EOxCloudless https://cloudless.eox.at by EOX IT Services GmbH "
                 "(Contains modified Copernicus Sentinel data 2016 & 2017), CC BY 4.0, through "
                 "EOX::Maps, https://maps.eox.at. Map lines and country "
                 "names: Natural Earth.");
    draw_rect(c.x + 10, c.y + c.h - 44, c.w - 20, 1, UI_SHADOW);
    draw_rect(c.x + 10, c.y + c.h - 43, c.w - 20, 1, UI_HILIGHT);
    if (ui_button_ex(ui_id("OK"), "OK", c.x + c.w - 85, c.y + c.h - 33, 75, UI_BUTTON_H, 1, 0) ||
        (UI.scope_has_focus && UI.key == SDLK_ESCAPE))
        ui_window_close(w);
}

/* ---- Settings ---- */

/* A setting kept elsewhere, as a check box. */
static void check_command(const char *label, int x, int y, int on, int cmd)
{
    if (ui_checkbox(label, x, y, &on))
        command(cmd);
}

static void settings_globe(rect r)
{
    static const char *const sizes[] = { "250 MB", "500 MB", "1 GB", "2 GB", "5 GB", "10 GB" };
    static const int mbs[] = { 250, 500, 1024, 2048, 5120, 10240 };
    int x = r.x + 10, y = r.y + 12, w = r.w - 20, i, sel = 2, on = globeview_online();
    long long kept = tilenet_kept_bytes();
    char line[100];

    ui_group("Sharper images", x, y, w, 164);
    if (ui_checkbox("&Download sharper satellite images when zoomed in", x + 12, y + 20, &on))
        globeview_set_online(on);
    ui_text_wrap(x + 30, y + 42, w - 42, UI_GRAYTEXT,
                 "About 10 m a pixel, from EOX (maps.eox.at). Its server sees your IP address "
                 "and which areas you look at. Images are kept on this computer, so places "
                 "you've seen stay sharp offline while this is on.");
    for (i = 0; i < 6; i++)
        if (globeview_keep_mb() >= mbs[i])
            sel = i;
    ui_label(x + 12, y + 108, "Keep at most:");
    if (ui_combo(ui_id("set_mb"), sizes, 6, &sel, x + 100, y + 104, 90))
        globeview_set_keep_mb(mbs[sel]);
    if (kept < 0)
        snprintf(line, sizeof(line), "Kept now: ...");
    else
        snprintf(line, sizeof(line), "Kept now: %.1f MB", kept / 1048576.0);
    ui_label(x + 12, y + 136, line);
    if (ui_button_ex(ui_id("set_clear"), "Delete Images", x + w - 112, y + 131, 100, UI_BUTTON_H, 0,
                     kept <= 0))
        tilenet_clear();

    y += 176;
    ui_group("On the globe", x, y, w, 88);
    check_command("Map &lines: coasts, borders, lakes and rivers", x + 12, y + 20,
                  globeview_lines(), CMD_MAP_LINES);
    check_command("Place &names", x + 12, y + 42, globeview_names(), CMD_MAP_NAMES);
    check_command("&Play the place under the crosshair", x + 12, y + 64, globeview_auto_tune(),
                  CMD_AUTO_TUNE);
}

static void settings_appearance(rect r)
{
    static const char *const looks[] = { "Classic", "System", "Breeze (KDE)", "Adwaita (GNOME)" };
    static const look_setting look_of[] = { LOOK_SET_CLASSIC, LOOK_SET_SYSTEM, LOOK_SET_BREEZE,
                                            LOOK_SET_ADWAITA };
    static const char *const sizes[] = { "Automatic", "100%", "125%", "150%", "175%", "200%",
                                         "250%", "300%" };
    int x = r.x + 10, y = r.y + 12, w = r.w - 20, i, sel = 0;

    ui_group("Look", x, y, w, 104);
    for (i = 0; i < 4; i++)
        if (look_of[i] == theme_setting())
            sel = i;
    ui_label(x + 12, y + 24, "Look:");
    if (ui_combo(ui_id("set_look"), looks, 4, &sel, x + 110, y + 20, 140))
        theme_set(look_of[sel]);
    for (i = 0, sel = 0; i < N_SCALES; i++)
        if (SCALES[i] == A.scale_setting)
            sel = i + 1;
    ui_label(x + 12, y + 52, "Interface size:");
    if (ui_combo(ui_id("set_size"), sizes, N_SCALES + 1, &sel, x + 110, y + 48, 140))
        A.scale_setting = sel ? SCALES[sel - 1] : 0;
    check_command("S&mooth screen fonts", x + 12, y + 78, font_smooth(), CMD_SMOOTH);

    y += 116;
    ui_group("Windows", x, y, w, 132);
    ui_checkbox("Open &maximised", x + 12, y + 20, &A.start_maximized);
    ui_checkbox("Windows inside stick to their &sides when the app is resized", x + 12, y + 42,
                &A.stick_windows);
    check_command("&Globe fills the window", x + 12, y + 64, A.w_globe->maximized, CMD_GLOBE_FILL);
    ui_checkbox("&Toolbar", x + 12, y + 86, &A.show_toolbar);
    ui_checkbox("Status &bar", x + 12, y + 108, &A.show_status);
}

/* Everything takes effect at once; it is saved on closing. */
static void settings_window(ui_window *w, rect c, void *ud)
{
    static const char *const tabs[] = { "Globe", "Appearance" };
    static int tab;
    rect body = ui_tabs(ui_id("set_tabs"), tabs, 2, &tab, c.x + 6, c.y + 6, c.w - 12, c.h - 48);
    (void)ud;
    if (tab == 0)
        settings_globe(body);
    else
        settings_appearance(body);
    if (ui_button_ex(ui_id("set_close"), "Close", c.x + c.w - 85, c.y + c.h - 33, 75, UI_BUTTON_H,
                     1, 0) ||
        (UI.scope_has_focus && UI.key == SDLK_ESCAPE))
        w->close_requested = 1;
    if (w->close_requested) {
        w->close_requested = 0;
        ui_window_close(w);
        if (!globeview_online())
            globeview_set_online(0); /* seen and left off: no more hint on the globe */
        globeview_save_settings();
        save_settings();
    }
}

/* ---- menus ---- */

static ui_menu_item file_items[] = {
    { "&Add Station by Address...", NULL, CMD_ADD, 0, NULL },
    { "&Reload Station Files", "F5", CMD_RELOAD, 0, NULL },
    { "&Download Station List...", NULL, CMD_DOWNLOAD, 0, NULL },
    { "&Open Data Folder", NULL, CMD_OPEN_FOLDER, 0, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&Settings...", "Ctrl+,", CMD_SETTINGS, 0, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "E&xit", "Alt+F4", CMD_EXIT, 0, NULL },
};
static ui_menu_item station_items[] = {
    { "&Play", NULL, CMD_PLAY, 0, NULL },
    { "&Stop", NULL, CMD_STOP, 0, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "Add to &Favourites", "Ctrl+D", CMD_FAV, 0, NULL },
    { "P&lace This Station...", NULL, CMD_PLACE, 0, NULL },
    { "P&roperties", "Alt+Enter", CMD_PROPS, 0, NULL },
    { "Open &Website", NULL, CMD_WEBSITE, 0, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&Hold Playing Station", "Ctrl+H", CMD_HOLD, 0, NULL },
    { "Show Playing Station on &Globe", "Ctrl+B", CMD_LOCATE, 0, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&Find...", "Ctrl+F", CMD_FIND, 0, NULL },
    { "Random Pla&ce", "Ctrl+R", CMD_RANDOM, 0, NULL },
};
static ui_menu_item size_items[] = {
    { "&Automatic", "Ctrl+0", CMD_SCALE_AUTO, MI_RADIO, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&100%", NULL, CMD_SCALE_FIRST + 0, MI_RADIO, NULL },
    { "12&5%", NULL, CMD_SCALE_FIRST + 1, MI_RADIO, NULL },
    { "1&50%", NULL, CMD_SCALE_FIRST + 2, MI_RADIO, NULL },
    { "1&75%", NULL, CMD_SCALE_FIRST + 3, MI_RADIO, NULL },
    { "&200%", NULL, CMD_SCALE_FIRST + 4, MI_RADIO, NULL },
    { "25&0%", NULL, CMD_SCALE_FIRST + 5, MI_RADIO, NULL },
    { "&300%", NULL, CMD_SCALE_FIRST + 6, MI_RADIO, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&Larger", "Ctrl++", CMD_ZOOM_IN, 0, NULL },
    { "S&maller", "Ctrl+-", CMD_ZOOM_OUT, 0, NULL },
};
static ui_menu size_menu = { size_items, 12 };
/* Linux only: Windows has the Classic look alone. */
static ui_menu_item look_items[] = {
    { "&Classic", NULL, CMD_LOOK_FIRST + LOOK_SET_CLASSIC, MI_RADIO, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&System", NULL, CMD_LOOK_FIRST + LOOK_SET_SYSTEM, MI_RADIO, NULL },
    { "&Breeze (KDE)", NULL, CMD_LOOK_FIRST + LOOK_SET_BREEZE, MI_RADIO, NULL },
    { "&Adwaita (GNOME)", NULL, CMD_LOOK_FIRST + LOOK_SET_ADWAITA, MI_RADIO, NULL },
};
static ui_menu look_menu = { look_items, 5 };
static ui_menu_item view_items[] = {
    { "&Toolbar", NULL, CMD_TOOLBAR, 0, NULL },
    { "Status &Bar", NULL, CMD_STATUSBAR, 0, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "Interface &Size", NULL, 0, 0, &size_menu },
    { "S&mooth Screen Fonts", NULL, CMD_SMOOTH, 0, NULL },
    { "&Look", NULL, 0, 0, &look_menu },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&Play Place Under Crosshair", NULL, CMD_AUTO_TUNE, 0, NULL },
    { "&Globe Fills Window", NULL, CMD_GLOBE_FILL, 0, NULL },
    { "Map L&ines", NULL, CMD_MAP_LINES, 0, NULL },
    { "Place &Names", NULL, CMD_MAP_NAMES, 0, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&Load Report...", NULL, CMD_REPORT, 0, NULL },
};
static ui_menu_item window_items[] = {
    { "&Cascade", NULL, CMD_CASCADE, 0, NULL },
    { "&Tile", NULL, CMD_TILE, 0, NULL },
    { "&Stick to Sides", NULL, CMD_STICK, 0, NULL },
    { "&Open Maximised", NULL, CMD_START_MAX, 0, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&1 Globe", NULL, CMD_SHOW_GLOBE, 0, NULL },
    { "&2 Stations", NULL, CMD_SHOW_STATIONS, 0, NULL },
    { "&3 Now Playing", NULL, CMD_SHOW_PLAYER, 0, NULL },
    { "&4 Stations Here", NULL, CMD_SHOW_PLACE, 0, NULL },
};
static ui_menu_item help_items[] = {
    { "&Control Gallery", NULL, CMD_GALLERY, 0, NULL },
    { NULL, NULL, 0, MI_SEPARATOR, NULL },
    { "&About Ensō Radio", NULL, CMD_ABOUT, 0, NULL },
};
static ui_menu menus[] = {
    { file_items, 8 }, { station_items, 13 }, { view_items, 13 }, { window_items, 9 },
    { help_items, 3 },
};
static const char *menu_labels[] = { "&File", "&Station", "&View", "&Window", "&Help" };

/* Sets the flags of the item with this command. */
static void set_item_flags(ui_menu *m, int cmd, unsigned flags)
{
    int i;
    for (i = 0; i < m->n; i++)
        if (m->items[i].command == cmd)
            m->items[i].flags = flags;
}


static void update_menu_checks(void)
{
    int i, cur = libview_current();
    const station *s = cur >= 0 ? &A.d.lib.stations.items[cur] : NULL;
    station_items[0].flags = cur < 0 && !A.url[0] ? MI_DISABLED : 0;
    station_items[1].flags = A.st.state == PLAYER_IDLE ? MI_DISABLED : 0;
    station_items[3].flags = s ? 0 : MI_DISABLED;
    station_items[3].label = s && userlist_index(&A.d.favs, s->url) >= 0
                                 ? "Remove from &Favourites" : "Add to &Favourites";
    station_items[4].flags = s && s->place < 0 ? 0 : MI_DISABLED;
    station_items[5].flags = s ? 0 : MI_DISABLED;
    {
        char web[512];
        station_items[6].flags = station_website(cur, web, sizeof(web)) ? 0 : MI_DISABLED;
    }
    set_item_flags(&menus[1], CMD_HOLD, A.hold ? MI_CHECKED : player_active() ? 0 : MI_DISABLED);
    set_item_flags(&menus[1], CMD_LOCATE,
                   A.playing_si >= 0 && A.d.lib.stations.items[A.playing_si].place >= 0
                       ? 0 : MI_DISABLED);
    view_items[0].flags = A.show_toolbar ? MI_CHECKED : 0;
    view_items[1].flags = A.show_status ? MI_CHECKED : 0;
    view_items[4].flags = font_smooth() ? MI_CHECKED : 0;
    for (i = 0; i < 12; i++)
        size_items[i].flags &= ~MI_CHECKED;
    if (A.scale_setting == 0)
        size_items[0].flags |= MI_CHECKED;
    for (i = 0; i < N_SCALES; i++)
        if (SCALES[i] == A.scale_setting)
            size_items[2 + i].flags |= MI_CHECKED;
    set_item_flags(&menus[2], CMD_AUTO_TUNE, globeview_auto_tune() ? MI_CHECKED : 0);
    set_item_flags(&menus[2], CMD_GLOBE_FILL, A.w_globe->maximized ? MI_CHECKED : 0);
    set_item_flags(&menus[2], CMD_MAP_LINES, globeview_lines() ? MI_CHECKED : 0);
    set_item_flags(&menus[2], CMD_MAP_NAMES, globeview_names() ? MI_CHECKED : 0);
    for (i = 0; i < look_menu.n; i++)
        if (look_items[i].command)
            look_items[i].flags = MI_RADIO | (look_items[i].command - CMD_LOOK_FIRST ==
                                                      (int)theme_setting() ? MI_CHECKED : 0);
    set_item_flags(&menus[3], CMD_STICK, A.stick_windows ? MI_CHECKED : 0);
    set_item_flags(&menus[3], CMD_START_MAX, A.start_maximized ? MI_CHECKED : 0);
    set_item_flags(&menus[3], CMD_SHOW_GLOBE, A.w_globe->open ? MI_CHECKED : 0);
    set_item_flags(&menus[3], CMD_SHOW_STATIONS, A.w_stations->open ? MI_CHECKED : 0);
    set_item_flags(&menus[3], CMD_SHOW_PLAYER, A.w_player->open ? MI_CHECKED : 0);
    set_item_flags(&menus[3], CMD_SHOW_PLACE, placeview_window->open ? MI_CHECKED : 0);
}

static void show_dialog(ui_window *w)
{
    ui_window_center(w);
    UI.focus = 0;
    ui_window_show(w);
}

static void command(int cmd)
{
    switch (cmd) {
    case CMD_PLAY: {
        int si = libview_current();
        if (si >= 0)
            play_from_list(si);
        else
            play_address();
        break;
    }
    case CMD_STOP: stop_playing(); break;
    case CMD_HOLD: toggle_hold(); break;
    case CMD_LOCATE:
        if (A.playing_si >= 0 && A.d.lib.stations.items[A.playing_si].place >= 0) {
            A.w_globe->minimized = 0;
            globeview_focus_place(A.d.lib.stations.items[A.playing_si].place);
        }
        break;
    case CMD_SHOW_PLACE: globeview_list_place(); break;
    case CMD_EXIT: A.quit = 1; break;
    case CMD_FAV: libview_toggle_favourite(libview_current()); break;
    case CMD_PROPS: libview_properties(libview_current()); break;
    case CMD_WEBSITE: {
        char web[512];
        if (station_website(libview_current(), web, sizeof(web)))
            open_website(web);
        break;
    }
    case CMD_PLACE: libview_place(libview_current()); break;
    case CMD_RANDOM: libview_random_place(); break;
    case CMD_FIND:
        ui_window_show(A.w_stations);
        libview_focus_search();
        break;
    case CMD_ADD: libview_add_by_address(); break;
    case CMD_RELOAD: reload_library(); break;
    case CMD_OPEN_FOLDER: fs_open_folder(PATHS.data); break;
    case CMD_DOWNLOAD: listdlg_open(); break;
    case CMD_REPORT:
        if (!libview_report_window->open)
            ui_window_center(libview_report_window);
        ui_window_show(libview_report_window);
        break;
    case CMD_TOOLBAR: A.show_toolbar = !A.show_toolbar; break;
    case CMD_STATUSBAR: A.show_status = !A.show_status; break;
    case CMD_SMOOTH: font_set_smooth(!font_smooth()); break;
    case CMD_SCALE_AUTO: A.scale_setting = 0; break;
    case CMD_ZOOM_IN:
    case CMD_ZOOM_OUT: {
        /* From the size in use (automatic included) to the next step. */
        int cur = (int)(A.cur_scale * 100 + 0.5f), i, pick = cur;
        if (cmd == CMD_ZOOM_IN) {
            for (i = 0; i < N_SCALES; i++)
                if (SCALES[i] > cur) {
                    pick = SCALES[i];
                    break;
                }
        } else {
            for (i = N_SCALES - 1; i >= 0; i--)
                if (SCALES[i] < cur) {
                    pick = SCALES[i];
                    break;
                }
        }
        A.scale_setting = pick;
        break;
    }
    case CMD_CASCADE: ui_cascade(); break;
    case CMD_TILE: ui_tile(); break;
    case CMD_STICK: A.stick_windows = !A.stick_windows; break;
    case CMD_START_MAX: A.start_maximized = !A.start_maximized; break;
    case CMD_SHOW_STATIONS: ui_window_show(A.w_stations); break;
    case CMD_SHOW_PLAYER: ui_window_show(A.w_player); break;
    case CMD_GALLERY: ui_window_show(A.w_gallery); break;
    case CMD_SHOW_GLOBE: ui_window_show(A.w_globe); break;
    case CMD_AUTO_TUNE: globeview_set_auto_tune(!globeview_auto_tune()); break;
    case CMD_MAP_LINES: globeview_set_lines(!globeview_lines()); break;
    case CMD_SETTINGS: show_dialog(A.w_settings); break;
    case CMD_MAP_NAMES: globeview_set_names(!globeview_names()); break;
    case CMD_GLOBE_FILL:
        A.w_globe->maximized = !A.w_globe->maximized;
        A.w_globe->minimized = 0;
        ui_window_show(A.w_globe);
        break;
    case CMD_ABOUT: show_dialog(A.w_about); break;
    default:
        if (cmd >= CMD_SCALE_FIRST && cmd < CMD_SCALE_FIRST + N_SCALES)
            A.scale_setting = SCALES[cmd - CMD_SCALE_FIRST];
        else if (cmd >= CMD_LOOK_FIRST && cmd <= CMD_LOOK_LAST)
            theme_set((look_setting)(cmd - CMD_LOOK_FIRST));
        break;
    }
}

/* ---- the main window ---- */

/* The display scale for the monitor the window is on, to the nearest
 * size on the menu. */
static float auto_scale(void)
{
    float s = SDL_GetWindowDisplayScale(A.win) * 100.0f;
    int i, best = 0;
    for (i = 1; i < N_SCALES; i++)
        if (SDL_fabsf(SCALES[i] - s) < SDL_fabsf(SCALES[best] - s))
            best = i;
    return SCALES[best] / 100.0f;
}

/* Where the windows go until the user moves them. The globe fills the
 * workspace; Now Playing and Stations float over its right-hand side, and
 * Stations Here over its left. Restored, the globe is a window on the left. */
static void default_layout(rect ws)
{
    int right_w = ws.w * 3 / 10, ph = A.w_player->min_h, m = 10, sh, i;
    rect *r = &placeview_window->home;
    ui_window *all[] = { A.w_globe, A.w_player, A.w_stations, placeview_window };

    if (right_w < 330)
        right_w = 330;
    if (right_w > 520)
        right_w = 520;
    /* Stations gets at least its minimum height: in a short window it
     * overlaps the bottom of the workspace rather than being squashed. */
    sh = ws.h - ph - 6 - 2 * m - 60;
    if (sh < A.w_stations->min_h)
        sh = A.w_stations->min_h;
    A.w_globe->home = (rect){ ws.x, ws.y, ws.w - right_w - 2 * m, ws.h };
    A.w_player->home = (rect){ ws.x + ws.w - right_w - m, ws.y + m, right_w, ph };
    A.w_stations->home = (rect){ ws.x + ws.w - right_w - m, ws.y + m + ph + 6, right_w, sh };

    /* Clear of the crosshair in the middle and of the globe's bottom
     * panel. */
    r->x = ws.x + m;
    r->y = ws.y + m;
    r->w = ws.w / 2 - 40 < 420 ? ws.w / 2 - 40 : 420;
    if (r->w < placeview_window->min_w)
        r->w = placeview_window->min_w;
    r->h = ws.h - 2 * m - 80 < 480 ? ws.h - 2 * m - 80 : 480;
    if (r->h < placeview_window->min_h)
        r->h = placeview_window->min_h;
    for (i = 0; i < 4; i++)
        all[i]->has_home = 1;
}

int app_start_maximized(void)
{
    return A.start_maximized;
}

int app_init(SDL_Window *win, const char *assets, const char *data)
{
    char fonts[1024];
    libview_hooks hooks = { play_from_list, visit_station, playing_station, status };
    placeview_hooks ph = { play_station, playing_station, player_active, website_hook };

    memset(&A, 0, sizeof(A));
    A.win = win;
    theme_set(LOOK_SET_CLASSIC); /* until the settings are read */
    A.playing_si = -1;
    snprintf(fonts, sizeof(fonts), "%sfonts%c", assets, assets[strlen(assets) - 1]);
    if (font_init(fonts) != 0) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ensō Radio",
                                 "The fonts are missing: Ensō Radio looks for them in "
                                 "share/systems.hiraeth.ensoradio/fonts/ next to its bin/ folder. Reinstalling "
                                 "may help.",
                                 win);
        return -1;
    }
    if (draw_init() != 0 || icons_init() != 0) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ensō Radio",
                                 "The graphics could not start. Ensō Radio needs OpenGL 3.3; "
                                 "updating the graphics driver may help.",
                                 win);
        return -1;
    }
    fs_set_dirs(data, assets);
    data_init(&A.d);
    load_settings();
    player_set_volume(A.volume);
    ui_init();

    A.w_stations = ui_window_new("Stations", ICON_LIST, 8, 8, 640, 440, UIW_RESIZABLE,
                                 libview_draw, NULL);
    A.w_stations->min_w = 420;
    A.w_stations->min_h = 220;
    A.w_player = ui_window_new("Now Playing", ICON_RADIO, 656, 8, 330, 278, UIW_RESIZABLE,
                               player_window, NULL);
    A.w_player->min_w = 280;
    A.w_player->min_h = 258;
    A.w_gallery = ui_window_new("Control Gallery", ICON_SETTINGS, 120, 60, 450, 380,
                                UIW_RESIZABLE, gallery_window, NULL);
    A.w_gallery->min_w = 450;
    A.w_gallery->min_h = 300;
    A.w_about = ui_window_new("About Ensō Radio", ICON_APP16, 0, 0, 400, 306,
                              UIW_DIALOG | UIW_MODAL, about_window, NULL);
    A.w_settings = ui_window_new("Settings", ICON_SETTINGS, 0, 0, 420, 392, UIW_DIALOG,
                                 settings_window, NULL);
    A.w_settings->keep_on_close = 1; /* it saves first */
    A.w_globe = ui_window_new("Globe", ICON_GLOBE, 8, 8, 640, 480,
                              UIW_RESIZABLE | UIW_BACKGROUND | UIW_NO_CLOSE, globeview_draw, NULL);
    A.w_globe->maximized = config_get_int(&A.d.cfg, "ui", "globe_fills", 1, 0, 1);
    A.w_globe->min_w = 320;
    A.w_globe->min_h = 240;
    libview_init(&A.d, &hooks);
    placeview_init(&A.d, &ph);
    listdlg_init(reload_library, status);
    {
        globeview_hooks gh = { play_station, playing_station, player_active, station_held,
                               toggle_hold, website_hook };
        globeview_init(&A.d, &gh, assets);
    }
    ui_window_show(A.w_stations);
    ui_window_show(A.w_player);
    ui_window_show(A.w_globe);

    if (A.d.report.errors) {
        char msg[200];
        snprintf(msg, sizeof(msg), "%d line%s in your station files %s skipped: see View, "
                 "Load Report", A.d.report.errors, A.d.report.errors == 1 ? "" : "s",
                 A.d.report.errors == 1 ? "was" : "were");
        status(msg);
    }
    return 0;
}

void app_event(const SDL_Event *e)
{
    int pw, ph, ww, wh;
    if (e->type == SDL_EVENT_QUIT || e->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
        A.quit = 1;
    SDL_GetWindowSizeInPixels(A.win, &pw, &ph);
    SDL_GetWindowSize(A.win, &ww, &wh);
    A.px_per_point = ww > 0 ? (float)pw / (float)ww : 1.0f;
    if (e->type == SDL_EVENT_KEY_DOWN) {
        SDL_Keycode k = e->key.key;
        int ctrl = (e->key.mod & SDL_KMOD_CTRL) != 0, cmd = 0, modal = 0, i;
        if (ctrl && (k == SDLK_EQUALS || k == SDLK_PLUS || k == SDLK_KP_PLUS))
            cmd = CMD_ZOOM_IN;
        else if (ctrl && (k == SDLK_MINUS || k == SDLK_KP_MINUS))
            cmd = CMD_ZOOM_OUT;
        else if (ctrl && (k == SDLK_0 || k == SDLK_KP_0))
            cmd = CMD_SCALE_AUTO;
        else if (ctrl && k == SDLK_D)
            cmd = CMD_FAV;
        else if (ctrl && k == SDLK_H)
            cmd = CMD_HOLD;
        else if (ctrl && k == SDLK_COMMA)
            cmd = CMD_SETTINGS;
        else if (ctrl && k == SDLK_B)
            cmd = CMD_LOCATE;
        else if (ctrl && k == SDLK_R)
            cmd = CMD_RANDOM;
        else if (ctrl && k == SDLK_F)
            cmd = CMD_FIND;
        else if (k == SDLK_F5)
            cmd = CMD_RELOAD;
        for (i = 0; i < UI.n_windows; i++)
            if (UI.windows[i]->open && (UI.windows[i]->flags & UIW_MODAL))
                modal = 1;
        /* Shortcuts wait while a dialog is open; zooming never has to. */
        if (cmd && (!modal || cmd == CMD_ZOOM_IN || cmd == CMD_ZOOM_OUT || cmd == CMD_SCALE_AUTO)) {
            command(cmd);
            return;
        }
    }
    ui_event(e, A.px_per_point / (A.cur_scale > 0 ? A.cur_scale : 1.0f));
}

static void set_cursor(SDL_SystemCursor c)
{
    if (c == A.cursor_now)
        return;
    if (!A.cursors[c])
        A.cursors[c] = SDL_CreateSystemCursor(c);
    if (A.cursors[c])
        SDL_SetCursor(A.cursors[c]);
    A.cursor_now = c;
}

static void separator(int x, int y)
{
    draw_rect(x, y + 5, 1, 20, UI_SHADOW);
    draw_rect(x + 1, y + 5, 1, 20, UI_HILIGHT);
}

static void toolbar(int x, int y, int w)
{
    int bx = x + 8, si = libview_current();
    int fav = si >= 0 && userlist_index(&A.d.favs, A.d.lib.stations.items[si].url) >= 0;
    draw_rect(x, y, w, 30, UI_FACE);
    /* The 9x "rebar": a raised band with a grip at its left. */
    ui_bevel(x, y, w, 30, BEVEL_THIN_UP);
    draw_rect(x + 3, y + 4, 1, 22, UI_HILIGHT);
    draw_rect(x + 4, y + 4, 1, 22, UI_SHADOW);
    if (ui_tool_button(0x7001, ICON_PLAY, bx, y + 4, 0, "Play"))
        command(CMD_PLAY);
    bx += 23;
    if (ui_tool_button(0x7002, ICON_STOP, bx, y + 4, 0, "Stop"))
        command(CMD_STOP);
    bx += 23;
    if (ui_tool_button_ex(0x7009, ICON_HOLD, bx, y + 4, A.hold, !A.hold && !player_active(),
                          "Hold the station while you browse others (Ctrl+H)"))
        command(CMD_HOLD);
    bx += 27;
    separator(bx - 3, y);
    bx += 4;
    if (ui_tool_button(0x7003, ICON_STAR, bx, y + 4, fav, "Favourite (Ctrl+D)"))
        command(CMD_FAV);
    bx += 23;
    if (ui_tool_button(0x7004, ICON_FIND, bx, y + 4, 0, "Find (Ctrl+F)"))
        command(CMD_FIND);
    bx += 23;
    if (ui_tool_button(0x7005, ICON_TOWN, bx, y + 4, 0, "Random Place (Ctrl+R)"))
        command(CMD_RANDOM);
    bx += 27;
    separator(bx - 3, y);
    bx += 4;
    if (ui_tool_button(0x7008, ICON_GLOBE, bx, y + 4, A.w_globe->open, "Globe"))
        command(CMD_SHOW_GLOBE);
    bx += 23;
    if (ui_tool_button(0x7006, ICON_LIST, bx, y + 4, A.w_stations->open, "Stations"))
        command(CMD_SHOW_STATIONS);
    bx += 23;
    if (ui_tool_button(0x7007, ICON_RADIO, bx, y + 4, A.w_player->open, "Now Playing"))
        command(CMD_SHOW_PLAYER);
}

int app_frame(void)
{
    int pw, ph, ww, wh, w, h, b, y, cmd;
    const char *panes[3];
    int widths[3];
    char pane_state[300], pane_fill[64];
    uint64_t now = SDL_GetTicks();

    SDL_GetWindowSizeInPixels(A.win, &pw, &ph);
    SDL_GetWindowSize(A.win, &ww, &wh);
    A.px_per_point = ww > 0 ? (float)pw / (float)ww : 1.0f;
    {
        float prev = A.cur_scale;
        A.cur_scale = A.scale_setting ? A.scale_setting / 100.0f : auto_scale();
        if (A.cur_scale != prev)
            LOG("ui: scale %d%% (display %d%%, content %d%%, %.2f pixels per point)",
                (int)(A.cur_scale * 100.0f + 0.5f),
                (int)(SDL_GetWindowDisplayScale(A.win) * 100.0f + 0.5f),
                (int)(SDL_GetDisplayContentScale(SDL_GetDisplayForWindow(A.win)) * 100.0f + 0.5f),
                A.px_per_point);
    }

    theme_poll();
    player_update();
    player_get_status(&A.st);
    font_poll();
    if (A.recent_dirty && now >= A.recent_due) {
        data_save_recent(&A.d);
        A.recent_dirty = 0;
    }

    draw_begin(pw, ph, A.cur_scale);
    w = draw_width();
    h = draw_height();
    ui_begin();
    update_menu_checks();

    b = 0; /* the desktop draws the window's border */
    draw_rect(0, 0, w, h, UI_FACE);
    {
        /* The desktop's title bar: "Station - Ensō Radio". */
        char t[600];
        if (A.playing_name[0] && A.st.state != PLAYER_IDLE)
            snprintf(t, sizeof(t), "%s - Ensō Radio", A.playing_name);
        else
            snprintf(t, sizeof(t), "Ensō Radio");
        if (strcmp(t, A.os_title) != 0) {
            snprintf(A.os_title, sizeof(A.os_title), "%s", t);
            SDL_SetWindowTitle(A.win, t);
        }
    }

    y = 0;
    cmd = ui_menu_bar(b, y, w - 2 * b, menu_labels, menus, 5);
    y += UI_MENU_H + 1;
    if (A.show_toolbar) {
        toolbar(b, y, w - 2 * b);
        y += 31;
    }

    {
        int sb = A.show_status ? 20 : 0;
        rect ws = { b + 2, y + 2, w - 2 * b - 4, h - b - sb - y - 4 };
        draw_rect(b, y, w - 2 * b, ws.h + 4, UI_WORKSPACE);
        ui_bevel(b, y, w - 2 * b, ws.h + 4, BEVEL_SUNKEN);
        UI.workspace = ws;
        draw_rect(ws.x, ws.y, ws.w, ws.h, UI_WORKSPACE);
        default_layout(ws);
        if (!A.first_frame)
            A.first_frame = now;
        /* Maximising can take effect a moment after the window opens, so
         * the layout follows that even with the setting off. */
        ui_windows_stick(A.stick_windows || now - A.first_frame < 1500);
        ui_windows();
        libview_menu_poll();
        if (A.show_status) {
            rect r = { b, h - b - sb, w - 2 * b, sb };
            if (A.status_msg[0] && now < A.status_until)
                snprintf(pane_state, sizeof(pane_state), "%s", A.status_msg);
            else
                snprintf(pane_state, sizeof(pane_state), "%s",
                         A.st.state == PLAYER_ERROR ? A.st.error : state_text(&A.st));
            snprintf(pane_fill, sizeof(pane_fill), "Buffer %u%%", A.st.fill_pct);
            panes[0] = pane_state;
            panes[1] = pane_fill;
            panes[2] = "Build " ENSO_BUILD;
            widths[0] = -1;
            widths[1] = 90;
            widths[2] = 70;
            ui_status_bar(r, panes, widths, 3);
        }
    }

    if (cmd)
        command(cmd);
    ui_end();
    draw_end();
    SDL_GL_SwapWindow(A.win);

    set_cursor(UI.cursor);
    if (UI.want_text && !A.text_input_on) {
        SDL_Rect r = { (int)(UI.text_rect.x * A.cur_scale / A.px_per_point),
                       (int)(UI.text_rect.y * A.cur_scale / A.px_per_point),
                       (int)(UI.text_rect.w * A.cur_scale / A.px_per_point),
                       (int)(UI.text_rect.h * A.cur_scale / A.px_per_point) };
        SDL_SetTextInputArea(A.win, &r, 0);
        SDL_StartTextInput(A.win);
        A.text_input_on = 1;
    } else if (!UI.want_text && A.text_input_on) {
        SDL_StopTextInput(A.win);
        A.text_input_on = 0;
    }
    return !A.quit;
}

void app_shutdown(void)
{
    int i;
    if (A.recent_dirty)
        data_save_recent(&A.d);
    list_download_shutdown();
    globeview_shutdown();
    save_settings();
    for (i = 0; i < SDL_SYSTEM_CURSOR_COUNT; i++)
        if (A.cursors[i])
            SDL_DestroyCursor(A.cursors[i]);
    libview_free();
    placeview_free();
    data_free(&A.d);
    draw_shutdown();
    font_free();
}
