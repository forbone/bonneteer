/* emote_corpus.c - see emote_corpus.h. */
#include "emote/emote_corpus.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void trim(char *s)
{
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    char *b = s;
    while (*b == ' ' || *b == '\t') b++;
    if (b != s) memmove(s, b, strlen(b) + 1);
}

static void append(char *dst, int size, const char *line)
{
    int l = (int)strlen(dst);
    snprintf(dst + l, (size_t)(size - l), "%s%s", l ? "\n" : "", line);
}

bool emote_case_next(const char **cursor, EmoteCase *out)
{
    memset(out, 0, sizeof *out);
    snprintf(out->cast, sizeof out->cast, "%s", EMOTE_DEFAULT_CAST);
    const char *s = *cursor;
    if (!s || !*s) return false;
    bool inCase = false;
    int section = 0;   /* 1 text, 2 expect, 3 key */
    while (*s) {
        const char *e = strchr(s, '\n');
        int len = e ? (int)(e - s) : (int)strlen(s);
        char line[4096];
        snprintf(line, sizeof line, "%.*s", len < 4095 ? len : 4095, s);
        char *cr = strchr(line, '\r');
        if (cr) *cr = 0;
        s = e ? e + 1 : s + len;
        if (line[0] == '@') {
            char key[16] = "";
            sscanf(line + 1, "%15s", key);
            char *val = line + 1 + strlen(key);
            trim(val);
            if (!strcmp(key, "case")) {
                inCase = true;
                section = 0;
                snprintf(out->id, sizeof out->id, "%s", val);
            } else if (!inCase) {
                continue;
            } else if (!strcmp(key, "cast")) {
                snprintf(out->cast, sizeof out->cast, "%s", val);
            } else if (!strcmp(key, "speaker")) {
                snprintf(out->speaker, sizeof out->speaker, "%s", val);
            } else if (!strcmp(key, "model")) {
                snprintf(out->model, sizeof out->model, "%s", val);
            } else if (!strcmp(key, "conv")) {
                snprintf(out->conv, sizeof out->conv, "%s", val);
            } else if (!strcmp(key, "text")) {
                section = 1;
            } else if (!strcmp(key, "expect")) {
                section = 2;
                out->hasExpect = true;
            } else if (!strcmp(key, "key")) {
                section = 3;
                out->hasKey = true;
            } else if (!strcmp(key, "end")) {
                *cursor = s;
                return true;
            }
            continue;
        }
        if (!inCase) continue;
        if (section == 1) append(out->text, sizeof out->text, line);
        else if (section == 2) {
            trim(line);
            if (line[0] && line[0] != '#') append(out->expect, sizeof out->expect, line);
        } else if (section == 3) {
            trim(line);
            if (line[0] == '+' || line[0] == '-') append(out->key, sizeof out->key, line);
        }
    }
    *cursor = s;
    return inCase;
}

void emote_case_write(FILE *f, const EmoteCase *c)
{
    fprintf(f, "@case %s\n", c->id[0] ? c->id : "-");
    if (c->cast[0] && strcmp(c->cast, EMOTE_DEFAULT_CAST)) fprintf(f, "@cast %s\n", c->cast);
    fprintf(f, "@speaker %s\n", c->speaker[0] ? c->speaker : "narrator");
    if (c->model[0]) fprintf(f, "@model %s\n", c->model);
    if (c->conv[0]) fprintf(f, "@conv %s\n", c->conv);
    fprintf(f, "@text\n%s\n", c->text);
    if (c->hasExpect) {
        fprintf(f, "@expect\n%s", c->expect);
        if (c->expect[0] && c->expect[strlen(c->expect) - 1] != '\n') fprintf(f, "\n");
    }
    if (c->hasKey) fprintf(f, "@key\n%s\n", c->key);
    fprintf(f, "@end\n\n");
}

void emote_cast_from_spec(EmoteCast *cast, const char *spec)
{
    char buf[4096];
    snprintf(buf, sizeof buf, "%s", spec ? spec : EMOTE_DEFAULT_CAST);
    for (char *a = buf; *a;) {
        char *semi = strchr(a, ';');
        if (semi) *semi = 0;
        char name[EMOTE_NAME_LEN] = "", aliases[EMOTE_ALIAS_LEN] = "";
        EmoteGender g = EMOTE_THEY;
        bool player = false;
        int n = 0;
        for (char *w = strtok(a, " \t"); w; w = strtok(NULL, " \t"), n++) {
            if (n == 0) {
                snprintf(name, sizeof name, "%s", w);
                for (char *p = name; *p; p++)
                    if (*p == '_') *p = ' ';
            } else if (!strcmp(w, "player")) player = true;
            else if (!strcmp(w, "he")) g = EMOTE_HE;
            else if (!strcmp(w, "she")) g = EMOTE_SHE;
            else if (!strcmp(w, "they")) g = EMOTE_THEY;
            else if (!strncmp(w, "aliases=", 8)) {
                snprintf(aliases, sizeof aliases, "%s", w + 8);
                for (char *p = aliases; *p; p++) {
                    if (*p == '|') *p = ',';
                    else if (*p == '_') *p = ' ';
                }
            }
        }
        if (name[0]) emote_cast_add_actor(cast, name, aliases, g, player);
        if (!semi) break;
        a = semi + 1;
    }
}

