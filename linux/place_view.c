/* See place_view.h. */
#include "place_view.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "library_view.h"
#include "search.h"
#include "track_info.h"

enum { COL_NAME, COL_GENRE, COL_FORMAT, COLS };

ui_window *placeview_window;

static app_data *D;
static placeview_hooks H;
static int cur_place = -1;
static char cur_name[200], cur_country[100]; /* to find it again after a reload */
static char filter[200], applied[200];
static int *rows;
static int focus_list; /* give the list the keyboard next frame */
static ui_column cols[COLS] = { { "Name", 180 }, { "Genre", 95 }, { "Format", 80 } };
static ui_listview lv;

static const station *st(int si)
{
    return &D->lib.stations.items[si];
}

static const char *cell_text(int si, int col)
{
    /* Two buffers, since a sort compares two rows at once. */
    static char buf[2][64];
    static int k;
    if (col == COL_NAME)
        return st(si)->name;
    if (col == COL_GENRE)
        return st(si)->genre;
    k ^= 1;
    notes_format(st(si)->notes, buf[k], sizeof(buf[k]));
    return buf[k];
}

static void cell(int row, int col, char *out, int n, void *ud)
{
    (void)ud;
    snprintf(out, (size_t)n, "%s", cell_text(rows[row], col));
}

static icon_id row_icon(int row, void *ud)
{
    int si = rows[row];
    (void)ud;
    if (si == H.playing())
        return ICON_SPEAKER;
    return userlist_index(&D->favs, st(si)->url) >= 0 ? ICON_STAR_SMALL : ICON_RADIO;
}

static int cmp_rows(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b, c = 0;
    if (lv.sort_col != COL_NAME) {
        const char *s = cell_text(x, lv.sort_col), *t = cell_text(y, lv.sort_col);
        /* Nothing known goes last, whichever way it's sorted. */
        if (!s[0] != !t[0])
            return s[0] ? -1 : 1;
        c = SDL_strcasecmp(s, t);
    }
    if (!c)
        c = strcmp(st(x)->sort_key ? st(x)->sort_key : "", st(y)->sort_key ? st(y)->sort_key : "");
    if (!c)
        c = x - y;
    return lv.sort_desc ? -c : c;
}

static void sort_rows(void)
{
    int i, keep = lv.sel >= 0 && lv.sel < lv.n_rows ? rows[lv.sel] : -1;
    if (lv.n_rows > 1)
        qsort(rows, (size_t)lv.n_rows, sizeof(int), cmp_rows);
    for (i = 0; keep >= 0 && i < lv.n_rows; i++)
        if (rows[i] == keep)
            lv.sel = i;
}

/* Fills the list again from the place and the filter, keeping the
 * selection, or else selecting the station that's playing. */
static void fill(void)
{
    const place *p;
    int i, keep = lv.sel >= 0 && lv.sel < lv.n_rows ? rows[lv.sel] : H.playing();

    lv.n_rows = 0;
    lv.sel = -1;
    lv.top = 0;
    snprintf(applied, sizeof(applied), "%s", filter);
    if (cur_place < 0)
        return;
    p = &D->lib.places[cur_place];
    free(rows);
    rows = malloc(sizeof(int) * ((size_t)p->n_stations + 1));
    if (!rows)
        return;
    i = stations_filter(&D->lib, p->stations, p->n_stations, filter, rows);
    lv.n_rows = i > 0 ? i : 0;
    for (i = 0; i < lv.n_rows; i++)
        if (rows[i] == keep)
            lv.sel = i;
    sort_rows();
    /* Roughly in the middle; the list itself stops at its ends. */
    if (lv.sel > 5)
        lv.top = lv.sel - 5;
}

static void set_place(int pl)
{
    const place *p;
    if (pl < 0 || pl >= D->lib.n_places || pl == cur_place)
        return;
    cur_place = pl;
    filter[0] = '\0';
    lv.n_rows = 0;
    lv.sel = -1;
    p = &D->lib.places[pl];
    snprintf(cur_name, sizeof(cur_name), "%s", p->name);
    snprintf(cur_country, sizeof(cur_country), "%s", p->country);
    snprintf(placeview_window->title, sizeof(placeview_window->title), "%s%s%s", p->name,
             p->country[0] ? ", " : "", p->country);
    fill();
}

void placeview_show(int pl)
{
    set_place(pl);
    focus_list = 1;
    ui_window_show(placeview_window);
}

void placeview_follow(int pl)
{
    if (placeview_window->open)
        set_place(pl);
}

