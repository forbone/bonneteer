/* emote_vocab.c - see emote_vocab.h. The file format is described in data/emote/base.emote. */
#include "emote/emote_vocab.h"
#include "emote/emote_lexicon.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const BONE_NAMES[EMOTE_BONE_COUNT] = {
    "root", "pelvis", "spine", "chest", "neck", "head",
    "shoulder.l", "upperarm.l", "forearm.l", "hand.l",
    "shoulder.r", "upperarm.r", "forearm.r", "hand.r",
    "thigh.l", "shin.l", "foot.l", "thigh.r", "shin.r", "foot.r",
};

const char *emote_bone_name(int b) { return b >= 0 && b < EMOTE_BONE_COUNT ? BONE_NAMES[b] : NULL; }

/* ------------------------------------------------------------------ state */

typedef struct Def { char name[32]; char *value; } Def;

typedef struct PatExtra {
    char *act;        /* a piece or behaviour by name (resolved in finish), or NULL */
    char *also;
    bool modeSet;     /* the phrase gave a mode */
} PatExtra;

static LexPattern *g_pat;
static PatExtra *g_patX;
static int g_npat, g_cappat;
static EmotePiece *g_piece;
static int g_npiece, g_cappiece;
static EmoteBehaviour *g_beh;
static int g_nbeh, g_capbeh;
static Def *g_def;
static int g_ndef, g_capdef;
static char g_msgs[8192];
static int g_gen = 1;
static bool g_loaded, g_tried;
static char g_root[1024];
static char g_basePath[1300];

const LexPattern *LEX_PATTERNS;
int LEX_PATTERN_COUNT;

