/* emote_test.c - the emote parser against hand-written cases and recorded LLM output.
 *
 *   emote_test                 checks tests/emote_cases.txt (hand-written) and tests/emote_golden.txt
 *                              (snapshots of the recorded corpus); prints what changed
 *                              and the trees of clauses in tests/tree_cases.txt
 *   emote_test --tree --text "..."
 *                              prints the text's clauses as a tree: how each hangs from the one above,
 *                              what became of it and the step it plays in
 *   emote_test --update        rewrites emote_golden.txt from tests/emote_corpus.txt, keeping a
 *                              note of how many snapshots changed
 *   emote_test --coverage      lists the corpus clauses the parser didn't understand, most common
 *                              first words first
 *   emote_test --logs DIR      the same for recorded conversations (the .txt files in DIR: a header
 *                              listing the cast, then NARRATOR: / YOU: messages; see read_log): the cast comes from each file's
 *                              header, every NARRATOR and YOU message is a text. --show prints how
 *                              each one was read instead
 *   emote_test --sentences F   the same for tagged sentences (narrator|player, a tab, the text),
 *                              each read on its own with a cast made from the names in it
 *                              (--list prints every clause not understood: ? unknown, - about
 *                              something else; --player he|she: the player's pronouns, they by default)
 *   emote_test --text "..."    parses one text and prints it (--speaker Mira, --cast "...",
 *                              --mods: with the mods in mods/ loaded too)
 *   emote_test --coverage --corpus FILE
 *                              coverage of another corpus (e.g. replies harvested from one model
 *                              by tools/harvest.py)
 *   emote_test --phrases       how many of the vocabulary's phrases the test files reach (--list:
 *                              the ones they don't)
 *   emote_test --every-phrase  makes up a sentence for every phrase of the vocabulary and checks that
 *                              it's read as that phrase: one that nothing is read as is dead, an
 *                              earlier one takes it all (--show prints the sentences; those it
 *                              can't make up are in tests/phrase_cases.txt)
 *   --trace-matches            with any of these: also prints every phrase acted on, one line each,
 *                              MATCH <tab> phrase index <tab> the word each choice in it matched,
 *                              joined by + <tab> the clause (tools/lint_pairs.py reads them)
 *   emote_test --score-llm FILE
 *                              scores a model's translations instead of the parser: FILE has the
 *                              key cases' ids, each with the commands the model wrote as @expect
 *                              (tools/llm_baseline.py makes it). Same checks, same score
 *
 * After the base cases it loads mods/ (the example mod) and checks tests/emote_mod_cases.txt.
 *
 * Run from the repository root (or pass --dir path/to/tests). The scene's props come from
 * examples/props.txt (--props FILE for another list).
 */
#include "emote/emote.h"
#include "emote/emote_corpus.h"
#include "emote/emote_lexicon.h"
#include "emote/emote_mods.h"
#include "emote/emote_vocab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#define strtok_r strtok_s
#endif

static char g_dir[512] = "tests";
static char *g_props;   /* examples/props.txt */
static char *g_llm;     /* --score-llm: a model's commands per case id */
extern bool emote_debug_chunks;

static void build_cast(EmoteCast *cast, const EmoteCase *c)
{
    emote_cast_init(cast);
    emote_cast_from_spec(cast, c->cast);
    if (g_props) emote_cast_add_props_text(cast, g_props);
    emote_cast_set_speaker(cast, c->speaker);
}

/* Parses a case, with what the messages before it in its conversation (@conv) left; the same
 * case parsed again (to print it after a failure) gets the same context. */
static void parse_case(const EmoteCase *c, const EmoteCast *cast, EmoteScript *s)
{
    static EmoteContext cur, before;
    static char conv[96], last[96];
    if (!c->conv[0]) {
        emote_parse(c->text, cast, s);
        return;
    }
    if (strcmp(conv, c->conv)) {
        snprintf(conv, sizeof conv, "%s", c->conv);
        emote_context_init(&cur);
        last[0] = 0;
    }
    if (strcmp(last, c->id)) {
        before = cur;
        snprintf(last, sizeof last, "%s", c->id);
    }
    cur = before;
    emote_parse_in(c->text, cast, &cur, s);
}

static const char *status_name(EmoteClauseStatus s)
{
    switch (s) {
    case ECS_SPEECH: return "speech";
    case ECS_MATCHED: return "ok";
    case ECS_NO_ACTOR: return "no actor";
    case ECS_NEGATED: return "negated";
    case ECS_UNREAL: return "unreal";
    default: return "UNKNOWN";
    }
}

static void print_parse(const EmoteCase *c, bool clauses)
{
    EmoteCast cast;
    build_cast(&cast, c);
    static EmoteScript s;
    parse_case(c, &cast, &s);
    static char buf[16384];
    emote_format(&s, &cast, buf, sizeof buf);
    printf("%s", buf);
    if (clauses) {
        for (int i = 0; i < s.clauseCount; i++) {
            const EmoteClause *cl = &s.clauses[i];
            if (cl->said)   /* the words: said before group N (by whom) */
                printf("   %-8s >%d %.*s   (%s)", "says", cl->group + 1, cl->len, c->text + cl->start,
                       cl->actor >= 0 ? cast.actors[cl->actor].name : "?");
            else
                printf("   %-8s [%d] %.*s", status_name(cl->status), cl->group + 1, cl->len, c->text + cl->start);
            if (cl->pattern >= 0) printf("   <- %.60s", emote_pattern_spec(cl->pattern));
            printf("\n");
        }
        for (int g = 0; g < s.groups; g++)
            if (s.delay[g] > 0) printf("   group %d waits %.2fs\n", g + 1, s.delay[g]);
        for (int i = 0; i < s.narrCount; i++) {   /* the descriptions, as they're told */
            const EmoteNarration *nr = &s.narr[i];
            if (nr->with) printf("   tells    [%d-%d] ", nr->group + 1, nr->lastGroup + 1);
            else printf("   tells    >%d    ", nr->group + 1);
            printf("%.*s   (%s)\n", nr->len, c->text + nr->start, nr->actor >= 0 ? cast.actors[nr->actor].name : "scene");
        }
    }
}

/* The clauses as the tree they make, each under the one it hangs from, with how it hangs, what became
 * of it and the group it's played in. */