void placeview_library_changed(void)
{
    /* The place's index means nothing in the new library: find it again by
     * name. */
    int i, had = cur_place >= 0;
    cur_place = -1;
    lv.n_rows = 0;
    lv.sel = -1;
    filter[0] = applied[0] = '\0';
    snprintf(placeview_window->title, sizeof(placeview_window->title), "Stations Here");
    for (i = 0; had && i < D->lib.n_places; i++)
        if (strcmp(D->lib.places[i].name, cur_name) == 0 &&
            strcmp(D->lib.places[i].country, cur_country) == 0) {
            set_place(i);
            break;
        }
}

static void play_row(int row)
{
    /* Clicking what's already on doesn't start it again. */
    if (row >= 0 && row < lv.n_rows && (rows[row] != H.playing() || !H.active()))
        H.play(rows[row]);
}

static void draw(ui_window *w, rect c, void *ud)
{
    unsigned filter_id = ui_id("pv_filter");
    int x = c.x + 6, y = c.y + 6, wide = c.w - 12, list_h = c.h - 6 - 27 - 30, flags, si, fav, web;
    char line[120];
    (void)w;
    (void)ud;

    if (cur_place < 0) {
        ui_text_wrap(x + 6, y + 6, wide - 12, UI_GRAYTEXT,
                     "Click a dot on the globe to see its stations here.");
        return;
    }
    if (focus_list) {
        UI.focus = lv.id;
        focus_list = 0;
    }
    /* Escape in the filter clears it; Down goes to the list. */
    if (UI.focus == filter_id && UI.scope_has_focus) {
        if (UI.key == SDLK_ESCAPE) {
            filter[0] = '\0';
            UI.key = 0;
        } else if (UI.key == SDLK_DOWN && lv.n_rows) {
            UI.focus = lv.id;
        }
    }
    ui_label(x, y + 4, "Filter:");
    flags = ui_edit(filter_id, filter, sizeof(filter), x + 38, y, wide - 38);
    if (strcmp(filter, applied) != 0)
        fill();
    if (flags == 2 && lv.n_rows) /* Enter plays the first match */
        play_row(lv.sel >= 0 ? lv.sel : 0);
    y += 27;

    {
        /* The names get whatever width the window has to spare. */
        static int fitted;
        if (wide != fitted) {
            int w0 = wide - 4 - UI_SCROLL_W - cols[COL_GENRE].width - cols[COL_FORMAT].width;
            cols[COL_NAME].width = w0 < 120 ? 120 : w0;
            fitted = wide;
        }
    }
    flags = ui_list(&lv, x, y, wide, list_h);
    if (flags & LV_SORTED)
        sort_rows();
    if (flags & (LV_CLICKED | LV_ACTIVATED))
        play_row(lv.sel);
    if (!lv.n_rows)
        ui_text_wrap(x + 12, y + 30, wide - 24, UI_GRAYTEXT,
                     "No station here matches. The filter looks in names, genres and formats.");
    if (UI.pressed[1] && ui_hover(x, y + 19, wide, list_h - 19) && lv.sel >= 0)
        libview_station_menu(rows[lv.sel]);
    y += list_h + 4;

    si = lv.sel >= 0 && lv.sel < lv.n_rows ? rows[lv.sel] : -1;
    fav = si >= 0 && userlist_index(&D->favs, st(si)->url) >= 0;
    web = si >= 0 && H.website(si, 0);
    if (ui_tool_button_ex(ui_id("pv_fav"), ICON_STAR, x, y, fav, si < 0,
                          fav ? "Remove from Favourites" : "Add to Favourites"))
        libview_toggle_favourite(si);
    if (ui_tool_button_ex(ui_id("pv_web"), ICON_WEB, x + 25, y, 0, !web,
                          web ? "Open the station's website" : "No website known"))
        H.website(si, 1);
    {
        int all = D->lib.places[cur_place].n_stations;
        if (lv.n_rows == all)
            snprintf(line, sizeof(line), "%d station%s", all, all == 1 ? "" : "s");
        else
            snprintf(line, sizeof(line), "%d of %d stations", lv.n_rows, all);
    }
    draw_text(x + wide - draw_text_width(UI_FONT, 0, line), y + 15, UI_FONT, 0, UI_GRAYTEXT, line);
}

void placeview_init(app_data *d, const placeview_hooks *hooks)
{
    D = d;
    H = *hooks;
    placeview_window = ui_window_new("Stations Here", ICON_TOWN, 10, 10, 380, 400, UIW_RESIZABLE,
                                     draw, NULL);
    placeview_window->min_w = 240;
    placeview_window->min_h = 200;
    lv.id = 0x57A7;
    lv.cols = cols;
    lv.n_cols = COLS;
    lv.sel = -1;
    lv.dragging_col = -1;
    lv.cell = cell;
    lv.row_icon = row_icon;
}

void placeview_free(void)
{
    free(rows);
    rows = NULL;
}
