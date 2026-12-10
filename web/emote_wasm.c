/* emote_wasm.c - the parser for the browser (web/build.sh compiles it with Emscripten).
 *
 * data/ and mods/ are embedded in the module's virtual file system, so the vocabulary loads the
 * same way it does on disk. Every call returns JSON in a buffer that stays valid until the next
 * call. A conversation is parsed whole each time (it's cheap), so the page holds no C state but
 * the vocabulary.
 *
 *   ew_init()                        loads data/ and mods/; returns {"phrases":..,"messages":".."}
 *   ew_set_extra(text)               an extra .emote file typed into the page (a playground mod),
 *                                    loaded after the mods; "" to drop it. Returns the same report
 *   ew_parse(cast, props, conv)      cast: "You player they; Mira she aliases=the elf";
 *                                    props: lines of examples/props.txt;
 *                                    conv: messages separated by a line "---", each one
 *                                    "Speaker: text" (or "narrator: text"; '_' for a space in a name).
 *                                    Returns [{"speaker":..,"text":..,"script":{...}}, ...]
 *   ew_vocab()                       the vocabulary's names, for the page's reference panel
 */
#include "emote/emote.h"
#include "emote/emote_corpus.h"
#include "emote/emote_json.h"
#include "emote/emote_mods.h"
#include "emote/emote_vocab.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define EXPORT EMSCRIPTEN_KEEPALIVE
#define EW_ROOT "/"   /* data/ and mods/ are embedded at the root of the virtual file system */
#else
#define EXPORT
#define EW_ROOT ""    /* natively (web/webhost.c): the working folder */
#endif

typedef struct Buf { char *p; int len, cap; } Buf;
static Buf g_out;
static char *g_extra;

static void reserve(Buf *b, int more)
{
    if (b->len + more + 1 <= b->cap) return;
    while (b->len + more + 1 > b->cap) b->cap = b->cap ? b->cap * 2 : 65536;
    b->p = realloc(b->p, (size_t)b->cap);
}

static void put(Buf *b, const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    reserve(b, n);
    vsnprintf(b->p + b->len, (size_t)(b->cap - b->len), fmt, ap2);
    va_end(ap2);
    b->len += n;
}

static void put_str(Buf *b, const char *s, int len)
{
    put(b, "\"");
    for (int i = 0; i < len && s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') put(b, "\\%c", c);
        else if (c == '\n') put(b, "\\n");
        else if (c == '\r') put(b, "\\r");
        else if (c == '\t') put(b, "\\t");
        else if (c < 0x20) put(b, "\\u%04x", c);
        else put(b, "%c", c);
    }
    put(b, "\"");
}

static void begin(void)
{
    g_out.len = 0;
    reserve(&g_out, 0);
    g_out.p[0] = 0;
}

static void load_one(const char *path, const char *mod, void *user)
{
    (void)user;
    emote_vocab_load_file(path, mod);
}

static const char *report(void)
{
    begin();
    put(&g_out, "{\"phrases\":%d,\"pieces\":%d,\"behaviours\":%d,\"playground\":%d,\"messages\":", emote_phrase_count(NULL),
        emote_piece_count(), emote_behaviour_count(), emote_phrase_count("playground"));
    const char *m = emote_vocab_messages();
    put_str(&g_out, m, (int)strlen(m));
    put(&g_out, "}");
    return g_out.p;
}

static void reload(void)
{
    emote_vocab_clear();
    emote_vocab_set_root(EW_ROOT);
    emote_vocab_load_base();
    emote_mods_for_each(EW_ROOT "mods", ".emote", load_one, NULL, NULL, 0);
    if (g_extra && g_extra[0]) emote_vocab_load_text(g_extra, "playground", "playground.emote");
    emote_vocab_finish();
}

EXPORT const char *ew_init(void)
{
    reload();
    return report();
}

EXPORT const char *ew_set_extra(const char *text)
{
    free(g_extra);
    size_t n = strlen(text ? text : "");
    g_extra = malloc(n + 1);
    memcpy(g_extra, text ? text : "", n + 1);
    reload();
    return report();
}