static int tree_from(const EmoteScript *s, const char *text, int parent, int depth, char *out, int size)
{
    int n = 0;
    for (int i = 0; i < s->clauseCount && n < size; i++) {
        const EmoteClause *cl = &s->clauses[i];
        if (cl->said || cl->parent != parent) continue;
        n += snprintf(out + n, (size_t)(size - n), "%*s%s: %.*s  (%s %d)\n", depth * 2, "", emote_link_name(cl->link), cl->len,
                      text + cl->start, status_name(cl->status), cl->group + 1);
        if (n < size) n += tree_from(s, text, i, depth + 1, out + n, size - n);
    }
    return n < size ? n : size;
}

static void print_tree(const EmoteCase *c)
{
    EmoteCast cast;
    build_cast(&cast, c);
    static EmoteScript s;
    static char buf[16384];
    parse_case(c, &cast, &s);
    buf[0] = 0;
    tree_from(&s, c->text, -1, 0, buf, sizeof buf);
    printf("%s", buf);
}

/* tests/tree_cases.txt: "> a sentence", then the tree it makes, as --tree prints it. */
static int run_trees(const char *name, int *total)
{
    char path[600];
    snprintf(path, sizeof path, "%s/%s", g_dir, name);
    char *data = emote_read_file(path);
    if (!data) { printf("can't read %s\n", path); return 1; }
    int n = 0, fails = 0;
    static char want[8192], got[16384];
    char *l = data;
    while (l && *l) {
        char *e = strchr(l, '\n');
        if (strncmp(l, "> ", 2)) {
            l = e ? e + 1 : NULL;
            continue;
        }
        EmoteCase c;
        memset(&c, 0, sizeof c);
        snprintf(c.cast, sizeof c.cast, "%s", EMOTE_DEFAULT_CAST);
        snprintf(c.speaker, sizeof c.speaker, "Mira");
        int k = e ? (int)(e - l) - 2 : (int)strlen(l) - 2;
        while (k > 0 && l[2 + k - 1] == '\r') k--;
        snprintf(c.text, sizeof c.text, "*%.*s*", k, l + 2);
        int w = 0;
        for (l = e ? e + 1 : NULL; l && *l && *l != '\n' && *l != '\r' && *l != '>'; l = e ? e + 1 : NULL) {
            e = strchr(l, '\n');
            int m = e ? (int)(e - l) : (int)strlen(l);
            while (m > 0 && l[m - 1] == '\r') m--;
            w += snprintf(want + w, sizeof want - (size_t)w, "%.*s\n", m, l);
            if (w >= (int)sizeof want - 1) break;
        }
        want[w] = 0;
        EmoteCast cast;
        build_cast(&cast, &c);
        static EmoteScript s;
        parse_case(&c, &cast, &s);
        got[0] = 0;
        tree_from(&s, c.text, -1, 0, got, sizeof got);
        n++;
        if (strcmp(want, got)) {
            fails++;
            printf("FAIL %s: %s\n  want:\n%s  got:\n%s", name, c.text, want, got);
        }
    }
    printf("%s: %d/%d pass\n", name, n - fails, n);
    free(data);
    *total += n;
    return fails;
}

static void parse_to(const EmoteCase *c, char *buf, int size)
{
    EmoteCast cast;
    build_cast(&cast, c);
    static EmoteScript s;
    parse_case(c, &cast, &s);
    emote_format(&s, &cast, buf, size);
    int l = (int)strlen(buf);
    while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == ' ')) buf[--l] = 0;
}

static void norm(char *s)
{
    /* trailing spaces and \r out of every line */
    char *w = s;
    for (char *r = s; *r; r++) {
        if (*r == '\r') continue;
        *w++ = *r;
    }
    *w = 0;
    int l = (int)strlen(s);
    while (l > 0 && (s[l - 1] == '\n' || s[l - 1] == ' ')) s[--l] = 0;
}

static int run_file(const char *name, bool required, int *total)
{
    char path[640];
    snprintf(path, sizeof path, "%s/%s", g_dir, name);
    char *data = emote_read_file(path);
    if (!data) {
        if (required) printf("can't read %s\n", path);
        return required ? 1 : 0;
    }
    const char *cur = data;
    static EmoteCase c;
    static char got[8192];
    int fails = 0, n = 0;
    while (emote_case_next(&cur, &c)) {
        if (!c.hasExpect) continue;
        n++;
        parse_to(&c, got, sizeof got);
        norm(c.expect);
        if (strcmp(got, c.expect) != 0) {
            fails++;
            printf("FAIL %s: %s\n  text: %s\n  want:\n", name, c.id, c.text);
            for (char *l = strtok(c.expect, "\n"); l; l = strtok(NULL, "\n")) printf("    %s\n", l);
            printf("  got:\n");
            char tmp[8192];
            snprintf(tmp, sizeof tmp, "%s", got);
            for (char *l = strtok(tmp, "\n"); l; l = strtok(NULL, "\n")) printf("    %s\n", l);
        }
    }
    printf("%s: %d/%d pass\n", name, n - fails, n);
    *total += n;
    free(data);
    return fails;
}

/* What a model wrote for this case (--score-llm), read and printed the way the parser's own
 * output is; nothing if it has no answer for it. */
static void llm_to(const EmoteCase *c, char *buf, int size)
{
    buf[0] = 0;
    const char *cur = g_llm;
    static EmoteCase m;
    while (emote_case_next(&cur, &m)) {
        if (strcmp(m.id, c->id) || !m.hasExpect) continue;
        EmoteCast cast;
        build_cast(&cast, c);
        static EmoteScript s;
        emote_parse_commands(m.expect, &cast, &s);
        emote_format(&s, &cast, buf, size);
        int l = (int)strlen(buf);
        while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == ' ')) buf[--l] = 0;
        return;
    }
}

/* Does one line of emote_format() output ("[2] Mira kneel t=William rel=front hold") have what a
 * @key line asks for ("Mira kneel t=William")? */