static char *dupstr(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

static void grow(void **arr, int *cap, int need, size_t elem)
{
    if (need <= *cap) return;
    int c = *cap ? *cap * 2 : 64;
    while (c < need) c *= 2;
    void *p = realloc(*arr, (size_t)c * elem);
    if (!p) return;
    memset((char *)p + (size_t)*cap * elem, 0, (size_t)(c - *cap) * elem);
    *arr = p;
    *cap = c;
}

static void msg(const char *file, int line, const char *fmt, ...)
{
    size_t n = strlen(g_msgs);
    if (n + 200 >= sizeof g_msgs) return;
    if (line > 0) n += (size_t)snprintf(g_msgs + n, sizeof g_msgs - n, "%s:%d: ", file, line);
    else n += (size_t)snprintf(g_msgs + n, sizeof g_msgs - n, "%s: ", file);
    va_list ap;
    va_start(ap, fmt);
    n += (size_t)vsnprintf(g_msgs + n, sizeof g_msgs - n, fmt, ap);
    va_end(ap);
    if (n + 1 < sizeof g_msgs) { g_msgs[n] = '\n'; g_msgs[n + 1] = 0; }
}

static void publish(void)
{
    LEX_PATTERNS = g_pat;
    LEX_PATTERN_COUNT = g_npat;
    g_gen++;
}

void emote_vocab_clear(void)
{
    for (int i = 0; i < g_npat; i++) {
        free((char *)g_pat[i].spec);
        free(g_patX[i].act);
        free(g_patX[i].also);
    }
    g_npat = 0;
    for (int i = 0; i < g_npiece; i++) free(g_piece[i].keys);
    g_npiece = 0;
    for (int i = 0; i < g_nbeh; i++) {
        for (int k = 0; k < g_beh[i].lineCount; k++) free(g_beh[i].lines[k]);
        free(g_beh[i].lines);
    }
    g_nbeh = 0;
    for (int i = 0; i < g_ndef; i++) free(g_def[i].value);
    g_ndef = 0;
    g_msgs[0] = 0;
    g_basePath[0] = 0;
    g_loaded = g_tried = false;
    publish();
}

void emote_vocab_set_root(const char *dir) { snprintf(g_root, sizeof g_root, "%s", dir ? dir : ""); }
int emote_vocab_generation(void) { return g_gen; }
const char *emote_vocab_messages(void) { return g_msgs; }
const char *emote_vocab_base_path(void) { return g_basePath; }

/* ------------------------------------------------------------------ names */

static int find_in(const char *(*fn)(int), int from, const char *w)
{
    for (int i = from; fn(i); i++)
        if (!strcmp(fn(i), w)) return i;
    return -1;
}

static int builtin_action(const char *w)
{
    for (int a = 1; a < EA_PIECE; a++)
        if (!strcmp(emote_action_name(a), w)) return a;
    return -1;
}

int emote_piece_count(void) { return g_npiece; }
const EmotePiece *emote_piece_get(int i) { return i >= 0 && i < g_npiece ? &g_piece[i] : NULL; }
int emote_behaviour_count(void) { return g_nbeh; }
const EmoteBehaviour *emote_behaviour_get(int i) { return i >= 0 && i < g_nbeh ? &g_beh[i] : NULL; }

int emote_piece_find(const char *name)
{
    for (int i = 0; i < g_npiece; i++)
        if (!strcmp(g_piece[i].name, name)) return i;
    return -1;
}

int emote_behaviour_find(const char *name)
{
    for (int i = 0; i < g_nbeh; i++)
        if (!strcmp(g_beh[i].name, name)) return i;
    return -1;
}

int emote_phrase_count(const char *source)
{
    if (!source) return g_npat;
    int n = 0;
    for (int i = 0; i < g_npat; i++)
        if (g_pat[i].source && !strcmp(g_pat[i].source, source)) n++;
    return n;
}

/* ------------------------------------------------------------------ reading */

typedef struct Reader {
    const char *file, *source;
    int line;
    /* phrases read from this file, put in front of the earlier ones at the end */
    LexPattern *pat;
    PatExtra *patX;
    int npat, cappat, cappatX;
    /* the piece or behaviour being read */
    int kind;                 /* 0 none, 1 piece, 2 behaviour */
    EmotePiece piece;
    int capkeys;
    EmoteBehaviour beh;
    int startLine;
    const char *src;          /* interned source name */
} Reader;

static const char *intern_source(const char *s)
{
    /* a handful of sources live as long as the program */
    static char *names[64];
    static int n;
    for (int i = 0; i < n; i++)
        if (!strcmp(names[i], s)) return names[i];
    if (n == 64) return "mod";
    names[n] = dupstr(s);
    return names[n++];
}

static void lower(char *s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

/* '#' starts a comment at the start of a line or when a space follows it ("#arm" is a noun) */
static void strip_comment(char *s)
{
    for (char *p = s; *p; p++) {
        if (*p != '#') continue;
        bool start = true;
        for (char *q = s; q < p; q++)
            if (*q != ' ' && *q != '\t') start = false;
        if (start || p[1] == ' ' || p[1] == '\t' || p[1] == 0 || p[1] == '\r') { *p = 0; return; }
    }
}

static const char *def_value(const char *name)
{
    for (int i = 0; i < g_ndef; i++)
        if (!strcmp(g_def[i].name, name)) return g_def[i].value;
    return NULL;
}

/* {NAME} -> the define's words */
static char *expand(Reader *r, const char *s)
{
    size_t cap = strlen(s) + 64, n = 0;
    char *o = malloc(cap);
    if (!o) return NULL;
    while (*s) {
        const char *add = s;
        size_t len = 1;
        if (*s == '{') {
            const char *e = strchr(s, '}');
            if (e) {
                char name[32];
                snprintf(name, sizeof name, "%.*s", (int)(e - s - 1), s + 1);
                const char *v = def_value(name);
                if (!v) {
                    msg(r->file, r->line, "unknown {%s}", name);
                    v = "";
                }
                add = v;
                len = strlen(v);
                s = e + 1;
            } else s++;
        } else s++;
        if (n + len + 1 > cap) {
            cap = (n + len + 1) * 2;
            char *p = realloc(o, cap);
            if (!p) { free(o); return NULL; }
            o = p;
        }
        memcpy(o + n, add, len);
        n += len;
    }
    o[n] = 0;
    return o;
}

static int split_words(char *s, char **w, int max)
{
    int n = 0;
    for (char *t = strtok(s, " \t"); t && n < max; t = strtok(NULL, " \t")) w[n++] = t;
    return n;
}

static bool name_ok(const char *s)
{
    if (!*s || strlen(s) >= EMOTE_NAME_LEN) return false;
    for (; *s; s++)
        if (!(islower((unsigned char)*s) || isdigit((unsigned char)*s) || *s == '_')) return false;
    return true;
}

static int mode_of(const char *w) { return find_in(emote_mode_name, 0, w); }

static void read_define(Reader *r, char *rest)
{
    char *name = rest;
    while (*rest && *rest != ' ' && *rest != '\t') rest++;
    if (*rest) *rest++ = 0;
    char *v = expand(r, trim(rest));
    if (!v) return;
    for (int i = 0; i < g_ndef; i++)
        if (!strcmp(g_def[i].name, name)) { free(g_def[i].value); g_def[i].value = v; return; }
    grow((void **)&g_def, &g_capdef, g_ndef + 1, sizeof *g_def);
    if (g_ndef >= g_capdef) { free(v); return; }
    snprintf(g_def[g_ndef].name, sizeof g_def[g_ndef].name, "%s", name);
    g_def[g_ndef++].value = v;
}

static void read_phrase(Reader *r, char *rest)
{
    char *arrow = strstr(rest, "=>");
    if (!arrow) { msg(r->file, r->line, "a phrase needs \"=>\" and a command"); return; }
    *arrow = 0;
    char *lhs = trim(rest);
    char rhsBuf[512];
    snprintf(rhsBuf, sizeof rhsBuf, "%s", arrow + 2);
    lower(rhsBuf);
    char *w[40];
    int n = split_words(rhsBuf, w, 40);
    if (!*lhs || !n) { msg(r->file, r->line, "an empty phrase"); return; }

    LexPattern p;
    PatExtra px;
    memset(&p, 0, sizeof p);
    memset(&px, 0, sizeof px);
    int a = builtin_action(w[0]);
    if (a > 0) p.action = (EmoteAction)a;
    else if (!strcmp(w[0], "nothing")) p.flags |= LX_NOTHING;   /* understood: nothing to act out */
    else if (name_ok(w[0])) px.act = dupstr(w[0]);   /* a piece or behaviour: resolved later */
    else { msg(r->file, r->line, "\"%s\" isn't an action", w[0]); return; }
    p.mode = a > 0 ? emote_action_default_mode((EmoteAction)a) : EM_ONCE;
    bool alsoNext = false;
    for (int i = 1; i < n; i++) {
        char *t = w[i];
        if (alsoNext) {
            int b = builtin_action(t);
            if (b > 0) p.also = (EmoteAction)b;
            else if (name_ok(t)) px.also = dupstr(t);
            else msg(r->file, r->line, "\"%s\" isn't an action", t);
            alsoNext = false;
            continue;
        }
        if (!strcmp(t, "+")) { alsoNext = true; continue; }
        char *eq = strchr(t, '=');
        if (eq) {
            *eq = 0;
            const char *k = t, *v = eq + 1;
            int x = -1;
            if (!strcmp(k, "expr")) { x = find_in(emote_expr_name, 0, v); if (x >= 0) p.expr = x; }
            else if (!strcmp(k, "arms")) { x = find_in(emote_arms_name, 0, v); if (x >= 0) p.arms = x; }
            else if (!strcmp(k, "rel")) { x = find_in(emote_rel_name, 1, v); if (x > 0) p.rel = (EmoteRel)x; }
            else if (!strcmp(k, "axis")) { x = find_in(emote_axis_name, 1, v); if (x > 0) p.axis = (EmoteAxis)x; }
            else if (!strcmp(k, "dir")) { x = find_in(emote_dir_name, 1, v); if (x > 0) p.dir = (EmoteDir)x; }
            else if (!strcmp(k, "part")) { x = find_in(emote_part_name, 1, v); if (x > 0) p.part = (EmotePart)x; }
            else if (!strcmp(k, "tpart")) { x = find_in(emote_part_name, 1, v); if (x > 0) p.tpart = (EmotePart)x; }
            else if (!strcmp(k, "i")) { p.intensity = (float)atof(v); x = p.intensity > 0 ? 1 : -1; }
            else if (!strcmp(k, "near")) { p.near = (float)atof(v); x = p.near > 0 ? 1 : -1; }
            else if (!strcmp(k, "spd")) { p.speed = (float)atof(v); x = p.speed > 0 ? 1 : -1; }
            else if (!strcmp(k, "n")) { p.count = atoi(v); x = p.count > 0 ? 1 : -1; }
            else if (!strcmp(k, "mode")) { x = mode_of(v); if (x >= 0) { p.mode = (EmoteMode)x; px.modeSet = true; } }
            if (x < 0) msg(r->file, r->line, "can't read %s=%s", k, v);
            continue;
        }
        int m = mode_of(t);
        if (m >= 0) { p.mode = (EmoteMode)m; px.modeSet = true; continue; }
        if (!strcmp(t, "gaze")) { p.flags |= LX_GAZE; continue; }
        if (!strcmp(t, "need_target")) { p.flags |= LX_NEEDT; continue; }
        if (!strcmp(t, "self")) { p.flags |= LX_SELF; continue; }
        if (!strcmp(t, "both")) { p.flags |= LX_BOTH; continue; }
        if (!strcmp(t, "foot")) { p.flags |= LX_FOOT; continue; }
        if (!strcmp(t, "each_other")) { p.flags |= LX_RECIP; continue; }
        if (!strcmp(t, "stopping")) { p.flags |= LX_STOP; continue; }
        if (!strcmp(t, "own")) { p.flags |= LX_OWN; continue; }
        if (!strcmp(t, "one")) { p.flags |= LX_ONE; continue; }
        if (!strcmp(t, "others")) { p.flags |= LX_OTHER; continue; }
        if (!strcmp(t, "carry")) { p.flags |= LX_CARRY; continue; }
        if (!strcmp(t, "weak")) { p.flags |= LX_WEAK; continue; }
        if (!strcmp(t, "context")) { p.flags |= LX_CONTEXT | LX_NEEDT; continue; }
        if (p.action == EA_EXPRESS && p.also != EA_EXPRESS) {
            int e = find_in(emote_expr_name, 0, t);
            if (e >= 0) { p.expr = e; continue; }
        }
        if (p.also == EA_EXPRESS) {
            int e = find_in(emote_expr_name, 0, t);
            if (e >= 0) { p.alsoExpr = e; continue; }
        }
        if (p.action == EA_ARMS) {
            int e = find_in(emote_arms_name, 0, t);
            if (e >= 0) { p.arms = e; continue; }
        }
        msg(r->file, r->line, "don't know \"%s\"", t);
    }
    char *spec = expand(r, lhs);
    if (!spec) { free(px.act); free(px.also); return; }
    p.spec = spec;
    p.source = r->src;
    p.line = r->line;
    grow((void **)&r->pat, &r->cappat, r->npat + 1, sizeof *r->pat);
    grow((void **)&r->patX, &r->cappatX, r->npat + 1, sizeof *r->patX);
    if (r->npat >= r->cappat || r->npat >= r->cappatX) return;
    r->pat[r->npat] = p;
    r->patX[r->npat] = px;
    r->npat++;
}

static int bone_of(const char *w, bool *both)
{
    char b[32];
    snprintf(b, sizeof b, "%s", w);
    lower(b);
    size_t n = strlen(b);
    if (n > 5 && !strcmp(b + n - 5, ".left")) strcpy(b + n - 5, ".l");
    n = strlen(b);
    if (n > 6 && !strcmp(b + n - 6, ".right")) strcpy(b + n - 6, ".r");
    *both = false;
    for (int i = 1; i < EMOTE_BONE_COUNT; i++)
        if (!strcmp(BONE_NAMES[i], b)) return i;
    char r[40];
    snprintf(r, sizeof r, "%s.r", b);
    for (int i = 1; i < EMOTE_BONE_COUNT; i++)
        if (!strcmp(BONE_NAMES[i], r)) { *both = true; return i; }
    return -1;
}

/* the same bone on the other side, or -1 */
static int other_side(int b)
{
    const char *n = BONE_NAMES[b];
    size_t len = strlen(n);
    if (len < 2 || n[len - 2] != '.') return -1;
    char o[32];
    snprintf(o, sizeof o, "%.*s.%c", (int)len - 2, n, n[len - 1] == 'l' ? 'r' : 'l');
    for (int i = 1; i < EMOTE_BONE_COUNT; i++)
        if (!strcmp(BONE_NAMES[i], o)) return i;
    return -1;
}

static void piece_key(Reader *r, int bone, float t, float x, float y, float z)
{
    EmotePiece *p = &r->piece;
    grow((void **)&p->keys, &r->capkeys, p->keyCount + 1, sizeof *p->keys);
    if (p->keyCount >= r->capkeys) return;
    p->keys[p->keyCount++] = (EmotePieceKey){ t, bone, x, y, z };
    p->bones |= 1u << bone;
}

static void read_piece_line(Reader *r, char *s)
{
    char *w[8];
    int n = split_words(s, w, 8);
    if (n != 6 || strcmp(w[0], "key")) {
        msg(r->file, r->line, "a piece line is: key <time> <bone> <x> <y> <z>");
        return;
    }
    bool both;
    int b = bone_of(w[2], &both);
    if (b < 1) { msg(r->file, r->line, "no bone called \"%s\"", w[2]); return; }
    float t = (float)atof(w[1]), x = (float)atof(w[3]), y = (float)atof(w[4]), z = (float)atof(w[5]);
    piece_key(r, b, t, x, y, z);
    if (both) piece_key(r, other_side(b), t, x, -y, -z);
}

static bool taken_by_other(Reader *r, const char *name, int kind)
{
    if (builtin_action(name) > 0) {
        msg(r->file, r->startLine, "\"%s\" is a built-in action: pick another name", name);
        return true;
    }
    if ((kind == 1 && emote_behaviour_find(name) >= 0) || (kind == 2 && emote_piece_find(name) >= 0)) {
        msg(r->file, r->startLine, "\"%s\" is already a %s", name, kind == 1 ? "behaviour" : "piece");
        return true;
    }
    return false;
}

static void end_piece(Reader *r)
{
    EmotePiece *p = &r->piece;
    if (!p->keyCount || taken_by_other(r, p->name, 1)) {
        if (!p->keyCount) msg(r->file, r->startLine, "piece %s has no keys", p->name);
        free(p->keys);
        return;
    }
    /* sort by time (stable) */
    for (int i = 1; i < p->keyCount; i++) {
        EmotePieceKey k = p->keys[i];
        int j = i;
        while (j > 0 && p->keys[j - 1].t > k.t) { p->keys[j] = p->keys[j - 1]; j--; }
        p->keys[j] = k;
    }
    float last = p->keys[p->keyCount - 1].t;
    if (p->length <= 0.0f) p->length = last;
    if (p->length < last) p->length = last;
    if (p->length <= 0.0f) p->length = 1.0f;
    for (int b = 0; b < EMOTE_BONE_COUNT; b++) {
        int c = 0;
        for (int i = 0; i < p->keyCount; i++) c += p->keys[i].bone == b;
        if (c > 24) msg(r->file, r->startLine, "piece %s: %s has %d keys, only the first 24 play", p->name, BONE_NAMES[b], c);
    }
    int i = emote_piece_find(p->name);
    if (i >= 0) free(g_piece[i].keys);
    else {
        grow((void **)&g_piece, &g_cappiece, g_npiece + 1, sizeof *g_piece);
        if (g_npiece >= g_cappiece) { free(p->keys); return; }
        i = g_npiece++;
    }
    g_piece[i] = *p;
}

static void end_behaviour(Reader *r)
{
    EmoteBehaviour *b = &r->beh;
    if (!b->lineCount || taken_by_other(r, b->name, 2)) {
        if (!b->lineCount) msg(r->file, r->startLine, "behaviour %s has no commands", b->name);
        for (int k = 0; k < b->lineCount; k++) free(b->lines[k]);
        free(b->lines);
        return;
    }
    int i = emote_behaviour_find(b->name);
    if (i >= 0) {
        for (int k = 0; k < g_beh[i].lineCount; k++) free(g_beh[i].lines[k]);
        free(g_beh[i].lines);
    } else {
        grow((void **)&g_beh, &g_capbeh, g_nbeh + 1, sizeof *g_beh);
        if (g_nbeh >= g_capbeh) return;
        i = g_nbeh++;
    }
    g_beh[i] = *b;
}

static void begin_block(Reader *r, int kind, char *rest)
{
    char *w[12];
    int n = split_words(rest, w, 12);
    r->kind = kind;
    r->startLine = r->line;
    memset(&r->piece, 0, sizeof r->piece);
    memset(&r->beh, 0, sizeof r->beh);
    r->capkeys = 0;
    char name[64] = "";
    if (n) snprintf(name, sizeof name, "%s", w[0]);
    lower(name);
    if (!name_ok(name)) {
        msg(r->file, r->line, "\"%s\" can't be a name: lower case letters, digits and _", name);
        snprintf(name, sizeof name, "unnamed_%d", r->line);
    }
    if (kind == 1) {
        EmotePiece *p = &r->piece;
        snprintf(p->name, sizeof p->name, "%s", name);
        snprintf(p->source, sizeof p->source, "%s", r->src);
        p->mode = EM_ONCE;
        p->face = -1;
        p->fade = 0.25f;
        for (int i = 1; i < n; i++) {
            char *t = w[i];
            lower(t);
            int m = mode_of(t);
            if (m >= 0 && m != EM_STOP) { p->mode = (EmoteMode)m; continue; }
            if (!strcmp(t, "add")) { p->additive = true; continue; }
            if (!strncmp(t, "walk=", 5)) { snprintf(p->walk, sizeof p->walk, "%s", t + 5); p->additive = true; continue; }
            if (!strncmp(t, "length=", 7)) { p->length = (float)atof(t + 7); continue; }
            if (!strncmp(t, "fade=", 5)) { p->fade = (float)atof(t + 5); continue; }
            if (!strncmp(t, "face=", 5)) {
                p->face = find_in(emote_expr_name, 0, t + 5);
                if (p->face < 0) msg(r->file, r->line, "no face called \"%s\"", t + 5);
                continue;
            }
            msg(r->file, r->line, "don't know \"%s\"", t);
        }
    } else {
        snprintf(r->beh.name, sizeof r->beh.name, "%s", name);
        snprintf(r->beh.source, sizeof r->beh.source, "%s", r->src);
        if (n > 1) msg(r->file, r->line, "a behaviour line is just: behaviour <name>");
    }
}

bool emote_vocab_load_text(const char *text, const char *source, const char *fileName)
{
    Reader r;
    memset(&r, 0, sizeof r);
    r.file = fileName ? fileName : source;
    r.source = source;
    r.src = intern_source(source ? source : "mod");
    const char *s = text;
    while (s && *s) {
        const char *e = strchr(s, '\n');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        char buf[2048];
        if (len >= sizeof buf) len = sizeof buf - 1;
        memcpy(buf, s, len);
        buf[len] = 0;
        r.line++;
        strip_comment(buf);
        char *l = trim(buf);
        if (*l) {
            char *rest = l;
            while (*rest && *rest != ' ' && *rest != '\t') rest++;
            char kw[32];
            snprintf(kw, sizeof kw, "%.*s", (int)(rest - l), l);
            lower(kw);
            rest = trim(rest);
            if (r.kind && !strcmp(kw, "end")) {
                if (r.kind == 1) end_piece(&r);
                else end_behaviour(&r);
                r.kind = 0;
            } else if (r.kind == 1) {
                read_piece_line(&r, l);
            } else if (r.kind == 2) {
                EmoteBehaviour *b = &r.beh;
                char **nl = realloc(b->lines, (size_t)(b->lineCount + 1) * sizeof *nl);
                if (nl) {
                    b->lines = nl;
                    char *c = dupstr(l);
                    if (c) lower(c);
                    b->lines[b->lineCount++] = c;
                }
            } else if (!strcmp(kw, "define")) read_define(&r, rest);
            else if (!strcmp(kw, "phrase")) read_phrase(&r, rest);
            else if (!strcmp(kw, "manner")) {
                int before = r.npat;
                read_phrase(&r, rest);
                if (r.npat > before) r.pat[r.npat - 1].flags |= LX_MANNER;
            }
            else if (!strcmp(kw, "piece")) begin_block(&r, 1, rest);
            else if (!strcmp(kw, "behaviour") || !strcmp(kw, "behavior")) begin_block(&r, 2, rest);
            else if (!strcmp(kw, "position")) {
                begin_block(&r, 2, rest);
                r.beh.position = true;
            }
            else msg(r.file, r.line, "don't know \"%s\" (define, phrase, manner, piece, behaviour, position)", kw);
        }
        if (!e) break;
        s = e + 1;
    }
    if (r.kind) {
        msg(r.file, r.startLine, "missing \"end\"");
        if (r.kind == 1) end_piece(&r);
        else end_behaviour(&r);
    }
    /* this file's phrases go before everything read earlier */
    if (r.npat) {
        int need = g_npat + r.npat;
        int cap = g_cappat;
        grow((void **)&g_pat, &cap, need, sizeof *g_pat);
        int cap2 = g_cappat;
        grow((void **)&g_patX, &cap2, need, sizeof *g_patX);
        g_cappat = cap < cap2 ? cap : cap2;
        if (need <= g_cappat) {
            memmove(g_pat + r.npat, g_pat, (size_t)g_npat * sizeof *g_pat);
            memmove(g_patX + r.npat, g_patX, (size_t)g_npat * sizeof *g_patX);
            memcpy(g_pat, r.pat, (size_t)r.npat * sizeof *g_pat);
            memcpy(g_patX, r.patX, (size_t)r.npat * sizeof *g_patX);
            g_npat = need;
        }
    }
    free(r.pat);
    free(r.patX);
    g_loaded = true;
    publish();
    return true;
}

bool emote_vocab_load_file(const char *path, const char *source)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return false; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    char label[200];
    snprintf(label, sizeof label, "%s/%s", source ? source : "", name);
    bool ok = emote_vocab_load_text(buf, source, label);
    free(buf);
    return ok;
}

/* ------------------------------------------------------------------ after loading */

static bool known_name(const char *w)
{
    return builtin_action(w) > 0 || emote_piece_find(w) >= 0 || emote_behaviour_find(w) >= 0;
}

static bool resolve(const char *name, EmoteAction *act, int *ext)
{
    int i = emote_piece_find(name);
    if (i >= 0) { *act = EA_PIECE; *ext = i; return true; }
    i = emote_behaviour_find(name);
    if (i >= 0) { *act = EA_BEHAVIOUR; *ext = i; return true; }
    return false;
}

void emote_vocab_finish(void)
{
    for (int i = 0; i < g_npat; i++) {
        LexPattern *p = &g_pat[i];
        PatExtra *x = &g_patX[i];
        if (x->act) {
            if (resolve(x->act, &p->action, &p->ext)) {
                if (!x->modeSet) p->mode = p->action == EA_PIECE ? g_piece[p->ext].mode : EM_ONCE;
            } else {
                p->action = EA_NONE;   /* the parser skips it */
                msg(p->source ? p->source : "?", 0, "phrase \"%s\" plays \"%s\", which isn't a piece or behaviour", p->spec, x->act);
            }
        }
        if (x->also && !resolve(x->also, &p->also, &p->alsoExt)) {
            p->also = EA_NONE;
            msg(p->source ? p->source : "?", 0, "phrase \"%s\": no piece or behaviour \"%s\"", p->spec, x->also);
        }
    }
    for (int i = 0; i < g_nbeh; i++) {
        const EmoteBehaviour *b = &g_beh[i];
        for (int k = 0; k < b->lineCount; k++) {
            char w[64];
            const char *l = b->lines[k];
            while (*l == '&' || *l == ' ') l++;
            if (l[0] == '@' && l[1] == ':') {   /* done by the one it's aimed at */
                l += 2;
                while (*l == ' ') l++;
            }
            snprintf(w, sizeof w, "%s", l);
            char *sp = strpbrk(w, " \t");
            if (sp) *sp = 0;
            if (!known_name(w)) msg(b->source, 0, "behaviour %s: \"%s\" isn't an action, piece or behaviour", b->name, w);
        }
    }
    publish();
}

bool emote_vocab_load_base(void)
{
    char path[1200];
    const char *tries[] = { "%sdata/emote/base.emote", "%s../data/emote/base.emote" };
    const char *roots[2] = { g_root, "" };
    for (int ri = 0; ri < 2; ri++) {
        if (ri == 0 && !g_root[0]) continue;
        for (int t = 0; t < 2; t++) {
            snprintf(path, sizeof path, tries[t], roots[ri]);
            FILE *f = fopen(path, "rb");
            if (!f) continue;
            fclose(f);
            snprintf(g_basePath, sizeof g_basePath, "%s", path);
            return emote_vocab_load_file(path, "base");
        }
    }
#ifdef BONNETEER_DATA_DIR
    /* the bonneteer checkout this was built from (a game built against it) */
    snprintf(path, sizeof path, "%semote/base.emote", BONNETEER_DATA_DIR);
    FILE *bf = fopen(path, "rb");
    if (bf) {
        fclose(bf);
        snprintf(g_basePath, sizeof g_basePath, "%s", path);
        return emote_vocab_load_file(path, "base");
    }
#endif
    msg("base", 0, "can't find data/emote/base.emote (looked next to %s and the working folder)", g_root[0] ? g_root : "the program");
    return false;
}

bool emote_vocab_ensure(void)
{
    if (g_loaded || g_tried) return g_loaded;
    g_tried = true;
    bool ok = emote_vocab_load_base();
    emote_vocab_finish();
    return ok;
}
