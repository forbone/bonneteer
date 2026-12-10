/* bench.c - how fast the parser is: every text in the test files, read again and again.
 *
 *   emote_bench [--rounds N] [--dir tests] [--json]
 *
 * Prints the time to load the vocabulary, then per message: mean, median, 99th percentile and
 * the slowest, and messages per second on one thread. Run a Release build. */
#include "emote/emote.h"
#include "emote/emote_corpus.h"
#include "emote/emote_mods.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static double now_us(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)f.QuadPart;
}
#else
#include <time.h>
static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}
#endif

typedef struct Msg { char cast[512], speaker[EMOTE_NAME_LEN], conv[96]; char *text; } Msg;

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

int main(int argc, char **argv)
{
    int rounds = 20;
    const char *dir = "tests";
    bool json = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dir") && i + 1 < argc) dir = argv[++i];
        else if (!strcmp(argv[i], "--json")) json = true;
    }
    if (rounds < 1) rounds = 1;

    double t0 = now_us();
    if (!emote_mods_reload(NULL, false, NULL)) {
        fprintf(stderr, "can't find data/emote/base.emote (run from the repository root)\n");
        return 1;
    }
    /* the first parse compiles the patterns */
    EmoteCast warm;
    emote_cast_init(&warm);
    emote_cast_from_spec(&warm, EMOTE_DEFAULT_CAST);
    static EmoteScript s;
    emote_parse("*waves*", &warm, &s);
    double loadUs = now_us() - t0;

    char *props = emote_read_file("examples/props.txt");
    static const char *const files[] = { "emote_corpus.txt", "emote_cases.txt", "emote_key_cases.txt", "emote_key_cases_nsfw.txt" };
    Msg *msgs = NULL;
    int n = 0, cap = 0;
    long bytes = 0;
    for (size_t f = 0; f < sizeof files / sizeof files[0]; f++) {
        char path[600];
        snprintf(path, sizeof path, "%s/%s", dir, files[f]);
        char *data = emote_read_file(path);
        if (!data && strstr(files[f], "_nsfw")) continue;   /* kept out of the repository: there or not */
        if (!data) { fprintf(stderr, "can't read %s\n", path); return 1; }
        const char *cur = data;
        static EmoteCase c;
        while (emote_case_next(&cur, &c)) {
            if (n == cap) msgs = realloc(msgs, sizeof *msgs * (size_t)(cap = cap ? cap * 2 : 256));
            Msg *m = &msgs[n++];
            snprintf(m->cast, sizeof m->cast, "%s", c.cast);
            snprintf(m->speaker, sizeof m->speaker, "%s", c.speaker);
            snprintf(m->conv, sizeof m->conv, "%s", c.conv);
            size_t l = strlen(c.text);
            m->text = malloc(l + 1);
            memcpy(m->text, c.text, l + 1);
            bytes += (long)l;
        }
        free(data);
    }

    double *t = malloc(sizeof *t * (size_t)n * (size_t)rounds);
    int nt = 0;
    double total = 0;
    EmoteContext ctx;
    for (int r = 0; r < rounds; r++) {
        const char *conv = "";
        for (int i = 0; i < n; i++) {
            Msg *m = &msgs[i];
            EmoteCast cast;   /* an engine builds its cast once per scene, so that isn't timed */
            emote_cast_init(&cast);
            emote_cast_from_spec(&cast, m->cast);
            if (props) emote_cast_add_props_text(&cast, props);
            emote_cast_set_speaker(&cast, m->speaker);
            double a = now_us();
            if (m->conv[0]) {
                if (strcmp(conv, m->conv)) emote_context_init(&ctx);
                conv = m->conv;
                emote_parse_in(m->text, &cast, &ctx, &s);
            } else {
                emote_parse(m->text, &cast, &s);
            }
            double d = now_us() - a;
            t[nt++] = d;
            total += d;
        }
    }
    qsort(t, (size_t)nt, sizeof *t, cmp_double);
    double mean = total / nt, p50 = t[nt / 2], p99 = t[(int)(nt * 0.99)], max = t[nt - 1];
    double perSec = 1e6 / mean;
    if (json) {
        printf("{\"messages\":%d,\"rounds\":%d,\"avgBytes\":%.0f,\"loadMs\":%.2f,\"meanUs\":%.1f,\"p50Us\":%.1f,\"p99Us\":%.1f,"
               "\"maxUs\":%.1f,\"perSecond\":%.0f}\n",
               n, rounds, (double)bytes / n, loadUs / 1000, mean, p50, p99, max, perSec);
    } else {
        printf("vocabulary load + compile: %.2f ms\n", loadUs / 1000);
        printf("%d messages (avg %.0f bytes) x %d rounds\n", n, (double)bytes / n, rounds);
        printf("per message: mean %.1f us, median %.1f us, p99 %.1f us, max %.1f us\n", mean, p50, p99, max);
        printf("throughput: %.0f messages/s on one thread\n", perSec);
    }
    for (int i = 0; i < n; i++) free(msgs[i].text);
    free(msgs);
    free(t);
    free(props);
    return 0;
}
