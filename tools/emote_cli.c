/* emote_cli.c - the parser from the command line, for scripts, other languages and quick checks.
 *
 *   emote_cli parse [options] [TEXT]     parses TEXT (or stdin) and prints the commands
 *       --cast SPEC        the people: "You player they; William he; Mira she aliases=the elf|warden"
 *       --speaker NAME     who wrote it (an actor, or "narrator": the default)
 *       --props FILE       the scene's props (default examples/props.txt, if it's there)
 *       --root DIR         where data/ and mods/ are (default: the working folder)
 *       --no-mods          the base vocabulary only
 *       --json             JSON (emote_json.h) instead of the text form
 *       --clauses          also show how each clause was read
 *       --chunks           each clause's chunks and the phrases matched in it, to stderr
 *       --conv             stdin is a conversation: messages separated by a line "---", each one
 *                          starting "Name:" (or "narrator:"); each is read with the ones before it
 *
 *   emote_cli prompt write [--speaker NAME] [--situation N] [--scene TEXT]
 *                                        the prompt that asks a model for a roleplay reply, as JSON
 *                                        {"system": ..., "user": ...} (for tools/harvest.py)
 *   emote_cli prompt translate [--speaker NAME] TEXT
 *                                        the prompt that asks a model to write the commands itself
 *   emote_cli situations                 how many stock situations there are
 *   emote_cli vocab                      every action, expression, arm pose, piece and behaviour
 *
 * --cast, --props, --root and --no-mods work for every command.
 */
#include "emote/emote.h"
#include "emote/emote_corpus.h"
#include "emote/emote_json.h"
#include "emote/emote_mods.h"
#include "emote/emote_prompt.h"
#include "emote/emote_vocab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern bool emote_debug_chunks;

static char *read_stdin(void)
{
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    for (;;) {
        if (n + 1024 > cap) buf = realloc(buf, cap *= 2);
        size_t got = fread(buf + n, 1, cap - n - 1, stdin);
        if (!got) break;
        n += got;
    }
    buf[n] = 0;
    return buf;
}

static void json_str(const char *s)
{
    putchar('"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') printf("\\%c", c);
        else if (c == '\n') printf("\\n");
        else if (c == '\r') printf("\\r");
        else if (c == '\t') printf("\\t");
        else if (c < 0x20) printf("\\u%04x", c);
        else putchar(c);
    }
    putchar('"');
}

static void print_script(const EmoteScript *s, const EmoteCast *cast, const char *text, bool json, bool clauses)
{
    static char buf[1 << 18];
    if (json) {
        emote_script_json(s, cast, buf, sizeof buf);
        printf("%s\n", buf);
        return;
    }
    emote_format(s, cast, buf, sizeof buf);
    printf("%s", buf);
    if (!clauses) return;
    for (int i = 0; i < s->clauseCount; i++) {
        const EmoteClause *cl = &s->clauses[i];
        printf("   %-8s %.*s", cl->said ? "says" : emote_clause_status_name(cl->status), cl->len, text + cl->start);
        if (cl->pattern >= 0) printf("   <- %.60s", emote_pattern_spec(cl->pattern));
        printf("\n");
    }
}

/* "Mira: text" -> speaker Mira; returns where the text starts */
static const char *split_speaker(const char *msg, char *speaker, int size)
{
    const char *colon = strchr(msg, ':');
    const char *nl = strchr(msg, '\n');
    if (colon && (!nl || colon < nl) && colon - msg < size) {
        int len = (int)(colon - msg);
        bool name = len > 0;   /* a name: no quotes, asterisks or more than one space in it */
        int spaces = 0;
        for (int i = 0; i < len; i++) {
            name &= msg[i] != '"' && msg[i] != '*';
            spaces += msg[i] == ' ';
        }
        name &= spaces <= 1;
        if (name) {
            snprintf(speaker, (size_t)size, "%.*s", len, msg);
            const char *t = colon + 1;
            while (*t == ' ' || *t == '\n' || *t == '\r') t++;
            return t;
        }
    }
    snprintf(speaker, (size_t)size, "narrator");
    return msg;
}

static int conversation(EmoteCast *cast, const char *all, bool json, bool clauses)
{
    EmoteContext ctx;
    emote_context_init(&ctx);
    char *copy = malloc(strlen(all) + 1);
    strcpy(copy, all);
    int n = 0;
    if (json) printf("[");
    for (char *m = copy; m && *m;) {
        char *sep = strstr(m, "\n---");
        if (sep) *sep = 0;
        while (*m == '\n' || *m == '\r' || *m == ' ') m++;
        if (*m) {
            char speaker[EMOTE_NAME_LEN];
            const char *text = split_speaker(m, speaker, sizeof speaker);
            emote_cast_set_speaker(cast, speaker);
            static EmoteScript s;
            emote_parse_in(text, cast, &ctx, &s);
            if (json) {
                printf("%s{\"speaker\":", n ? "," : "");
                json_str(speaker);
                printf(",\"script\":");
                print_script(&s, cast, text, true, false);
                printf("}");
            } else {
                printf("== %s: %s\n", speaker, text);
                print_script(&s, cast, text, false, clauses);
            }
            n++;
        }
        if (!sep) break;
        m = strchr(sep + 1, '\n');
    }
    if (json) printf("]\n");
    free(copy);
    return 0;
}

