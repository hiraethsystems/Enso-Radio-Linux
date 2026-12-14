/* Tests for core/webtile.c. */
#include <stdlib.h>
#include <string.h>

#include "test.h"
#include "webtile.h"

void run_webtile_tests(void)
{
    static const unsigned char jpg[] = { 0xFF, 0xD8, 0xFF, 0xE0, 1, 2, 0xFF, 0xD9 };
    static const unsigned char png[] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0 };
    char url[200];
    webtile t, u;
    unsigned char *buf;
    size_t n, i;

    /* Level 12 tile over Cardiff: the server's level 13. */
    CHECK(webtile_url(12, 4023, 876, 3, url, sizeof(url)) == 0);
    CHECK(strcmp(url, "https://tiles.maps.eox.at/wmts/1.0.0/s2cloudless/default/WGS84/"
                      "13/1753/8047.jpg") == 0);
    CHECK(webtile_url(7, 0, 0, 1, url, sizeof(url)) == 0 && strstr(url, "/8/0/1.jpg"));
    CHECK(webtile_url(7, 0, 0, 2, url, sizeof(url)) == 0 && strstr(url, "/8/1/0.jpg"));
    CHECK(webtile_url(7, 0, 0, 2, url, 20) == -1);

    CHECK(webtile_sniff(jpg, sizeof(jpg)) == WEBTILE_JPEG);
    CHECK(webtile_sniff(jpg, sizeof(jpg) - 1) == WEBTILE_BAD); /* cut short */
    CHECK(webtile_sniff(png, sizeof(png)) == WEBTILE_BLANK);
    CHECK(webtile_sniff((const unsigned char *)"<html></html>", 13) == WEBTILE_BAD);
    CHECK(webtile_sniff(jpg, 0) == WEBTILE_BAD);

    memset(&t, 0, sizeof(t));
    t.data[0] = jpg;
    t.size[0] = sizeof(jpg);
    t.data[3] = jpg;
    t.size[3] = 5;
    buf = webtile_pack(&t, &n);
    CHECK(buf != NULL && n == 24 + sizeof(jpg) + 5);
    if (buf) {
        CHECK(webtile_unpack(buf, n, &u) == 0);
        CHECK(u.size[0] == sizeof(jpg) && memcmp(u.data[0], jpg, sizeof(jpg)) == 0);
        CHECK(u.size[1] == 0 && u.data[1] == NULL && u.size[3] == 5);
        for (i = 0; i < n; i++)
            CHECK(webtile_unpack(buf, i, &u) == -1);
        buf[8 + 3] = 0xFF; /* a size beyond the file */
        CHECK(webtile_unpack(buf, n, &u) == -1);
        buf[0] = 'X';
        CHECK(webtile_unpack(buf, n, &u) == -1);
    }
    free(buf);

    {
        webtile_pace p;
        int k, got = 0;
        memset(&p, 0, sizeof(p));
        for (k = 0; k < 1000; k++)
            got += webtile_take(&p, 5000);
        CHECK(got == WEBTILE_BURST);
        for (k = 0; k < 10000; k += 10) /* ten seconds, asking all the time */
            got += webtile_take(&p, 5000 + (unsigned long long)k);
        CHECK(got >= WEBTILE_BURST + 10 * WEBTILE_PER_S - 1 &&
              got <= WEBTILE_BURST + 10 * WEBTILE_PER_S);
        for (k = 0, got = 0; k < 1000; k++)
            got += webtile_take(&p, 10000000);
        CHECK(got == WEBTILE_BURST); /* no more than one burst saved up */
    }
    /* Coarse first, then from the middle out, across the date line too. */
    CHECK(webtile_order(7, 0, 0, 51.5, -3.2) < webtile_order(9, 503, 109, 51.5, -3.2));
    CHECK(webtile_order(12, 4023, 876, 51.48, -3.18) < webtile_order(12, 4025, 876, 51.48, -3.18));
    CHECK(webtile_order(7, 255, 64, 0, -179.9) < webtile_order(7, 3, 64, 0, -179.9));

    CHECK(webtile_backoff_s(1) == 5 && webtile_backoff_s(2) == 10);
    CHECK(webtile_backoff_s(7) == 300 && webtile_backoff_s(1000) == 300);
}