/* "Mira: text" -> "Mira"; anything else is the narrator's */
static const char *split_speaker(const char *msg, char *speaker, int size)
{
    const char *colon = strchr(msg, ':');
    const char *nl = strchr(msg, '\n');
    if (colon && (!nl || colon < nl) && colon > msg && colon - msg < size) {
        bool name = true;
        for (const char *p = msg; p < colon; p++) name &= *p != '"' && *p != '*' && *p != ' ';
        if (name) {
            snprintf(speaker, (size_t)size, "%.*s", (int)(colon - msg), msg);
            for (char *q = speaker; *q; q++)
                if (*q == '_') *q = ' ';   /* "Ada_Lovelace:" is Ada Lovelace speaking */
            const char *t = colon + 1;
            while (*t == ' ') t++;
            return t;
        }
    }
    snprintf(speaker, (size_t)size, "narrator");
    return msg;
}

EXPORT const char *ew_parse(const char *castSpec, const char *props, const char *conv)
{
    static EmoteCast cast;
    emote_cast_init(&cast);
    emote_cast_from_spec(&cast, castSpec && castSpec[0] ? castSpec : EMOTE_DEFAULT_CAST);
    if (props) emote_cast_add_props_text(&cast, props);

    static EmoteContext ctx;
    emote_context_init(&ctx);
    static EmoteScript s;
    static char json[1 << 17];
    size_t n = strlen(conv ? conv : "");
    char *copy = malloc(n + 1);
    memcpy(copy, conv ? conv : "", n + 1);

    begin();
    put(&g_out, "[");
    int count = 0;
    for (char *m = copy; m && *m;) {
        char *sep = strstr(m, "\n---");
        if (sep) *sep = 0;
        while (*m == '\n' || *m == '\r' || *m == ' ') m++;
        if (*m) {
            char speaker[EMOTE_NAME_LEN];
            const char *text = split_speaker(m, speaker, sizeof speaker);
            emote_cast_set_speaker(&cast, speaker);
            emote_parse_in(text, &cast, &ctx, &s);
            emote_script_json(&s, &cast, json, sizeof json);
            put(&g_out, "%s{\"speaker\":", count ? "," : "");
            put_str(&g_out, speaker, (int)strlen(speaker));
            put(&g_out, ",\"text\":");
            put_str(&g_out, text, (int)strlen(text));
            put(&g_out, ",\"script\":%s}", json);
            count++;
        }
        if (!sep) break;
        m = strchr(sep + 1, '\n');
    }
    put(&g_out, "]");
    free(copy);
    return g_out.p;
}

static void put_list(const char *key, const char *(*name)(int), int from, bool first)
{
    put(&g_out, "%s\"%s\":[", first ? "" : ",", key);
    for (int i = from; name(i); i++) put(&g_out, "%s\"%s\"", i > from ? "," : "", name(i));
    put(&g_out, "]");
}

EXPORT const char *ew_vocab(void)
{
    begin();
    put(&g_out, "{\"actions\":[");
    bool first = true;
    for (int a = 1; a < EA_PIECE; a++) {
        if (a == EA_TEMPO || a == EA_SEX) continue;
        put(&g_out, "%s\"%s\"", first ? "" : ",", emote_action_name(a));
        first = false;
    }
    put(&g_out, "]");
    put_list("expressions", emote_expr_name, 0, false);
    put_list("arms", emote_arms_name, 0, false);
    put_list("parts", emote_part_name, 1, false);
    put(&g_out, ",\"pieces\":[");
    for (int i = 0; i < emote_piece_count(); i++) put(&g_out, "%s\"%s\"", i ? "," : "", emote_piece_get(i)->name);
    put(&g_out, "],\"behaviours\":[");
    for (int i = 0; i < emote_behaviour_count(); i++) put(&g_out, "%s\"%s\"", i ? "," : "", emote_behaviour_get(i)->name);
    put(&g_out, "]}");
    return g_out.p;
}
