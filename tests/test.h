/* Minimal test helpers shared by the ensoradio_test sources. */
#ifndef ENSO_TEST_H
#define ENSO_TEST_H

#include <stdio.h>

extern int failures;
extern int checks;

#define CHECK(cond)                                                        \
    do {                                                                   \
        checks++;                                                          \
        if (!(cond)) {                                                     \
            failures++;                                                    \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,         \
                    __LINE__, #cond);                                      \
        }                                                                  \
    } while (0)

void run_library_tests(void);
void run_globe_tests(void);
void run_placenames_tests(void);
void run_stick_tests(void);
void run_webtile_tests(void);
void run_controls_tests(void);
void run_stationfile_tests(void);
void run_bidi_tests(void);
void run_stream_tests(void);
void run_hls_tests(void);
void run_rb_tests(void);
/* ensoradio_test FILE...: checks generated stations files instead. */
int check_station_files(int argc, char **argv);

#endif