static bool key_matches(const char *want, const char *line)
{
    char w[256], l[512];
    snprintf(w, sizeof w, "%s", want);
    snprintf(l, sizeof l, "%s", line);
    char *lt[32], *save = NULL;
    int nl = 0;
    char *p = l;
    if (*p == '[' && strchr(p, ']')) p = strchr(p, ']') + 1;
    for (char *t = strtok_r(p, " ", &save); t && nl < 32; t = strtok_r(NULL, " ", &save)) lt[nl++] = t;
    int k = 0;
    for (char *t = strtok_r(w, " ", &save); t; t = strtok_r(NULL, " ", &save), k++) {
        if (k < 2) {   /* the actor, then the action */
            if (k >= nl || strcmp(lt[k], t)) return false;
            continue;
        }
        bool found = false;
        size_t n = strlen(t);
        for (int i = 2; i < nl && !found; i++)
            found = !strcmp(lt[i], t) || (!strncmp(t, "t=", 2) && !strchr(t, '.') && !strncmp(lt[i], t, n) && lt[i][n] == '.');
        if (!found) return false;
    }
    return true;
}

/* Does any line of the output have it? "Mira" alone: anything by Mira; "anything": any line. */
static bool key_found(const char *want, const char *got)
{
    char lines[8192], *save = NULL;
    snprintf(lines, sizeof lines, "%s", got);
    for (char *l = strtok_r(lines, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        if (!strcmp(want, "anything")) return true;
        if (!strchr(want, ' ')) {
            const char *a = l[0] == '[' && strchr(l, ']') ? strchr(l, ']') + 2 : l;
            size_t n = strlen(want);
            if (!strncmp(a, want, n) && a[n] == ' ') return true;
        } else if (key_matches(want, l)) return true;
    }
    return false;
}

/* The key clauses: a score, the share of @key checks that hold, failing only below the floor the
 * file sets ("# floor: 80"), so fixes raise it and a regression shows. An optional file that isn't
 * there (emote_key_cases_nsfw.txt, kept out of the repository) is skipped. */
static int score_file(const char *name, bool optional)
{
    char path[640];
    snprintf(path, sizeof path, "%s/%s", g_dir, name);
    char *data = emote_read_file(path);
    if (!data) {
        if (optional) return 0;
        printf("can't read %s\n", path);
        return 1;
    }
    int floor = 0;
    const char *f = strstr(data, "# floor:");
    if (f) floor = atoi(f + 8);
    const char *cur = data;
    static EmoteCase c;
    static char got[8192];
    int checks = 0, held = 0, cases = 0;
    while (emote_case_next(&cur, &c)) {
        if (!c.hasKey) continue;
        cases++;
        if (g_llm) llm_to(&c, got, sizeof got);
        else parse_to(&c, got, sizeof got);
        char keys[2048], *save = NULL;
        snprintf(keys, sizeof keys, "%s", c.key);
        bool printed = false;
        for (char *k = strtok_r(keys, "\n", &save); k; k = strtok_r(NULL, "\n", &save)) {
            bool must = k[0] == '+';
            const char *want = k + 1;
            while (*want == ' ') want++;
            checks++;
            if (key_found(want, got) == must) {
                held++;
                continue;
            }
            if (!printed) {
                printf("MISS %s: %s\n  text: %s\n  got:\n", name, c.id, c.text);
                char tmp[8192], *s3 = NULL;
                snprintf(tmp, sizeof tmp, "%s", got);
                for (char *l = strtok_r(tmp, "\n", &s3); l; l = strtok_r(NULL, "\n", &s3)) printf("    %s\n", l);
                printed = true;
            }
            printf("  missed: %s\n", k);
        }
    }
    free(data);
    int pct = checks ? held * 100 / checks : 100;
    printf("%s: %d%% of key checks hold (%d/%d in %d cases, floor %d%%)\n", name, pct, held, checks, cases, floor);
    return pct < floor ? 1 : 0;
}

static int update_golden(void)
{
    char in[640], out[640];
    snprintf(in, sizeof in, "%s/emote_corpus.txt", g_dir);
    snprintf(out, sizeof out, "%s/emote_golden.txt", g_dir);
    char *data = emote_read_file(in);
    if (!data) { printf("can't read %s\n", in); return 1; }
    char *old = emote_read_file(out);
    FILE *f = fopen(out, "wb");
    if (!f) { printf("can't write %s\n", out); free(data); return 1; }
    fprintf(f, "# Snapshots of how the parser reads every text in emote_corpus.txt. Made by\n"
               "# `emote_test --update`; review the diff before committing it.\n\n");
    const char *cur = data;
    static EmoteCase c;
    int n = 0, changed = 0;
    while (emote_case_next(&cur, &c)) {
        parse_to(&c, c.expect, sizeof c.expect);
        c.hasExpect = true;
        /* compare with the old snapshot of the same id */
        if (old) {
            const char *oc = old;
            static EmoteCase o;
            bool found = false;
            while (emote_case_next(&oc, &o)) {
                if (strcmp(o.id, c.id)) continue;
                found = true;
                norm(o.expect);
                if (strcmp(o.expect, c.expect)) changed++;
                break;
            }
            if (!found) changed++;
        }
        emote_case_write(f, &c);
        n++;
    }
    fclose(f);
    printf("wrote %d snapshots to %s (%d new or changed)\n", n, out, changed);
    free(data);
    free(old);
    return 0;
}

typedef struct Miss { char key[48]; int n; char example[200]; } Miss;

typedef struct CaseList { EmoteCase *v; int n, cap; } CaseList;

static EmoteCase *case_push(CaseList *l)
{
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->v = realloc(l->v, sizeof *l->v * (size_t)l->cap);
    }
    EmoteCase *c = &l->v[l->n++];
    memset(c, 0, sizeof *c);
    return c;
}

/* --list: print every clause that wasn't understood (or was about something else), not just counts */
static bool g_list;
static const char *g_player = "they";   /* --player: the player's pronouns in --sentences casts */