static void vocab(void)
{
    printf("actions:");
    for (int a = 1; a < EA_PIECE; a++)
        if (a != EA_TEMPO && a != EA_SEX) printf(" %s", emote_action_name(a));
    printf("\nexpressions:");
    for (int e = 0; emote_expr_name(e); e++) printf(" %s", emote_expr_name(e));
    printf("\narm poses:");
    for (int a = 0; emote_arms_name(a); a++) printf(" %s", emote_arms_name(a));
    printf("\nbody parts:");
    for (int p = 1; emote_part_name(p); p++) printf(" %s", emote_part_name(p));
    printf("\npieces (%d):", emote_piece_count());
    for (int i = 0; i < emote_piece_count(); i++) printf(" %s", emote_piece_get(i)->name);
    printf("\nbehaviours (%d):", emote_behaviour_count());
    for (int i = 0; i < emote_behaviour_count(); i++)
        printf(" %s%s", emote_behaviour_get(i)->name, emote_behaviour_get(i)->position ? "(position)" : "");
    printf("\nphrases: %d\n", emote_phrase_count(NULL));
}

static void usage(void)
{
    fprintf(stderr, "usage: emote_cli parse|prompt|situations|vocab [options]  (see tools/emote_cli.c)\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) { usage(); return 2; }
    const char *cmd = argv[1], *sub = NULL;
    const char *castSpec = EMOTE_DEFAULT_CAST, *speaker = "narrator", *propsFile = NULL, *root = NULL, *text = NULL;
    const char *scene = NULL;
    int situation = 0;
    bool json = false, clauses = false, mods = true, conv = false;
    int i = 2;
    if (!strcmp(cmd, "prompt") && argc > 2) sub = argv[i++];
    for (; i < argc; i++) {
        const char *a = argv[i];
        bool more = i + 1 < argc;
        if (!strcmp(a, "--cast") && more) castSpec = argv[++i];
        else if (!strcmp(a, "--speaker") && more) speaker = argv[++i];
        else if (!strcmp(a, "--props") && more) propsFile = argv[++i];
        else if (!strcmp(a, "--root") && more) root = argv[++i];
        else if (!strcmp(a, "--scene") && more) scene = argv[++i];
        else if (!strcmp(a, "--situation") && more) situation = atoi(argv[++i]);
        else if (!strcmp(a, "--no-mods")) mods = false;
        else if (!strcmp(a, "--json")) json = true;
        else if (!strcmp(a, "--clauses")) clauses = true;
        else if (!strcmp(a, "--chunks")) emote_debug_chunks = true;   /* each clause's chunks and matches, to stderr */
        else if (!strcmp(a, "--conv")) conv = true;
        else if (a[0] == '-' && a[1] == '-') { fprintf(stderr, "unknown option %s\n", a); return 2; }
        else text = a;
    }

    if (!emote_mods_reload(root, mods, NULL)) {
        fprintf(stderr, "can't find data/emote/base.emote (run from the repository root, or pass --root DIR)\n");
        return 1;
    }
    if (emote_vocab_messages()[0]) fprintf(stderr, "vocabulary:\n%s", emote_vocab_messages());

    EmoteCast cast;
    emote_cast_init(&cast);
    emote_cast_from_spec(&cast, castSpec);
    char *props = emote_read_file(propsFile ? propsFile : "examples/props.txt");
    if (props) emote_cast_add_props_text(&cast, props);
    else if (propsFile) { fprintf(stderr, "can't read %s\n", propsFile); return 1; }
    free(props);
    emote_cast_set_speaker(&cast, speaker);

    if (!strcmp(cmd, "vocab")) { vocab(); return 0; }
    if (!strcmp(cmd, "situations")) { printf("%d\n", emote_prompt_situation_count()); return 0; }

    if (!strcmp(cmd, "prompt")) {
        static char sys[16384], user[8192];
        if (sub && !strcmp(sub, "write")) {
            const char *sc = scene ? scene
                                   : "The room: a stone chamber with a crate, a small box, a barrel, a bench, a stool, a table with a "
                                     "mug and a bottle on it, a treasure chest, a stone pillar, a skull on the floor, and a door in the "
                                     "back wall.";
            int n = emote_prompt_situation_count();
            emote_prompt_write_system(&cast, cast.speaker, sc, sys, sizeof sys);
            emote_prompt_write_user(&cast, cast.speaker, emote_prompt_situation(((situation % n) + n) % n), user, sizeof user);
        } else if (sub && !strcmp(sub, "translate")) {
            char *t = text ? NULL : read_stdin();
            emote_prompt_translate_system(&cast, sys, sizeof sys);
            emote_prompt_translate_user(&cast, text ? text : t, user, sizeof user);
            free(t);
        } else {
            usage();
            return 2;
        }
        printf("{\"system\":");
        json_str(sys);
        printf(",\"user\":");
        json_str(user);
        printf("}\n");
        return 0;
    }

    if (!strcmp(cmd, "parse")) {
        char *t = text ? NULL : read_stdin();
        int rc = 0;
        if (conv) {
            rc = conversation(&cast, text ? text : t, json, clauses);
        } else {
            static EmoteScript s;
            emote_parse(text ? text : t, &cast, &s);
            print_script(&s, &cast, text ? text : t, json, clauses);
        }
        free(t);
        return rc;
    }

    usage();
    return 2;
}
