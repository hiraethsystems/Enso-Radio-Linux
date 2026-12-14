/* See webtile.h. */
#include "webtile.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC "ENSOTIL1"
#define HEAD (8 + 4 * WEBTILE_PARTS)

int webtile_url(int level, int x, int y, int part, char *out, size_t n)
{
    int len = snprintf(out, n,
                       "https://tiles.maps.eox.at/wmts/1.0.0/s2cloudless/default/WGS84/%d/%d/%d.jpg",
                       level + 1, 2 * y + part / 2, 2 * x + part % 2);
    return len > 0 && (size_t)len < n ? 0 : -1;
}

webtile_kind webtile_sniff(const unsigned char *d, size_t n)
{
    static const unsigned char png[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    if (n > 4 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF)
        return d[n - 2] == 0xFF && d[n - 1] == 0xD9 ? WEBTILE_JPEG : WEBTILE_BAD;
    if (n > 8 && memcmp(d, png, 8) == 0)
        return WEBTILE_BLANK;
    return WEBTILE_BAD;
}

unsigned char *webtile_pack(const webtile *t, size_t *size)
{
    size_t total = HEAD, at = HEAD;
    unsigned char *buf;
    int i, k;
    for (i = 0; i < WEBTILE_PARTS; i++) {
        if (t->size[i] > WEBTILE_PART_MAX)
            return NULL;
        total += t->size[i];
    }
    buf = malloc(total);
    if (!buf)
        return NULL;
    memcpy(buf, MAGIC, 8);
    for (i = 0; i < WEBTILE_PARTS; i++) {
        for (k = 0; k < 4; k++)
            buf[8 + 4 * i + k] = (unsigned char)(t->size[i] >> (8 * k));
        if (t->size[i])
            memcpy(buf + at, t->data[i], t->size[i]);
        at += t->size[i];
    }
    *size = total;
    return buf;
}

int webtile_unpack(const unsigned char *buf, size_t size, webtile *t)
{
    size_t at = HEAD;
    int i;
    memset(t, 0, sizeof(*t));
    if (size < HEAD || memcmp(buf, MAGIC, 8) != 0)
        return -1;
    for (i = 0; i < WEBTILE_PARTS; i++) {
        const unsigned char *p = buf + 8 + 4 * i;
        size_t n = p[0] | (size_t)p[1] << 8 | (size_t)p[2] << 16 | (size_t)p[3] << 24;
        if (n > WEBTILE_PART_MAX || n > size - at)
            return -1;
        t->data[i] = n ? buf + at : NULL;
        t->size[i] = n;
        at += n;
    }
    return at == size ? 0 : -1;
}

int webtile_backoff_s(int failures)
{
    int s = 5;
    while (--failures > 0 && s < 300)
        s *= 2;
    return s < 300 ? s : 300;
}

int webtile_take(webtile_pace *p, unsigned long long now_ms)
{
    if (!p->started) {
        p->started = 1;
        p->tokens = WEBTILE_BURST;
    } else if (now_ms > p->last_ms) {
        p->tokens += (double)(now_ms - p->last_ms) * WEBTILE_PER_S / 1000.0;
        if (p->tokens > WEBTILE_BURST)
            p->tokens = WEBTILE_BURST;
    }
    p->last_ms = now_ms;
    if (p->tokens < 1)
        return 0;
    p->tokens -= 1;
    return 1;
}

double webtile_order(int level, int x, int y, double lat, double lon)
{
    double size = 180.0 / (1 << level), dx = fabs(-180.0 + (x + 0.5) * size - lon);
    double dy = fabs(90.0 - (y + 0.5) * size - lat);
    if (dx > 180)
        dx = 360 - dx;
    dx *= cos(lat * 3.14159265358979 / 180);
    /* At most 360 degrees away, so a level always outweighs distance. */
    return level * 1000.0 + sqrt(dx * dx + dy * dy);
}