static int coverage_of(const CaseList *list)
{
    static Miss miss[2000];
    int nmiss = 0, clauses = 0, known = 0, unknown = 0, noactor = 0, neg = 0, unreal = 0, texts = 0;
    for (int ci = 0; ci < list->n; ci++) {
        const EmoteCase c = list->v[ci];
        texts++;
        EmoteCast cast;
        build_cast(&cast, &c);
        static EmoteScript s;
        parse_case(&c, &cast, &s);
        for (int i = 0; i < s.clauseCount; i++) {
            const EmoteClause *cl = &s.clauses[i];
            if (cl->status == ECS_SPEECH) continue;
            clauses++;
            if (cl->status == ECS_MATCHED) { known++; continue; }
            if (cl->status == ECS_NO_ACTOR) {
                if (g_list) printf("-\t%.*s\n", cl->len, c.text + cl->start);
                noactor++;
                continue;
            }
            if (cl->status == ECS_NEGATED) { neg++; continue; }
            if (cl->status == ECS_UNREAL) { unreal++; continue; }
            unknown++;
            if (g_list) printf("?\t%.*s\n", cl->len, c.text + cl->start);
            char ex[200];
            snprintf(ex, sizeof ex, "%.*s", cl->len < 190 ? cl->len : 190, c.text + cl->start);
            /* group by the clause's verb-ish word: skip names and pronouns crudely */
            char key[48] = "";
            char tmp[200];
            snprintf(tmp, sizeof tmp, "%s", ex);
            static const char *const skip[] = { "she", "he", "they", "i", "you", "her", "his", "their", "the", "a",
                                                "an", "my", "your", "its", "and", "then", NULL };
            for (char *w = strtok(tmp, " ,.;!?*\"'"); w; w = strtok(NULL, " ,.;!?*\"'")) {
                char lw[48];
                int k = 0;
                for (; w[k] && k < 47; k++) lw[k] = (char)(w[k] >= 'A' && w[k] <= 'Z' ? w[k] + 32 : w[k]);
                lw[k] = 0;
                bool sk = false;
                for (int q = 0; skip[q]; q++) sk |= !strcmp(lw, skip[q]);
                for (int a = 0; a < cast.actorCount; a++) {
                    char nm[EMOTE_NAME_LEN];
                    int j = 0;
                    for (; cast.actors[a].name[j] && j < EMOTE_NAME_LEN - 1; j++)
                        nm[j] = (char)(cast.actors[a].name[j] >= 'A' && cast.actors[a].name[j] <= 'Z' ? cast.actors[a].name[j] + 32 : cast.actors[a].name[j]);
                    nm[j] = 0;
                    sk |= !strcmp(lw, nm);
                }
                if (!sk) { snprintf(key, sizeof key, "%s", lw); break; }
            }
            int m = 0;
            for (; m < nmiss; m++)
                if (!strcmp(miss[m].key, key)) break;
            if (m == nmiss && nmiss < 2000) {
                snprintf(miss[nmiss].key, sizeof miss[nmiss].key, "%s", key);
                snprintf(miss[nmiss].example, sizeof miss[nmiss].example, "%s", ex);
                miss[nmiss++].n = 0;
            }
            if (m < 2000) miss[m].n++;
        }
    }
    /* most common first */
    for (int i = 1; i < nmiss; i++)
        for (int j = i; j > 0 && miss[j].n > miss[j - 1].n; j--) {
            Miss t = miss[j];
            miss[j] = miss[j - 1];
            miss[j - 1] = t;
        }
    printf("%d texts, %d action clauses: %d understood (%.0f%%), %d unknown, %d about something else, %d negated, %d not happening\n\n",
           texts, clauses, known, clauses ? 100.0 * known / clauses : 0.0, unknown, noactor, neg, unreal);
    for (int i = 0; i < nmiss; i++) printf("%4d  %-14s e.g. %s\n", miss[i].n, miss[i].key, miss[i].example);
    return 0;
}

/* --phrases: how many of the vocabulary's phrases the test files make the parser use (a phrase no
 * test reaches can break without anything noticing); --list prints the ones none reach. */
static int phrase_coverage(void)
{
    static const char *const files[] = { "emote_cases.txt", "emote_corpus.txt", "emote_key_cases.txt", "emote_key_cases_nsfw.txt" };
    int n = emote_pattern_count();
    if (n <= 0) {
        EmoteCast warm;
        emote_cast_init(&warm);
        static EmoteScript w;
        emote_parse("*waves*", &warm, &w);
        n = emote_pattern_count();
    }
    int *hits = calloc((size_t)(n > 0 ? n : 1), sizeof *hits);
    int texts = 0;
    for (size_t f = 0; f < sizeof files / sizeof files[0]; f++) {
        char path[640];
        snprintf(path, sizeof path, "%s/%s", g_dir, files[f]);
        char *data = emote_read_file(path);
        if (!data) continue;
        const char *cur = data;
        static EmoteCase c;
        while (emote_case_next(&cur, &c)) {
            EmoteCast cast;
            build_cast(&cast, &c);
            static EmoteScript s;
            parse_case(&c, &cast, &s);
            texts++;
            for (int i = 0; i < s.clauseCount; i++)
                if (s.clauses[i].pattern >= 0 && s.clauses[i].pattern < n) hits[s.clauses[i].pattern]++;
        }
        free(data);
    }
    int used = 0;
    for (int i = 0; i < n; i++) used += hits[i] > 0;
    printf("%d texts use %d of %d phrases (%.0f%%)\n", texts, used, n, n ? 100.0 * used / n : 0.0);
    if (g_list)
        for (int i = 0; i < n; i++)
            if (!hits[i]) printf("  unused: %s\n", emote_pattern_spec(i));
    free(hits);
    return 0;
}

/* ------------------------------------------------------------------ every phrase
 *
 * A phrase in the vocabulary that nothing is ever read as is a mistake: an earlier one takes
 * everything it could match, or it's written in a way no sentence comes out as. So for each one,
 * sentences are made up from the phrase itself ("lean ?back against @O": "She leans against the
 * table.") until one is read as that phrase. What can't be made up like that has a sentence of its
 * own in tests/phrase_cases.txt. */

static unsigned g_dice;

static int roll(int n)
{
    g_dice = g_dice * 1664525u + 1013904223u;
    return n > 0 ? (int)((g_dice >> 12) % (unsigned)n) : 0;
}

static void add(char *out, size_t size, const char *s)
{
    size_t n = strlen(out);
    snprintf(out + n, size - n, "%s%s", n && s[0] && out[n - 1] != ' ' && s[0] != '\'' ? " " : "", s);
}

