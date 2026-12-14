/* See tilenet.h. */
#include "tilenet.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <utime.h>

#include <SDL3/SDL.h>
#include <curl/curl.h>

#include "fs.h"
#include "log.h"
#include "player.h"

#define USER_AGENT "EnsoRadio/" ENSO_VERSION " (" ENSO_PLATFORM_NAME "; globe imagery)"
#define QUEUE_MAX 512
#define JOBS 4          /* tiles at once, of four pictures each */
#define SETTLE_MS 120   /* asked for this long before it is started */
#define CONNECTIONS 6   /* as a web browser would */

typedef struct {
    int level, x, y;
    Uint64 since;
} tile_id;

typedef struct {
    unsigned char *data;
    size_t size, cap;
    CURL *curl;
} part;

typedef struct {
    int used, left, failed;
    tile_id id;
    part parts[WEBTILE_PARTS];
} job;

static char dir[1100];
static tilenet_fn on_done;
static SDL_Mutex *lock;
static SDL_Thread *thread;
static CURLM *multi;
/* Under the lock. */
static tile_id queue[QUEUE_MAX];
static int n_queue, enabled, quitting, failures;
static Uint64 pause_until;
static Sint64 limit_bytes = (Sint64)1024 << 20, kept_bytes = -1;
static int recount, clearing;
static double look_lat, look_lon;
/* The download thread's own. */
static job jobs[JOBS];
static webtile_pace pace;

static void tile_path(int level, int x, int y, char *out, size_t n)
{
    snprintf(out, n, "%s%02d-%04d-%04d.tile", dir, level, x, y);
}

/* ---- the kept files ---- */

int tilenet_kept(int level, int x, int y, unsigned char **buf, webtile *t)
{
    char path[1200];
    size_t n;
    tile_path(level, x, y, path, sizeof(path));
    *buf = SDL_LoadFile(path, &n);
    if (!*buf)
        return 0;
    if (webtile_unpack(*buf, n, t) != 0) {
        SDL_free(*buf);
        *buf = NULL;
        remove(path);
        return 0;
    }
    utime(path, NULL); /* used now: pruned last */
    return 1;
}

void tilenet_forget(int level, int x, int y)
{
    char path[1200];
    tile_path(level, x, y, path, sizeof(path));
    remove(path);
}

typedef struct {
    char name[32];
    SDL_Time time;
    Sint64 size;
} kept_file;

static int by_age(const void *a, const void *b)
{
    SDL_Time x = ((const kept_file *)a)->time, y = ((const kept_file *)b)->time;
    return x < y ? -1 : x > y;
}

/* Adds up the folder, and deletes what hasn't been looked at for longest
 * once it is over the limit, down to a bit below it; or everything. */
static void prune(int everything)
{
    int i, n = 0, deleted = 0;
    char **names = SDL_GlobDirectory(dir, "*.tile", 0, &n);
    kept_file *f = names ? calloc((size_t)n + 1, sizeof(*f)) : NULL;
    Sint64 sum = 0, limit;
    SDL_LockMutex(lock);
    limit = limit_bytes;
    SDL_UnlockMutex(lock);
    for (i = 0; f && i < n; i++) {
        char path[1200];
        SDL_PathInfo info;
        snprintf(path, sizeof(path), "%s%s", dir, names[i]);
        if (strlen(names[i]) < sizeof(f[i].name) && SDL_GetPathInfo(path, &info)) {
            snprintf(f[i].name, sizeof(f[i].name), "%s", names[i]);
            f[i].time = info.modify_time;
            f[i].size = (Sint64)info.size;
            sum += f[i].size;
        }
    }
    if (f && (everything || sum > limit)) {
        Sint64 target = everything ? -1 : limit / 10 * 8;
        qsort(f, (size_t)n, sizeof(*f), by_age);
        for (i = 0; i < n && sum > target; i++) {
            char path[1200];
            if (!f[i].name[0])
                continue;
            snprintf(path, sizeof(path), "%s%s", dir, f[i].name);
            if (remove(path) == 0) {
                sum -= f[i].size;
                deleted++;
            }
        }
        LOG("imagery: %d kept files deleted, %d MB left", deleted, (int)(sum >> 20));
    }
    free(f);
    SDL_free(names);
    SDL_LockMutex(lock);
    kept_bytes = sum;
    SDL_UnlockMutex(lock);
}

static void keep(const tile_id *id, const webtile *t)
{
    char path[1200];
    size_t n;
    int over = 0;
    unsigned char *buf = webtile_pack(t, &n);
    if (!buf)
        return;
    tile_path(id->level, id->x, id->y, path, sizeof(path));
    if (fs_write_file(path, (const char *)buf, n) == 0) {
        SDL_LockMutex(lock);
        kept_bytes += (Sint64)n;
        over = kept_bytes > limit_bytes;
        SDL_UnlockMutex(lock);
    }
    free(buf);
    if (over)
        prune(0);
}

/* ---- downloading ---- */

