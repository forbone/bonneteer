/* fuzz_standalone.c - a small mutation fuzzer for compilers without libFuzzer (GCC, MSVC).
 *
 *   emote_fuzz [--iterations N] [--seed S] [--dir tests]
 *
 * Takes every text in the test files and feeds the fuzz target (fuzz_parse.c) mutated copies:
 * bytes flipped, inserted and deleted, pieces of other texts spliced in, asterisks and quotes
 * scattered, words repeated. It finds crashes and, built with -DBONNETEER_SANITIZE=ON, memory errors.
 * libFuzzer (fuzz_parse.c with Clang) is the stronger tool; this one runs anywhere. */
#include "emote/emote.h"
#include "emote/emote_corpus.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerInitialize(int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 16);
}

typedef struct Seeds { char **v; int n, cap; } Seeds;

static void add_seed(Seeds *s, const char *t)
{
    if (s->n == s->cap) s->v = realloc(s->v, sizeof *s->v * (size_t)(s->cap = s->cap ? s->cap * 2 : 256));
    size_t l = strlen(t);
    s->v[s->n] = malloc(l + 1);
    memcpy(s->v[s->n++], t, l + 1);
}

static const char *const TOKENS[] = { "*", "\"", " ", "\n", ",", ".", " and ", " then ", " her ", " his ", " him ",
                                      " you ", " the ", " doesn't ", " if ", " slowly ", " Mira ", " William ", " I ",
                                      "'s ", " keeps ", "[1] ", " t=", "Mira hug t=William hold\n", "\xC3\xA9", "\xE2\x80\x9C",
                                      "\xE2\x80\x9D", "\xF0\x9F\x98\x80", "\xFF", "\x01" };

int main(int argc, char **argv)
{
    long iterations = 200000;
    const char *dir = "tests";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--iterations") && i + 1 < argc) iterations = atol(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) g_rng = (uint64_t)atoll(argv[++i]) * 2654435761u + 1;
        else if (!strcmp(argv[i], "--dir") && i + 1 < argc) dir = argv[++i];
    }
    LLVMFuzzerInitialize(&argc, &argv);

    Seeds seeds = { 0 };
    static const char *const files[] = { "emote_corpus.txt", "emote_cases.txt", "emote_key_cases.txt", "emote_key_cases_nsfw.txt", "emote_mod_cases.txt" };
    for (size_t f = 0; f < sizeof files / sizeof files[0]; f++) {
        char path[600];
        snprintf(path, sizeof path, "%s/%s", dir, files[f]);
        char *data = emote_read_file(path);
        if (!data) continue;
        const char *cur = data;
        static EmoteCase c;
        while (emote_case_next(&cur, &c)) add_seed(&seeds, c.text);
        free(data);
    }
    if (!seeds.n) { fprintf(stderr, "no seeds in %s\n", dir); return 1; }
    printf("%d seeds, %ld iterations\n", seeds.n, iterations);

    enum { MAX = 6000 };
    static uint8_t buf[MAX + 64];
    for (long it = 0; it < iterations; it++) {
        const char *base = seeds.v[rnd() % (uint32_t)seeds.n];
        size_t n = strlen(base);
        if (n > MAX) n = MAX;
        memcpy(buf, base, n);
        int muts = 1 + (int)(rnd() % 8);
        for (int m = 0; m < muts; m++) {
            size_t at = n ? rnd() % (uint32_t)n : 0;
            switch (rnd() % 6) {
            case 0:   /* flip a byte */
                if (n) buf[at] ^= (uint8_t)(1u << (rnd() % 8));
                break;
            case 1:   /* delete a run */
                if (n) {
                    size_t len = 1 + rnd() % 16;
                    if (at + len > n) len = n - at;
                    memmove(buf + at, buf + at + len, n - at - len);
                    n -= len;
                }
                break;
            case 2: { /* insert a token */
                const char *t = TOKENS[rnd() % (sizeof TOKENS / sizeof TOKENS[0])];
                size_t len = strlen(t);
                if (n + len > MAX) break;
                memmove(buf + at + len, buf + at, n - at);
                memcpy(buf + at, t, len);
                n += len;
                break;
            }
            case 3: { /* splice in part of another text */
                const char *o = seeds.v[rnd() % (uint32_t)seeds.n];
                size_t ol = strlen(o);
                if (!ol) break;
                size_t from = rnd() % (uint32_t)ol, len = 1 + rnd() % 80;
                if (from + len > ol) len = ol - from;
                if (n + len > MAX) break;
                memmove(buf + at + len, buf + at, n - at);
                memcpy(buf + at, o + from, len);
                n += len;
                break;
            }
            case 4: { /* repeat a run */
                size_t len = 1 + rnd() % 24;
                if (at + len > n || n + len > MAX) break;
                memmove(buf + at + len, buf + at, n - at);
                n += len;
                break;
            }
            default: /* a random byte */
                if (n) buf[at] = (uint8_t)rnd();
                break;
            }
        }
        LLVMFuzzerTestOneInput(buf, n);
        if ((it + 1) % 50000 == 0) {
            printf("  %ld\n", it + 1);
            fflush(stdout);
        }
    }
    printf("ok: %ld inputs, no crashes\n", iterations);
    for (int i = 0; i < seeds.n; i++) free(seeds.v[i]);
    free(seeds.v);
    return 0;
}