/* "sit" -> "sits", "get_up" -> "gets up" */
static void third_person(const char *verb, char *out, size_t size)
{
    char v[80];
    snprintf(v, sizeof v, "%.79s", verb);
    char *rest = strchr(v, '_');
    if (rest) *rest++ = 0;
    size_t n = strlen(v);
    char last = n ? v[n - 1] : 0, prev = n > 1 ? v[n - 2] : 0;
    if (!strcmp(v, "have")) snprintf(out, size, "has");
    else if (!strcmp(v, "be")) snprintf(out, size, "is");
    else if (last == 'y' && !strchr("aeou", prev)) { v[n - 1] = 0; snprintf(out, size, "%sies", v); }
    else if (strchr("sxzo", last) || (last == 'h' && strchr("sc", prev))) snprintf(out, size, "%ses", v);
    else snprintf(out, size, "%ss", v);
    if (rest) { size_t k = strlen(out); snprintf(out + k, size - k, " %s", rest); }
}

static const char *pick(const char *const *list)
{
    int n = 0;
    while (list[n]) n++;
    return list[roll(n)];
}

/* one sentence that ought to be read as the phrase */
static void make_up(const char *spec, char *out, size_t size)
{
    static const char *const T[] = { "William", "him", "William's shoulder", "his chest", "the table", "the wall", "the mug", "her hip", "the floor", "his hand", "each other", NULL };
    static const char *const A[] = { "William", "him", "William", "each other", NULL };
    static const char *const P[] = { "William's shoulder", "his arm", "his chest", "her hip", "her knee", "his hand", "her chest", "his face", "her hair", "his hips", "her face", "his back", NULL };
    static const char *const Q[] = { "the shoulder", "the back", "the arm", "the hand", "the cheek", "the waist", NULL };
    static const char *const O[] = { "the table", "the wall", "the crate", "the floor", "the bench", "the door", "the mug", "it", NULL };
    static const char *const E[] = { "her hand", "her hands", "a hand", "her palm", "her fist", "her foot", "her fingers", "one hand", NULL };
    static const char *const D[] = { "up", "down", "away", "back", "forward", "to the side", "around", NULL };
    static const char *const X[] = { "up and down", "back and forth", "side to side", NULL };
    static const char *const H[] = { "the mug", "a mug", "it", "the bottle", NULL };
    static const char *const N[] = { "the ribbon", "a ribbon", "the parcel", NULL };
    static const char *const DET[] = { "her", "the", "a", "his", "her", "", "one", "William's", NULL };
    static const char *const WHO[] = { "Mira", "She", "Mira", "She", "They", NULL };
    char buf[4096], *save = NULL;
    snprintf(buf, sizeof buf, "%s", spec);
    out[0] = 0;
    bool first = true, verbed = false;
    for (char *el = strtok_r(buf, " \t", &save); el; el = strtok_r(NULL, " \t", &save)) {
        if (*el == '?') {
            el++;
            if (roll(3)) continue;
        }
        char kind = *el;
        if (kind == '#' || kind == '@') el++;
        if (kind == '@') {
            const char *const *of = *el == 'T' ? T : *el == 'A' ? A : *el == 'P' ? P : *el == 'Q' ? Q : *el == 'O' ? O : *el == 'E' ? E
                                  : *el == 'D' ? D : *el == 'X' ? X : *el == 'H' ? H : N;
            const char *w = pick(of);
            if (first && *el == 'E') w = pick((const char *const[]){ "Mira's hand", "Mira's hands", "Her fingers", "Her palm", "Her foot", "One hand", NULL });
            add(out, size, w);
            first = false;
            continue;
        }
        /* one of the alternatives */
        char *alt[256], *in = NULL;
        int n = 0;
        for (char *w = strtok_r(el, "|", &in); w && n < 256; w = strtok_r(NULL, "|", &in)) alt[n++] = w;
        if (!n) continue;
        char w[96];
        snprintf(w, sizeof w, "%s", alt[roll(n)]);
        if (kind == '#') {
            bool pronoun = !strcmp(w, "it") || !strcmp(w, "them") || !strcmp(w, "him") || !strcmp(w, "herself") || !strcmp(w, "himself") ||
                           !strcmp(w, "themselves") || !strcmp(w, "yourself") || !strcmp(w, "myself") || !strcmp(w, "itself") || !strcmp(w, "that");
            if (first) add(out, size, roll(2) ? "Mira's" : "Her");
            else if (!pronoun) add(out, size, pick(DET));
            bool plural = !pronoun && !roll(3);
            size_t k = strlen(w);
            if (plural && w[k - 1] != 's') snprintf(w + k, sizeof w - k, "s");
        } else if (!verbed) {
            if (first) add(out, size, pick(WHO));
            if (first && !roll(4)) add(out, size, roll(2) ? "looks" : "is");   /* ("angry") */
            else if (first || roll(2)) {
                char v[96];
                third_person(w, v, sizeof v);
                snprintf(w, sizeof w, "%s", v);
            }
            verbed = true;
        }
        for (char *c = w; *c; c++)
            if (*c == '_') *c = ' ';
        add(out, size, w);
        first = false;
    }
    size_t n = strlen(out);
    snprintf(out + n, size - n, ".");
}

static bool reads_as(const char *text, const char *speaker, int pattern)
{
    static EmoteCase c;
    static EmoteScript s;
    memset(&c, 0, sizeof c);
    snprintf(c.cast, sizeof c.cast, "%s", EMOTE_DEFAULT_CAST);
    snprintf(c.speaker, sizeof c.speaker, "%s", speaker);
    snprintf(c.text, sizeof c.text, "*%s*", text);
    EmoteCast cast;
    build_cast(&cast, &c);
    parse_case(&c, &cast, &s);
    for (int i = 0; i < s.clauseCount; i++)
        if (s.clauses[i].pattern == pattern) return true;
    return false;
}

/* a "manner" line ("{M_ANGRY}|angry => express angry"): each of its words, said of someone who's
 * doing something, shows on their face */
static bool shows_manner(int pattern, char *text, size_t size)
{
    char buf[4096], *save = NULL;
    snprintf(buf, sizeof buf, "%s", emote_pattern_spec(pattern));
    for (char *w = strtok_r(buf, "|", &save); w; w = strtok_r(NULL, "|", &save)) {
        snprintf(text, size, "*Mira waves, %s.*", w);
        for (char *c = text; *c; c++)
            if (*c == '_') *c = ' ';
        EmoteCast cast;
        emote_cast_init(&cast);
        emote_cast_from_spec(&cast, EMOTE_DEFAULT_CAST);
        static EmoteScript s;
        emote_parse(text, &cast, &s);
        for (int i = 0; i < s.count; i++)
            if (s.cmds[i].action == EA_EXPRESS && s.cmds[i].expr == LEX_PATTERNS[pattern].expr) return true;
    }
    return false;
}