static size_t on_data(char *p, size_t size, size_t nmemb, void *ud)
{
    part *q = ud;
    size_t n = size * nmemb;
    if (q->size + n > WEBTILE_PART_MAX)
        return 0; /* aborts it */
    if (q->size + n > q->cap) {
        size_t cap = q->cap ? q->cap * 2 : 32768;
        unsigned char *d;
        while (cap < q->size + n)
            cap *= 2;
        d = realloc(q->data, cap);
        if (!d)
            return 0;
        q->data = d;
        q->cap = cap;
    }
    memcpy(q->data + q->size, p, n);
    q->size += n;
    return n;
}

static void drop_parts(job *j)
{
    int i;
    for (i = 0; i < WEBTILE_PARTS; i++) {
        part *p = &j->parts[i];
        if (p->curl) {
            curl_multi_remove_handle(multi, p->curl);
            curl_easy_cleanup(p->curl);
        }
        free(p->data);
        memset(p, 0, sizeof(*p));
    }
    j->used = 0;
}

static void start(job *j, tile_id id)
{
    int i;
    memset(j, 0, sizeof(*j));
    j->used = 1;
    j->id = id;
    for (i = 0; i < WEBTILE_PARTS; i++) {
        char url[256];
        CURL *c = curl_easy_init();
        if (!c || webtile_url(id.level, id.x, id.y, i, url, sizeof(url)) != 0) {
            curl_easy_cleanup(c);
            j->failed = 1;
            continue;
        }
        curl_easy_setopt(c, CURLOPT_URL, url);
        player_tls_setup(c);
        curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        /* The server now and then breaks off HTTP/2 streams. */
        curl_easy_setopt(c, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
        /* No redirects: the server uses them to say "too many requests". */
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 100L);
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 15L);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &j->parts[i]);
        curl_easy_setopt(c, CURLOPT_PRIVATE, (char *)j);
        j->parts[i].curl = c;
        if (curl_multi_add_handle(multi, c) == CURLM_OK)
            j->left++;
        else
            j->failed = 1;
    }
}

static void failed(const char *why)
{
    Uint64 now = SDL_GetTicks();
    int s = 0;
    SDL_LockMutex(lock);
    /* The others in the air fail with it: count them as one. */
    if (now >= pause_until) {
        s = webtile_backoff_s(++failures);
        pause_until = now + (Uint64)s * 1000;
    }
    SDL_UnlockMutex(lock);
    if (s)
        LOG("imagery: %s; trying again in %d s", why, s);
}

static void finish(job *j)
{
    webtile t;
    tile_id id = j->id;
    int i;
    memset(&t, 0, sizeof(t));
    for (i = 0; i < WEBTILE_PARTS && !j->failed; i++) {
        part *p = &j->parts[i];
        webtile_kind k = webtile_sniff(p->data, p->size);
        if (k == WEBTILE_BAD) {
            j->failed = 1;
            failed("the server sent something that isn't a picture");
        } else if (k == WEBTILE_JPEG) {
            t.data[i] = p->data;
            t.size[i] = p->size;
        }
    }
    if (!j->failed) {
        SDL_LockMutex(lock);
        failures = 0;
        SDL_UnlockMutex(lock);
        keep(&id, &t);
        on_done(id.level, id.x, id.y, &t);
    } else {
        on_done(id.level, id.x, id.y, NULL);
    }
    drop_parts(j);
}

static void collect(void)
{
    CURLMsg *m;
    int left, i;
    while ((m = curl_multi_info_read(multi, &left)) != NULL) {
        char *priv = NULL;
        long code = 0;
        CURLcode rc = m->data.result;
        job *j;
        if (m->msg != CURLMSG_DONE)
            continue;
        curl_easy_getinfo(m->easy_handle, CURLINFO_PRIVATE, &priv);
        curl_easy_getinfo(m->easy_handle, CURLINFO_RESPONSE_CODE, &code);
        j = (job *)priv;
        j->left--;
        if (rc != CURLE_OK || code != 200) {
            char why[200];
            if (rc != CURLE_OK)
                snprintf(why, sizeof(why), "%s", curl_easy_strerror(rc));
            else
                snprintf(why, sizeof(why), "the server answered %ld", code);
            j->failed = 1;
            failed(why);
        }
    }
    for (i = 0; i < JOBS; i++)
        if (jobs[i].used && jobs[i].left <= 0)
            finish(&jobs[i]);
}

/* Takes the next tile to download off the queue, if it may start now.
 * Under the lock. */
static int next(tile_id *id)
{
    Uint64 now = SDL_GetTicks();
    double best_order = 0;
    int i, best = -1;
    for (i = 0; i < n_queue; i++) {
        double o;
        if (now - queue[i].since < SETTLE_MS)
            continue;
        o = webtile_order(queue[i].level, queue[i].x, queue[i].y, look_lat, look_lon);
        if (best < 0 || o < best_order) {
            best = i;
            best_order = o;
        }
    }
    if (best < 0 || !webtile_take(&pace, now))
        return 0;
    *id = queue[best];
    queue[best] = queue[--n_queue];
    return 1;
}

