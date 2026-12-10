/* webhost.c - emote_wasm.c as a native program, for web/dev_server.mjs: the page can be tried
 * and tested without Emscripten, against exactly the code the browser build runs.
 *
 * Reads one request from stdin: a command line ("init", "vocab", "extra" or "parse"), then its
 * arguments, each as a line with its length in bytes followed by the bytes. "extra" takes the
 * extra .emote text; "parse" takes four: the extra text, the cast, the props and the
 * conversation. Writes the JSON reply to stdout.
 * Run from the repository root (it reads data/ and mods/ from there). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *ew_init(void);
const char *ew_set_extra(const char *text);
const char *ew_parse(const char *castSpec, const char *props, const char *conv);
const char *ew_vocab(void);

static char *read_arg(FILE *f)
{
    long n = 0;
    if (fscanf(f, "%ld", &n) != 1 || n < 0 || n > (1 << 24)) return NULL;
    fgetc(f);   /* the newline after the length */
    char *s = malloc((size_t)n + 1);
    size_t got = fread(s, 1, (size_t)n, f);
    s[got] = 0;
    return s;
}

int main(void)
{
#ifdef _WIN32
    /* the bytes go through as they are (no \r\n translation) */
    extern int _setmode(int, int);
    _setmode(0, 0x8000);
    _setmode(1, 0x8000);
#endif
    char cmd[32] = "";
    if (scanf("%31s", cmd) != 1) return 2;
    fgetc(stdin);
    /* the vocabulary lives at "/" in the browser build; here, the working folder */
    if (!strcmp(cmd, "init")) {
        fputs(ew_init(), stdout);
    } else if (!strcmp(cmd, "vocab")) {
        ew_init();
        fputs(ew_vocab(), stdout);
    } else if (!strcmp(cmd, "extra")) {
        char *extra = read_arg(stdin);
        if (!extra) return 2;
        fputs(ew_set_extra(extra), stdout);
    } else if (!strcmp(cmd, "parse")) {
        char *extra = read_arg(stdin), *cast = read_arg(stdin), *props = read_arg(stdin), *conv = read_arg(stdin);
        if (!extra || !cast || !props || !conv) return 2;
        ew_set_extra(extra);
        fputs(ew_parse(cast, props, conv), stdout);
    } else {
        return 2;
    }
    return 0;
}