static int every_phrase(bool show)
{
    emote_parse("*waves*", &(EmoteCast){ 0 }, &(EmoteScript){ 0 });
    int n = emote_pattern_count(), made = 0, own = 0, known = 0, bad = 0;
    char path[640];
    snprintf(path, sizeof path, "%s/phrase_cases.txt", g_dir);
    char *data = emote_read_file(path);
    char *lines[1024];
    int count = 0;
    for (char *save = NULL, *l = data ? strtok_r(data, "\r\n", &save) : NULL; l && count < 1024; l = strtok_r(NULL, "\r\n", &save))
        if (*l && *l != '#') lines[count++] = l;
    for (int i = 0; i < n; i++) {
        char text[1024];
        bool ok = false;
        g_dice = 12345u + (unsigned)i * 7919u;
        bool manner = (LEX_PATTERNS[i].flags & LX_MANNER) != 0;
        if (manner) ok = shows_manner(i, text, sizeof text);
        for (int k = 0; k < 600 && !ok && !manner; k++) {
            make_up(emote_pattern_spec(i), text, sizeof text);
            ok = reads_as(text, "Mira", i);
        }
        if (ok) { made++; if (show) printf("  %s\n      <- %s\n", text, emote_pattern_spec(i)); continue; }
        bool dead = false;
        for (int k = 0; k < count && !ok; k++) {
            if (lines[k][0] == '-') dead |= !strncmp(emote_pattern_spec(i), lines[k] + 2, strlen(lines[k] + 2));
            else ok = reads_as(lines[k], "Mira", i);
        }
        if (ok) { own++; continue; }
        if (dead) { known++; continue; }
        int line = 0;
        const char *src = emote_pattern_source(i, &line);
        printf("  nothing is read as %s:%d: %s\n", src ? src : "?", line, emote_pattern_spec(i));
        bad++;
    }
    free(data);
    printf("%s: %d of %d phrases can be reached (%d by sentences made up from them, %d by tests/phrase_cases.txt); %d known not to be, %d new\n",
           bad ? "FAILED" : "ok", made + own, n, made, own, known, bad);
    return bad ? 1 : 0;
}

static int coverage(const char *corpus)
{
    char in[640];
    if (corpus) snprintf(in, sizeof in, "%s", corpus);
    else snprintf(in, sizeof in, "%s/emote_corpus.txt", g_dir);
    char *data = emote_read_file(in);
    if (!data) { printf("can't read %s\n", in); return 1; }
    const char *cur = data;
    CaseList list = { 0 };
    static EmoteCase c;
    while (emote_case_next(&cur, &c)) *case_push(&list) = c;
    coverage_of(&list);
    free(list.v);
    free(data);
    return 0;
}

/* ------------------------------------------------------------------ recorded conversations */

/* "she/her" -> "she" (also inside "female, she/her"); "they" if it says neither */
static const char *pronoun_in(const char *s, int len)
{
    for (int i = 0; i + 4 <= len; i++) {
        if (!strncmp(s + i, "she/", 4)) return "she";
        if (!strncmp(s + i, "he/", 3) && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '(' || s[i - 1] == ',')) return "he";
    }
    return "they";
}

static void spaces_to_underscores(char *s)
{
    for (; *s; s++)
        if (*s == ' ') *s = '_';
        else if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 32);
}

/* One recorded conversation as cases: the people in its header make the cast (with their role
 * as an alias), each NARRATOR / YOU message is a text. */
static int read_log(const char *path, const char *fileName, CaseList *out)
{
    char *data = emote_read_file(path);
    if (!data) return 0;
    char cast[512];
    snprintf(cast, sizeof cast, "You player they aliases=adventurer|the_adventurer");
    int msgs = 0;
    char *save = NULL;
    char *lines[4096];
    int nl = 0;
    for (char *l = strtok_r(data, "\n", &save); l && nl < 4096; l = strtok_r(NULL, "\n", &save)) {
        int k = (int)strlen(l);
        while (k > 0 && (l[k - 1] == '\r' || l[k - 1] == ' ')) l[--k] = 0;
        lines[nl++] = l;
    }
    /* strtok dropped the blank lines; the messages are told apart by their headers, so that's fine */
    for (int i = 0; i < nl; i++) {
        const char *l = lines[i];
        if (!strncmp(l, "# The adventurer", 16)) {
            const char *colon = strstr(l, "): ");
            if (!colon) colon = strstr(l, "\"): ");
            const char *pr = pronoun_in(l, colon ? (int)(colon - l) : (int)strlen(l));
            /* the player is "they" unless the header says (the cast spec's first actor) */
            char rest[sizeof cast];
            snprintf(rest, sizeof rest, "%s", cast + strlen("You player they"));
            snprintf(cast, sizeof cast, "You player %s%.480s", pr, rest);
        } else if (!strncmp(l, "#   ", 4) && l[4] != ' ' && strchr(l, '(')) {
            const char *open = strchr(l, '('), *close = strchr(open, ')');
            if (!close) continue;
            char name[64], role[96] = "";
            snprintf(name, sizeof name, "%.*s", (int)(open - l - 5), l + 4);
            if (close[1] == ',' && close[2] == ' ') snprintf(role, sizeof role, "%.95s", close + 3);
            spaces_to_underscores(role);
            for (char *p = name; *p; p++)
                if (*p == ' ') *p = '_';
            int n = (int)strlen(cast);
            snprintf(cast + n, sizeof cast - (size_t)n, "; %s %s%s%s%s%s", name, pronoun_in(open, (int)(close - open)),
                     role[0] ? " aliases=" : "", role, role[0] ? "|the_" : "", role);
        } else if (!strcmp(l, "NARRATOR:") || !strcmp(l, "YOU:")) {
            bool narr = l[0] == 'N';
            EmoteCase *c = case_push(out);
            snprintf(c->id, sizeof c->id, "%.80s#%d", fileName, ++msgs);
            snprintf(c->conv, sizeof c->conv, "%.95s", fileName);   /* each message with the ones before */
            snprintf(c->cast, sizeof c->cast, "%s", cast);
            snprintf(c->speaker, sizeof c->speaker, "%s", narr ? "narrator" : "You");
            int n = 0;
            for (i++; i < nl; i++) {
                const char *t = lines[i];
                if (!strcmp(t, "NARRATOR:") || !strcmp(t, "YOU:") || !strncmp(t, "-- ", 3) || !strncmp(t, "(the narrator", 13) ||
                    t[0] == '#')
                    break;
                n += snprintf(c->text + n, sizeof c->text - (size_t)n, "%s%s", n ? "\n\n" : "", t);
                if (n >= (int)sizeof c->text) n = (int)sizeof c->text - 1;
            }
            i--;
            if (!c->text[0]) out->n--;
        }
    }
    free(data);
    return msgs;
}