static int SDLCALL run(void *ud)
{
    int i, running;
    (void)ud;
    prune(0);
    for (;;) {
        int quit, on, paused, again, all;
        SDL_LockMutex(lock);
        quit = quitting;
        on = enabled;
        paused = SDL_GetTicks() < pause_until;
        again = recount;
        all = clearing;
        recount = clearing = 0;
        SDL_UnlockMutex(lock);
        if (quit)
            break;
        if (again || all)
            prune(all);
        if (!on)
            for (i = 0; i < JOBS; i++)
                if (jobs[i].used) {
                    tile_id id = jobs[i].id;
                    drop_parts(&jobs[i]);
                    on_done(id.level, id.x, id.y, NULL);
                }
        for (i = 0; i < JOBS || !on || paused; i++) {
            tile_id id = { -1, 0, 0, 0 };
            if (on && !paused && jobs[i].used)
                continue;
            SDL_LockMutex(lock);
            if (on && !paused)
                next(&id);
            else if (n_queue)
                id = queue[--n_queue];
            SDL_UnlockMutex(lock);
            if (id.level < 0)
                break;
            if (on && !paused)
                start(&jobs[i], id);
            else
                on_done(id.level, id.x, id.y, NULL);
        }
        curl_multi_perform(multi, &running);
        collect();
        curl_multi_poll(multi, NULL, 0, 50, NULL);
    }
    for (i = 0; i < JOBS; i++)
        if (jobs[i].used)
            drop_parts(&jobs[i]);
    return 0;
}

/* ---- from the other threads ---- */

void tilenet_init(const char *cache_dir, tilenet_fn done)
{
    snprintf(dir, sizeof(dir), "%s", cache_dir);
    on_done = done;
    lock = SDL_CreateMutex();
}

/* Starts the thread. It downloads nothing until enabled. */
static int begin(void)
{
    if (thread || !lock)
        return thread != NULL;
    multi = curl_multi_init();
    if (!multi)
        return 0;
    curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, (long)CONNECTIONS);
    fs_mkdir(dir);
    {
        /* Finds the certificates now, on the main thread. */
        CURL *c = curl_easy_init();
        if (c)
            player_tls_setup(c);
        curl_easy_cleanup(c);
    }
    thread = SDL_CreateThread(run, "enso_imagery", NULL);
    return thread != NULL;
}

void tilenet_enable(int on)
{
    if ((!on && !thread) || !begin())
        return;
    SDL_LockMutex(lock);
    enabled = on;
    failures = 0;
    pause_until = 0;
    SDL_UnlockMutex(lock);
    curl_multi_wakeup(multi);
}

void tilenet_set_limit_mb(int mb)
{
    if (!lock)
        return;
    SDL_LockMutex(lock);
    limit_bytes = (Sint64)mb << 20;
    recount = 1;
    SDL_UnlockMutex(lock);
    if (thread)
        curl_multi_wakeup(multi);
}

long long tilenet_kept_bytes(void)
{
    long long n;
    if (!begin())
        return -1;
    SDL_LockMutex(lock);
    n = kept_bytes;
    SDL_UnlockMutex(lock);
    return n;
}

void tilenet_clear(void)
{
    if (!begin())
        return;
    SDL_LockMutex(lock);
    clearing = 1;
    SDL_UnlockMutex(lock);
    curl_multi_wakeup(multi);
}

void tilenet_shutdown(void)
{
    if (thread) {
        SDL_LockMutex(lock);
        quitting = 1;
        SDL_UnlockMutex(lock);
        curl_multi_wakeup(multi);
        SDL_WaitThread(thread, NULL);
        curl_multi_cleanup(multi);
        thread = NULL;
    }
    SDL_DestroyMutex(lock);
    lock = NULL;
}

void tilenet_request(int level, int x, int y)
{
    tile_id id = { level, x, y, SDL_GetTicks() };
    int full;
    SDL_LockMutex(lock);
    full = !thread || n_queue == QUEUE_MAX;
    if (!full)
        queue[n_queue++] = id;
    SDL_UnlockMutex(lock);
    if (full)
        on_done(level, x, y, NULL);
    else
        curl_multi_wakeup(multi);
}

void tilenet_look_at(double lat, double lon)
{
    if (!lock)
        return;
    SDL_LockMutex(lock);
    look_lat = lat;
    look_lon = lon;
    SDL_UnlockMutex(lock);
}

void tilenet_drop(int (*keep_fn)(int level, int x, int y))
{
    int i, k = 0;
    if (!lock)
        return;
    SDL_LockMutex(lock);
    for (i = 0; i < n_queue; i++)
        if (keep_fn(queue[i].level, queue[i].x, queue[i].y))
            queue[k++] = queue[i];
    n_queue = k;
    SDL_UnlockMutex(lock);
}

int tilenet_failing(void)
{
    int r;
    if (!lock)
        return 0;
    SDL_LockMutex(lock);
    r = enabled && failures > 0;
    SDL_UnlockMutex(lock);
    return r;
}