void emote_cast_set_speaker(EmoteCast *cast, const char *speaker)
{
    cast->speaker = -1;
    if (speaker && speaker[0] && strcmp(speaker, "narrator")) cast->speaker = emote_cast_find_actor(cast, speaker);
}

void emote_cast_spec(const EmoteCast *c, char *buf, int size)
{
    int n = 0;
    if (size <= 0) return;
    buf[0] = 0;
    for (int i = 0; i < c->actorCount && n < size; i++) {
        const EmoteActorDef *a = &c->actors[i];
        n += snprintf(buf + n, (size_t)(size - n), "%s%s%s %s", i ? "; " : "", a->name, a->player ? " player" : "",
                      a->gender == EMOTE_HE ? "he" : a->gender == EMOTE_SHE ? "she" : "they");
        if (a->aliases[0] && n < size) {
            n += snprintf(buf + n, (size_t)(size - n), " aliases=");
            for (const char *p = a->aliases; *p && n < size - 1; p++) buf[n++] = *p == ',' ? '|' : *p == ' ' ? '_' : *p;
            buf[n] = 0;
        }
    }
}

bool emote_log_append(const char *path, const char *kind, const EmoteCast *cast, const char *model, const char *text,
                      const char *expect)
{
    static EmoteCase c;
    static int serial;
    memset(&c, 0, sizeof c);
    snprintf(c.id, sizeof c.id, "%s-%lld-%d", kind, (long long)time(NULL), ++serial);
    emote_cast_spec(cast, c.cast, sizeof c.cast);
    snprintf(c.speaker, sizeof c.speaker, "%s", cast->speaker >= 0 && cast->speaker < cast->actorCount ? cast->actors[cast->speaker].name : "narrator");
    snprintf(c.model, sizeof c.model, "%s", model ? model : "");
    snprintf(c.text, sizeof c.text, "%s", text);
    if (expect) {
        c.hasExpect = true;
        snprintf(c.expect, sizeof c.expect, "%s", expect);
    }
    FILE *f = fopen(path, "a");
    if (!f) return false;
    emote_case_write(f, &c);
    fclose(f);
    return true;
}

char *emote_read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return NULL; }
    char *b = malloc((size_t)n + 1);
    if (!b) { fclose(f); return NULL; }
    size_t r = fread(b, 1, (size_t)n, f);
    b[r] = 0;
    fclose(f);
    return b;
}

int emote_cast_add_props_text(EmoteCast *cast, const char *text)
{
    static const struct { const char *word; unsigned flag; } FLAGS[] = {
        { "seat", EMOTE_PROP_SEAT }, { "surface", EMOTE_PROP_SURFACE }, { "lean", EMOTE_PROP_LEAN },
        { "hold", EMOTE_PROP_HOLD }, { "carry", EMOTE_PROP_CARRY },     { "lie", EMOTE_PROP_LIE },
    };
    int added = 0;
    for (const char *s = text; s && *s;) {
        const char *e = strchr(s, '\n');
        int len = e ? (int)(e - s) : (int)strlen(s);
        char line[512];
        snprintf(line, sizeof line, "%.*s", len < 511 ? len : 511, s);
        s = e ? e + 1 : s + len;
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        char *f1 = strchr(line, '|');
        char *f2 = f1 ? strchr(f1 + 1, '|') : NULL;
        if (f1) *f1++ = 0;
        if (f2) *f2++ = 0;
        trim(line);
        if (!line[0]) continue;
        char aliases[EMOTE_ALIAS_LEN] = "";
        if (f1) {
            snprintf(aliases, sizeof aliases, "%s", f1);
            trim(aliases);
        }
        unsigned flags = 0;
        if (f2) {
            for (char *w = strtok(f2, " ,\t\r"); w; w = strtok(NULL, " ,\t\r"))
                for (size_t k = 0; k < sizeof FLAGS / sizeof FLAGS[0]; k++)
                    if (!strcmp(w, FLAGS[k].word)) flags |= FLAGS[k].flag;
        }
        if (emote_cast_add_prop(cast, line, aliases, flags) >= 0) added++;
    }
    return added;
}