typedef struct LogFiles { CaseList *list; int files; } LogFiles;

static void log_file(const char *path, const char *dir, void *user)
{
    LogFiles *lf = user;
    const char *name = path + strlen(dir);
    while (*name == '/' || *name == '\\') name++;
    if (read_log(path, name, lf->list) > 0) lf->files++;
}

static int logs(const char *dir, bool show)
{
    CaseList list = { 0 };
    LogFiles lf = { &list, 0 };
    /* in name (= time) order */
    /* (.log: a conversation up to one message, as tools/realplay.py and flag_cases.py keep them) */
    bool any = emote_list_files(dir, ".txt", log_file, &lf);
    any |= emote_list_files(dir, ".log", log_file, &lf);
    if (!any) { printf("no .txt or .log files in %s\n", dir); return 1; }
    int files = lf.files;
    printf("%d conversation%s, %d messages\n", files, files == 1 ? "" : "s", list.n);
    if (show) {
        for (int i = 0; i < list.n; i++) {
            printf("\n== %s (%s)\n%s\n--\n", list.v[i].id, list.v[i].speaker, list.v[i].text);
            print_parse(&list.v[i], true);
        }
    } else {
        coverage_of(&list);
    }
    free(list.v);
    return 0;
}

/* ------------------------------------------------------------------ a list of sentences */

typedef struct StrList { char **v; int n, cap; } StrList;

static int cmp_strp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static bool strlist_has(const StrList *l, const char *w)
{
    return l->n && bsearch(&w, l->v, (size_t)l->n, sizeof *l->v, cmp_strp) != NULL;
}

/* every all-lower-case word in text, sorted */
static void lower_words(const char *text, StrList *l)
{
    for (const char *p = text; *p;) {
        while (*p && !(*p >= 'a' && *p <= 'z') && !(*p >= 'A' && *p <= 'Z')) p++;
        const char *w = p;
        bool lower = true;
        while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '-') lower &= !(*p >= 'A' && *p <= 'Z'), p++;
        int len = (int)(p - w);
        if (!len || !lower || len >= 48) continue;
        if (l->n == l->cap) {
            l->cap = l->cap ? l->cap * 2 : 1024;
            l->v = realloc(l->v, sizeof *l->v * (size_t)l->cap);
        }
        l->v[l->n] = malloc((size_t)len + 1);
        memcpy(l->v[l->n], w, (size_t)len);
        l->v[l->n++][len] = 0;
    }
    qsort(l->v, (size_t)l->n, sizeof *l->v, cmp_strp);
}

/* tools/split_sentences.py --tag output: "narrator<TAB>sentence" / "player<TAB>sentence", one
 * per line, out of context. Each sentence gets a cast of its own: the player ("You"), a woman and
 * a man ("she" and "he" with no name), and anyone the sentence names (a capitalised word that isn't
 * one of the sentence's ordinary words), with the gender its pronouns suggest. */
/* the words the file has in lower case somewhere: a capitalised word that isn't one of them
 * ("Lioisan", but not "Torchlight" or "Ahead") is a name */
static StrList g_lowerWords;

static bool is_name(const char *w, int len)
{
    if (len < 2 || len >= 48 || w[0] < 'A' || w[0] > 'Z') return false;
    for (int i = 1; i < len; i++)
        if (!((w[i] >= 'a' && w[i] <= 'z') || w[i] == '-')) return false;
    char lw[48];
    for (int i = 0; i < len; i++) lw[i] = (char)(w[i] >= 'A' && w[i] <= 'Z' ? w[i] + 32 : w[i]);
    lw[len] = 0;
    return !strlist_has(&g_lowerWords, lw);
}

static void sentence_cast(const char *text, char *cast, int size)
{
    bool she = false, he = false;
    for (const char *p = text; *p; p++) {
        if (p != text && ((p[-1] >= 'a' && p[-1] <= 'z') || (p[-1] >= 'A' && p[-1] <= 'Z'))) continue;
        if (!strncmp(p, "she ", 4) || !strncmp(p, "She ", 4) || !strncmp(p, "her", 3) || !strncmp(p, "Her", 3)) she = true;
        if (!strncmp(p, "he ", 3) || !strncmp(p, "He ", 3) || !strncmp(p, "him", 3) || !strncmp(p, "his", 3) ||
            !strncmp(p, "His", 3))
            he = true;
    }
    int n = snprintf(cast, (size_t)size, "You player %s aliases=adventurer|the_adventurer", g_player);
    int names = 0;
    char seen[8][EMOTE_NAME_LEN];
    for (const char *p = text; *p && names < 8;) {
        while (*p && !((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))) p++;
        const char *w = p;
        while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '-') p++;
        int len = (int)(p - w);
        if (!len || !is_name(w, len) || len >= EMOTE_NAME_LEN) continue;
        bool dup = false;
        for (int k = 0; k < names; k++) dup |= (int)strlen(seen[k]) == len && !strncmp(seen[k], w, (size_t)len);
        if (dup) continue;
        snprintf(seen[names++], EMOTE_NAME_LEN, "%.*s", len, w);
        /* a named one takes the pronoun the sentence uses (the first named, she before he) */
        const char *g = she ? "she" : he ? "he" : "they";
        if (she) she = false;
        else if (he) he = false;
        n += snprintf(cast + n, (size_t)(size - n), "; %.*s %s", len, w, g);
    }
    /* whoever's left of "she" and "he" without a name */
    if (she) n += snprintf(cast + n, (size_t)(size - n), "; Woman she");
    if (he) n += snprintf(cast + n, (size_t)(size - n), "; Man he");
    if (!names && !she && !he) snprintf(cast + n, (size_t)(size - n), "; Woman she; Man he");
}

static int sentences(const char *path, bool show)
{
    char *data = emote_read_file(path);
    if (!data) { printf("can't read %s\n", path); return 1; }
    CaseList list = { 0 };
    lower_words(data, &g_lowerWords);
    char *save = NULL;
    for (char *l = strtok_r(data, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        int k = (int)strlen(l);
        while (k > 0 && (l[k - 1] == '\r' || l[k - 1] == ' ')) l[--k] = 0;
        char *tab = strchr(l, '\t');
        const char *who = "narrator", *t = l;
        if (tab) {
            *tab = 0;
            who = l;
            t = tab + 1;
        }
        if (!*t) continue;
        EmoteCase *c = case_push(&list);
        snprintf(c->id, sizeof c->id, "line %d", list.n);
        sentence_cast(t, c->cast, sizeof c->cast);
        snprintf(c->speaker, sizeof c->speaker, "%s", strcmp(who, "player") ? "narrator" : "You");
        /* the sentence is action (a narrator's prose, a player's line in asterisks) */
        if (strcmp(who, "player")) snprintf(c->text, sizeof c->text, "%s", t);
        else snprintf(c->text, sizeof c->text, "*%s*", t);
    }
    printf("%d sentences\n", list.n);
    if (show) {
        for (int i = 0; i < list.n; i++) {
            printf("\n== %s (%s; %s)\n%s\n--\n", list.v[i].id, list.v[i].speaker, list.v[i].cast, list.v[i].text);
            print_parse(&list.v[i], true);
        }
    } else {
        coverage_of(&list);
    }
    free(list.v);
    free(data);
    return 0;
}

static void trace_match(int pattern, int n, const char *const *words, const char *text, int len, void *user)
{
    (void)user;
    int line = 0;
    const char *src = emote_pattern_source(pattern, &line);
    printf("MATCH\t%s:%d\t", src ? src : "?", line);
    for (int i = 0; i < n; i++) printf("%s%s", i ? "+" : "", words[i]);
    putchar('\t');
    for (int i = 0; i < len; i++) putchar(text[i] == '\n' || text[i] == '\r' || text[i] == '\t' ? ' ' : text[i]);
    putchar('\n');
}

int main(int argc, char **argv)
{
    const char *text = NULL, *speaker = "Mira", *castSpec = NULL, *logDir = NULL, *sentFile = NULL;
    const char *propsFile = "examples/props.txt", *corpusFile = NULL, *llmFile = NULL;
    bool update = false, cov = false, mods = false, show = false, phrases = false, tree = false, every = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--update")) update = true;
        else if (!strcmp(argv[i], "--coverage")) cov = true;
        else if (!strcmp(argv[i], "--phrases")) phrases = true;
        else if (!strcmp(argv[i], "--every-phrase")) every = true;
        else if (!strcmp(argv[i], "--tree")) tree = true;
        else if (!strcmp(argv[i], "--chunks")) emote_debug_chunks = true;
        else if (!strcmp(argv[i], "--trace-matches")) emote_set_match_hook(trace_match, NULL);
        else if (!strcmp(argv[i], "--mods")) mods = true;
        else if (!strcmp(argv[i], "--text") && i + 1 < argc) text = argv[++i];
        else if (!strcmp(argv[i], "--speaker") && i + 1 < argc) speaker = argv[++i];
        else if (!strcmp(argv[i], "--cast") && i + 1 < argc) castSpec = argv[++i];
        else if (!strcmp(argv[i], "--dir") && i + 1 < argc) snprintf(g_dir, sizeof g_dir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--logs") && i + 1 < argc) logDir = argv[++i];
        else if (!strcmp(argv[i], "--sentences") && i + 1 < argc) sentFile = argv[++i];
        else if (!strcmp(argv[i], "--show")) show = true;
        else if (!strcmp(argv[i], "--list")) g_list = true;
        else if (!strcmp(argv[i], "--player") && i + 1 < argc) g_player = argv[++i];
        else if (!strcmp(argv[i], "--props") && i + 1 < argc) propsFile = argv[++i];
        else if (!strcmp(argv[i], "--corpus") && i + 1 < argc) corpusFile = argv[++i];
        else if (!strcmp(argv[i], "--score-llm") && i + 1 < argc) llmFile = argv[++i];
    }
    g_props = emote_read_file(propsFile);
    if (!g_props) {
        printf("can't read %s (run from the repository root, or pass --props FILE)\n", propsFile);
        return 1;
    }
    if (mods) emote_mods_reload(NULL, true, NULL);
    if (text) {
        static EmoteCase c;
        memset(&c, 0, sizeof c);
        snprintf(c.cast, sizeof c.cast, "%s", castSpec ? castSpec : EMOTE_DEFAULT_CAST);
        snprintf(c.speaker, sizeof c.speaker, "%s", speaker);
        snprintf(c.text, sizeof c.text, "%s", text);
        if (tree) print_tree(&c);
        else print_parse(&c, true);
        if (emote_vocab_messages()[0]) printf("vocabulary:\n%s", emote_vocab_messages());
        return 0;
    }
    if (logDir) return logs(logDir, show);
    if (sentFile) return sentences(sentFile, show);
    if (update) return update_golden();
    if (cov) return coverage(corpusFile);
    if (phrases) return phrase_coverage();
    if (every) return every_phrase(show);
    if (llmFile) {
        g_llm = emote_read_file(llmFile);
        if (!g_llm) { printf("can't read %s\n", llmFile); return 1; }
        score_file("emote_key_cases.txt", false);
        score_file("emote_key_cases_nsfw.txt", true);
        return 0;
    }
    int total = 0, fails = 0;
    fails += run_file("emote_cases.txt", true, &total);
    fails += run_file("emote_golden.txt", false, &total);
    fails += run_trees("tree_cases.txt", &total);
    fails += score_file("emote_key_cases.txt", false);
    fails += score_file("emote_key_cases_nsfw.txt", true);
    /* the same parser with mods/ on top */
    emote_mods_reload(NULL, true, NULL);
    fails += run_file("emote_mod_cases.txt", true, &total);
    if (emote_vocab_messages()[0]) {   /* a phrase or a piece the files got wrong */
        printf("vocabulary:\n%s", emote_vocab_messages());
        fails++;
    }
    printf("%s: %d failing of %d\n", fails ? "FAILED" : "ok", fails, total);
    return fails ? 1 : 0;
}
