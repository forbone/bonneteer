/* emote_parse.c - the grammar: roleplay actions in, EmoteCmds out.
 *
 * For each run of action text:
 *   1. tokens   lower-cased words and punctuation; "doesn't" -> does + a negation mark,
 *               "William's" -> william + 's, and multi-word phrases joined ("in front of" -> in_front_of)
 *   2. names    actor and prop names and aliases are found and marked
 *   3. chunks   noun phrases ("her left hand", "the edge of the table", "William's shoulder") become
 *               one chunk each, with what they refer to; everything else stays a word
 *   4. clauses  the sentence is cut into pieces with a verb each at most, and the pieces hung on each
 *               other as a tree (emote_tree.c): clauses inside clauses, as deep as they go. A clause's
 *               place says whether it happens ("refuses to", "who had", "if"), and who does it when it
 *               doesn't: named, a pronoun resolved against who was mentioned last, or the clause above's
 *   5. matching every lexicon pattern is tried against each clause; the best scoring match becomes
 *               commands, then what's left of the clause is tried again
 *   6. rules    "gives him a nod", "with a smile", hands on your own hips -> arms akimbo, shaking
 *               someone's hand -> a handshake; cues (slowly, twice, keeps...) and negation
 */
#include "emote/emote.h"
#include "emote/emote_lexicon.h"
#include "emote/emote_tree.h"
#include "emote/emote_vocab.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WLEN      40
#define MAX_TOK   512
#define MAX_CHUNK 512
#define MAX_EL    16
#define MAX_GAP   3
#define MAX_SUBJ  4
#define MAX_ENT   256
#define MAX_LEM   10
#define MAX_CLAUSE_PER_SENT 48

/* ------------------------------------------------------------------ small helpers */

static bool in_list(const char *w, const char *const *list)
{
    for (int i = 0; list[i]; i++)
        if (list[i][0] == w[0] && strcmp(w, list[i]) == 0) return true;   /* (the first letter settles most of them) */
    return false;
}

static bool ends_with(const char *w, const char *suf)
{
    size_t a = strlen(w), b = strlen(suf);
    return a >= b && strcmp(w + a - b, suf) == 0;
}

static void lower_copy(char *d, int size, const char *s, int n)
{
    int k = 0;
    for (int i = 0; i < n && k < size - 1; i++) d[k++] = (char)tolower((unsigned char)s[i]);
    d[k] = 0;
}

/* Candidate base forms of a word: itself, irregulars, and the usual suffixes stripped. Over-generates
 * on purpose; a candidate only matters if some table has it. */
typedef struct Lemmas { int n; char w[MAX_LEM][WLEN]; } Lemmas;

static void lem_add(Lemmas *l, const char *s, int len, const char *suffix)
{
    char b[WLEN];
    int sl = suffix ? (int)strlen(suffix) : 0;
    if (len <= 0 || len + sl >= WLEN || l->n >= MAX_LEM) return;
    memcpy(b, s, (size_t)len);
    if (sl) memcpy(b + len, suffix, (size_t)sl);
    b[len + sl] = 0;
    for (int i = 0; i < l->n; i++)
        if (strcmp(l->w[i], b) == 0) return;
    strcpy(l->w[l->n++], b);
}

static void lemmas(const char *w, Lemmas *l)
{
    int L = (int)strlen(w);
    l->n = 0;
    lem_add(l, w, L, NULL);
    for (int i = 0; LEX_IRREGULAR[i][0]; i++)
        if (strcmp(w, LEX_IRREGULAR[i][0]) == 0) lem_add(l, LEX_IRREGULAR[i][1], (int)strlen(LEX_IRREGULAR[i][1]), NULL);
    if (L > 3 && ends_with(w, "ies")) lem_add(l, w, L - 3, "y");
    if (L > 3 && ends_with(w, "ied")) lem_add(l, w, L - 3, "y");
    if (L > 3 && ends_with(w, "es")) lem_add(l, w, L - 2, NULL);
    if (L > 2 && w[L - 1] == 's' && w[L - 2] != 's') lem_add(l, w, L - 1, NULL);
    if (L > 3 && ends_with(w, "ed")) {
        lem_add(l, w, L - 2, NULL);
        lem_add(l, w, L - 1, NULL);
        if (L > 4 && w[L - 3] == w[L - 4]) lem_add(l, w, L - 3, NULL);
    }
    if (L > 4 && ends_with(w, "ing")) {
        lem_add(l, w, L - 3, NULL);
        lem_add(l, w, L - 3, "e");
        if (L > 5 && w[L - 4] == w[L - 5]) lem_add(l, w, L - 4, NULL);
        if (ends_with(w, "ying")) lem_add(l, w, L - 4, "ie");
    }
}

static bool lem_has(const Lemmas *l, const char *base)
{
    for (int i = 0; i < l->n; i++)
        if (l->w[i][0] == base[0] && strcmp(l->w[i], base) == 0) return true;
    return false;
}

/* sorted string sets */
typedef struct StrSet { int n, cap; const char **s; } StrSet;

static int cmp_str(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

static void set_add(StrSet *s, const char *w)
{
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 256;
        s->s = realloc(s->s, (size_t)s->cap * sizeof *s->s);
    }
    s->s[s->n++] = w;
}

static void set_finish(StrSet *s)
{
    if (!s->n) return;
    qsort(s->s, (size_t)s->n, sizeof *s->s, cmp_str);
    int k = 0;
    for (int i = 0; i < s->n; i++)
        if (k == 0 || strcmp(s->s[k - 1], s->s[i]) != 0) s->s[k++] = s->s[i];
    s->n = k;
}

static bool set_has(const StrSet *s, const char *w)
{
    return s->n && bsearch(&w, s->s, (size_t)s->n, sizeof *s->s, cmp_str) != NULL;
}

static bool set_has_lem(const StrSet *s, const Lemmas *l)
{
    for (int i = 0; i < l->n; i++)
        if (set_has(s, l->w[i])) return true;
    return false;
}

/* ------------------------------------------------------------------ word classes */

static const char *const DETS[] = {
    "the", "a", "an", "this", "that", "these", "those", "some", "another", "one", "two", "three", "few",
    "several", "both", "each", "every", "either", "any", NULL
};

static const char *const FUNC[] = {
    "on", "upon", "onto", "in", "into", "at", "to", "toward", "towards", "against", "over", "across", "from",
    "with", "by", "behind", "beside", "besides", "through", "around", "round", "about", "under", "beneath",
    "below", "above", "along", "alongside", "up", "down", "off", "out", "away", "and", "or", "nor",
    "but", "then", "as", "while", "whilst", "before", "after", "of", "for", "like", "near", "past", "between",
    "among", "within", "without", "is", "are", "was", "were", "be", "been", "being", "am", "has", "have",
    "had", "does", "do", "did", "can", "could", "will", "would", "should", "may", "might", "must", "not",
    "very", "so", "too", "just", "still", "again", "also", "even", "if", "than", "which", "who", "whom",
    "whose", "where", "when", "until", "till", "though", "although", "because", "since", "once", "only",
    "almost", "nearly", "now", "yet", "next_to", "in_front_of", "close_to", "away_from", "up_to", "over_to",
    "on_top_of", "out_of", "ahead_of", "across_from", "in_the_direction_of", "over_at", "down_at", "up_at",
    "back_at", "across_at", "round_at", "around_at", "out_at", "sideways_at", "across_to", "atop", "toward",
    "beyond", "inside", "outside", "opposite", "aside", "amid", "amongst", "throughout", NULL
};

static const char *const SPLIT_PAR[] = {
    "and", "or", "nor", "as", "while", "whilst", "when", "whenever", "but", "yet", "so", "though", "although", "because",
    "whereupon", "whereas", NULL
};
static const char *const SPLIT_SEQ[] = { "then", "before", "after", "until", "till", "afterward", "afterwards", NULL };

/* how a body part is held, in a phrase without a verb ("arms loose", "wings half-spread") */
static const char *const HELD_WORDS[] = { "loose", "spread", "half-spread", "outstretched", "wide", "limp", "slack", "folded", "crossed", "tucked", "raised", "lifted", NULL };
/* where a part of someone is put about themselves: "arms braced behind him", "at his sides" */
static const char *const BESIDE_WORDS[] = { "behind", "beside", "at", "by", "before", "below", "above", "under", "underneath", "beneath", NULL };
/* where a hand is on someone: "along his arm", "in her hair", "from his waist" */
static const char *const PATH_PREPS[] = { "from", "along", "in", "into", "across", "over", "on", "onto", "against", "through",
                                          "at", "down", "up", "around", NULL };
/* "looks around her", "the bench behind her": where she is, so her own */
static const char *const AROUND_WORDS[] = { "around", "round", "about", "near", "beside", "behind", "below", "beneath", "under",
                                            "underneath", "above", "before", "past", "within", NULL };
static const char *const DEFINITE[] = { "the", "that", "this", "those", "these", NULL };
static const char *const BE[] = { "is", "are", "was", "were", "am", NULL };
static const char *const DEGREE[] = {
    "so", "very", "too", "quite", "still", "almost", "nearly", "all", "just", "completely", "perfectly", "entirely",
    "suddenly", "now", "not", "never", "always", "rather", "a_little", "a_bit", NULL
};
static const char *const STILL_WORDS[] = {
    "still", "motionless", "frozen", "silent", "quiet", "rigid", "stiff", "unmoving", "immobile", "stock_still",
    "stockstill", "statue", NULL
};

/* A clause that opens with one of these and matches nothing is a comment on the one before ("more
 * to herself than to you", "not to his face", "there's a dry edge to it"), not an unknown action. */
static const char *const ASIDE_LEADS[] = {
    "more", "less", "rather", "than", "not", "even", "there", "here", "half", "only", "almost", "nearly",
    "like", "if", "though", "too", "quite", "barely", "hardly", "no", "nothing", "something", "somehow", "right",
    "just", "somewhere", "close", NULL
};

static const char *const DIR_NOUNS[] = {
    "ceiling", "sky", "heavens", "floorboards", "flagstones", "distance", "shadows", "horizon", NULL
};

static const char *const WEAPONS[] = {
    "hilt", "sword", "blade", "weapon", "dagger", "knife", "pommel", "axe", "mace", "scabbard", "sheath",
    "rapier", "saber", "sabre", "longsword", "staff", "wand", "club", "hammer", "spear", "crossbow", NULL
};

static const char *const LOOK_PREPS[] = {
    "at", "to", "toward", "towards", "in_the_direction_of", "over_at", "across_at", "up_at", "down_at", "back_at", NULL
};

enum { PG_NONE, PG_I, PG_YOU, PG_HE, PG_SHE, PG_THEY, PG_IT, PG_WE };
enum { PC_NONE, PC_SUBJ, PC_OBJ, PC_POSS, PC_REFL, PC_SUBJOBJ };

typedef struct Pron { const char *w; int pg, pc; } Pron;
static const Pron PRONOUNS[] = {
    { "i", PG_I, PC_SUBJ }, { "me", PG_I, PC_OBJ }, { "my", PG_I, PC_POSS }, { "myself", PG_I, PC_REFL },
    { "you", PG_YOU, PC_SUBJOBJ }, { "your", PG_YOU, PC_POSS }, { "yourself", PG_YOU, PC_REFL },
    { "yourselves", PG_YOU, PC_REFL },
    { "he", PG_HE, PC_SUBJ }, { "him", PG_HE, PC_OBJ }, { "his", PG_HE, PC_POSS }, { "himself", PG_HE, PC_REFL },
    { "she", PG_SHE, PC_SUBJ }, { "her", PG_SHE, PC_POSS }, { "herself", PG_SHE, PC_REFL },
    { "they", PG_THEY, PC_SUBJ }, { "they_both", PG_THEY, PC_SUBJ }, { "them", PG_THEY, PC_OBJ }, { "their", PG_THEY, PC_POSS },
    { "themselves", PG_THEY, PC_REFL }, { "themself", PG_THEY, PC_REFL },
    { "it", PG_IT, PC_SUBJOBJ }, { "its", PG_IT, PC_POSS }, { "itself", PG_IT, PC_REFL },
    { "we", PG_WE, PC_SUBJ }, { "us", PG_WE, PC_OBJ }, { "our", PG_WE, PC_POSS }, { "ourselves", PG_WE, PC_REFL },
    /* "her eyes find his", "covers his hand with hers": the person's (hand, eyes...) */
    { "hers", PG_SHE, PC_OBJ }, { "theirs", PG_THEY, PC_OBJ }, { "yours", PG_YOU, PC_OBJ }, { "mine", PG_I, PC_OBJ },
    { "ours", PG_WE, PC_OBJ },
    { NULL, 0, 0 }
};

static const Pron *pronoun(const char *w)
{
    for (int i = 0; PRONOUNS[i].w; i++)
        if (strcmp(w, PRONOUNS[i].w) == 0) return &PRONOUNS[i];
    return NULL;
}

static const LexWord *word_in(const LexWord *t, const Lemmas *l)
{
    for (int i = 0; t[i].w; i++)
        if (lem_has(l, t[i].w)) return &t[i];
    return NULL;
}

static const LexWord *word_exact(const LexWord *t, const char *w)
{
    for (int i = 0; t[i].w; i++)
        if (strcmp(t[i].w, w) == 0) return &t[i];
    return NULL;
}

static int axis_of(const char *w)
{
    if (!strcmp(w, "back_and_forth") || !strcmp(w, "forward") || !strcmp(w, "forwards") || !strcmp(w, "backward") ||
        !strcmp(w, "backwards"))
        return EX_FWD_BACK;
    if (!strcmp(w, "up_and_down") || !strcmp(w, "vertically")) return EX_UP_DOWN;
    if (!strcmp(w, "side_to_side") || !strcmp(w, "sideways") || !strcmp(w, "horizontally")) return EX_SIDE;
    return EX_NONE;
}

static int rel_of(const char *w)
{
    static const char *const nextTo[] = { "beside", "next_to", "by", "alongside", "near", "close_to", "to_stand_beside",
                                          "to_stand_next_to", "to_stand_by", "to_stand_near", NULL };
    static const char *const front[] = { "in_front_of", "before", "opposite", "across_from", "ahead_of", "to_face", NULL };
    if (!strcmp(w, "behind")) return EREL_BEHIND;
    if (in_list(w, nextTo)) return EREL_NEXT_TO;
    if (in_list(w, front)) return EREL_FRONT;
    if (!strcmp(w, "away_from") || !strcmp(w, "out_of_reach_of")) return EREL_AWAY;
    if (!strcmp(w, "between")) return EREL_BETWEEN;
    if (!strcmp(w, "past")) return EREL_PAST;
    if (!strcmp(w, "around") || !strcmp(w, "round")) return EREL_AROUND;
    return EREL_NONE;
}

/* ------------------------------------------------------------------ compiled patterns */

typedef struct PEl {
    char kind;          /* 'w' words, 'n' noun, 's' slot */
    char slot;          /* T A P O E D X H Q N */
    bool opt;
    int nalt;
    const char **alt;
} PEl;

typedef struct PPat { int n; PEl el[MAX_EL]; char *buf; } PPat;

typedef struct Join { int n; char w[8][WLEN]; const char *to; } Join;

static PPat *g_pats;
static StrSet g_verbs;    /* literal pattern words (mostly verbs and particles), light and speech verbs */
static StrSet g_nouns;    /* #nouns in the patterns */
static StrSet g_speech;
static StrSet g_voice;    /* LEX_VOICE_WORDS */
static StrSet g_stay;     /* LEX_STAY_VERBS */
static StrSet g_stillNeg; /* LEX_STILL_NEG */
static Join *g_joins;
static int g_njoin;
static bool g_ready;
static int g_readyGen;    /* the vocabulary generation the patterns were compiled from */
static int g_npats;

static void compile_pattern(int i)
{
    PPat *p = &g_pats[i];
    char *buf = malloc(strlen(LEX_PATTERNS[i].spec) + 1);   /* lives until the vocabulary changes */
    strcpy(buf, LEX_PATTERNS[i].spec);
    p->buf = buf;
    char *s = buf;
    while (*s && p->n < MAX_EL) {
        while (*s == ' ') s++;
        if (!*s) break;
        char *e = s;
        while (*e && *e != ' ') e++;
        bool more = *e != 0;
        *e = 0;
        PEl *el = &p->el[p->n++];
        if (*s == '?') { el->opt = true; s++; }
        if (*s == '@') {
            el->kind = 's';
            el->slot = s[1];
        } else {
            el->kind = 'w';
            if (*s == '#') { el->kind = 'n'; s++; }
            int n = 1;
            for (char *q = s; *q; q++) n += *q == '|';
            el->alt = malloc((size_t)n * sizeof *el->alt);
            char *q = s;
            for (;;) {
                char *bar = strchr(q, '|');
                if (bar) *bar = 0;
                el->alt[el->nalt++] = q;
                set_add(el->kind == 'w' ? &g_verbs : &g_nouns, q);
                if (!bar) break;
                q = bar + 1;
            }
        }
        s = more ? e + 1 : e;
    }
}

static void lex_free_patterns(void)
{
    for (int i = 0; i < g_npats; i++) {
        for (int e = 0; e < g_pats[i].n; e++) free(g_pats[i].el[e].alt);
        free(g_pats[i].buf);
    }
    free(g_pats);
    g_pats = NULL;
    g_npats = 0;
    g_verbs.n = g_nouns.n = g_speech.n = g_voice.n = g_stay.n = g_stillNeg.n = 0;
}

static void lex_init(void)
{
    emote_vocab_ensure();
    if (g_ready && g_readyGen == emote_vocab_generation()) return;
    lex_free_patterns();
    g_readyGen = emote_vocab_generation();
    g_npats = LEX_PATTERN_COUNT;
    g_pats = calloc((size_t)(LEX_PATTERN_COUNT ? LEX_PATTERN_COUNT : 1), sizeof *g_pats);
    for (int i = 0; i < LEX_PATTERN_COUNT; i++) compile_pattern(i);
    for (int i = 0; LEX_LIGHT_VERBS[i]; i++) set_add(&g_verbs, LEX_LIGHT_VERBS[i]);
    for (int i = 0; LEX_SPEECH_VERBS[i]; i++) {
        set_add(&g_verbs, LEX_SPEECH_VERBS[i]);
        set_add(&g_speech, LEX_SPEECH_VERBS[i]);
    }
    for (int i = 0; LEX_VOICE_WORDS[i]; i++) set_add(&g_voice, LEX_VOICE_WORDS[i]);
    for (int i = 0; LEX_STAY_VERBS[i]; i++) set_add(&g_stay, LEX_STAY_VERBS[i]);
    for (int i = 0; LEX_STILL_NEG[i]; i++) set_add(&g_stillNeg, LEX_STILL_NEG[i]);
    set_finish(&g_verbs);
    set_finish(&g_nouns);
    set_finish(&g_speech);
    set_finish(&g_voice);
    set_finish(&g_stay);
    set_finish(&g_stillNeg);

    if (g_joins) { g_ready = true; return; }   /* the joins don't change */
    for (g_njoin = 0; LEX_JOINS[g_njoin][0]; g_njoin++) {}
    g_joins = calloc((size_t)g_njoin, sizeof *g_joins);
    for (int i = 0; i < g_njoin; i++) {
        Join *j = &g_joins[i];
        j->to = LEX_JOINS[i][1];
        const char *s = LEX_JOINS[i][0];
        while (*s && j->n < 8) {
            while (*s == ' ') s++;
            const char *e = s;
            while (*e && *e != ' ') e++;
            if (e > s) lower_copy(j->w[j->n++], WLEN, s, (int)(e - s));
            s = e;
        }
    }
    g_ready = true;
}

int emote_pattern_count(void) { lex_init(); return LEX_PATTERN_COUNT; }

const char *emote_pattern_spec(int i)
{
    return i >= 0 && i < LEX_PATTERN_COUNT ? LEX_PATTERNS[i].spec : NULL;
}

const char *emote_pattern_source(int i, int *line)
{
    if (line) *line = i >= 0 && i < LEX_PATTERN_COUNT ? LEX_PATTERNS[i].line : 0;
    return i >= 0 && i < LEX_PATTERN_COUNT ? LEX_PATTERNS[i].source : NULL;
}

/* ------------------------------------------------------------------ the cast */

void emote_cast_init(EmoteCast *c)
{
    memset(c, 0, sizeof *c);
    c->speaker = -1;
    c->listener = -1;
}

int emote_cast_add_actor(EmoteCast *c, const char *name, const char *aliases, EmoteGender g, bool player)
{
    if (c->actorCount >= EMOTE_MAX_ACTORS) return -1;
    EmoteActorDef *a = &c->actors[c->actorCount];
    snprintf(a->name, sizeof a->name, "%s", name ? name : "");
    snprintf(a->aliases, sizeof a->aliases, "%s", aliases ? aliases : "");
    a->gender = g;
    a->player = player;
    return c->actorCount++;
}

int emote_cast_add_prop(EmoteCast *c, const char *name, const char *aliases, unsigned flags)
{
    if (c->propCount >= EMOTE_MAX_PROPS) return -1;
    EmotePropDef *p = &c->props[c->propCount];
    snprintf(p->name, sizeof p->name, "%s", name ? name : "");
    snprintf(p->aliases, sizeof p->aliases, "%s", aliases ? aliases : "");
    p->flags = flags;
    return c->propCount++;
}

/* case-insensitive, '_' = ' ', ignoring a leading "the " */
static bool name_eq(const char *a, const char *b)
{
    if (!strncmp(b, "the ", 4)) b += 4;
    for (; *a && *b; a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x == '_') x = ' ';
        if (y == '_') y = ' ';
        if (x != y) return false;
    }
    return !*a && !*b;
}

static bool alias_list_has(const char *list, const char *name)
{
    char buf[EMOTE_ALIAS_LEN];
    snprintf(buf, sizeof buf, "%s", list);
    for (char *s = buf; *s;) {
        char *e = strchr(s, ',');
        if (e) *e = 0;
        while (*s == ' ') s++;
        char *t = s + strlen(s);
        while (t > s && t[-1] == ' ') *--t = 0;
        if (*s && name_eq(name, s)) return true;
        if (!e) break;
        s = e + 1;
    }
    return false;
}

int emote_cast_find_actor(const EmoteCast *c, const char *name)
{
    for (int i = 0; i < c->actorCount; i++)
        if (name_eq(name, c->actors[i].name)) return i;
    for (int i = 0; i < c->actorCount; i++)
        if (alias_list_has(c->actors[i].aliases, name)) return i;
    return -1;
}

int emote_cast_find_prop(const EmoteCast *c, const char *name)
{
    for (int i = 0; i < c->propCount; i++)
        if (name_eq(name, c->props[i].name)) return i;
    for (int i = 0; i < c->propCount; i++)
        if (alias_list_has(c->props[i].aliases, name)) return i;
    return -1;
}

/* ------------------------------------------------------------------ parser state */

typedef struct Tok {
    char w[WLEN];
    int start, end;       /* bytes in the text */
    char punct;           /* 0 = a word */
    bool neg;             /* had n't */
    bool poss;            /* the possessive 's */
    bool be;              /* had 's / 're / 'm for is / are / am: "he's", "you're" */
    bool modal;           /* had 'll: "she'll" */
    bool cap;             /* started with a capital */
    Lemmas lem;
    int entEnd;           /* > 0: a name starts here and runs to entEnd */
    char entKind;         /* 'a' actor, 'p' prop */
    int entId;
    unsigned but;               /* "everyone except William": bit per one of the cast who isn't in it */
} Tok;

enum { NK_NONE, NK_ACTOR, NK_PART, NK_PROP, NK_SURFACE, NK_ACTNOUN, NK_IT, NK_DIRNOUN, NK_GROUP, NK_OTHER };

typedef struct Chunk {
    char kind;            /* 'w' word, 'n' noun phrase, 'p' punctuation */
    int t0, t1, head;
    bool noun;            /* has a noun reading (always for 'n'; some words too: "hand", "shoulder") */
    int nk;
    int pg, pc;           /* a pronoun */
    int person;           /* LEX_PERSONS index */
    int actor;            /* who it is (NK_ACTOR) or whose (NK_PART, NK_ACTNOUN); -1 = unknown */
    int owner;            /* an owner named outright ("William's") */
    int ownerPerson;      /* ... or by a person noun ("the man's") */
    int ownerPg;          /* ... or by a possessive pronoun ("her") */
    EmotePart part;
    EmoteSide side;
    int partFlags;
    int prop, surface, dir, actnoun;
    bool plural, det, weapon, both;
} Chunk;

typedef struct Clause {
    int c0, c1;
    bool seq;                    /* began with then / before / after */
    int sk[MAX_SUBJ], nsk;       /* chunks naming the subject */
    char how;                    /* 0 none, 'a' named, 'p' owner of a body part, 'n' action noun first, 'x' not an actor */
    int subj[MAX_SUBJ], nsubj;
    int sw;                      /* the splitter word chunk it began after, -1 */
    int about;                   /* the chunk naming who does it, in the clause before ("tells William | to
                                  * sit"), -1 */
    int gap;                     /* the chunk it's about, left out of it ("the woman | he is kissing"), -1 */
    int gapOn;                   /* ... and the word before it ("the bench | on which he sits"), -1 */
    int from;                    /* the clause whose subject does it, -1 */
    bool unreal;                 /* not happening now: told, not acted */
    bool undone;                 /* isn't done: "without looking at him" */
    bool acts;                   /* it's something done, in a word or two ("but stays") */
    bool governs;                /* its verb is about the clause under it ("remembers | hugging him") */
    bool described;              /* its subject is the person just before it, as the clause before had them */
    bool again;                  /* "he does": the words are another clause's, done by someone else */
    int saidFrom, saidTo;        /* where its own words are, when they aren't its chunks (bytes), or -1 */
    bool really;                 /* its "not" isn't one: "doesn't sit until he does" */
    int handled;                 /* a passive with no one named doing it ("William is pushed"): its verb's chunk, or 0 */
    bool does;                   /* it began after a does put in front: "so does she", "not once does she" */
} Clause;

typedef struct Cues {
    float intensity, speed, pauseLen;
    float near;            /* CUE_NEAR: how close a move ends up (m), 0 = not said */
    bool loop, once, hold, stop, pause;
    bool begins;           /* "starts rubbing": it goes on, when it's a thing that does */
    int count;
    int neg[8], nneg;
} Cues;

typedef struct Ent { char kind; int id; int n; char w[4][WLEN]; } Ent;

typedef struct Ctx {
    const char *text;
    bool refOwnEff;          /* ref_of: an unowned hand is the doer's (leaning, sitting on it) */
    const EmoteCast *cast;
    EmoteScript *out;
    Tok tok[MAX_TOK];
    int ntok;
    Chunk ch[MAX_CHUNK];
    int nch;
    Ent ent[MAX_ENT];
    int nent;
    /* who's who */
    int me, you, deflt;
    int recent[8], nrecent;     /* actors, most recently mentioned first */
    /* the conversation so far (emote_parse_in): who the messages before this one were about */
    int carried[8], ncarried;   /* mentioned, most recently first, as the last message left it */
    int lastSubj;               /* the narrator's last subject in the message before (-1) */
    int youNamedClause;         /* the clause the narrator last called the player by a name (-9) */
    int lastGroin;              /* whose groin this message named last (-1) */
    int handOn[EMOTE_MAX_ACTORS];   /* whose groin each one's hand was on, coming in (-1) */
    int partner[EMOTE_MAX_ACTORS];   /* whom each one last touched or was touched by, -1 */
    bool inPos[EMOTE_MAX_ACTORS];    /* in a position with partner[] (a touch elsewhere doesn't pair them) */
    bool firstPerson;           /* the speaker writes "I": their "he"/"she" is someone else */
    int alsoPg[EMOTE_MAX_ACTORS];    /* a pronoun the text also calls them by (EmoteContext.alsoCalled), 0 none */
    bool youNamed;              /* the narrator has called the player something other than "you" */
    int subj[MAX_SUBJ], nsubj;  /* the running subject */
    int subjHist[4], nsubjHist; /* this message's earlier subjects, latest first */
    int plural[MAX_SUBJ], nplural;
    int addressee;
    int lastProp;
    int propOn[EMOTE_MAX_ACTORS];   /* the thing each one's hands were on when this line began (EmoteContext) */
    int lastSurface;            /* a door, wall or ceiling named after it, else EMS_NONE */
    int lastPropBy, lastPropSaid;   /* whose clause named it, and how many lines had been said then */
    int nsaid;                      /* lines said so far (blanked ones too) */
    int handOwner;              /* whose hands came up last: "one catches your shoulder, the other..." */
    bool handSubj;              /* this clause's subject is a hand carried over ("...against your shoulder, slide down to grip") */
    bool groinSubj;             /* ... or a groin ("the bulge firms, pressing against the fabric") */
    bool footSubj;              /* ... or a foot ("his foot slides closer, pressing into her"): not her leaning */
    bool thingPrev;             /* thingSubj, for the clause before */
    bool youNamedHere;          /* youNamed, by this message itself */
    bool thingSubj;             /* ... or a thing of theirs ("his tail flicks, then wraps round her ankle"): not him curling up */
    int lastPartActor;          /* the body part last named ("grabs your shoulders and moves it"), */
    EmotePart lastPart;         /* when it came after any prop: "it" is that, not the prop */
    EmoteSide lastPartSide;
    int held[EMOTE_MAX_ACTORS];
    EmoteRef sentTarget;        /* the last target in this sentence ("...and squeezes") */
    EmoteRef touchTarget[EMOTE_MAX_ACTORS];   /* what each one's hand last touched, all message */
    EmoteRef touchOn[EMOTE_MAX_ACTORS];       /* ... and what it was left on, coming in (EmoteContext) */
    bool touchCarry;            /* this clause may touch it again ("His thumb brushes once") */
    int clauseNo, partClause, ownPartClause;  /* when the parts below were named */
    int partIs;                 /* the clause that says what a part (not the face) is like: "his hand is warm" */
    int thingsClause;           /* when some things were last named: "the laces..., working them loose" */
    int sentC0;                 /* the sentence being read: its first chunk */
    int sentCmd0;               /* ... and its first command */
    int joinC, joinT;           /* where clauses put together again go (chunks, tokens) */
    bool noLook;                /* it says someone isn't looked at: no look at anyone goes in on its own */
    int askedC0, askedC1;       /* what was last asked for or wanted ("asks him to sit"), for "he does" */
    int didC0, didC1, didBy;    /* what was last done, and by whom, for "so does he" */
    int ownPartActor;           /* someone's own pair of parts, last named ("closes her eyes"), */
    EmotePart ownPart;          /* for "them" ("...then opens them") */
    EmoteSide ownPartSide;
    /* timing */
    int group;
    bool groupUsed;
    float pending;
    int clauseIdx;
    int clauseCmd0;             /* first command of the clause being processed */
    Cues pendingCues;
    bool hasPendingCues;
    /* quotes inside an action ("she stands, \"I'm done,\" and walks off"), said when the clauses
     * get to them */
    int nquote, quoteNext;
    int quoteS[16], quoteE[16];
} Ctx;

/* ------------------------------------------------------------------ groups and records */

static void boundary(Ctx *x)
{
    if (x->groupUsed) {
        if (x->group < EMOTE_MAX_CLAUSES - 1) x->group++;
        x->groupUsed = false;
    }
}

static void open_group(Ctx *x)
{
    if (x->groupUsed) return;
    x->out->delay[x->group] = x->pending;
    x->pending = 0;
    x->groupUsed = true;
    x->out->groups = x->group + 1;
}

static int record_clause(Ctx *x, int start, int end, EmoteClauseStatus st, int actor)
{
    EmoteScript *o = x->out;
    if (o->clauseCount >= EMOTE_MAX_CLAUSES || end <= start) return -1;
    EmoteClause *c = &o->clauses[o->clauseCount];
    c->start = start;
    c->len = end - start;
    c->status = st;
    c->actor = actor;
    c->pattern = -1;
    c->group = x->group;
    c->parent = -1;
    c->link = EL_MAIN;
    return o->clauseCount++;
}

float emote_speech_estimate(const char *text, int len)
{
    float t = 0.0f;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c >= 0x80 && c < 0xC0) continue;           /* the rest of a UTF-8 letter */
        if (isalnum(c) || c >= 0xC0) t += 0.055f;
        else if (c == ',' || c == ';' || c == ':') t += 0.20f;
        else if (c == '.' || c == '!' || c == '?') t += i + 1 < len ? 0.32f : 0.0f;
        else t += 0.03f;
    }
    return t;
}

/* "Hello William!" - William is who the next wave is for */
static void speech_names(Ctx *x, int s, int e)
{
    for (int i = s; i < e;) {
        while (i < e && !isalnum((unsigned char)x->text[i])) i++;
        int w0 = i;
        while (i < e && (isalnum((unsigned char)x->text[i]) || x->text[i] == '-')) i++;
        if (i == w0) break;
        char w[WLEN];
        lower_copy(w, WLEN, x->text + w0, i - w0);
        for (int a = 0; a < x->cast->actorCount; a++) {
            if (a == x->me) continue;
            char nm[EMOTE_NAME_LEN];
            lower_copy(nm, sizeof nm, x->cast->actors[a].name, (int)strlen(x->cast->actors[a].name));
            char *sp = strchr(nm, ' ');
            if (sp) *sp = 0;
            if (nm[0] && !strcmp(w, nm)) x->addressee = a;
        }
    }
}

/* "-", "-." or "—": a blank where the words should be (the model left them out), so nothing is
 * said. "..." and "?!" are said: a beat, a look. */
static bool blank_words(const char *text, int s, int e)
{
    const unsigned char *t = (const unsigned char *)text;
    bool dash = false;
    for (int i = s; i < e; i++) {
        if (t[i] == '-' || t[i] == '_') dash = true;
        else if (i + 2 < e && t[i] == 0xE2 && t[i + 1] == 0x80 && (t[i + 2] == 0x93 || t[i + 2] == 0x94)) {
            dash = true;
            i += 2;
        } else if (isalnum(t[i]) || t[i] >= 0x80) return false;
    }
    return dash;
}

/* speech: words someone says. They go between the group before and the group after (the stage
 * says them once the one before is done, and the next waits for them). names: look for who
 * they're for now (a quote inside an action has had that done when it was found). */
static void speech(Ctx *x, int s, int e, bool names)
{
    int letters = 0;
    for (int i = s; i < e; i++) letters += !isspace((unsigned char)x->text[i]);
    if (!letters) return;
    x->nsaid++;
    /* just the words: no spaces or quote marks round them */
    for (;;) {
        const unsigned char *t = (const unsigned char *)x->text;
        if (s < e && (isspace(t[s]) || t[s] == '"')) s++;
        else if (e > s && (isspace(t[e - 1]) || t[e - 1] == '"')) e--;
        else if (e - s >= 3 && t[s] == 0xE2 && t[s + 1] == 0x80 && (t[s + 2] == 0x9C || t[s + 2] == 0x9D)) s += 3;
        else if (e - s >= 3 && t[e - 3] == 0xE2 && t[e - 2] == 0x80 && (t[e - 1] == 0x9C || t[e - 1] == 0x9D)) e -= 3;
        else break;
    }
    if (e <= s || blank_words(x->text, s, e)) return;
    int ci = record_clause(x, s, e, ECS_SPEECH, x->me);
    boundary(x);
    if (ci >= 0) {
        x->out->clauses[ci].said = true;
        x->out->clauses[ci].group = x->group;
    }
    if (names) speech_names(x, s, e);
}

/* The quotes found inside this action that start before byte `upto`, said now. */
static void flush_quotes(Ctx *x, int upto)
{
    while (x->quoteNext < x->nquote && x->quoteS[x->quoteNext] < upto) {
        speech(x, x->quoteS[x->quoteNext], x->quoteE[x->quoteNext], false);
        x->quoteNext++;
    }
}

/* ------------------------------------------------------------------ tokens */

/* UTF-8 punctuation that matters: returns its ASCII stand-in and sets *len, or 0 */
static char utf8_mark(const char *p, int left, int *len)
{
    const unsigned char *u = (const unsigned char *)p;
    if (left >= 3 && u[0] == 0xE2 && u[1] == 0x80) {
        *len = 3;
        switch (u[2]) {
        case 0x98: case 0x99: return '\'';
        case 0x9C: case 0x9D: return '"';
        case 0x93: case 0x94: return '-';
        case 0xA6: return '.';
        }
    }
    *len = 1;
    return 0;
}

static Tok *push_tok(Ctx *x, const char *w, int wl, int start, int end, char punct)
{
    if (x->ntok >= MAX_TOK) return NULL;
    Tok *t = &x->tok[x->ntok++];
    memset(t, 0, sizeof *t);
    if (punct) {
        t->punct = punct;
        t->w[0] = punct;
    } else if (w) {
        lower_copy(t->w, WLEN, w, wl);
        t->cap = isupper((unsigned char)w[0]) != 0;
    }
    t->start = start;
    t->end = end;
    return t;
}

static bool is_word_byte(const char *text, int i, int e)
{
    unsigned char c = (unsigned char)text[i];
    if (isalnum(c)) return true;
    if (c >= 0x80) {
        int l;
        return utf8_mark(text + i, e - i, &l) == 0;
    }
    return false;
}

static void tokenize(Ctx *x, int s, int e)
{
    const char *text = x->text;
    int i = s;
    while (i < e) {
        unsigned char c = (unsigned char)text[i];
        int ml;
        char mark = c >= 0x80 ? utf8_mark(text + i, e - i, &ml) : 0;
        if (c >= 0x80 && !mark) ml = 1;
        if (isspace(c)) { i++; continue; }
        if (c == '"' || mark == '"') {                     /* speech inside an action */
            int q0 = i + (mark ? 3 : 1), q1 = q0, ql = 1;
            while (q1 < e) {
                int l;
                if (text[q1] == '"') { ql = 1; break; }
                if (utf8_mark(text + q1, e - q1, &l) == '"') { ql = 3; break; }
                q1++;
            }
            /* who it's for counts from here; the words are said when the clauses get here */
            speech_names(x, q0, q1);
            if (x->nquote < 16) {
                x->quoteS[x->nquote] = q0;
                x->quoteE[x->nquote] = q1;
                x->nquote++;
            } else {
                speech(x, q0, q1, false);
            }
            push_tok(x, NULL, 0, i, i + 1, ',');
            i = q1 < e ? q1 + ql : e;
            continue;
        }
        if (is_word_byte(text, i, e)) {
            int w0 = i;
            while (i < e) {
                if (is_word_byte(text, i, e)) { i++; continue; }
                if (text[i] == '-' && i + 1 < e && isalpha((unsigned char)text[i + 1])) { i++; continue; }
                break;
            }
            int wend = i;
            bool apos = false;
            char suffix[8] = "";
            int al = 0;
            if (i < e && (text[i] == '\'' || (utf8_mark(text + i, e - i, &al) == '\''))) {
                if (text[i] == '\'') al = 1;
                apos = true;
                int j = i + al, k = j;
                while (k < e && isalpha((unsigned char)text[k])) k++;
                lower_copy(suffix, sizeof suffix, text + j, k - j);
                i = k;
            }
            Tok *t = push_tok(x, text + w0, wend - w0, w0, i, 0);
            if (!t) return;
            if (apos) {
                if (!strcmp(suffix, "t")) {
                    t->neg = true;
                    size_t L = strlen(t->w);
                    if (L > 2 && t->w[L - 1] == 'n') t->w[L - 1] = 0;
                } else if (!strcmp(suffix, "s") || (!suffix[0] && ends_with(t->w, "s"))) {
                    static const char *const isWords[] = { "he", "she", "it", "that", "there", "who", "what",
                                                            "here", "where", "everyone", NULL };
                    if (!in_list(t->w, isWords)) push_tok(x, NULL, 0, wend, i, 0), x->tok[x->ntok - 1].poss = true,
                                                  strcpy(x->tok[x->ntok - 1].w, "'s");
                    else if (suffix[0]) t->be = true;
                } else if (!strcmp(suffix, "re") || !strcmp(suffix, "m")) {
                    t->be = true;
                } else if (!strcmp(suffix, "ll")) {
                    t->modal = true;
                }
            }
            continue;
        }
        if (mark == '-' || (c == '-' && i + 1 < e && text[i + 1] == '-')) {
            push_tok(x, NULL, 0, i, i + (mark ? 3 : 2), '-');
            i += mark ? 3 : 2;
            continue;
        }
        if (mark == '.') { push_tok(x, NULL, 0, i, i + 3, '.'); i += 3; continue; }
        if (c < 0x80 && strchr(",;:.!?()", (char)c)) { push_tok(x, NULL, 0, i, i + 1, (char)c); i++; continue; }
        i += (c >= 0x80) ? ml : 1;
    }
}

static void apply_joins(Ctx *x)
{
    int k = 0;
    for (int i = 0; i < x->ntok;) {
        int best = -1, bestN = 1;
        if (!x->tok[i].punct && !x->tok[i].poss) {
            for (int j = 0; j < g_njoin; j++) {
                const Join *jn = &g_joins[j];
                /* (one word for another, "in-between": only if nothing longer starts there) */
                if ((jn->n < bestN || (jn->n == bestN && (best >= 0 || jn->n > 1))) || i + jn->n > x->ntok) continue;
                bool ok = true;
                for (int m = 0; m < jn->n && ok; m++) ok = !x->tok[i + m].punct && !strcmp(x->tok[i + m].w, jn->w[m]);
                if (ok) { best = j; bestN = jn->n; }
            }
        }
        Tok t = x->tok[i];
        if (best >= 0) {
            snprintf(t.w, WLEN, "%s", g_joins[best].to);
            t.end = x->tok[i + bestN - 1].end;
            for (int m = 0; m < bestN; m++) t.neg |= x->tok[i + m].neg;
            /* "the small of his back": whose it is was inside the words joined, so "his" takes
             * the place of "the" ("his small_of_back") */
            for (int m = 0; m < bestN; m++) {
                const char *w = x->tok[i + m].w;
                bool poss = !strcmp(w, "his") || !strcmp(w, "her") || !strcmp(w, "their") || !strcmp(w, "your") || !strcmp(w, "my");
                if (poss && k > 0 && !strcmp(x->tok[k - 1].w, "the")) {
                    snprintf(x->tok[k - 1].w, WLEN, "%s", w);
                }
            }
        }
        x->tok[k++] = t;
        i += bestN;
    }
    x->ntok = k;
}

static bool is_func(const char *w);
static bool is_det(const char *w);
static bool is_verbish(const Tok *t);

/* tokens [i, i+n) become the one word `to` */
static void one_word(Ctx *x, int i, int n, const char *to)
{
    if (n > x->ntok - i) n = x->ntok - i;
    if (n < 1) return;
    size_t len = strlen(to) < WLEN ? strlen(to) : WLEN - 1;
    memmove(x->tok[i].w, to, len);   /* (it can be one of the words itself) */
    x->tok[i].w[len] = 0;
    x->tok[i].end = x->tok[i + n - 1].end;
    memmove(&x->tok[i + 1], &x->tok[i + n], (size_t)(x->ntok - i - n) * sizeof x->tok[0]);
    x->ntok -= n - 1;
}

/* "(walks) to the middle of the wide, empty room": that's a place, "room_middle" (said of a table,
 * or of anything else that isn't where they all are, the words stay as they are) */
static void join_middle(Ctx *x)
{
    static const char *const TO[] = { "to", "into", "toward", "towards", "for", "over_to", "onto", NULL };
    static const char *const MID[] = { "middle", "center", "centre", "heart", NULL };
    static const char *const PLACE[] = { "room", "chamber", "hall", "floor", "clearing", "cell", "cave", "cavern", "courtyard", "tavern",
                                         "inn", "square", "cellar", "glade", "yard", "arena", "camp", "kitchen", "circle", "space", "vault",
                                         "crypt", "bedroom", "street", "plaza", NULL };
    for (int i = 0; i + 5 < x->ntok; i++) {
        if (x->tok[i].punct || !in_list(x->tok[i].w, TO) || strcmp(x->tok[i + 1].w, "the") || !in_list(x->tok[i + 2].w, MID) ||
            strcmp(x->tok[i + 3].w, "of") || x->tok[i + 4].punct || !is_det(x->tok[i + 4].w))
            continue;
        int e = i + 5;
        while (e < x->ntok && e < i + 9 && !in_list(x->tok[e].w, PLACE) &&
               (x->tok[e].punct ? x->tok[e].punct == ',' : !is_func(x->tok[e].w))) e++;
        if (e < x->ntok && !x->tok[e].punct && in_list(x->tok[e].w, PLACE)) one_word(x, i + 1, e - i, "room_middle");
    }
}

/* the one of the cast named at token i ("William", "the elf"), and how many words that takes; -1 */
static int named_at(const Ctx *x, int i, int *n)
{
    int the = i + 1 < x->ntok && !strcmp(x->tok[i].w, "the") ? 1 : 0, best = -1;
    *n = 0;
    for (int j = 0; j < x->nent; j++) {
        const Ent *en = &x->ent[j];
        if (en->kind != 'a' || en->n + the <= *n || i + the + en->n > x->ntok) continue;
        bool ok = true;
        for (int m = 0; m < en->n && ok; m++) ok = !x->tok[i + the + m].punct && !strcmp(x->tok[i + the + m].w, en->w[m]);
        if (ok) best = en->id, *n = en->n + the;
    }
    if (best < 0 && (!strcmp(x->tok[i].w, "you") || !strcmp(x->tok[i].w, "me"))) {
        best = x->tok[i].w[0] == 'y' ? x->you : x->me;
        *n = 1;
    }
    return best;
}

/* "everyone except William", "all of them but Mira and you": everyone, and who isn't in it; "nobody
 * but William": William */
static void everyone_but(Ctx *x)
{
    static const char *const ALL[] = { "everyone", "everybody", "all", NULL }, *const NONE[] = { "nobody", "none", "no_one", NULL };
    static const char *const BUT[] = { "but", "except", "save", "besides", "excluding", "bar", NULL };
    for (int i = 0; i + 2 < x->ntok; i++) {
        bool no = !strcmp(x->tok[i].w, "no") && !strcmp(x->tok[i + 1].w, "one");
        bool none = no || in_list(x->tok[i].w, NONE);
        if (x->tok[i].punct || !(none || in_list(x->tok[i].w, ALL))) continue;
        int j = i + (no ? 2 : 1);
        if (j < x->ntok && !strcmp(x->tok[j].w, "else")) j++;
        if (j + 1 < x->ntok && !strcmp(x->tok[j].w, "of")) j += 2;
        bool aside = j < x->ntok && x->tok[j].punct == ',';
        j += aside;
        if (j + 1 >= x->ntok || x->tok[j].punct || !in_list(x->tok[j].w, BUT)) continue;
        int but = j++, n;
        if (j < x->ntok && !strcmp(x->tok[j].w, "for")) j++;
        if (none) {
            if (named_at(x, j, &n) < 0) continue;
            memmove(&x->tok[i], &x->tok[j], (size_t)(x->ntok - j) * sizeof x->tok[0]);
            x->ntok -= j - i;
            continue;
        }
        /* ("all but one of them kneel": nobody knows which) */
        static const char *const SOME[] = { "one", "two", "three", "four", "five", NULL };
        if (in_list(x->tok[j].w, SOME) && j + 1 < x->ntok) {
            bool of = j + 2 < x->ntok && !strcmp(x->tok[j + 1].w, "of");
            one_word(x, i, j + (of ? 3 : 1) - i, "somebody");
            continue;
        }
        unsigned out = 0;
        while (j < x->ntok) {
            int who = named_at(x, j, &n);
            if (who < 0) break;
            out |= 1u << who;
            j += n;
            if (j + 1 < x->ntok && (x->tok[j].punct == ',' || !strcmp(x->tok[j].w, "and")) && named_at(x, j + 1, &n) >= 0) j++;
            else break;
        }
        if (!out || j <= but) continue;
        if (aside && j < x->ntok && x->tok[j].punct == ',') j++;
        one_word(x, i, j - i, "everyone");
        x->tok[i].but = out;
    }
}

/* "takes the hat from his head and puts it on her own", "covers her hand with his own", "his
 * forehead against her own": what's left out is what was named just before */
static void own_what(Ctx *x)
{
    static const char *const WHOSE[] = { "his", "her", "their", "my", "your", NULL };
    for (int i = 2; i < x->ntok && x->ntok < MAX_TOK - 1; i++) {
        if (strcmp(x->tok[i].w, "own") || !in_list(x->tok[i - 1].w, WHOSE) || !strcmp(x->tok[i - 2].w, "in")) continue;
        if (i + 1 < x->ntok && !x->tok[i + 1].punct && strcmp(x->tok[i + 1].w, "and") && strcmp(x->tok[i + 1].w, "while")) continue;
        int from = -1;
        for (int k = i - 2; k > 0 && from < 0 && strcmp(x->tok[k].w, "."); k--) {
            if (!in_list(x->tok[k - 1].w, WHOSE) && !x->tok[k - 1].poss) continue;
            for (int p = 0; LEX_PARTS[p].w && from < 0; p++)
                if (!strcmp(x->tok[k].w, LEX_PARTS[p].w)) from = k;
        }
        if (from < 0) continue;
        memmove(&x->tok[i + 2], &x->tok[i + 1], (size_t)(x->ntok - i - 1) * sizeof x->tok[0]);
        x->ntok++;
        int start = x->tok[i].start, end = x->tok[i].end;
        x->tok[i + 1] = x->tok[from];
        x->tok[i + 1].start = start;
        x->tok[i + 1].end = end;
    }
}

/* "Mug in hand, she wanders over", "sits, a book in her hands", "stands there with a sword in one
 * hand": holding it */
static void thing_in_hand(Ctx *x)
{
    static const char *const WHOSE[] = { "a", "an", "the", "his", "her", "their", "my", "your", "one", "each", "both", "still", "another", NULL };
    for (int i = 0; i + 2 < x->ntok; i++) {
        bool with = !strcmp(x->tok[i].w, "with");
        if (x->tok[i].punct || !(with || i == 0 || x->tok[i - 1].punct)) continue;
        int j = i + with, noun = -1;
        while (j < x->ntok && in_list(x->tok[j].w, WHOSE)) j++;
        for (int m = 0; m < 3 && j < x->ntok && !x->tok[j].punct && !x->tok[j].poss && strcmp(x->tok[j].w, "in"); m++, j++) noun = j;
        if (noun < 0 || j + 1 >= x->ntok || strcmp(x->tok[j].w, "in")) continue;
        bool part = is_func(x->tok[noun].w) || pronoun(x->tok[noun].w);
        for (int k = i; k <= noun && !part; k++) {
            part = ends_with(x->tok[k].w, "ing") || ends_with(x->tok[k].w, "ed");
            static const char *const ARMS[] = { "sword", "blade", "dagger", "knife", "axe", "mace", "staff", "wand", "spear", "bow", "rapier", "hammer", "club", NULL };
            for (int p = 0; LEX_PARTS[p].w && !part; p++) part = !strcmp(x->tok[k].w, LEX_PARTS[p].w) && LEX_PARTS[p].a != EP_CHEST && !in_list(x->tok[k].w, ARMS);
        }
        int h = j + 1;
        while (h < x->ntok && in_list(x->tok[h].w, WHOSE)) h++;
        if (part || h >= x->ntok || (strcmp(x->tok[h].w, "hand") && strcmp(x->tok[h].w, "hands"))) continue;
        if (h + 1 < x->ntok && !x->tok[h + 1].punct && strcmp(x->tok[h + 1].w, "and")) continue;
        /* "in her hands" goes; "holding" comes first */
        int end = x->tok[h].end;
        memmove(&x->tok[j], &x->tok[h + 1], (size_t)(x->ntok - h - 1) * sizeof x->tok[0]);
        x->ntok -= h + 1 - j;
        x->tok[j - 1].end = end;
        if (!with) {
            memmove(&x->tok[i + 1], &x->tok[i], (size_t)(x->ntok - i) * sizeof x->tok[0]);
            x->ntok++;
        }
        snprintf(x->tok[i].w, WLEN, "holding");
        x->tok[i].cap = false;
    }
}

static bool subject_word(const char *w)
{
    static const char *const SUBJ[] = { "he", "she", "they", "i", "we", "you", "it", NULL };
    return in_list(w, SUBJ);
}

/* Does a comparison with someone or something doing something start at i? "like a cat stretching",
 * "like someone who's lost", "(the interest) of a man counting coins", "(slow) as a blade being drawn" */
static bool simile_at(const Ctx *x, int i)
{
    static const char *const ONE[] = { "a", "an", "someone", "somebody", "something", NULL };
    static const char *const AIR[] = { "interest", "ease", "air", "look", "manner", "patience", "care", "confidence", "calm", "grace",
                                       "expression", "intensity", "focus", "precision", "satisfaction", "resignation", "smile", "grin",
                                       "curiosity", "eyes", "weariness", "poise", "way", "hunger", "caution", "certainty", NULL };
    static const char *const NOT[] = { "evening", "morning", "ceiling", "ring", "king", "string", "wing", "spring", "thing", "being",
                                       "painting", "building", "nothing", "anything", "everything", "something", NULL };
    static const char *const SEEMS[] = { "look", "looks", "looked", "looking", "seem", "seems", "sound", "sounds", NULL };
    const Tok *t = &x->tok[i];
    bool like = !strcmp(t->w, "like") && !(i > 0 && in_list(t[-1].w, SEEMS)), of = !strcmp(t->w, "of") && i > 0 && in_list(t[-1].w, AIR), as = !strcmp(t->w, "as");
    if ((!like && !of && !as) || t->punct || i + 2 >= x->ntok || t[1].punct || !in_list(t[1].w, ONE)) return false;
    bool one = strcmp(t[1].w, "a") && strcmp(t[1].w, "an");
    /* ("slow as a man smoothing silk", "quiet as a cat stalking a bird") */
    static const char *const SLOW[] = { "slow", "careful", "gentle", "quiet", "soft", "calm", "still", "patient", "easy", "light", "steady", "proud",
                                        "smug", "sure", "certain", "deliberate", "precise", "quick", "delicate", "tender", "solemn", NULL };
    if (as && i > 0 && in_list(t[-1].w, SLOW)) as = false;
    for (int k = i + (one ? 2 : 3); k < x->ntok && k < i + 8 && !x->tok[k].punct; k++) {
        const char *w = x->tok[k].w;
        if (as) {
            if (!strcmp(w, "being")) return true;
            continue;
        }
        if (!strcmp(w, "who") || !strcmp(w, "that")) return true;
        if (!strcmp(w, "and") || !strcmp(w, "as") || !strcmp(w, "while") || !strcmp(w, "before") || !strcmp(w, "then")) return false;
        if (strlen(w) > 4 && ends_with(w, "ing") && !in_list(w, NOT)) return true;
    }
    return false;
}

/* A few ways to say something plainer, put the plain way before anything is read:
 *   "the moment he sits", "the instant that he sits"  as soon as he sits
 *   "every time he bows"                              whenever he bows
 *   "far from laughing, he frowns"                    instead of laughing, he frowns
 *   "both of them sit", "they both sit"               they, and there are two of them
 *   "what makes him laugh is her voice"               it makes him laugh, her voice */
static void reword(Ctx *x)
{
    static const char *const WHEN[] = { "moment", "instant", "second", "minute", NULL };
    static const char *const WHO[] = { "he", "she", "they", "you", "i", "we", "it", "the", "his", "her", "their", "your", "my", NULL };
    static const char *const BEFORE[] = { "and", "or", "but", "as", "while", "when", "whenever", "until", "till", "before", "after",
                                          "then", "that", "if", "so", "because", NULL };
    /* "reading every flinch and blush": things to read, not a blush of hers */
    for (int i = 0; i + 3 < x->ntok; i++) {
        if (strcmp(x->tok[i].w, "every") && strcmp(x->tok[i].w, "each")) continue;
        if (x->tok[i + 1].punct || strcmp(x->tok[i + 2].w, "and") || x->tok[i + 3].punct || ends_with(x->tok[i + 3].w, "s") ||
            (i + 4 < x->ntok && !x->tok[i + 4].punct && strcmp(x->tok[i + 4].w, "of"))) continue;
        x->tok[i + 1].end = x->tok[i + 3].end;
        memmove(&x->tok[i + 2], &x->tok[i + 4], (size_t)(x->ntok - i - 4) * sizeof x->tok[0]);
        x->ntok -= 2;
    }
    /* "her breath shudders out of her": let go of in a rush, not a shudder of hers */
    for (int i = 0; i + 2 < x->ntok; i++)
        if (!strcmp(x->tok[i].w, "breath") && !strncmp(x->tok[i + 1].w, "shudder", 7) &&
            (!strcmp(x->tok[i + 2].w, "out") || !strcmp(x->tok[i + 2].w, "from") || !strcmp(x->tok[i + 2].w, "free") || !strcmp(x->tok[i + 2].w, "out_of")))
            snprintf(x->tok[i + 1].w, WLEN, "rushes");
    /* "faint freckles", "a tremor, faint as thunder": weak, not someone fainting ("they faint" is) */
    for (int i = 0; i < x->ntok; i++) {
        static const char *const WHOF[] = { "i", "you", "we", "they", "to", "will", "would", "might", "may", "could", "can", "not", "almost", "nearly", "must",
                                            "and", "both", "then", "never", "should", "didn't", "don't", "just", NULL };
        if (strcmp(x->tok[i].w, "faint") || (i > 0 && !x->tok[i - 1].punct && in_list(x->tok[i - 1].w, WHOF) &&
                                             (i + 1 >= x->ntok || x->tok[i + 1].punct || !is_verbish(&x->tok[i + 1])))) continue;
        snprintf(x->tok[i].w, WLEN, "faintish");
    }
    /* "a small, knowing smile tugs at her mouth": one thing described twice, not two clauses */
    for (int i = 2; i + 2 < x->ntok; i++) {
        const Tok *t = &x->tok[i];
        if (t->punct != ',' || !ends_with(t[1].w, "ing") || t[-1].punct || !(is_det(t[-2].w) || in_list(t[-2].w, WHO))) continue;
        bool noun = false, thing = false;
        for (int p = 0; LEX_ACTNOUNS[p].w && !noun; p++) noun = !strcmp(t[2].w, LEX_ACTNOUNS[p].w);
        for (int p = 0; LEX_PARTS[p].w && !thing; p++) thing = !strcmp(t[-1].w, LEX_PARTS[p].w);
        if (!noun || thing || t[-1].entEnd || is_func(t[-1].w)) continue;
        memmove(&x->tok[i], &x->tok[i + 1], (size_t)(x->ntok - i - 1) * sizeof x->tok[0]);
        x->ntok--;
    }
    for (int i = 0; i + 2 < x->ntok; i++) {
        Tok *t = &x->tok[i];
        if (t->punct || t->poss) continue;
        /* "she looks at him like she's weighing a blade": as if she were */
        static const char *const SEEMS[] = { "look", "looks", "looked", "feel", "feels", "felt", "seem", "seems", "sound", "sounds", NULL };
        if (!strcmp(t->w, "like") && i > 0 && !in_list(t[-1].w, SEEMS) && x->ntok < MAX_TOK - 1 && subject_word(t[1].w) && !t[1].poss &&
            (t[1].be || t[1].modal || is_func(t[2].w) || is_verbish(&t[2]))) {
            memmove(&t[1], &t[0], (size_t)(x->ntok - i) * sizeof *t);
            x->ntok++;
            snprintf(t[0].w, WLEN, "as");
            snprintf(t[1].w, WLEN, "if");
            continue;
        }
        /* "grins like a cat stretching in the sun", "with the interest of a man counting coins", "slow
         * as a blade being drawn": what someone else would be doing, not what she does */
        if (i > 0 && !t[-1].punct && x->ntok < MAX_TOK - 1 && simile_at(x, i)) {
            memmove(&t[1], &t[0], (size_t)(x->ntok - i) * sizeof *t);
            x->ntok++;
            snprintf(t[0].w, WLEN, "as");
            snprintf(t[1].w, WLEN, "if");
            i++;
            continue;
        }
        const Tok *was = i > 0 && !t[-1].punct ? &t[-1] : NULL;
        int that = i + 3 < x->ntok && !strcmp(t[2].w, "that") ? 1 : 0;
        const Tok *who = &t[2 + that];
        bool starts = !who->punct && (in_list(who->w, WHO) || who->cap) && i + 3 + that < x->ntok && !t[1].punct;
        /* "thumps the table so hard that the mug jumps": he thumps it hard, and the mug jumps (with
         * "that he ..." it's a clause of its own already) */
        if (!strcmp(t->w, "so") && was && i + 4 < x->ntok && !t[1].punct && !is_func(t[1].w) && !strcmp(t[2].w, "that") && is_det(t[3].w)) {
            t[2].punct = ',';
            snprintf(t[2].w, WLEN, ",");
            memmove(&x->tok[i], &x->tok[i + 1], (size_t)(x->ntok - i - 1) * sizeof x->tok[0]);
            x->ntok--;
            continue;
        }
        /* "Mira, who, it seems, loosens her robe": the aside says nothing about what's done */
        if (!strcmp(t->w, "who")) {
            int j = t[1].punct == ',' ? 2 : 1;
            if (i + j + 2 < x->ntok && !strcmp(t[j].w, "it") && (lem_has(&t[j + 1].lem, "seem") || lem_has(&t[j + 1].lem, "appear")) &&
                strcmp(t[j + 2].w, "that") && strcmp(t[j + 2].w, "to")) {
                one_word(x, i, j + 2 + (t[j + 2].punct == ','), "who");
                continue;
            }
        }
        if (starts && !strcmp(t->w, "the") && in_list(t[1].w, WHEN) && !(was && is_func(was->w) && !in_list(was->w, BEFORE))) {
            one_word(x, i, 2 + that, "as_soon_as");
        } else if (starts && (!strcmp(t->w, "every") || !strcmp(t->w, "each")) && !strcmp(t[1].w, "time")) {
            one_word(x, i, 2 + that, "whenever");
        } else if (!strcmp(t->w, "far") && !strcmp(t[1].w, "from") && ends_with(t[2].w, "ing")) {
            one_word(x, i, 2, "instead_of");
        } else if (!was || in_list(was->w, BEFORE)) {
            int n = 0, k = !strcmp(t->w, "the") ? 1 : 0;
            if (k ? !strcmp(t[1].w, "two") || !strcmp(t[1].w, "pair") : !strcmp(t->w, "both"))
                n = i + k + 3 < x->ntok && !strcmp(t[k + 1].w, "of") && !strcmp(t[k + 2].w, "them") ? k + 3 : 0;
            else if (!strcmp(t->w, "they") && !strcmp(t[1].w, "both")) n = 2;
            if (n) { one_word(x, i, n, "they_both"); continue; }
            /* "all of them", "the three of them", "all four of us", "we all" */
            static const char *const MANY[] = { "three", "four", "five", "six", NULL };
            int m = !strcmp(t->w, "all") || !strcmp(t->w, "the") ? 1 : 0;
            bool many = !strcmp(t->w, "all") || (m && in_list(t[1].w, MANY));
            if (m && in_list(t[m].w, MANY)) m++;
            if (many && i + m + 1 < x->ntok && !strcmp(t[m].w, "of") && (!strcmp(t[m + 1].w, "them") || !strcmp(t[m + 1].w, "us")))
                n = m + 2;
            else if (!strcmp(t->w, "we") && !strcmp(t[1].w, "all"))
                n = 2;
            if (n) { one_word(x, i, n, "everyone"); continue; }
            /* ("the three guards": the guards) */
            if (!strcmp(t->w, "the") && in_list(t[1].w, MANY) && ends_with(t[2].w, "s")) one_word(x, i, 2, "the");
            /* "all of the bottles", "some of the chairs", "all the candles": the bottles */
            static const char *const SOME[] = { "all", "both", "most", "some", "many", NULL };
            static const char *const THE[] = { "the", "his", "her", "their", "my", "your", "these", "those", NULL };
            static const char *const NOT_THINGS[] = { "way", "time", "while", "same", "more", "better", "worse", "air", "strength", NULL };
            if (i + 3 < x->ntok && in_list(t->w, SOME) && !strcmp(t[1].w, "of") && in_list(t[2].w, THE) && !t[3].punct)
                one_word(x, i, 3, t[2].w);
            else if (!strcmp(t->w, "all") && in_list(t[1].w, THE) && !t[2].punct && !in_list(t[2].w, NOT_THINGS))
                one_word(x, i, 2, t[1].w);
            Lemmas l;
            lemmas(t[1].w, &l);
            if (strcmp(t->w, "what") || t[1].punct || !lem_has(&l, "make")) continue;
            int is = -1, end = i + 2;
            for (; end < x->ntok && (!x->tok[end].punct || x->tok[end].punct == ','); end++)
                if (is < 0 && end > i + 3 && (!strcmp(x->tok[end].w, "is") || !strcmp(x->tok[end].w, "was"))) is = end;
            if (is < 0 || (end < x->ntok && x->tok[end].punct == '?')) continue;
            strcpy(t->w, "it");
            x->tok[is].w[0] = 0;
            x->tok[is].punct = ',';
        }
    }
}

static void add_ent(Ctx *x, char kind, int id, const char *phrase)
{
    if (x->nent >= MAX_ENT) return;
    Ent *e = &x->ent[x->nent];
    memset(e, 0, sizeof *e);
    e->kind = kind;
    e->id = id;
    const char *s = phrase;
    while (*s == ' ') s++;
    if (!strncmp(s, "the ", 4)) s += 4;
    while (*s && e->n < 4) {
        while (*s == ' ' || *s == '_') s++;
        const char *t = s;
        while (*t && *t != ' ' && *t != '_') t++;
        if (t > s) lower_copy(e->w[e->n++], WLEN, s, (int)(t - s));
        s = t;
    }
    if (e->n) x->nent++;
}

/* the noun in the first of someone's other names when that's several words: "retired smuggler who
 * came back" is a smuggler. false: it's one word (a name already), or no noun to be sure of */
static bool role_noun(const char *aliases, char *out)
{
    static const char *const ENDS[] = { "who", "that", "of", "with", "from", "for", "to", "in", "at", "and", "on", "turned", "by", "whose", "without", NULL };
    char words[6][WLEN];
    int n = 0;
    const char *p = aliases;
    while (*p && *p != ',') {
        while (*p == ' ') p++;
        int l = 0;
        char w[WLEN];
        for (; *p && *p != ' ' && *p != ','; p++)
            if (l < WLEN - 1) w[l++] = (char)tolower((unsigned char)*p);
        w[l] = 0;
        if (!l) continue;
        if (in_list(w, ENDS) || n == 6) break;
        snprintf(words[n++], WLEN, "%s", w);
    }
    if (n < 2 || !strcmp(words[0], "the")) return false;
    const char *w = words[n - 1];
    size_t l = strlen(w);
    if (l < 4 || is_func(w) || ends_with(w, "ly") || ends_with(w, "ing") || ends_with(w, "ed")) return false;
    for (int i = 0; i < (int)l; i++) if (!isalpha((unsigned char)w[i])) return false;
    for (int i = 0; LEX_PARTS[i].w; i++) if (!strcmp(w, LEX_PARTS[i].w)) return false;
    snprintf(out, WLEN, "%s", w);
    return true;
}

static void add_ent_list(Ctx *x, char kind, int id, const char *list)
{
    char buf[EMOTE_ALIAS_LEN];
    snprintf(buf, sizeof buf, "%s", list);
    for (char *s = buf; *s;) {
        char *e = strchr(s, ',');
        if (e) *e = 0;
        add_ent(x, kind, id, s);
        if (!e) break;
        s = e + 1;
    }
}

static bool is_det(const char *w);
static bool is_verbish(const Tok *t);
static bool is_func(const char *w);

/* "Dor" for Dorian: a capitalised word that starts exactly one name (and isn't a word the
 * grammar knows) is a short name for them */
static int nickname(const Ctx *x, const Tok *t)
{
    int n = (int)strlen(t->w);
    if (!t->cap || t->punct || t->poss || n < 3 || is_det(t->w) || is_func(t->w) || pronoun(t->w) ||
        set_has_lem(&g_verbs, &t->lem) || set_has_lem(&g_nouns, &t->lem))
        return -1;
    int found = -1;
    for (int a = 0; a < x->cast->actorCount; a++) {
        const char *nm = x->cast->actors[a].name;
        int k = 0;
        while (k < n && nm[k] && tolower((unsigned char)nm[k]) == t->w[k]) k++;
        if (k < n || !nm[k] || nm[k] == ' ') continue;   /* not a prefix, or the whole name */
        if (found >= 0) return -1;                        /* two of them: can't tell */
        found = a;
    }
    return found;
}

/* "sits in the chair", in a room with stools and no word of chairs: a stool. The prop an everyday
 * word stands for, -1 */
static int alike(const Ctx *x, int i)
{
    const Tok *t = &x->tok[i];
    if (i < 1 || t->punct || t->poss) return -1;
    /* (a thing that's there: "the fire", "her old chair"; not "fires", "seat yourself") */
    bool det = false;
    for (int j = i - 1; j >= 0 && j >= i - 3 && !det && !x->tok[j].punct; j--) {
        det = is_det(x->tok[j].w);
        if (!det && (set_has_lem(&g_verbs, &x->tok[j].lem) || is_func(x->tok[j].w))) return -1;
    }
    if (!det) return -1;
    for (int k = 0; LEX_ALIKE[k][0]; k++) {
        if (!lem_has(&t->lem, LEX_ALIKE[k][0])) continue;
        int p = emote_cast_find_prop(x->cast, LEX_ALIKE[k][1]);
        if (p >= 0) return p;
    }
    return -1;
}

static void mark_entities(Ctx *x)
{
    /* what comes after what someone does, not after a thing: "rocks on her heels", "drinks deep" */
    static const char *const HOW[] = { "from", "again", "deep", "on", "back", "forward", "against", "over", "up", "down", "off", "away", "at", "into", "out", "it", "them", NULL };
    for (int i = 0; i < x->ntok;) {
        int best = -1, bestN = 0;
        if (!x->tok[i].punct && !x->tok[i].poss) {
            for (int j = 0; j < x->nent; j++) {
                const Ent *en = &x->ent[j];
                if (en->n <= bestN || i + en->n > x->ntok) continue;
                bool ok = true;
                for (int m = 0; m < en->n && ok; m++) {
                    const Tok *t = &x->tok[i + m];
                    if (t->punct || t->poss) ok = false;
                    else if (m == en->n - 1 && en->kind == 'p') ok = lem_has(&t->lem, en->w[m]);
                    else ok = !strcmp(t->w, en->w[m]);
                }
                if (ok) { best = j; bestN = en->n; }
            }
        }
        /* "picks up the mug and drinks": after "and" or "then", a bare "drinks" (no "the", nothing
         * after it but how or from what) is what they do, not drinks to be had */
        int thing = -1;
        if (best >= 0 ? bestN == 1 && x->ent[best].kind == 'p' : i > 0 && (thing = alike(x, i)) >= 0) thing = 1;
        if (thing > 0 && i > 0 &&
            (!strcmp(x->tok[i - 1].w, "and") || !strcmp(x->tok[i - 1].w, "then") ||
             (x->tok[i - 1].punct == ',' && i + 1 < x->ntok && !strcmp(x->tok[i + 1].w, "from"))) && ends_with(x->tok[i].w, "s") &&
            set_has_lem(&g_verbs, &x->tok[i].lem) &&
            (i + 1 >= x->ntok || x->tok[i + 1].punct || ends_with(x->tok[i + 1].w, "ly") || in_list(x->tok[i + 1].w, HOW) ||
             /* ("bends and cradles the back of his head": what she does to something) */
             in_list(x->tok[i + 1].w, (const char *const[]){ "the", "his", "her", "their", "your", "my", "its", "him", "them", "you", "me", NULL }))) {
            i++;
            continue;
        }
        if (best >= 0) {
            x->tok[i].entEnd = i + bestN;
            x->tok[i].entKind = x->ent[best].kind;
            x->tok[i].entId = x->ent[best].id;
            i += bestN;
        } else {
            int nick = nickname(x, &x->tok[i]), like = nick < 0 ? alike(x, i) : -1;
            if (nick >= 0 || like >= 0) {
                x->tok[i].entEnd = i + 1;
                x->tok[i].entKind = nick >= 0 ? 'a' : 'p';
                x->tok[i].entId = nick >= 0 ? nick : like;
            }
            i++;
        }
    }
}

/* ------------------------------------------------------------------ chunks */

static bool is_det(const char *w) { return in_list(w, DETS); }
static bool is_func(const char *w) { return in_list(w, FUNC); }
static bool is_dirword(const char *w) { return word_exact(LEX_DIRS, w) != NULL && !in_list(w, DIR_NOUNS); }
/* (a word a pattern spells out, "one", "two" in "steps back a pace or two", is no verb for it:
 * "walks to one of the benches" goes on past it) */
static bool is_verbish(const Tok *t) { return !is_det(t->w) && set_has_lem(&g_verbs, &t->lem); }

static void chunk_clear(Chunk *c)
{
    memset(c, 0, sizeof *c);
    c->actor = c->owner = c->ownerPerson = c->person = -1;
    c->prop = c->surface = c->dir = c->actnoun = -1;
}

static bool pairable(EmotePart p)
{
    switch (p) {
    case EP_SHOULDER: case EP_ARM: case EP_ELBOW: case EP_FOREARM: case EP_HAND: case EP_FIST: case EP_HIP:
    case EP_LEG: case EP_KNEE: case EP_FOOT: case EP_CHEEK: case EP_EAR:
        return true;
    default:
        return false;
    }
}

/* the noun reading of one token (not names), into c */

/* "edge", "lid", "bands": a place on something (plurals too) */
static bool loc_noun(const char *w)
{
    if (in_list(w, LEX_LOCATION_NOUNS)) return true;
    char sing[WLEN];
    int n = (int)strlen(w);
    if (n <= 3 || w[n - 1] != 's') return false;
    snprintf(sing, sizeof sing, "%.*s", n - 1, w);
    return in_list(sing, LEX_LOCATION_NOUNS);
}

static bool noun_info(Ctx *x, int k, Chunk *c)
{
    const Tok *t = &x->tok[k];
    if (t->punct || t->poss) return false;
    const LexWord *lw;
    /* a noun only takes a plural ending: "guarded" isn't a guard, "headed" no head, "armed" no
     * arm (though "ring" and "bed" are themselves) */
    Lemmas nl = t->lem;
    size_t L = strlen(t->w);
    if ((L > 4 && ends_with(t->w, "ing")) || (L > 3 && ends_with(t->w, "ed"))) {
        nl.n = 0;
        lem_add(&nl, t->w, (int)L, NULL);
    }
    /* "his clothed length", "along her length": whose length, a groin ("the length of the hall"
     * isn't) */
    /* ...and someone's own "entrance" is no doorway ("the entrance" is) */
    if (!strcmp(t->w, "length") || !strcmp(t->w, "entrance")) {
        static const char *const POSS[] = { "his", "her", "their", "my", "your", NULL };
        for (int j = k - 1; j >= 0 && j >= k - 3 && !x->tok[j].punct; j--) {
            if (in_list(x->tok[j].w, POSS) || x->tok[j].poss) {
                c->nk = NK_PART;
                c->part = t->w[0] == 'l' ? EP_GROIN : EP_REAR;
                return true;
            }
            if (is_func(x->tok[j].w) || is_det(x->tok[j].w)) break;
        }
    }
    if ((lw = word_in(LEX_PARTS, &nl))) {
        c->nk = NK_PART;
        c->part = (EmotePart)lw->a;
        c->partFlags = lw->b;
        c->weapon = in_list(lw->w, WEAPONS);
        c->plural = strcmp(t->w, lw->w) != 0 && strcmp(lw->w, "teeth") != 0;
        return true;
    }
    if ((lw = word_in(LEX_SURFACES, &nl))) {
        c->nk = NK_SURFACE;
        c->surface = lw->a;
        const LexWord *d = word_exact(LEX_DIRS, lw->w);
        if (d) c->dir = d->a;
        return true;
    }
    if (in_list(t->w, DIR_NOUNS)) {
        const LexWord *d = word_exact(LEX_DIRS, t->w);
        c->nk = NK_DIRNOUN;
        c->dir = d ? d->a : ED_AWAY;
        return true;
    }
    if ((lw = word_in(LEX_PERSONS, &nl))) {
        /* "the guards", "three figures": more than one of them is a group */
        bool many = lw->b == PERSON_GROUP || (lw->b == PERSON_ANY && strcmp(t->w, lw->w) && ends_with(t->w, "s"));
        c->nk = many ? NK_GROUP : NK_ACTOR;
        c->person = (int)(lw - LEX_PERSONS);
        c->plural = many;
        return true;
    }
    /* (a "stretch", a "nod"; "the stretched heat" is how the heat is) */
    if ((lw = word_in(LEX_ACTNOUNS, &t->lem)) && !(ends_with(t->w, "ed") && !ends_with(lw->w, "ed"))) {
        c->nk = NK_ACTNOUN;
        c->actnoun = (int)(lw - LEX_ACTNOUNS);
        return true;
    }
    if (set_has_lem(&g_nouns, &t->lem) || loc_noun(t->w)) {
        c->nk = NK_OTHER;
        return true;
    }
    return false;
}

static void ent_info(Ctx *x, int k, Chunk *c)
{
    const Tok *t = &x->tok[k];
    if (t->entKind == 'a') {
        c->nk = NK_ACTOR;
        c->actor = t->entId;
    } else {
        c->nk = NK_PROP;
        c->prop = t->entId;
    }
    c->head = t->entEnd - 1;
}

/* a noun phrase without "'s" chains or "of": [det|possessive] [modifiers] head */
static int np_simple(Ctx *x, int i, int b, Chunk *c, bool implicitDet)
{
    chunk_clear(c);
    c->kind = 'n';
    c->noun = true;
    c->t0 = i;
    if (i >= b) return 0;
    const Tok *t = &x->tok[i];
    if (t->punct || t->poss) return 0;
    bool det = implicitDet;
    int j = i;
    int detTok = -1;
    if (!implicitDet) {
        /* "to cup his jaw": after a bare "to" and before whose, a thing's name that is also a
         * verb is the verb */
        if (t->entEnd == i + 1 && i > 0 && !strcmp(x->tok[i - 1].w, "to") && is_verbish(t) && i + 1 < b &&
            !x->tok[i + 1].punct && (is_det(x->tok[i + 1].w) || pronoun(x->tok[i + 1].w) || x->tok[i + 1].poss))
            return 0;
        if (t->entEnd) {
            /* "chest still rising", "chest heaving": a bare body part, not the treasure chest */
            Chunk tmp;
            chunk_clear(&tmp);
            int v = i + 1;
            while (v < b && !x->tok[v].punct && (in_list(x->tok[v].w, DEGREE) || ends_with(x->tok[v].w, "ly"))) v++;
            if (t->entKind == 'p' && t->entEnd == i + 1 && v < b && !x->tok[v].punct &&
                (ends_with(x->tok[v].w, "ing") || (ends_with(x->tok[v].w, "s") && is_verbish(&x->tok[v]))) &&
                noun_info(x, i, &tmp) && tmp.nk == NK_PART) {
                *c = tmp;
                c->kind = 'n';
                c->noun = true;
                c->t0 = i;
                c->head = i;
                return i + 1;
            }
            ent_info(x, i, c);
            return t->entEnd;
        }
        const Pron *pr = pronoun(t->w);
        if (pr) {
            /* "her hands keep his pressed to her cheek", "holds her pinned against the wall": how they're held,
             * not whose pressed something it is */
            static const char *const HELD_SO[] = { "pressed", "pinned", "trapped", "held", "clamped", "clasped", "caught", NULL };
            static const char *const HELD_BY[] = { "to", "against", "between", "beneath", "under", "there", "in", "at", "on", "flat", "tight", "tightly", NULL };
            bool heldSo = (!strcmp(t->w, "his") || !strcmp(t->w, "her")) && i + 2 < b && !x->tok[i + 1].punct && !x->tok[i + 2].punct &&
                          in_list(x->tok[i + 1].w, HELD_SO) && in_list(x->tok[i + 2].w, HELD_BY);
            if (pr->pc != PC_POSS || heldSo) {
                c->nk = pr->pg == PG_IT ? NK_IT : NK_ACTOR;
                c->pg = pr->pg;
                c->pc = pr->pc;
                c->head = i;
                c->plural = pr->pg == PG_THEY || pr->pg == PG_WE;
                return i + 1;
            }
            c->ownerPg = pr->pg;
            det = true;
            detTok = i;
            j = i + 1;
        } else if (is_det(t->w)) {
            if (!strcmp(t->w, "one") && i + 1 < b && is_verbish(&x->tok[i + 1]) && ends_with(x->tok[i + 1].w, "s")) {
                /* "one catches your shoulder": "one" is the subject and "catches" the verb */
                Chunk tmp;
                chunk_clear(&tmp);
                if (!(noun_info(x, i + 1, &tmp) && tmp.nk == NK_PART)) return 0;
            }
            det = true;
            detTok = i;
            if (!strcmp(t->w, "both")) c->both = true;
            j = i + 1;
        }
    }
    c->det = det;
    int mods = 0, firstMod = -1, lastMod = -1;
    bool afterComma = false;
    for (int k = j; k < b && k < j + 6; k++) {
        const Tok *u = &x->tok[k];
        if (u->punct) {
            if (u->punct == ',' && det && mods > 0 && k + 1 < b && !x->tok[k + 1].punct && !is_func(x->tok[k + 1].w) &&
                !pronoun(x->tok[k + 1].w)) {
                afterComma = true;
                continue;   /* "a slow, deliberate nod" */
            }
            break;
        }
        if (u->poss) break;
        if (afterComma && u->entEnd && u->entKind == 'a') break;   /* ("Without waiting for an answer, William ...") */
        /* "sags against the bedpost, chest heaving", "grips the rail, knuckles whitening": the next thing said */
        if (afterComma && k + 1 < b && !x->tok[k + 1].punct && (ends_with(x->tok[k + 1].w, "ing") || ends_with(x->tok[k + 1].w, "ed"))) {
            Chunk part;
            chunk_clear(&part);
            if (noun_info(x, k, &part) && part.nk == NK_PART) break;
        }
        if (u->entEnd) {
            Chunk tmp;
            chunk_clear(&tmp);
            /* "her chest" is a body part even when there's a treasure chest about */
            if ((c->ownerPg || implicitDet) && u->entKind == 'p' && u->entEnd == k + 1 && noun_info(x, k, &tmp) && tmp.nk == NK_PART) {
                c->nk = NK_PART;
                c->part = tmp.part;
                c->partFlags = tmp.partFlags;
                c->weapon = tmp.weapon;
                c->plural = tmp.plural;
                c->head = k;
                return k + 1;
            }
            ent_info(x, k, c);
            /* "the candle flame", "the barrel lid", "the bench's edge" said as "the bench edge": a
             * part of the thing, the thing all the same */
            static const char *const BIT[] = { "flame", "flames", "wick", "smoke", "wax", "lid", "leg", "legs", "edge", "top", "rim",
                                               "surface", "light", "glow", NULL };
            if (u->entKind == 'p' && u->entEnd < b && !x->tok[u->entEnd].punct && in_list(x->tok[u->entEnd].w, BIT) &&
                (u->entEnd + 1 >= b || x->tok[u->entEnd + 1].punct || is_verbish(&x->tok[u->entEnd + 1]) || is_func(x->tok[u->entEnd + 1].w))) {
                c->head = u->entEnd;
                return u->entEnd + 1;
            }
            return u->entEnd;
        }
        /* "her still sore arm", "the now empty bench", "her very cold hands": how much, or since when,
         * between whose it is and what it's like */
        if (det && k == j + mods && k + 2 < b && !x->tok[k + 1].punct && !x->tok[k + 2].punct && !x->tok[k + 1].poss) {
            static const char *const HOW[] = { "still", "now", "once", "very", "so", "too", "just", "almost", "nearly", "quite", NULL };
            const Tok *v = &x->tok[k + 1], *n = &x->tok[k + 2];
            Chunk t1, t2;
            chunk_clear(&t1);
            chunk_clear(&t2);
            if (in_list(u->w, HOW) && !v->entEnd && !is_func(v->w) && !is_det(v->w) && !pronoun(v->w) && !is_dirword(v->w) &&
                (!is_verbish(v) || !(ends_with(v->w, "s") || ends_with(v->w, "ing"))) && (!noun_info(x, k + 1, &t1) || t1.nk == NK_OTHER) &&
                ((n->entEnd && n->entKind == 'p') || (!n->entEnd && !is_func(n->w) && noun_info(x, k + 2, &t2)))) {
                if (firstMod < 0) firstMod = k;
                lastMod = k;
                mods++;
                continue;
            }
        }
        if (is_func(u->w) || is_det(u->w) || pronoun(u->w)) break;
        /* "her whisper follows you", "his murmur carries": whose it is, then what it does */
        static const char *const SAID[] = { "whisper", "murmur", "mutter", "drawl", "purr", "hum", NULL };
        /* (and "its arch carved with vines": what a thing has, not what it does) */
        if (c->ownerPg && k == j && k + 1 < b && !x->tok[k + 1].punct &&
            (in_list(u->w, SAID) || (c->ownerPg == PG_IT && is_verbish(u) && is_verbish(&x->tok[k + 1]) && !noun_info(x, k, &(Chunk){ 0 })))) {
            c->nk = NK_OTHER;
            c->head = k;
            return k + 1;
        }
        Chunk tmp;
        chunk_clear(&tmp);
        /* "a slow, wicked smile": how it is, though "slow", "quiet", "light" and "calm" are nouns too */
        static const char *const HOW_TOO[] = { "slow", "quiet", "light", "calm", NULL };
        /* ("a slow, measuring look": a look, though "look" is a verb too) */
        static const char *const GESTURE_N[] = { "look", "glance", "stare", "nod", "shrug", "wink", "once-over", NULL };
        if (det && k + 3 < b && in_list(u->w, HOW_TOO) && x->tok[k + 1].punct == ',' && !x->tok[k + 2].punct && !is_func(x->tok[k + 2].w) &&
            !is_det(x->tok[k + 2].w) && !pronoun(x->tok[k + 2].w) && !x->tok[k + 2].entEnd && !x->tok[k + 3].punct && !x->tok[k + 3].entEnd) {
            Chunk t2;
            chunk_clear(&t2);
            if (noun_info(x, k + 3, &t2) || in_list(x->tok[k + 3].w, GESTURE_N) || (k + 4 < b && !strcmp(x->tok[k + 4].w, "of"))) {
                if (firstMod < 0) firstMod = k;
                lastMod = k;
                mods++;
                continue;
            }
        }
        /* "a small knowing smile": what the smile's like */
        if (det && mods > 0 && ends_with(u->w, "ing") && k + 1 < b && !u->punct && !x->tok[k + 1].punct) {
            bool what = false;
            for (int p = 0; LEX_ACTNOUNS[p].w && !what; p++) what = !strcmp(x->tok[k + 1].w, LEX_ACTNOUNS[p].w);
            if (what) {
                if (firstMod < 0) firstMod = k;
                lastMod = k;
                mods++;
                continue;
            }
        }
        if ((det || !is_dirword(u->w)) && noun_info(x, k, &tmp)) {
            /* a bare "hand": could be the verb, but not "..., fingers splayed on the wood" (a part
             * at the start of a clause, then how it is) */
            bool absolute = tmp.nk == NK_PART && (k == 0 || x->tok[k - 1].punct) && k + 1 < b && !x->tok[k + 1].punct &&
                            (ends_with(x->tok[k + 1].w, "ed") || ends_with(x->tok[k + 1].w, "ing"));
            if (!det && k == j && is_verbish(u) && !absolute) return 0;
            /* "gloved hand on the rail", "gauntleted fist raised": a hand with a glove on; "gold eyes
             * lifting", "silver hair loose": what colour, though gold's also a thing to pick up */
            static const char *const COLOUR[] = { "gold", "silver", "copper", "bronze", "orange", "rose", "crystal", "iron", "steel", "stone",
                                                  "snow", "honey", "amber", "ivory", "emerald", "sapphire", "ruby", "violet", "chestnut", "coal", NULL };
            if (!det && k == j && tmp.nk == NK_OTHER && (ends_with(u->w, "ed") || in_list(u->w, COLOUR)) && k + 1 < b && !x->tok[k + 1].punct && !x->tok[k + 1].entEnd) {
                Chunk t2;
                chunk_clear(&t2);
                if (noun_info(x, k + 1, &t2) && t2.nk == NK_PART) {
                    mods++;
                    continue;
                }
            }
            /* "a slow, measuring look", "a quiet knowing smile": how it is (the comma gone by now) */
            if (det && tmp.nk == NK_OTHER && in_list(u->w, HOW_TOO) && k + 2 < b && !x->tok[k + 1].punct && !x->tok[k + 2].punct &&
                (ends_with(x->tok[k + 1].w, "ing") || ends_with(x->tok[k + 1].w, "ed"))) {
                bool what = in_list(x->tok[k + 2].w, GESTURE_N);
                for (int p = 0; LEX_ACTNOUNS[p].w && !what; p++) what = !strcmp(x->tok[k + 2].w, LEX_ACTNOUNS[p].w);
                if (what) {
                    if (firstMod < 0) firstMod = k;
                    lastMod = k;
                    mods++;
                    afterComma = false;
                    continue;
                }
            }
            /* a weak noun followed by a real one is a modifier: "a little smile", "the iron door",
             * and so is a person noun before another: "the dwarf warrior" */
            if ((tmp.nk == NK_OTHER || tmp.nk == NK_ACTOR) && det && k + 1 < b && !x->tok[k + 1].punct && !x->tok[k + 1].poss &&
                !is_func(x->tok[k + 1].w)) {
                Chunk t2;
                chunk_clear(&t2);
                /* (but not a thing before someone's name: "across the room Wren shifts" is the room,
                 * then Wren) */
                bool real = tmp.nk == NK_OTHER ? ((x->tok[k + 1].entEnd && x->tok[k + 1].entKind != 'a') ||
                                                  (noun_info(x, k + 1, &t2) && t2.nk != NK_OTHER && t2.nk != NK_ACTOR))
                                               : (!x->tok[k + 1].entEnd && noun_info(x, k + 1, &t2) && t2.nk == NK_ACTOR);
                /* "the tail lashes": one tail, so "lashes" is what it does, not eyelashes; "her wings
                 * shiver": wings, so it's what they do, not a shiver (but "her gloved fingers") */
                if (real && tmp.nk == NK_OTHER && !x->tok[k + 1].entEnd && is_verbish(&x->tok[k + 1]) &&
                    ((ends_with(x->tok[k + 1].w, "s") && !ends_with(u->w, "s") && !ends_with(u->w, "ed") && t2.nk == NK_PART) ||
                     (ends_with(u->w, "s") && !ends_with(u->w, "ss") && !ends_with(x->tok[k + 1].w, "s") &&
                      !ends_with(x->tok[k + 1].w, "ing") && !ends_with(x->tok[k + 1].w, "ed"))))
                    real = false;
                /* "the other bench", "the other wall", "her other hand": which one, not someone else */
                if (tmp.nk == NK_ACTOR && tmp.person >= 0 && LEX_PERSONS[tmp.person].b == PERSON_OTHER && !real) {
                    chunk_clear(&t2);
                    real = (x->tok[k + 1].entEnd && x->tok[k + 1].entKind == 'p') ||
                           (noun_info(x, k + 1, &t2) && (t2.nk == NK_SURFACE || t2.nk == NK_PART));
                }
                /* "her other hand": not the one already at it (a first hand is the right one) */
                if (tmp.nk == NK_ACTOR && tmp.person >= 0 && LEX_PERSONS[tmp.person].b == PERSON_OTHER && real &&
                    t2.nk == NK_PART && (t2.part == EP_HAND || t2.part == EP_ARM || t2.part == EP_FIST || t2.part == EP_FINGER) &&
                    !c->side)
                    c->side = ES_LEFT;
                if (!is_dirword(x->tok[k + 1].w) && real) {
                    if (firstMod < 0) firstMod = k;
                    lastMod = k;
                    mods++;
                    afterComma = false;
                    continue;
                }
            }
            /* "a shuddering cry", "a trembling breath": an -ing before the noun is how it is */
            if (tmp.nk == NK_ACTNOUN && det && ends_with(u->w, "ing") && k + 1 < b && !x->tok[k + 1].punct &&
                !x->tok[k + 1].poss && !is_func(x->tok[k + 1].w) && !ends_with(x->tok[k + 1].w, "s") &&
                !ends_with(x->tok[k + 1].w, "ed") && !ends_with(x->tok[k + 1].w, "ing") && !is_dirword(x->tok[k + 1].w)) {
                Chunk t2;
                chunk_clear(&t2);
                if (noun_info(x, k + 1, &t2) || is_verbish(&x->tok[k + 1])) {
                    if (firstMod < 0) firstMod = k;
                    lastMod = k;
                    mods++;
                    afterComma = false;
                    continue;
                }
            }
            int h = k;
            /* compound nouns: "her sword hilt" */
            while (h + 1 < b && !x->tok[h + 1].punct && !x->tok[h + 1].poss && !x->tok[h + 1].entEnd &&
                   !is_func(x->tok[h + 1].w) && !pronoun(x->tok[h + 1].w) && !is_verbish(&x->tok[h + 1])) {
                Chunk t2;
                chunk_clear(&t2);
                if (!noun_info(x, h + 1, &t2) || !(t2.nk == NK_PART || t2.nk == NK_OTHER || t2.nk == NK_SURFACE)) break;
                tmp = t2;
                h++;
            }
            EmoteSide side = c->side;
            bool both = c->both;
            int ownerPg = c->ownerPg;
            int t0 = c->t0;
            *c = tmp;
            c->kind = 'n';
            c->noun = true;
            c->t0 = t0;
            c->side = side;
            c->both = both;
            c->ownerPg = ownerPg;
            c->det = det;
            c->head = h;
            if (both) c->side = ES_BOTH;
            /* "one of her hands": one of them */
            if (c->plural && c->nk == NK_PART && t0 >= 2 && !strcmp(x->tok[t0 - 1].w, "of") &&
                (!strcmp(x->tok[t0 - 2].w, "one") || !strcmp(x->tok[t0 - 2].w, "either")))
                c->plural = false;
            return h + 1;
        }
        if (!strcmp(u->w, "left") || !strcmp(u->w, "right")) {
            c->side = !strcmp(u->w, "left") ? ES_LEFT : ES_RIGHT;
            /* "with my left hand ... with my right": the hand, said once */
            if (det && mods == 0 && detTok >= 1 && detTok == k - 1 && !strcmp(x->tok[detTok - 1].w, "with") &&
                (k + 1 >= b || x->tok[k + 1].punct || is_func(x->tok[k + 1].w) || !strcmp(x->tok[k + 1].w, "while"))) {
                c->kind = 'n';
                c->noun = true;
                c->nk = NK_PART;
                c->part = EP_HAND;
                c->partFlags |= 1;   /* (an effector) */
                c->head = k;
                return k + 1;
            }
            /* "stands to your left", "on her right": that side of them */
            static const char *const BY[] = { "to", "at", "on", "by", NULL };
            if (c->ownerPg && mods == 0 && detTok >= 1 && detTok == k - 1 && in_list(x->tok[detTok - 1].w, BY) &&
                (k + 1 >= b || x->tok[k + 1].punct || is_func(x->tok[k + 1].w))) {
                c->kind = 'n';
                c->noun = true;
                c->nk = NK_PART;
                c->part = EP_WAIST;
                c->head = k;
                return k + 1;
            }
            mods++;
            continue;
        }
        if (!det) {
            /* "iron bars slam down", "cold fingers brush your cheek": a word that's no verb in front
             * of a noun we know is what it's made of or like */
            Chunk t2;
            chunk_clear(&t2);
            if (k == j && !is_verbish(u) && !ends_with(u->w, "ly") && !is_dirword(u->w) && k + 1 < b &&
                !x->tok[k + 1].punct && !x->tok[k + 1].poss && !x->tok[k + 1].entEnd && !is_func(x->tok[k + 1].w) &&
                noun_info(x, k + 1, &t2) && (t2.nk == NK_PART || t2.nk == NK_SURFACE || t2.nk == NK_PROP)) {
                mods++;
                continue;
            }
            return 0;
        }
        /* "her voice softens": softens is the verb (but "a slow, deliberate walk", "her dark green
         * shorts": adjectives, with a noun right after) */
        bool adjBeforeNoun = false;
        if (mods > 0 && is_verbish(u) && !ends_with(u->w, "s") && !ends_with(u->w, "ing") &&
            k + 1 < b && !x->tok[k + 1].punct && !x->tok[k + 1].poss && (!x->tok[k + 1].entEnd || x->tok[k + 1].entKind == 'p') &&
            !is_func(x->tok[k + 1].w)) {
            Chunk t2;
            chunk_clear(&t2);
            adjBeforeNoun = noun_info(x, k + 1, &t2) || x->tok[k + 1].entEnd ||
                            (k + 2 < b && !strcmp(x->tok[k + 2].w, "of") && !c->ownerPg && !is_det(x->tok[k + 1].w));   /* "the slow, steady sweep of" */
            /* "softened" before a noun is a verb ("her voice softened words"), except before a body
             * part: "his tousled red hair", "her furrowed brow" */
            if (adjBeforeNoun && ends_with(u->w, "ed")) adjBeforeNoun = t2.nk == NK_PART;
        }
        /* "a rough circle of crates", "a slow turn of her head": after "a"/"the", a word with "of"
         * after it is the noun */
        if (mods > 0 && is_verbish(u) && !ends_with(u->w, "s") && !c->ownerPg && detTok >= 0 && k + 1 < b &&
            !strcmp(x->tok[k + 1].w, "of") &&
            (!strcmp(x->tok[detTok].w, "a") || !strcmp(x->tok[detTok].w, "an") || !strcmp(x->tok[detTok].w, "the"))) {
            int t0 = c->t0;
            chunk_clear(c);
            c->kind = 'n';
            c->noun = true;
            c->nk = NK_OTHER;
            c->t0 = t0;
            c->det = true;
            c->head = k;
            return k + 1;
        }
        /* "a low cry", "a short, broken cry that rings out": after "a", a plain form with
         * nothing more to the phrase is the noun (a verb after it would be "cries") */
        bool aNoun = mods > 0 && detTok >= 0 && (!strcmp(x->tok[detTok].w, "a") || !strcmp(x->tok[detTok].w, "an")) &&
                     !ends_with(u->w, "s") && !ends_with(u->w, "ed") && !ends_with(u->w, "ing") &&
                     (k + 1 >= b || x->tok[k + 1].punct || is_func(x->tok[k + 1].w) || !strcmp(x->tok[k + 1].w, "that") ||
                      !strcmp(x->tok[k + 1].w, "which"));
        if (mods > 0 && is_verbish(u) && !adjBeforeNoun && !aNoun &&
            !(afterComma && !ends_with(u->w, "ing") && k + 1 < b && !x->tok[k + 1].punct && !x->tok[k + 1].poss &&
              !is_func(x->tok[k + 1].w) && !is_det(x->tok[k + 1].w) && !pronoun(x->tok[k + 1].w)))
            break;
        if (firstMod < 0) firstMod = k;
        lastMod = k;
        mods++;
        afterComma = false;
    }
    if (!det) return 0;
    if (c->ownerPg && c->ownerPg != PG_SHE && c->ownerPg != PG_IT && detTok == i &&
        (i + 1 >= b || x->tok[i + 1].punct || is_func(x->tok[i + 1].w))) {
        /* "her eyes find his": his eyes, near enough him */
        c->nk = NK_ACTOR;
        c->pg = c->ownerPg;
        c->pc = PC_OBJ;
        c->ownerPg = 0;
        c->head = i;
        c->plural = c->pg == PG_THEY || c->pg == PG_WE;
        return i + 1;
    }
    if (c->ownerPg == PG_SHE && detTok == i) {   /* "her" with no noun after it is "her", the person */
        c->nk = NK_ACTOR;
        c->pg = PG_SHE;
        c->pc = PC_OBJ;
        c->ownerPg = 0;
        c->head = i;
        return i + 1;
    }
    if (c->ownerPg || firstMod < 0) return 0;
    /* a thing we don't know: "the lantern" */
    int h = lastMod > firstMod ? lastMod : firstMod;
    while (h + 1 < b && !x->tok[h + 1].punct && !x->tok[h + 1].poss && !is_func(x->tok[h + 1].w) &&
           !is_det(x->tok[h + 1].w) && !pronoun(x->tok[h + 1].w) && !is_verbish(&x->tok[h + 1]) &&
           !ends_with(x->tok[h + 1].w, "ly") && h + 1 < j + 4)
        h++;
    c->nk = NK_OTHER;
    c->head = h;
    return h + 1;
}

static bool lem_in(const Lemmas *l, const char *const *list);

/* "makes her smile", "lets her pull him up": her, and what she does, not a smile or a pull of hers */
/* "pushes her back onto the chest", "pulls her back": her, and which way (not her back, as in "rubs her
 * back", "presses her back against the wall") */
static bool her_backward(const Ctx *x, int i, int b)
{
    static const char *const MOVES[] = { "push", "shove", "pull", "drag", "throw", "knock", "drive", "force", "walk", "guide", "ease", "bring",
                                         "send", "fling", "toss", "nudge", "yank", "tug", "haul", "steer", "lead", "chase", "follow", NULL };
    static const char *const WHERE[] = { "onto", "into", "against", "to", "toward", "towards", "down", "up", "from", "on", "in", "inside", "across",
                                         "until", "and", "then", "before", "when", "as", "a", "over_to", "away_from", "out_of", "with", NULL };
    if (i < 1 || i + 1 >= b || strcmp(x->tok[i].w, "her") || strcmp(x->tok[i + 1].w, "back") || !lem_in(&x->tok[i - 1].lem, MOVES)) return false;
    return i + 2 >= b || x->tok[i + 2].punct || in_list(x->tok[i + 2].w, WHERE) || ends_with(x->tok[i + 2].w, "ly");
}

static bool irregular(const char *w);
static bool her_doing(const Ctx *x, int i, int b)
{
    static const char *const MAKES[] = { "let", "make", "help", "watch", "hear", "see", "bid", NULL };
    static const char *const THINGS[] = { "look", "work", "watch", "name", "lead", "dress", "way", NULL };
    if (i < 1 || i + 1 >= b || strcmp(x->tok[i].w, "her")) return false;
    const Tok *v = &x->tok[i + 1];
    /* ("Beside her kneels William") */
    if (i + 2 < b && !v->punct && !v->entEnd && x->tok[i + 2].entEnd && x->tok[i + 2].entKind == 'a' && is_verbish(v) && !is_func(v->w) &&
        (ends_with(v->w, "s") || irregular(v->w)))
        return true;
    /* ("sending her stumbling back") */
    if ((lem_has(&x->tok[i - 1].lem, "send") || lem_has(&x->tok[i - 1].lem, "leave")) && !v->punct && is_verbish(v) && ends_with(v->w, "ing")) return true;
    if (!lem_in(&x->tok[i - 1].lem, MAKES)) return false;
    if (v->punct || v->entEnd || !is_verbish(v) || is_func(v->w) || in_list(v->w, THINGS) || ends_with(v->w, "s") || ends_with(v->w, "ed"))
        return false;
    /* ("lets her long coat fall", "lets her free hand drop": what it's like, not what she does) */
    static const char *const LIKE[] = { "long", "warm", "cool", "dry", "wet", "free", "open", "loose", "clean", "slim", "smooth", "dirty",
                                        "bare", "empty", NULL };
    if (in_list(v->w, LIKE) && i + 2 < b && !x->tok[i + 2].punct)
        for (int p = 0; LEX_PARTS[p].w; p++)
            if (lem_has(&x->tok[i + 2].lem, LEX_PARTS[p].w)) return false;
    for (int p = 0; LEX_PARTS[p].w; p++)
        if (!strcmp(LEX_PARTS[p].w, v->w)) return false;
    return true;
}

static int np_at(Ctx *x, int i, int b, Chunk *c)
{
    static const char *const HINTS[] = { "ghost", "hint", "trace", "flicker", "flash", "shadow", "suggestion", "beginning", "start",
                                         "touch", "glimmer", "twitch", "echo", NULL };
    if (her_doing(x, i, b) || her_backward(x, i, b)) b = i + 1;
    /* ("before he left smiles": he left, and there's no left smile) */
    if (i > 0 && !strcmp(x->tok[i].w, "left") && !x->tok[i - 1].punct) {
        const Pron *p = pronoun(x->tok[i - 1].w);
        bool part = false;
        for (int j = 0; LEX_PARTS[j].w && i + 1 < b && !part; j++) part = lem_has(&x->tok[i + 1].lem, LEX_PARTS[j].w);
        if (p && p->pc == PC_SUBJ && !part) return 0;
    }
    /* ("the one who bows") */
    if (i + 2 < b && !strcmp(x->tok[i].w, "the") && !strcmp(x->tok[i + 1].w, "one") &&
        (!strcmp(x->tok[i + 2].w, "who") || !strcmp(x->tok[i + 2].w, "whom"))) {
        chunk_clear(c);
        c->kind = 'n';
        c->noun = c->det = true;
        c->nk = NK_OTHER;
        c->t0 = i;
        c->head = i + 1;
        return i + 2;
    }
    int end = np_simple(x, i, b, c, false);
    if (!end) return 0;
    int t0 = c->t0;
    while (end < b && x->tok[end].poss) {                /* "William's shoulder", "the man's hand" */
        Chunk owner = *c, n2;
        int e2 = np_simple(x, end + 1, b, &n2, true);
        if (!e2 || owner.nk != NK_ACTOR) { end++; break; }
        if (owner.actor >= 0) n2.owner = owner.actor;
        else if (owner.person >= 0) n2.ownerPerson = owner.person;
        else if (owner.pg) n2.ownerPg = owner.pg;
        n2.t0 = t0;
        *c = n2;
        end = e2;
    }
    if (end + 1 < b && !strcmp(x->tok[end].w, "of")) {   /* "the edge of the table" */
        Chunk n2;
        int e2 = np_at(x, end + 1, b, &n2);
        if (e2) {
            bool loc = in_list(x->tok[c->head].w, LEX_LOCATION_NOUNS);
            if (loc && (n2.nk == NK_PART || n2.nk == NK_PROP || n2.nk == NK_SURFACE || n2.nk == NK_ACTOR)) {
                n2.t0 = t0;
                *c = n2;
                end = e2;
            } else if (c->nk == NK_PART && n2.nk == NK_ACTOR) {
                if (n2.actor >= 0) c->owner = n2.actor;
                else if (n2.person >= 0) c->ownerPerson = n2.person;
                else c->ownerPg = n2.pg;
                end = e2;
            } else if (c->nk == NK_PART && n2.nk == NK_PART) {
                n2.t0 = t0;
                *c = n2;
                end = e2;
            } else if (c->nk == NK_SURFACE && n2.nk == NK_PROP) {
                n2.t0 = t0;                               /* "the wood of the table": the table */
                *c = n2;
                end = e2;
            } else if (c->nk == NK_PROP && n2.nk == NK_OTHER) {
                end = e2;                                 /* "a mug of ale" */
            } else if (c->nk == NK_OTHER && n2.nk == NK_ACTNOUN && lem_in(&x->tok[c->head].lem, HINTS)) {
                n2.t0 = t0;                               /* "the ghost of a smile": a smile, only just */
                *c = n2;
                end = e2;
            } else if (c->nk == NK_PART && c->owner < 0 && c->ownerPerson < 0 && !c->ownerPg &&
                       (n2.nk == NK_PROP || n2.nk == NK_SURFACE || n2.nk == NK_OTHER)) {
                /* "the wooden frame of the bed", "the spines of the books": a part of a thing */
                n2.t0 = t0;
                *c = n2;
                end = e2;
            }
        }
    }
    /* "perches on the box next to him, her heels bumping the side": the side of the thing just
     * named, not his (no one's named as its owner, and a thing was just now) */
    if (c->nk == NK_PART && !c->plural && c->det && c->owner < 0 && c->ownerPerson < 0 && !c->ownerPg &&
        !strcmp(x->tok[c->head].w, "side") && c->head + 1 < x->ntok && strcmp(x->tok[c->head + 1].w, "of")) {
        bool thing = false;
        for (int t = c->t0 - 1; t >= 0 && !thing; t--) {
            if (x->tok[t].punct == '.' || x->tok[t].punct == '!' || x->tok[t].punct == '?') break;
            thing = x->tok[t].entKind == 'p' && x->tok[t].entEnd > t;
        }
        if (thing) {
            c->nk = NK_OTHER;
            c->part = EP_NONE;
        }
    }
    /* "trails a fingertip along the spines", "the frames": a part each body has one of, many of
     * them and nobody's, are things' (a bookshelf's), not anyone's */
    if (c->nk == NK_PART && c->plural && c->det && c->owner < 0 && c->ownerPerson < 0 && !c->ownerPg &&
        (c->part == EP_BACK || c->part == EP_BODY || c->part == EP_CHEST || c->part == EP_HEAD || c->part == EP_NECK)) {
        c->nk = NK_OTHER;
        c->part = EP_NONE;
    }
    if (c->ownerPg == PG_IT && (c->nk == NK_OTHER || c->nk == NK_PART)) {
        /* "its lid", "its iron bands": a place on whatever "it" is */
        if (loc_noun(x->tok[c->head].w)) {
            c->nk = NK_IT;
            c->pg = PG_IT;
            c->ownerPg = 0;
        }
    }
    c->t0 = t0;
    return end;
}

static void build_chunks(Ctx *x)
{
    x->nch = 0;
    for (int i = 0; i < x->ntok && x->nch < MAX_CHUNK;) {
        Chunk *c = &x->ch[x->nch];
        const Tok *t = &x->tok[i];
        if (t->punct) {
            chunk_clear(c);
            c->kind = 'p';
            c->t0 = c->head = i;
            c->t1 = i + 1;
            x->nch++;
            i++;
            continue;
        }
        if (t->poss) { i++; continue; }
        int e = np_at(x, i, x->ntok, c);
        /* "she rocks against you", "I cup the back of her head": a bare noun right after whoever
         * does it (past an adverb: "she slowly rocks") is the verb, when there's a verb by that name */
        if (e == i + 1 && !c->det && c->owner < 0 && !c->ownerPg && (c->nk == NK_PROP || c->nk == NK_PART) &&
            is_verbish(t)) {
            int p = x->nch - 1;
            while (p >= 0 && x->ch[p].kind == 'w' && ends_with(x->tok[x->ch[p].head].w, "ly")) p--;
            const Chunk *s = p >= 0 ? &x->ch[p] : NULL;
            if (s && s->kind == 'n' && s->nk == NK_ACTOR && s->pc != PC_OBJ && s->pc != PC_POSS && !x->tok[i - 1].poss)
                e = i;
            /* ("her palm cradles the nape of his neck": after a hand, a "-s" with whose or what next) */
            const Tok *nx = i + 1 < x->ntok ? &x->tok[i + 1] : NULL;
            if (s && p == x->nch - 1 && s->kind == 'n' && s->nk == NK_PART && !s->plural &&
                (s->part == EP_HAND || s->part == EP_FINGER || s->part == EP_FIST) &&
                ends_with(t->w, "s") && !x->tok[i - 1].poss && nx && !nx->punct &&
                (is_det(nx->w) || nx->poss || nx->entEnd || pronoun(nx->w)))
                e = i;
        }
        if (e > i) {
            c->t1 = e;
            /* "clings to your hand and hair": both of them yours */
            const Chunk *o = x->nch >= 2 ? &x->ch[x->nch - 2] : NULL;
            if (o && c->nk == NK_PART && !c->det && c->owner < 0 && c->ownerPerson < 0 && !c->ownerPg && c->actor < 0 &&
                o->kind == 'n' && o->nk == NK_PART && (o->owner >= 0 || o->ownerPerson >= 0 || o->ownerPg) &&
                x->ch[x->nch - 1].kind == 'w' && !strcmp(x->tok[x->ch[x->nch - 1].head].w, "and") && c->t0 == i &&
                !(e < x->ntok && !x->tok[e].punct && is_verbish(&x->tok[e]))) {
                c->owner = o->owner;
                c->ownerPerson = o->ownerPerson;
                c->ownerPg = o->ownerPg;
                c->actor = o->actor;
            }
            x->nch++;
            i = e;
            continue;
        }
        chunk_clear(c);
        c->kind = 'w';
        c->t0 = c->head = i;
        c->t1 = i + 1;
        Chunk tmp;
        chunk_clear(&tmp);
        /* ("to grip your hip": not a grip of hers) */
        static const char *const TO_DO[] = { "grip", "grasp", "clutch", "clasp", "hold", "palm", "finger", "thumb", "knee", "elbow", "shoulder", "face", NULL };
        bool todo = i > 0 && !strcmp(x->tok[i - 1].w, "to") && in_list(t->w, TO_DO) && i + 1 < x->ntok && !x->tok[i + 1].punct &&
                    (is_det(x->tok[i + 1].w) || pronoun(x->tok[i + 1].w) || x->tok[i + 1].poss);
        if (!is_dirword(t->w) && !todo && noun_info(x, i, &tmp)) {
            tmp.kind = 'w';
            tmp.t0 = tmp.head = i;
            tmp.t1 = i + 1;
            tmp.noun = true;
            *c = tmp;
        }
        x->nch++;
        i++;
    }
}

/* ------------------------------------------------------------------ who's who */

static bool gender_is(const Ctx *x, int a, int pg)
{
    if (a < 0 || a >= x->cast->actorCount) return false;
    EmoteGender g = x->cast->actors[a].gender;
    return (pg == PG_HE && g == EMOTE_HE) || (pg == PG_SHE && g == EMOTE_SHE) || (pg == PG_THEY && g == EMOTE_THEY);
}

/* the chunk is "you", "your hand", "yourself": the narrator calling the player "you", which isn't
 * naming them some other way ("When you're close enough, he sits up" is someone else sitting up) */
static bool says_you(const Ctx *x, const Chunk *c)
{
    static const char *const YOU[] = { "you", "your", "yourself", "yours", NULL };
    for (int t = c->t0; t < c->t1; t++)
        if (in_list(x->tok[t].w, YOU)) return true;
    return false;
}

/* Could "he"/"she"/"they" be `a`? The narrator calls the player "you", so to the narrator a
 * third-person pronoun is the player only once it has named them some other way ("the
 * adventurer ... her focus is all on him"), or when nobody else in the room goes by it
 * ("Corvin's grin widens, and he leans back" with a male player is Corvin leaning). */
static bool you_here(const Ctx *x)
{
    static const char *const YOU[] = { "you", "your", "yourself", "yours", NULL };
    for (int k = x->sentC0; k < x->nch; k++) {
        const Chunk *c = &x->ch[k];
        if (c->kind == 'p' && k > x->sentC0 && strchr(".!?", x->tok[c->head].punct)) break;
        for (int i = c->t0; i < c->t1; i++)
            if (in_list(x->tok[i].w, YOU)) return true;
    }
    return false;
}
static bool word_at(const Ctx *x, int k, int c1, const char *w);
static bool pron_fits(const Ctx *x, int a, int pg)
{
    if (!gender_is(x, a, pg)) return false;
    if (x->firstPerson && a == x->me) return false;   /* "I take his hand": not my own */
    if (x->cast->speaker >= 0 || !x->cast->actors[a].player || x->youNamed) return true;
    /* in a position "his tongue" may well be the player's (not where the same sentence says "your") */
    if (x->inPos[a] && !you_here(x)) return true;
    for (int b = 0; b < x->cast->actorCount; b++)
        if (!x->cast->actors[b].player && gender_is(x, b, pg)) return false;
    return true;
}

/* pron_fits, or a pronoun the text has taken to calling them by ("her" for a man the model
 * thinks is a woman): only for someone else's part or someone done to, never for who's doing it */
static bool pron_fits_text(const Ctx *x, int a, int pg)
{
    if (pron_fits(x, a, pg)) return true;
    if (a < 0 || a >= EMOTE_MAX_ACTORS || a >= x->cast->actorCount || !pg || x->alsoPg[a] != pg) return false;
    return !(x->firstPerson && a == x->me);
}

static bool gender_exists(const Ctx *x, int pg)
{
    for (int a = 0; a < x->cast->actorCount; a++)
        if (gender_is(x, a, pg)) return true;
    return false;
}

static void push_recent(Ctx *x, int a)
{
    if (a < 0) return;
    int k = 0;
    int keep[8];
    keep[k++] = a;
    for (int i = 0; i < x->nrecent && k < 8; i++)
        if (x->recent[i] != a) keep[k++] = x->recent[i];
    memcpy(x->recent, keep, sizeof keep);
    x->nrecent = k;
}

/* "I'm struck and distracted by Mira's smile as she leans close": whoever a clause names, by
 * themself or by what's theirs, is who the next "she" is, whether or not the clause does anything */
static void names_come_up(Ctx *x, int c0, int c1, int subj)
{
    for (int k = c0; k < c1; k++) {
        const Chunk *c = &x->ch[k];
        int who = c->actor >= 0 ? c->actor : c->owner;   /* (a clause left unread hasn't had its parts looked up) */
        if (c->noun && (c->nk == NK_ACTOR || c->nk == NK_PART || c->nk == NK_ACTNOUN) && who >= 0 && who != subj)
            push_recent(x, who);
    }
}

/* someone other than `a`: another subject of this clause, whoever was mentioned last, "you" */
static int other_actor(const Ctx *x, int a)
{
    for (int i = 0; i < x->nsubj; i++)
        if (x->subj[i] != a) return x->subj[i];
    for (int i = 0; i < x->nrecent; i++)
        if (x->recent[i] != a) return x->recent[i];
    if (x->you >= 0 && x->you != a) return x->you;
    for (int i = 0; i < x->cast->actorCount; i++)
        if (i != a) return i;
    return a;
}

static int resolve_pron(Ctx *x, int pg, int pc, int subj, bool selfLikely)
{
    if (pg == PG_I || pg == PG_WE) return x->me >= 0 ? x->me : x->deflt;
    if (pg == PG_YOU) return x->you >= 0 ? x->you : x->deflt;
    if (pg == PG_NONE || pg == PG_IT) return -1;
    bool exists = gender_exists(x, pg);
    if (pc == PC_REFL) return subj >= 0 ? subj : x->deflt;
    if (pc == PC_SUBJ) {
        int run = x->nsubj ? x->subj[0] : -1;
        if (run >= 0 && (pron_fits(x, run, pg) || !exists)) return run;
        /* a character's message that opens on "She ..." before naming anyone: the one writing it,
         * who writes of themselves in the third person ("*She crosses her arms*" from Wren, in a
         * group where Mira had just spoken), not whoever the last message was about */
        if (run < 0 && x->me >= 0 && !x->firstPerson && x->nsubjHist == 0 &&
            x->nrecent <= (x->you >= 0 ? 1 : 0) && pron_fits(x, x->me, pg))
            return x->me;
        /* the narrator's next message: "He lines himself up" goes on with whoever the last one
         * was about (not the player it addresses) */
        if (run < 0 && x->lastSubj >= 0 && x->lastSubj < x->cast->actorCount && pron_fits(x, x->lastSubj, pg))
            return x->lastSubj;
        /* "William draws his sword while Mira holds the adventurer back. He kneels": the narrator's "he" goes on
         * with the last one doing things, before whoever was last done to. So does a character's
         * own message ("Mira glances past you toward Wren. She leans back on one hand": Mira), as
         * in a group chat, where the others are named all through it */
        for (int i = 0; i < x->nsubjHist; i++)
                if (pron_fits(x, x->subjHist[i], pg)) return x->subjHist[i];
        for (int i = 0; i < x->nrecent; i++)
            if (pron_fits(x, x->recent[i], pg)) return x->recent[i];
        /* nobody yet in this message: whoever the speaker was just with, then the last message's */
        if (x->me >= 0 && x->partner[x->me] >= 0 && x->partner[x->me] != x->me && pron_fits(x, x->partner[x->me], pg))
            return x->partner[x->me];
        for (int i = 0; i < x->ncarried; i++)
            if (x->carried[i] != x->me && pron_fits(x, x->carried[i], pg)) return x->carried[i];
        if (pron_fits(x, x->me, pg)) return x->me;
        for (int pass = 0; pass < 2; pass++)
            for (int a = 0; a < x->cast->actorCount; a++)
                if (pron_fits(x, a, pg) && (pass || !x->cast->actors[a].player)) return a;
        return run >= 0 ? run : x->deflt;
    }
    /* object or possessive */
    bool subjFits = subj >= 0 && (pron_fits(x, subj, pg) || !exists);
    /* ("I pause, my free hand just above her hip": in my own words, "her" isn't me) */
    if (x->firstPerson && subj >= 0 && subj == x->me && (pg == PG_HE || pg == PG_SHE)) subjFits = false;
    /* ("she glances up at his face", and nobody's said to be a he: not hers, it's the one nothing's
     * said about) */
    if (pc == PC_POSS && !exists && subj >= 0 && subj < x->cast->actorCount && (gender_is(x, subj, PG_HE) || gender_is(x, subj, PG_SHE)))
        for (int a = 0; a < x->cast->actorCount && subjFits; a++)
            if (a != subj && !gender_is(x, a, PG_HE) && !gender_is(x, a, PG_SHE)) subjFits = false;
    /* "moves up behind the adventurer, his hands settling on his shoulders": the one just named, not his own */
    if (pc == PC_POSS && selfLikely && x->you >= 0 && x->you != subj && x->clauseNo - x->youNamedClause <= 1 &&
        x->cast->speaker < 0 && pron_fits(x, x->you, pg))
        return x->you;
    if (pc == PC_POSS && subjFits && selfLikely) return subj;
    for (int i = 0; i < x->nrecent; i++)
        if (x->recent[i] != subj && pron_fits_text(x, x->recent[i], pg)) return x->recent[i];
    /* nobody in this message: whoever they were just with ("I stroke her thigh" after the
     * narrator had her climb into your lap), then whoever the last message was about */
    {
        int who = subj >= 0 ? subj : x->me;
        int pa = who >= 0 ? x->partner[who] : -1;
        if (pa >= 0 && pa != subj && pron_fits_text(x, pa, pg)) return pa;
        for (int i = 0; i < x->ncarried; i++)
            if (x->carried[i] != subj && pron_fits_text(x, x->carried[i], pg)) return x->carried[i];
    }
    if (pron_fits(x, x->you, pg) && x->you != subj) return x->you;
    if (pc == PC_OBJ || !subjFits) {
        for (int a = 0; a < x->cast->actorCount; a++)
            if (a != subj && pron_fits(x, a, pg)) return a;
    }
    /* "Pell steps aside to give them room": "them" isn't Pell (that'd be "themselves") */
    if (pc == PC_OBJ && x->you != subj && gender_is(x, x->you, pg)) return x->you;
    /* "I look at them" with nobody who goes by they: the others, not me ("themselves" would be) */
    if (pc == PC_OBJ && pg == PG_THEY && !exists) return other_actor(x, subj);
    if (subjFits) return subj;
    /* nobody fits as the narrator's "he" goes: still someone who is a "he" (the player, whom
     * it hasn't named yet), before anyone at all */
    for (int a = 0; a < x->cast->actorCount; a++)
        if (a != subj && gender_is(x, a, pg)) return a;
    return other_actor(x, subj);   /* nobody fits: someone's pronouns came out wrong */
}

static int resolve_person(Ctx *x, int person, int subj, bool asSubject)
{
    const LexWord *p = &LEX_PERSONS[person];
    if (p->b == PERSON_PLAYER) {
        for (int a = 0; a < x->cast->actorCount; a++)
            if (x->cast->actors[a].player) return a;
    }
    if (p->b == PERSON_OTHER) return other_actor(x, subj);
    int g = p->a == EMOTE_HE ? PG_HE : p->a == EMOTE_SHE ? PG_SHE : PG_NONE;
    for (int i = 0; i < x->nrecent; i++) {
        int a = x->recent[i];
        if ((asSubject || a != subj) && (!g || gender_is(x, a, g)) && !x->cast->actors[a].player) return a;
    }
    for (int pass = 0; pass < 2; pass++)
        for (int a = 0; a < x->cast->actorCount; a++)
            if ((asSubject || a != subj) && (!g || gender_is(x, a, g)) && (pass || !x->cast->actors[a].player)) return a;
    return asSubject ? x->deflt : other_actor(x, subj);
}

/* "his" for someone the text had been calling "her": it's back to their own pronoun */
static void note_called(Ctx *x, int a, int pg)
{
    if (a >= 0 && a < EMOTE_MAX_ACTORS && (pg == PG_HE || pg == PG_SHE) && gender_is(x, a, pg)) x->alsoPg[a] = 0;
}

/* the head of him, said of what's in someone's hand: "the slick head", "the sensitive head" */
static const char *const GROIN_HEAD_ADJS[] = { "sensitive", "slick", "swollen", "flushed", "leaking", "aching", "throbbing",
                                              "glistening", "engorged", "weeping", "dripping", "slippery", "swelling", NULL };
static const char *const GROIN_SHAPE[] = { "head", "tip", "shape", "length", "outline", "base", "root", NULL };
static const char *const GROIN_HAND[] = { "finger", "fingers", "hand", "hands", "fist", "grip", "palm", "thumb", "fingertips", NULL };
static const char *const GROIN_VERBS[] = { "stroke", "fondle", "pump", "jerk", "milk", "work", "squeeze", "tease", "rub", "palm",
                                         "grip", "grasp", "fist", NULL };
static const char *const CLOTH[] = { "cloth", "fabric", "clothes", "clothing", "trousers", "breeches", "pants", "leathers",
                                   "linen", "smallclothes", "material", NULL };
static const char *const GARMENTS[] = {
    "tunic", "robe", "cloak", "cape", "coat", "shirt", "dress", "skirt", "sash", "hem", "sleeve", "vest", "jerkin",
    "hood", "scarf", "collar", "fabric", "cloth", "clothes", "clothing", "garb", "gown", "blouse", "bodice", "chemise",
    "doublet", "trousers", "breeches", "pants", "leggings", "kilt", "loincloth", "hair", "braid", "ponytail", "mane",
    "curl", "strand", "fringe", "bang", "lock", "tress", "hat", "helm", "helmet", NULL
};

/* "him" meaning what of him is in someone's hand, once their hand's been there: "wrapping her
 * fingers around him", "stroking him through the cloth", "the slick head of him", "the shape of
 * him" (whose hand: the one doing it) */
static bool groin_him(Ctx *x, const Chunk *c, int who, int subj)
{
    if (who < 0 || who >= EMOTE_MAX_ACTORS || subj < 0 || subj >= EMOTE_MAX_ACTORS || who == subj) return false;
    if (c->pc == PC_SUBJ || c->pc == PC_POSS || c->pc == PC_REFL) return false;
    bool adj = false, shape = false;
    for (int t = c->t0; t < c->t1; t++) {
        adj |= in_list(x->tok[t].w, GROIN_HEAD_ADJS);
        shape |= in_list(x->tok[t].w, GROIN_SHAPE);
    }
    if (shape && adj) return true;   /* "the slick head of him" */
    if (x->lastGroin != who && x->handOn[subj] != who) return false;
    if (shape) return true;
    int p = c->t0 - 1;
    if (p >= 1 && !strcmp(x->tok[p].w, "of") && in_list(x->tok[p - 1].w, GROIN_SHAPE)) return true;   /* "the shape of him" */
    if (p >= 0 && !strcmp(x->tok[p].w, "around")) {
        /* fingers round him, not arms: "her arm loops around him" is a hold */
        bool hand = false, arm = false;
        for (int t = p - 1; t >= 0 && t >= p - 7 && !x->tok[t].punct; t--) {
            hand |= in_list(x->tok[t].w, GROIN_HAND);
            arm |= lem_has(&x->tok[t].lem, "arm");
        }
        if (hand && !arm) return true;
    }
    if (p >= 0) {
        int v = p;
        if (v >= 1 && (x->tok[v].poss || is_det(x->tok[v].w))) v = -1;
        if (v >= 0)
            for (int i = 0; GROIN_VERBS[i]; i++)
                if (lem_has(&x->tok[v].lem, GROIN_VERBS[i])) return true;
    }
    /* "him through the cloth" */
    int n = c->t1;
    if (n + 1 < x->ntok && !strcmp(x->tok[n].w, "through"))
        for (int t = n + 1; t < x->ntok && t <= n + 3; t++)
            if (in_list(x->tok[t].w, CLOTH)) return true;
    return false;
}

/* "the short hairs above your collar": a part nobody's named as whose, placed by someone's
 * part or clothes right after it, is theirs (-1: not that) */
static int whose_by_place(Ctx *x, const Chunk *c, int subj)
{
    static const char *const BY[] = { "at", "above", "below", "beneath", "under", "behind", "along", "near", NULL };
    /* (not what does things: "a hand at his collar" is the one doing it's) */
    switch (c->part) {
    case EP_HAND: case EP_FINGER: case EP_FIST: case EP_ARM: case EP_FOOT: case EP_LEG: case EP_KNEE: case EP_MOUTH:
    case EP_HEAD: case EP_EYES: return -1;
    default: break;
    }
    int k = (int)(c - x->ch);
    if (k + 2 >= x->nch) return -1;
    const Chunk *p = &x->ch[k + 1], *d = &x->ch[k + 2];
    if (p->kind != 'w' || p->t1 - p->t0 != 1 || !in_list(x->tok[p->t0].w, BY)) return -1;
    if (d->kind != 'n' || (d->nk != NK_PART && d->nk != NK_OTHER)) return -1;
    if (d->owner >= 0) return d->owner;
    if (d->ownerPerson >= 0) return resolve_person(x, d->ownerPerson, subj, false);
    if (d->ownerPg && d->ownerPg != PG_IT) return resolve_pron(x, d->ownerPg, PC_POSS, subj, false);
    return -1;
}

static bool holdable(const Ctx *x, int prop);

static void resolve_chunk(Ctx *x, Chunk *c, int subj, bool asSubject)
{
    if (!c->noun) return;
    switch (c->nk) {
    case NK_ACTOR:
        if (c->pg == PG_THEY && c->pc == PC_OBJ && !asSubject && x->nplural == 0) {
            /* "takes your hands and kisses them", "closes her eyes, then opens them" */
            int who = -1;
            EmotePart part = EP_NONE;
            EmoteSide side = ES_ANY;
            /* (some things named since the part: "tilts your chin up. Her hand moves to the laces
             * of her trousers, working them loose": the laces) */
            bool things = x->clauseNo - x->thingsClause <= 1 && x->thingsClause > x->partClause &&
                          x->thingsClause > x->ownPartClause;
            /* ("rests my palms on my thighs. I glance at the fire, then back to them": at the two of
             * them, not at my thighs) */
            bool gazeAt = c->t0 >= 1 && in_list(x->tok[c->t0 - 1].w, (const char *const[]){ "to", "at", "toward", "towards", "over", NULL });
            bool gazed = false, back = false;
            for (int t = c->t0 - 2; gazeAt && t >= 0 && t >= c->t0 - 9 && x->tok[t].punct != '.' && !gazed; t--) {
                gazed = lem_in(&x->tok[t].lem, (const char *const[]){ "look", "glance", "gaze", "stare", "peek", "peer", "glare", "smile", "grin", "nod", NULL });
                back |= !strcmp(x->tok[t].w, "back");
            }
            if (gazeAt && gazed && back) {
            } else if (things) {
            } else if (x->lastPartActor >= 0 && x->clauseNo - x->partClause <= 1) {
                who = x->lastPartActor;
                part = x->lastPart;
                side = x->lastPartSide;
            } else if (x->ownPartActor >= 0 && x->clauseNo - x->ownPartClause <= 1) {
                who = x->ownPartActor;
                part = x->ownPart;
                side = x->ownPartSide;
            }
            if (who >= 0) {
                c->nk = NK_PART;
                c->actor = who;
                c->part = part;
                c->side = side;
                c->plural = true;
                break;
            }
            /* "moves to the laces of her trousers, working them loose": those things, no one */
            if (x->clauseNo - x->thingsClause <= 1) {
                c->nk = NK_OTHER;
                c->actor = -1;
                break;
            }
        }
        /* (but "a moan breaks from her", "a laugh escapes him": a sound out of her is hers) */
        static const char *const OUT_OF[] = { "break", "escape", "spill", "tear", "rip", "burst", "slip", "rumble", "pour",
                                              "rise", "come", "leave", "wrench", "drag", "punch", NULL };
        bool outOf = false;
        for (int q = 0; OUT_OF[q] && c->t0 > 0 && !outOf; q++)
            outOf = lem_has(&x->tok[c->t0 - 1].lem, OUT_OF[q]) ||
                    (c->t0 > 1 && (!strcmp(x->tok[c->t0 - 1].w, "from") || !strcmp(x->tok[c->t0 - 1].w, "out_of")) && lem_has(&x->tok[c->t0 - 2].lem, OUT_OF[q]));
        /* ... and out of whoever the text is on: "Brann looks you over. A quiet laugh escapes him" */
        bool sound = false;
        if (outOf && !asSubject && c->pg && subj >= 0 && pron_fits(x, subj, c->pg)) {
            int k = (int)(c - x->ch) - 1;
            while (k > 0 && x->ch[k].kind == 'w') k--;
            sound = k >= x->sentC0 && x->ch[k].kind == 'n' && (x->ch[k].nk == NK_ACTNOUN || x->ch[k].nk == NK_OTHER) &&
                    (k == 0 || x->ch[k - 1].kind == 'p' || word_at(x, k - 1, x->nch, "and") || word_at(x, k - 1, x->nch, "as"));
        }
        /* "Mira's eyes flick to Wren's throat as she swallows": the throat's owner does */
        int throat = -1;
        if (asSubject && c->pg && c->t0 > 1 && c->t1 < x->ntok && !strcmp(x->tok[c->t0 - 1].w, "as") &&
            (lem_has(&x->tok[c->t1].lem, "swallow") || lem_has(&x->tok[c->t1].lem, "gulp")) && c - x->ch >= 2 && c[-2].kind == 'n' &&
            c[-2].nk == NK_PART && c[-2].part == EP_NECK && c[-2].actor >= 0 && pron_fits(x, c[-2].actor, c->pg))
            throat = c[-2].actor;
        /* "she reaches behind her", "looks back over his shoulder... behind him": behind herself */
        bool behindSelf = !asSubject && c->pg && subj >= 0 && c->t0 >= 2 && !strcmp(x->tok[c->t0 - 1].w, "behind") &&
                          lem_in(&x->tok[c->t0 - 2].lem, (const char *const[]){ "reach", "glance", "look", "gesture", "wave", "point", "grope", NULL }) &&
                          pron_fits(x, subj, c->pg) && !(x->firstPerson && subj == x->me);
        /* "picks up the dice, shakes them once in a loose fist, then sets them down": the dice,
         * things named in this sentence with no one named since */
        bool things = false;
        if (!asSubject && c->pg == PG_THEY && c->pc != PC_REFL)
            for (const Chunk *k = c - 1; k >= x->ch + x->sentC0 && !things; k--) {
                if (k->kind != 'n') continue;
                if (k->nk == NK_ACTOR && !(k->pg && k->pc == PC_SUBJ) && k->actor != subj) break;
                /* (past "in a loose fist"; "her hands", though, may be what they are) */
                if ((k->nk == NK_PART && (k->plural || k->both)) || k->nk == NK_PROP) break;
                if (k->nk == NK_OTHER && k->head >= 0 && !k->ownerPg && k->owner < 0) {
                    static const char *const MANY[] = { "dice", "coins", "cards", "bones", "stones", "pebbles", "keys", "papers", "notes", "maps",
                                                        "berries", "sweets", "flowers", "beads", "gems", "pieces", "scraps", "tokens", "chips",
                                                        "letters", "pages", "sticks", "twigs", "herbs", "nuts", "seeds", "cups", "mugs", NULL };
                    if (in_list(x->tok[k->head].w, MANY)) things = true;
                }
            }
        if (things) {
            c->nk = NK_IT;
            c->actor = -1;
            c->prop = -1;
        }
        else if (sound) c->actor = subj;
        else if (throat >= 0) c->actor = throat;
        else if (behindSelf) c->actor = subj;
        else if (c->pg) c->actor = resolve_pron(x, c->pg, asSubject ? PC_SUBJ : (c->pc == PC_SUBJOBJ ? PC_OBJ : c->pc), subj, false);
        else if (c->person >= 0) c->actor = resolve_person(x, c->person, subj, asSubject);
        /* "She ... holding her there" with only one woman in the room: a "her" done to isn't who's
         * doing it (that'd be "herself"), so it's the other one, whom the text calls "her" (a slip
         * of the model's; "looks around her" is still her own surroundings) */
        if (c->pg && !asSubject && (c->pc == PC_OBJ || c->pc == PC_SUBJOBJ) && (c->pg == PG_HE || c->pg == PG_SHE) &&
            subj >= 0 && c->actor == subj && c->t0 > 0 && !in_list(x->tok[c->t0 - 1].w, AROUND_WORDS) && !outOf) {
            int alt = -1;
            for (int i = 0; i < x->nrecent && alt < 0; i++)
                if (x->recent[i] != subj) alt = x->recent[i];
            if (alt < 0) alt = other_actor(x, subj);
            if (alt >= 0 && alt != subj && !gender_is(x, alt, c->pg) && alt < EMOTE_MAX_ACTORS) {
                c->actor = alt;
                x->alsoPg[alt] = c->pg;
            }
        }
        note_called(x, c->actor, c->pg);
        if (!asSubject && groin_him(x, c, c->actor, subj)) {
            c->nk = NK_PART;
            c->part = EP_GROIN;
            x->lastGroin = c->actor;
        }
        break;
    case NK_PART:
    case NK_ACTNOUN:
    case NK_OTHER:
        /* "the obvious outline pressing beneath her skirt": what's under them */
        if (c->nk == NK_OTHER && in_list(x->tok[c->head].w, GROIN_SHAPE) && c->owner < 0 && c->ownerPerson < 0 && !c->ownerPg)
            for (int t = c->t1; t < x->ntok && t <= c->t1 + 4 && !x->tok[t].punct; t++)
                if (in_list(x->tok[t].w, CLOTH) && t > 0 && (x->tok[t - 1].poss || pronoun(x->tok[t - 1].w))) {
                    const Pron *pw = pronoun(x->tok[t - 1].w);
                    int who = pw && pw->pg != PG_IT ? resolve_pron(x, pw->pg, PC_POSS, subj, false) : -1;
                    if (who >= 0 && who != subj) {
                        c->nk = NK_PART;
                        c->part = EP_GROIN;
                        c->actor = c->owner = who;
                        x->lastGroin = who;
                        return;
                    }
                }
        /* "the front of his breeches": what's there */
        if (c->nk == NK_PART && c->part == EP_HIP && in_list(x->tok[c->head].w, CLOTH))
            for (int t = c->t0; t < c->head; t++)
                if (!strcmp(x->tok[t].w, "front")) c->part = EP_GROIN;
        /* "the sensitive head", "the slick tip": no one's own head */
        if (c->nk == NK_PART && c->part == EP_HEAD && c->owner < 0 && c->ownerPerson < 0 && !c->ownerPg)
            for (int t = c->t0; t < c->t1; t++)
                if (in_list(x->tok[t].w, GROIN_HEAD_ADJS)) c->part = EP_GROIN;
        if (c->owner >= 0) c->actor = c->owner;
        else if (c->ownerPerson >= 0) c->actor = resolve_person(x, c->ownerPerson, subj, asSubject);
        else if (c->ownerPg && c->ownerPg != PG_IT) {
            /* "she lets her head fall back": what someone lets go a certain way is their own */
            bool let = c->t0 > 0 && (lem_has(&x->tok[c->t0 - 1].lem, "let") || lem_has(&x->tok[c->t0 - 1].lem, "allow"));
            /* "her own thigh": the one doing it, whoever else the text calls "her" */
            bool own = false;
            for (int t = c->t0; t < c->t1 && !own; t++) own = !strcmp(x->tok[t].w, "own");
            /* "her hand slides from her thigh", "her other hand moves to the laces of her
             * trousers": where a hand comes from, and the clothes it works at, are its owner's */
            if (x->handSubj && !asSubject && ((c->t0 > 0 && !strcmp(x->tok[c->t0 - 1].w, "from")) ||
                                              in_list(x->tok[c->head].w, CLOTH)))
                own = true;
            /* ("presses a palm to her own chest", just after touching the player's cheek: hers) */
            bool ownWord = false;
            for (int t = c->t0; t < c->t1 && !ownWord; t++) ownWord = !strcmp(x->tok[t].w, "own");
            /* "taps a gauntleted finger against his breastplate", "unbuckles his belt": what one
             * wears, said with a "his" that fits the one doing it, is theirs (someone else's is
             * "your robe", or named); not after another "his" in the clause ("crosses his arms
             * over his breastplate" goes with the arms) */
            static const char *const WORN[] = { "breastplate", "armor", "armour", "cuirass", "belt", "buckle", "vest", "tunic",
                                                "doublet", "jerkin", "sash", "gauntlet", "gauntlets", "bracer", "bracers", NULL };
            bool otherPoss = false;
            for (int t = c->t0 - 1; t >= 0 && !x->tok[t].punct && !otherPoss; t--)
                otherPoss = in_list(x->tok[t].w, (const char *const[]){ "his", "her", "their", NULL });
            if (!asSubject && in_list(x->tok[c->head].w, WORN) && !x->handSubj && !otherPoss) own = true;
            /* ("sits down, unbuckling the strap at her shoulder": hers, whoever was looked at last) */
            static const char *const FASTENING[] = { "strap", "straps", "buckle", "buckles", "clasp", "clasps", "button", "buttons",
                                                     "lace", "laces", "fastening", "fastenings", "tie", "ties", NULL };
            if (!asSubject && c->nk == NK_PART && c->t0 > 1 && !x->handSubj && !otherPoss &&
                (!strcmp(x->tok[c->t0 - 1].w, "at") || !strcmp(x->tok[c->t0 - 1].w, "on")) &&
                in_list(x->tok[c->t0 - 2].w, FASTENING)) own = true;
            /* "leans back against the table with his legs spread", "waits with her arms crossed": how
             * the one doing it is ("plays with her hair" may be anyone's) */
            static const char *const AT_WITH[] = { "play", "toy", "fiddle", "mess", "help", "do", NULL };
            if (!asSubject && c->t0 > 1 && !strcmp(x->tok[c->t0 - 1].w, "with") && !x->tok[c->t0 - 2].punct &&
                !lem_in(&x->tok[c->t0 - 2].lem, AT_WITH) && subj >= 0 && pron_fits(x, subj, c->ownerPg)) own = true;
            /* "his cloak down around his thighs", "her hair falling over her shoulders": one his, one
             * her (a hand of his on "his shoulder" may well be on someone else's) */
            if (!asSubject && subj >= 0 && c->nk == NK_PART && pron_fits(x, subj, c->ownerPg))
                for (const Chunk *k = c - 1; k >= x->ch && k->kind != 'p' && !own; k--)
                    own = k->kind == 'n' && k->ownerPg == c->ownerPg && (k == x->ch || k[-1].kind == 'p') &&
                          (k->nk == NK_OTHER || (k->nk == NK_PART && (k->part == EP_HAIR || in_list(x->tok[k->head].w, GARMENTS) || in_list(x->tok[k->head].w, CLOTH))));
            /* "slides her fingers into his hair", "runs her hand over his chest": a hand sent
             * somewhere is the one sending it's, whoever else the text calls "her" */
            int after = c->t1 + (c->t1 + 1 < x->ntok && ends_with(x->tok[c->t1].w, "ly") && !x->tok[c->t1 + 1].punct ? 1 : 0);
            if (!asSubject && !own && subj >= 0 && c->nk == NK_PART && pron_fits(x, subj, c->ownerPg) && c->t1 < x->ntok &&
                (c->part == EP_HAND || c->part == EP_FINGER || c->part == EP_FIST || c->part == EP_ARM) &&
                in_list(x->tok[after].w, (const char *const[]){ "into", "over", "onto", "along", "through", "across", "against",
                                                               "under", "beneath", "around", "round", "up", "down", "to",
                                                               "higher", "lower", "further", "a_little", "a_bit", "slightly", NULL }))
                own = true;   /* (and "moving her palm a little further") */
            /* "raps a knuckle against his arm", "drums her nails on her thigh": a finger tapped on
             * one's own arm (on someone else's it'd be "taps his arm") */
            if (!asSubject && !own && subj >= 0 && c->nk == NK_PART && pron_fits(x, subj, c->ownerPg) && c->t0 >= 3 &&
                in_list(x->tok[c->t0 - 1].w, (const char *const[]){ "against", "on", NULL }) &&
                in_list(x->tok[c->t0 - 2].w, (const char *const[]){ "finger", "fingers", "fingertip", "fingertips", "nail", "nails",
                                                                   "knuckle", "knuckles", "claw", "claws", NULL })) {
                for (int t = c->t0 - 3; t >= 0 && t >= c->t0 - 5 && !x->tok[t].punct && !own; t--)
                    own = lem_in(&x->tok[t].lem, (const char *const[]){ "tap", "drum", "rap", "thrum", NULL });
            }
            /* "hides her face in her hands", "hides his head between his palms": the face's own */
            if (!asSubject && !own && subj >= 0 && c->nk == NK_PART && pron_fits(x, subj, c->ownerPg) && c > x->ch + 1 &&
                (c->part == EP_HAND || c->part == EP_FINGER) && c[-1].kind == 'w' &&
                in_list(x->tok[c[-1].t0].w, (const char *const[]){ "in", "into", "between", "behind", NULL }) && c[-2].kind == 'n' &&
                c[-2].nk == NK_PART && (c[-2].part == EP_FACE || c[-2].part == EP_HEAD || c[-2].part == EP_EYES) && c[-2].ownerPg == c->ownerPg)
                own = true;
            /* ("two fingers drumming idly on his knee": the finger first, then what it taps) */
            if (!asSubject && !own && subj >= 0 && c->nk == NK_PART && pron_fits(x, subj, c->ownerPg) && c->t0 >= 3 &&
                in_list(x->tok[c->t0 - 1].w, (const char *const[]){ "against", "on", "upon", NULL })) {
                int t = c->t0 - 2;
                if (t > 0 && ends_with(x->tok[t].w, "ly")) t--;
                if (t > 0 && lem_in(&x->tok[t].lem, (const char *const[]){ "tap", "drum", "rap", "thrum", NULL }) &&
                    in_list(x->tok[t - 1].w, (const char *const[]){ "finger", "fingers", "fingertip", "fingertips", "nail", "nails",
                                                                   "knuckle", "knuckles", "claw", "claws", NULL }))
                    own = true;
            }
            /* ("before sliding her hand slowly": the one sliding it, whoever else she is with) */
            if (!asSubject && !own && subj >= 0 && c->nk == NK_PART && pron_fits(x, subj, c->ownerPg) && c->t0 > 1 &&
                (c->part == EP_HAND || c->part == EP_FINGER || c->part == EP_FIST) &&
                lem_in(&x->tok[c->t0 - 1].lem, (const char *const[]){ "slide", "slip", "run", "trail", "pump", "snake", "ease", NULL }))
                own = true;
            /* "catches his wrist and brings it down onto her thigh": where one guides
             * someone else's hand to, said with a "her" that fits her, is on her */
            if (!asSubject && !own && subj >= 0 && pron_fits(x, subj, c->ownerPg)) {
                static const char *const GUIDE[] = { "guide", "bring", "lead", "draw", "pull", "press", "place", "put", "move",
                                                     "push", "lift", "set", "lay", "tug", "drag", NULL };
                for (int t = c->t0 - 2; t >= 0 && t >= c->t0 - 10 && !x->tok[t].punct && !own; t--)
                    own = lem_in(&x->tok[t].lem, GUIDE) && (!strcmp(x->tok[t + 1].w, "it") || !strcmp(x->tok[t + 1].w, "them"));
            }
            /* "his fingers move from her shoulder up to her neck": a hand going on from someone
             * is on them still, if the "his" fits them */
            int was = -1;
            if (x->handSubj && !asSubject && !own && !ownWord && !let && c->nk == NK_PART && subj >= 0 && subj < EMOTE_MAX_ACTORS &&
                !gender_is(x, subj, c->ownerPg)) {   /* (a "her" that may be her own is left to resolve_pron) */
                EmoteRef r = x->touchTarget[subj].kind == ER_ACTOR ? x->touchTarget[subj] : x->touchOn[subj];
                if (r.kind == ER_ACTOR && r.id != subj && r.id >= 0 && gender_is(x, r.id, c->ownerPg) && !(x->firstPerson && r.id == x->me))
                    was = r.id;   /* (the player too: it's him the hand's on) */
            }
            if (was >= 0) c->actor = was;
            else if (ownWord && !asSubject && subj >= 0 && pron_fits(x, subj, c->ownerPg)) c->actor = subj;
            else c->actor = resolve_pron(x, c->ownerPg, asSubject ? PC_SUBJ : PC_POSS, subj, (c->partFlags & 2) != 0 || let || own);
            /* "Wren shifts by the bookshelf ... Her fingers tighten in your hair", in Mira's own
             * message: the hand on you is the one who's been touching you (the speaker), not the
             * woman last named across the room, unless this sentence names her */
            if (asSubject && c->nk == NK_PART && (c->part == EP_HAND || c->part == EP_FINGER || c->part == EP_FIST) &&
                x->me >= 0 && x->me < EMOTE_MAX_ACTORS && !x->firstPerson && c->actor >= 0 && c->actor < EMOTE_MAX_ACTORS &&
                c->actor != x->me && pron_fits(x, x->me, c->ownerPg)) {
                int pl = -1;
                for (int a = 0; a < x->cast->actorCount; a++)
                    if (x->cast->actors[a].player) pl = a;
                bool toYou = false, named = false;
                for (int t = c->t1; t < x->ntok && !x->tok[t].punct && !toYou; t++)
                    toYou = !strcmp(x->tok[t].w, "your") || !strcmp(x->tok[t].w, "you");
                for (const Chunk *k = x->ch + x->sentC0; k < c && !named; k++)
                    named = k->kind == 'n' && k->nk == NK_ACTOR && k->actor == c->actor && !k->pg;
                /* (the speaker on you in this message, or the one last with you; the other not) */
                bool meOn = x->touchTarget[x->me].kind == ER_ACTOR && x->touchTarget[x->me].id == pl;
                bool herOn = x->touchTarget[c->actor].kind == ER_ACTOR && x->touchTarget[c->actor].id == pl;
                /* ("Wren crosses to you. Her fingers brush your hair": she came over to do it) */
                for (int i = 0; i < x->out->count && !herOn; i++) {
                    const EmoteCmd *o = &x->out->cmds[i];
                    herOn = o->actor == c->actor && (o->action == EA_MOVE || o->action == EA_APPROACH) &&
                            o->target.kind == ER_ACTOR && o->target.id == pl;
                }
                if (pl >= 0 && pl != c->actor && toYou && !named && !herOn &&
                    (meOn || (x->partner[x->me] == pl && x->partner[c->actor] != pl)))
                    c->actor = x->me;
            }
            note_called(x, c->actor, c->ownerPg);
        }
        /* "the short hairs above your collar", "the skin at his nape": whoever's collar it is */
        else if (c->nk == NK_PART && !asSubject && c->det && (c->actor = whose_by_place(x, c, subj)) >= 0) {
        }
        /* a groin with no owner given: the one whose groin was named last, the one their hand's
         * on, or whom they're in a position with */
        else if (c->nk == NK_PART && c->part == EP_GROIN && !asSubject && subj >= 0 && subj < EMOTE_MAX_ACTORS &&
                 x->lastGroin >= 0 && x->lastGroin != subj)
            c->actor = x->lastGroin;
        else if (c->nk == NK_PART && c->part == EP_GROIN && !asSubject && subj >= 0 && subj < EMOTE_MAX_ACTORS &&
                 x->handOn[subj] >= 0 && x->handOn[subj] != subj)
            c->actor = x->handOn[subj];
        else if (c->nk == NK_PART && c->part == EP_GROIN && !asSubject && subj >= 0 && subj < EMOTE_MAX_ACTORS &&
                 x->inPos[subj] && x->partner[subj] >= 0 && x->partner[subj] != subj)
            c->actor = x->partner[subj];
        else c->actor = -1;
        /* "the shape straining beneath his clothes", "pressing against the bulge under his
         * trousers": what's under them */
        if (c->nk == NK_PART && c->part == EP_BODY && in_list(x->tok[c->head].w, CLOTH) && c->actor >= 0 && c->actor != subj &&
            c->t0 > 0 && (!strcmp(x->tok[c->t0 - 1].w, "beneath") || !strcmp(x->tok[c->t0 - 1].w, "under") ||
                          !strcmp(x->tok[c->t0 - 1].w, "underneath")))
            for (int t = c->t0 - 2; t >= 0 && t >= c->t0 - 4 && !x->tok[t].punct; t--)
                if (in_list(x->tok[t].w, GROIN_SHAPE) || !strcmp(x->tok[t].w, "bulge") || lem_has(&x->tok[t].lem, "strain"))
                    c->part = EP_GROIN;
        if (c->nk == NK_PART && c->part == EP_GROIN && c->actor >= 0) x->lastGroin = c->actor;
        break;
    case NK_IT: {
        c->prop = (subj >= 0 && x->held[subj] >= 0) ? x->held[subj] : x->lastProp;
        /* "sits on the crate ... pulls a thin leather cord from her belt, then holds it up": the
         * cord, a small thing named in this sentence, not the crate from before */
        static const char *const SMALL[] = { "cord", "rope", "string", "ribbon", "strap", "thong", "chalk", "coin", "key", "ring", "stone",
                                             "blanket", "fur", "pelt", "towel", "sheet", "shawl", "scarf", "quilt", "rug",
                                             "pebble", "feather", "flower", "card", "dice", "die", "token", "pendant", "locket", "necklace",
                                             "bracelet", "charm", "scrap", "cloth", "rag", "bandage", "needle", "thread", "comb", "brush",
                                             "letter", "note", "scroll", "vial", "potion", "trinket", NULL };
        /* (or the sentence before: "takes out a second blanket. She shakes it out once") */
        if (c->prop >= 0 && !(subj >= 0 && x->held[subj] == c->prop))
            for (const Chunk *k = c - 1, *lo = x->ch + x->sentC0; k >= x->ch; k--) {
                if (k < lo && k->kind == 'p' && strchr(".!?", x->tok[k->t0].punct) && k < lo - 1) break;
                if (k->kind != 'n') continue;
                if (k->nk == NK_PROP && k->prop == c->prop) break;
                if (k->nk == NK_OTHER && k->head >= 0 && in_list(x->tok[k->head].w, SMALL)) {
                    c->prop = -1;
                    break;
                }
            }
        /* "He leans back against the crate. '...' She tsks, reaching for it": someone else's
         * crate, from before a line was said, is not what she reaches for (the line said what) */
        if ((subj < 0 || x->held[subj] < 0) && c->prop >= 0 && x->lastPropSaid < x->nsaid && x->lastPropBy != subj &&
            !holdable(x, c->prop))
            c->prop = -1;
        /* "closes the door and leans against it" */
        if ((subj < 0 || x->held[subj] < 0) && x->lastPartActor < 0 && x->lastSurface != EMS_NONE && x->lastPropSaid == x->nsaid) {
            c->nk = NK_SURFACE;
            c->surface = x->lastSurface;
            c->prop = -1;
        }
        /* "rocks into your touch, chasing it": the feeling, not the hand */
        static const char *const CHASE[] = { "chase", "seek", "hunt", NULL };
        bool chased = c->t0 > 0 && lem_in(&x->tok[c->t0 - 1].lem, CHASE);
        /* "fidgets with her vest ... reaches for the waterskin and takes a sip. When she lowers
         * it": the waterskin, named since the vest */
        static const char *const HELD[] = { "waterskin", "wineskin", "canteen", "flask", "bottle", "bowl", "cup", "mug", "goblet", "tankard",
                                            "glass", "jar", "ladle", "spoon", "knife", "dagger", "key", "coin", "letter", "note", "map",
                                            "scroll", "book", "pipe", "skull", "candle", "lantern", "torch", "apple", "bread", NULL };
        for (const Chunk *k = c - 1; k >= x->ch && !chased; k--) {
            if (k->kind != 'n') continue;
            if (k->nk == NK_PART || k->nk == NK_PROP || k->nk == NK_IT) break;
            if (k->nk == NK_OTHER && k->head >= 0 && in_list(x->tok[k->head].w, HELD)) chased = true;
        }
        if ((subj < 0 || x->held[subj] < 0) && x->lastPartActor >= 0 && !chased) {
            /* "takes your hand and kisses it", "grabs your shoulders and shakes it" */
            c->nk = NK_PART;
            c->actor = x->lastPartActor;
            c->part = x->lastPart;
            c->side = x->lastPartSide;
            c->prop = -1;
            /* ("takes her hand and presses it to his chest": hers, there) */
            if (c->part == EP_HAND || c->part == EP_FINGER || c->part == EP_FIST) c->partFlags |= 1;
        }
        break;
    }
    default:
        break;
    }
}

/* ------------------------------------------------------------------ clauses and subjects */

static bool actorish(const Chunk *c)
{
    return c->kind == 'n' && (c->nk == NK_ACTOR || c->nk == NK_GROUP);
}

static bool subject_pronoun(const Chunk *c)
{
    return c->kind == 'n' && c->nk == NK_ACTOR && c->pg && (c->pc == PC_SUBJ || c->pc == PC_SUBJOBJ);
}

static bool skip_lead(const Ctx *x, const Chunk *c);

static SynForm verb_at(const Ctx *x, int k, int c0);
static bool word_at(const Ctx *x, int k, int c1, const char *w);
static const char *chunk_word(const Ctx *x, int k);
static bool only_denies(const Ctx *x, int a, int b);
static bool prep_at(const Ctx *x, int k);
static bool word_at(const Ctx *x, int k, int c1, const char *w);

static bool splitter(Ctx *x, int k, int c0, int c1, char *kind)
{
    const Chunk *c = &x->ch[k];
    if (c->kind != 'w') return false;
    const char *w = x->tok[c->head].w;
    if (in_list(w, SPLIT_SEQ)) {
        bool prep = !strcmp(w, "before") || !strcmp(w, "after") || !strcmp(w, "until") || !strcmp(w, "till");
        /* ("before William leaves": a clause, "before William": a place) */
        if (prep && k + 2 < c1 && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR &&
            verb_at(x, k + 2, k + 1) == SV_FINITE && !(k > c0 && only_denies(x, k - 1, k))) {
            *kind = 's';
            return true;
        }
        /* ("until you're standing between his knees") */
        if (prep && k + 2 < c1 && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR && x->tok[x->ch[k + 1].t1 - 1].be) {
            *kind = 's';
            return true;
        }
        /* ("Before William, who is sitting, stands, ...": his standing is still to come) */
        if (prep && k == c0 && k + 3 < c1 && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR &&
            word_at(x, x->ch[k + 2].kind == 'p' ? k + 3 : k + 2, c1, "who")) {
            *kind = 's';
            return true;
        }
        if (prep && k + 1 < c1 && x->ch[k + 1].kind == 'n' && !subject_pronoun(&x->ch[k + 1])) {
            /* "until her forehead nearly touches his": a body part doing something is a clause (a
             * person isn't split off: "not before the adventurer catches it" leaves the subject be) */
            if (x->ch[k + 1].nk != NK_PART) return false;
            int j = k + 2;
            while (j < c1 && x->ch[j].kind == 'w' && skip_lead(x, &x->ch[j])) j++;
            if (!(j < c1 && x->ch[j].kind == 'w' && is_verbish(&x->tok[x->ch[j].head]) && !is_func(x->tok[x->ch[j].head].w)))
                return false;
        }
        *kind = 's';
        return true;
    }
    /* "Only once you stand close enough ... does she allow her gaze to drift": the inverted "does
     * she" starts the sentence's main clause, with a subject of its own */
    if ((!strcmp(w, "does") || !strcmp(w, "did")) && k > c0 && k + 1 < c1 && x->ch[k + 1].kind == 'n' &&
        x->ch[k + 1].nk == NK_ACTOR && x->ch[k + 1].pc != PC_OBJ && x->ch[k + 1].pc != PC_POSS &&
        !actorish(&x->ch[k - 1])) {
        *kind = 'p';
        return true;
    }
    if (in_list(w, SPLIT_PAR)) {
        /* ("takes her a while to stand") */
        if (!strcmp(w, "while") && c->t0 > 0 && (!strcmp(x->tok[c->t0 - 1].w, "a") || !strcmp(x->tok[c->t0 - 1].w, "little"))) return false;
        /* "so angry that ...", "bows so low": how much */
        if (!strcmp(w, "so") && k > c0 && k + 1 < c1 && x->ch[k + 1].kind == 'w' && strcmp(chunk_word(x, k + 1), "that") &&
            strcmp(chunk_word(x, k + 1), "does") && strcmp(chunk_word(x, k + 1), "did") && strcmp(chunk_word(x, k + 1), "is") &&
            (word_at(x, k - 1, c1, "is") || word_at(x, k - 1, c1, "was") || verb_at(x, k + 1, k + 1) == SV_NONE))
            return false;
        /* "she hasn't yet bid you kneel": "not yet", not "and yet" */
        if (!strcmp(w, "yet") && c->t0 > 0 &&
            (x->tok[c->t0 - 1].neg || !strcmp(x->tok[c->t0 - 1].w, "not") || !strcmp(x->tok[c->t0 - 1].w, "never")))
            return false;
        if ((!strcmp(w, "and") || !strcmp(w, "or")) && k > c0 && k + 1 < c1 && actorish(&x->ch[k - 1]) &&
            actorish(&x->ch[k + 1]) && !subject_pronoun(&x->ch[k + 1]) &&
            /* (but "smiles at William and William at her") */
            !(k - 2 >= c0 && k + 3 <= c1 && x->ch[k - 2].kind == 'w' && x->ch[k + 2].kind == 'w' && prep_at(x, k + 2) &&
              !strcmp(x->tok[x->ch[k - 2].head].w, x->tok[x->ch[k + 2].head].w)))
            return false;   /* "William and Mira" */
        if (!strcmp(w, "and") && k - 2 >= c0 && k + 1 < c1 && x->ch[k - 1].kind == 'n' && x->ch[k + 1].kind == 'n' &&
            !subject_pronoun(&x->ch[k + 1]) && x->ch[k - 2].kind == 'w' && !strcmp(x->tok[x->ch[k - 2].head].w, "between"))
            return false;   /* "between the adventurer and the door" */
        *kind = 'p';
        return true;
    }
    return false;
}

/* "halts close enough that you must look up at him": the "that" clause has a subject of its own */
static bool that_clause(Ctx *x, int k, int c1)
{
    const Chunk *c = &x->ch[k];
    if (c->kind != 'n' || c->nk != NK_ACTOR || c->t1 - c->t0 < 2) return false;
    const char *w = x->tok[c->t0].w;
    if (strcmp(w, "that") && strcmp(w, "so")) return false;
    return k + 1 < c1 && x->ch[k + 1].kind == 'w';
}

/* "stops at your side, close enough that his voice drops near your ear", "near enough that her
 * thighs nearly brush your knees": what comes after the "that" is a clause about that thing (k:
 * the "that"), and the "close enough" stays with the move */
static bool enough_that(Ctx *x, int k, int c1)
{
    const Chunk *c = &x->ch[k];
    if (c->kind != 'w' || strcmp(x->tok[c->head].w, "that") || k < 1 || k + 2 >= c1) return false;
    const Chunk *e = &x->ch[k - 1], *o = &x->ch[k + 1];
    if (e->kind != 'w' || (strcmp(x->tok[e->head].w, "enough") && strcmp(x->tok[e->head].w, "just_enough"))) return false;
    if (o->kind != 'n' || !o->noun || (o->nk != NK_PART && o->nk != NK_OTHER)) return false;
    int j = k + 2;
    while (j < c1 && x->ch[j].kind == 'w' && skip_lead(x, &x->ch[j])) j++;
    return j < c1 && x->ch[j].kind == 'w' && is_verbish(&x->tok[x->ch[j].head]);
}

/* "aimed half at you, half at the woman standing near the bookshelf": the one standing there is
 * the woman, so what she's doing is a clause of its own, about her (k: the "standing") */
static bool described_actor(Ctx *x, int k, int start, int c1)
{
    static const char *const PREPS[] = { "at", "to", "toward", "towards", "on", "upon", "with", "over", "past", NULL };
    static const char *const POSTURE[] = { "standing", "sitting", "seated", "kneeling", "leaning", "lounging", "lying",
                                           "perched", "crouching", "crouched", "reclining", "sprawled", "slumped",
                                           "waiting", "hovering", "lingering", "hanging", NULL };
    if (k - 2 < start || k >= c1) return false;
    const Chunk *c = &x->ch[k - 1], *p = &x->ch[k - 2], *v = &x->ch[k];
    if (c->kind != 'n' || c->nk != NK_ACTOR || c->pg) return false;
    if (p->kind != 'w' || !in_list(x->tok[p->t1 - 1].w, PREPS)) return false;
    return v->kind == 'w' && in_list(x->tok[v->t0].w, POSTURE);
}

static bool skip_lead(const Ctx *x, const Chunk *c)
{
    if (c->kind != 'w') return false;
    const Tok *t = &x->tok[c->head];
    if (ends_with(t->w, "ly") && !is_verbish(t)) return true;
    if (word_in(LEX_CUES, &t->lem) && !is_verbish(t)) return true;
    static const char *const lead[] = { "now", "also", "still", "just", "then", "and", "finally", "once", "again",
                                        "even", "only", "almost", "does", "did", NULL };
    return in_list(t->w, lead);
}

/* Is it a thing that does the clause's verb, past the words that open it? "At last the bars sink into the
 * floor", "behind her the door shuts", "from the shelf a book falls", "the two crates sit open", "dust
 * falls from the ceiling", "..., which bow and rise with the flame". Not a hand or a sleeve: those are
 * someone's. */
static bool thing_does(const Ctx *x, const Clause *cl)
{
    static const char *const LEAD[] = { "at_last", "suddenly", "somewhere", "then", "now", "just", "before", "after", "as", "when", "while",
                                        "until", "till", "where", "and", "but", "the", "all_at_once", "at_once", "eventually", "slowly",
                                        "above", "below", "overhead", "nearby", "outside", "far", "once", "still", "even", "gradually",
                                        "immediately", "instantly", "abruptly", "one_by_one", NULL };
    static const char *const FROM[] = { "from", "behind", "above", "below", "beneath", "under", "with", "on", "in", "at", "near", "beside", "by",
                                        "around", "across", "over", "beyond", "inside", "outside", "through", "between", "against", "along",
                                        "in_front_of", "next_to", "before", "to", NULL };
    static const char *const MASS[] = { "dust", "water", "smoke", "rain", "steam", "snow", "ash", "sand", "wind", "mist", "fog", "light",
                                        "silence", "darkness", "torchlight", "candlelight", "firelight", "moonlight", "sunlight", "lamplight",
                                        "wax", "embers", "sparks", "shadows", "leaves", "thunder", "flames", NULL };
    int k = cl->c0;
    if (k >= cl->c1 || x->ch[k].kind == 'p') return false;
    /* "the torchlight shivers", read as one thing: a shiver, but the light's */
    if (x->ch[k].kind == 'n' && x->ch[k].nk == NK_ACTNOUN && x->ch[k].t1 - x->ch[k].t0 >= 2 && ends_with(chunk_word(x, k), "s")) {
        static const char *const LIT[] = { "flame", "candle", "lantern", "torch", "fire", "door", "floor", "wall", "ground", "bench", "table", "air", "bed",
                                           "surface", "shadow", "crate", "glass", "lamp", "rope", "chain", "ceiling", NULL };
        const char *w = x->tok[x->ch[k].head - 1].w;
        if (in_list(w, MASS) || in_list(w, LIT)) return true;
    }
    /* "the shadows, which bow and rise": the shadows, unless it's what someone did ("which makes him laugh") */
    if (k > 0 && cl->about >= 0 && x->ch[k].kind == 'w' && (word_at(x, k - 1, k, "which") || word_at(x, k - 1, k, "that"))) {
        static const char *const DOES[] = { "make", "let", "get", "earn", "draw", "bring", "cause", "send", "leave", "seem", NULL };
        const Chunk *d = &x->ch[cl->about];
        return (d->nk == NK_PROP || d->nk == NK_SURFACE || d->nk == NK_OTHER || d->nk == NK_DIRNOUN) && !d->ownerPg && d->owner < 0 && d->ownerPerson < 0 &&
               !lem_in(&x->tok[x->ch[k].head].lem, DOES) && verb_at(x, k, k) != SV_NONE;
    }
    int n0 = k;
    while (k < cl->c1 && word_at(x, k, cl->c1, "and")) k++;
    if (k + 3 < cl->c1 && word_at(x, k + 1, cl->c1, "by") && !strcmp(chunk_word(x, k), chunk_word(x, k + 2))) k += 3;   /* "one by one the bars sink" */
    while (k < cl->c1 && x->ch[k].kind == 'w' && (in_list(chunk_word(x, k), LEAD) || (ends_with(chunk_word(x, k), "ly") && k == cl->c0))) k++;
    /* (where, before who: one phrase of it) */
    if (k + 2 < cl->c1 && x->ch[k].kind == 'w' && in_list(chunk_word(x, k), FROM) && x->ch[k + 1].kind == 'n' && x->ch[k + 2].kind == 'n') k += 2;
    /* (which one: "the two crates by the wall sit open") */
    int at = k + 1;
    while (at + 2 < cl->c1 && x->ch[at].kind == 'w' && in_list(chunk_word(x, at), FROM) && x->ch[at + 1].kind == 'n') at += 2;
    if (at >= cl->c1) return false;
    const Chunk *c = &x->ch[k], *v = &x->ch[at];
    if (v->kind != 'w') return false;
    const char *w = x->tok[c->head].w, *does = chunk_word(x, at);
    bool finite = verb_at(x, at, cl->c0) != SV_NONE || ends_with(does, "s") || x->tok[v->head].be;
    if (ends_with(does, "ing") || !finite) return false;
    if (c->t1 - c->t0 == 1 && in_list(w, MASS) && (k == cl->c0 || k > n0)) return ends_with(does, "s") || ends_with(w, "s");
    return k > n0 && c->kind == 'n' && (c->nk == NK_PROP || c->nk == NK_SURFACE || c->nk == NK_OTHER || c->nk == NK_DIRNOUN) &&
           !c->ownerPg && c->owner < 0 && c->ownerPerson < 0 && c->actor < 0 && (c->det || c->plural);
}

static void detect_subject(Ctx *x, Clause *cl)
{
    cl->how = 0;
    cl->nsk = 0;
    int k = cl->c0;
    if (thing_does(x, cl)) {
        cl->how = 'x';
        return;
    }
    while (k < cl->c1 && skip_lead(x, &x->ch[k])) k++;
    /* ("sees | that he is kneeling") */
    if (k + 1 < cl->c1 && word_at(x, k, cl->c1, "that") && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR) k++;
    if (k >= cl->c1) return;
    const Chunk *c = &x->ch[k];
    if (cl->described) {   /* "...at the woman standing near the bookshelf" */
        cl->how = 'a';
        cl->sk[cl->nsk++] = cl->c0 - 1;
        return;
    }
    /* "I look at Wren, who loosens her robe": whoever was just named does what follows "who" */
    if (c->kind == 'w' && !strcmp(x->tok[c->head].w, "who") && k == cl->c0) {
        int j = k - 1;
        while (j >= 0 && x->ch[j].kind == 'p' && x->tok[x->ch[j].t0].punct == ',') j--;
        if (j >= 0 && x->ch[j].kind == 'n' && x->ch[j].nk == NK_ACTOR && x->ch[j].pc != PC_POSS) {
            cl->how = 'a';
            cl->sk[cl->nsk++] = j;
            return;
        }
    }
    if (c->kind == 'w') {
        const Tok *t = &x->tok[c->head];
        /* "Across the room Wren shifts", "near the door she waits": where, then who */
        static const char *const WHERE[] = { "across", "near", "by", "beside", "behind", "at", "in", "on", "from",
                                             "over", "under", "inside", "outside", "through", "beyond", "against",
                                             "atop", "upon", "within", NULL };
        if (k == cl->c0 && in_list(t->w, WHERE) && k + 3 < cl->c1 && x->ch[k + 1].kind == 'n' &&
            x->ch[k + 1].nk != NK_ACTOR && x->ch[k + 1].nk != NK_GROUP && x->ch[k + 2].kind == 'n' &&
            x->ch[k + 2].nk == NK_ACTOR && x->ch[k + 2].pc != PC_OBJ && x->ch[k + 2].pc != PC_POSS &&
            x->ch[k + 3].kind == 'w') {
            cl->how = 'a';
            cl->sk[cl->nsk++] = k + 2;
            return;
        }
        /* "something in his eyes sharpens", "something flickers across her face": it's about them */
        if (!strcmp(t->w, "something") || !strcmp(t->w, "anything"))
            for (int j = k + 1; j < cl->c1 && j <= k + 3; j++) {
                const Chunk *d = &x->ch[j];
                if (d->kind == 'p' || (d->kind == 'n' && d->nk != NK_PART)) break;
                if (d->kind == 'n' && (d->owner >= 0 || d->ownerPerson >= 0 || (d->ownerPg && d->ownerPg != PG_IT))) {
                    cl->how = 'p';
                    cl->sk[cl->nsk++] = j;
                    return;
                }
            }
        /* "Garrick nods": a capitalised word we don't know, where the subject goes */
        if (t->cap && !c->noun && !is_verbish(t) && !is_func(t->w) && !word_in(LEX_CUES, &t->lem) &&
            !ends_with(t->w, "ing") && !ends_with(t->w, "ed") && k + 1 < cl->c1 && x->ch[k + 1].kind == 'w')
            cl->how = 'x';
        /* "..., but invitation edged in expectation": a word we don't know, then what was done to
         * it, is a thing described, not the last one named doing something */
        if (!t->cap && !c->noun && !is_verbish(t) && !is_func(t->w) && !word_in(LEX_CUES, &t->lem) &&
            !ends_with(t->w, "ly") && !ends_with(t->w, "ing") && !ends_with(t->w, "ed") && k + 1 < cl->c1 &&
            x->ch[k + 1].kind == 'w' && ends_with(x->tok[x->ch[k + 1].head].w, "ed") && !x->tok[x->ch[k + 1].head].be)
            cl->how = 'x';
        return;
    }
    if (c->kind != 'n') return;
    /* "the wet heat of his mouth closes around her", "the weight of her hand settles on his
     * shoulder": it's the mouth, the hand, doing it */
    static const char *const FEEL[] = { "heat", "warmth", "weight", "press", "pressure", "touch", "feel", "brush",
                                        "softness", "wetness", "slickness", "slide", "drag", "warmth", NULL };
    if (c->nk == NK_OTHER && in_list(x->tok[c->head].w, FEEL) && k + 2 < cl->c1 && x->ch[k + 1].kind == 'w' &&
        !strcmp(x->tok[x->ch[k + 1].head].w, "of")) {
        const Chunk *d = &x->ch[k + 2];
        if (d->kind == 'n' && d->nk == NK_PART && (d->owner >= 0 || d->ownerPerson >= 0 || (d->ownerPg && d->ownerPg != PG_IT))) {
            cl->how = 'p';
            cl->sk[cl->nsk++] = k + 2;
            return;
        }
    }
    if ((c->nk == NK_ACTOR && c->pc != PC_OBJ && c->pc != PC_POSS) || c->nk == NK_GROUP) {
        cl->how = 'a';
        cl->sk[cl->nsk++] = k;
        while (k + 2 < cl->c1 && cl->nsk < MAX_SUBJ && x->ch[k + 1].kind == 'w' &&
               (!strcmp(x->tok[x->ch[k + 1].head].w, "and")) && actorish(&x->ch[k + 2])) {
            cl->sk[cl->nsk++] = k + 2;
            k += 2;
        }
        return;
    }
    if (c->nk == NK_PART && (c->owner >= 0 || c->ownerPerson >= 0 || (c->ownerPg && c->ownerPg != PG_IT))) {
        cl->how = 'p';
        cl->sk[cl->nsk++] = k;
        return;
    }
    if (c->nk == NK_ACTNOUN) {
        /* "Mira's smile widens", "her laugh rings out": whoever's smile it is smiles (and the
         * verb is the smile's: "his flush reaches his ears" isn't him reaching) */
        if (c->owner >= 0 || c->ownerPerson >= 0 || (c->ownerPg && c->ownerPg != PG_IT)) {
            cl->how = 'n';
            cl->sk[cl->nsk++] = k;
            return;
        }
        /* "a smile tugs at her lips": the lips' owner */
        for (int j = k + 1; j < cl->c1; j++) {
            const Chunk *d = &x->ch[j];
            if (d->kind == 'n' && d->nk == NK_PART && (d->owner >= 0 || d->ownerPerson >= 0 || (d->ownerPg && d->ownerPg != PG_IT))) {
                cl->how = 'n';
                cl->sk[cl->nsk++] = j;
                return;
            }
        }
        /* "a sob tears out of her": hers */
        for (int j = k + 2; j < cl->c1; j++)
            if (x->ch[j].kind == 'n' && x->ch[j].nk == NK_ACTOR && (word_at(x, j - 1, cl->c1, "out_of") || word_at(x, j - 1, cl->c1, "from") ||
                                                                     word_at(x, j - 1, cl->c1, "through"))) {   /* "a shiver runs through him" */
                cl->how = 'n';
                cl->sk[cl->nsk++] = j;
                return;
            }
        return;
    }
    /* "a low sound escapes her, half a laugh": hers */
    /* (but "as the words leave him" isn't him leaving) */
    if (c->nk == NK_OTHER && (!strcmp(x->tok[c->head].w, "sound") || !strcmp(x->tok[c->head].w, "noise")) && k + 2 < cl->c1 &&
        x->ch[k + 1].kind == 'w' && lem_has(&x->tok[x->ch[k + 1].head].lem, "escape") &&
        x->ch[k + 2].kind == 'n' && x->ch[k + 2].nk == NK_ACTOR) {
        cl->how = 'n';
        cl->sk[cl->nsk++] = k + 2;
        return;
    }
    /* "a faint crease appears between his brows": his doing */
    if (c->nk == NK_OTHER && (!strcmp(x->tok[c->head].w, "crease") || !strcmp(x->tok[c->head].w, "furrow")))
        for (int j = k + 1; j < cl->c1 && x->ch[j].kind != 'p'; j++)
            if (x->ch[j].kind == 'n' && x->ch[j].nk == NK_PART && (x->ch[j].ownerPg || x->ch[j].owner >= 0 || x->ch[j].ownerPerson >= 0)) {
                cl->how = 'p';
                cl->sk[cl->nsk++] = j;
                return;
            }
    /* "the door creaks", "the torchlight flickers" (where the unknown noun phrase swallowed the verb) */
    if ((c->nk == NK_PROP || c->nk == NK_SURFACE || c->nk == NK_OTHER || c->nk == NK_IT || c->nk == NK_DIRNOUN) &&
        (k + 1 < cl->c1 ? x->ch[k + 1].kind == 'w' : (c->nk == NK_OTHER && c->det)))
        cl->how = 'x';
    if (c->nk == NK_OTHER && (c->ownerPg || c->owner >= 0)) {   /* "her voice softens" */
        cl->how = 'p';
        cl->sk[cl->nsk++] = k;
    }
}

/* "William, | Mira, | and Brann laugh": the names before it that are a clause of nothing else do it
 * too (first in the list, so the last one stays the one the verb comes after) */
static void listed_subjects(const Ctx *x, Clause *cls, int i)
{
    Clause *cl = &cls[i];
    if (cl->how != 'a' || cl->nsk < 1 || i < 1) return;
    int k = cl->sk[cl->nsk - 1];
    if (k < 1 || !word_at(x, k - 1, k, "and")) return;
    for (int j = i - 1; j >= 0 && cl->nsk < MAX_SUBJ; j--) {
        const Clause *b = &cls[j];
        int at = -1, others = 0;
        for (int q = b->c0; q < b->c1; q++) {
            if (x->ch[q].kind == 'p') others += x->tok[x->ch[q].t0].punct != ',';
            else if (at < 0 && actorish(&x->ch[q]) && x->ch[q].pc != PC_OBJ && x->ch[q].pc != PC_POSS) at = q;
            else others++;
        }
        if (at < 0 || others || at + 1 >= x->nch || x->ch[at + 1].kind != 'p' || x->tok[x->ch[at + 1].t0].punct != ',') return;
        for (int q = cl->nsk++; q > 0; q--) cl->sk[q] = cl->sk[q - 1];
        cl->sk[0] = at;
    }
}

/* does the clause open on a body part (nobody's said whose: "Amber eyes trace...")? */
static bool part_first(Ctx *x, const Clause *cl)
{
    int k = cl->c0;
    while (k < cl->c1 && skip_lead(x, &x->ch[k])) k++;
    return k < cl->c1 && x->ch[k].kind == 'n' && x->ch[k].nk == NK_PART;
}

/* "guards", "villagers": people by their trade, more than one (one of the cast is "the guard",
 * but hardly two of them "the guards"; "three people glance up" can be them) */
static bool crowd_noun(const char *w)
{
    static const char *const CROWD[] = { "guards", "soldiers", "villagers", "merchants", "strangers", "cultists", "acolytes", "monks",
                                         "mercenaries", "smugglers", "thieves", "sentries", "jailers", "knights", "nobles", NULL };
    return in_list(w, CROWD);
}

/* the people a subject chunk stands for */
static int subject_actors(Ctx *x, Clause *cl, int *out)
{
    int n = 0;
    for (int s = 0; s < cl->nsk && n < MAX_SUBJ; s++) {
        Chunk *c = &x->ch[cl->sk[s]];
        bool group = c->nk == NK_GROUP;
        /* "the shake in his arms as they push at the floor": "they" are the arms just named */
        if (c->nk == NK_ACTOR && c->pg == PG_THEY && cl->nsk == 1 && !x->nplural) {
            const Chunk *d = NULL;
            for (int k = cl->sk[s] - 1; k >= 0 && k >= cl->sk[s] - 4; k--) {
                if (x->ch[k].kind == 'p' && strchr(".!?", x->tok[x->ch[k].t0].punct ? x->tok[x->ch[k].t0].punct : ' ')) break;
                if (x->ch[k].kind != 'n') continue;
                d = &x->ch[k];
                break;
            }
            if (d && d->nk == NK_PART && d->plural && d->actor >= 0 && d->part != EP_BODY) {
                int k = cl->sk[s];
                Chunk keep = x->ch[k];
                x->ch[k] = *d;
                x->ch[k].kind = 'n';
                x->ch[k].t0 = keep.t0;
                x->ch[k].t1 = keep.t1;
                x->ch[k].head = keep.head;
                x->ch[k].owner = d->actor;
                cl->how = 'p';
                out[n++] = d->actor;
                continue;
            }
        }
        if (c->nk == NK_ACTOR && c->pg == PG_THEY) {
            /* "they both", "they all", or no one who goes by they (the narrator calls the player "you") */
            const char *next = c->t1 < x->ntok ? x->tok[c->t1].w : "";
            bool narratorPlayer = x->cast->speaker < 0;
            bool anyThey = false;
            /* "William and Mira nod. They sit", "they look at you", "they walk to the door together":
             * more than one, whoever goes by "they" */
            static const char *const AS_ONE[] = { "together", "arm_in_arm", "side_by_side", "hand_in_hand", "in_unison", NULL };
            bool toYou = false, asOne = false, byOne = false;
            for (int k = cl->sk[s] + 1; k < cl->c1; k++) {
                toYou |= x->ch[k].nk == NK_ACTOR && x->ch[k].kind == 'n' && !strcmp(chunk_word(x, k), "you") && x->you >= 0;
                asOne |= in_list(chunk_word(x, k), AS_ONE);
            }
            for (int t = c->t0 - 1; t >= 2 && t >= c->t0 - 5; t--)
                byOne |= !strcmp(x->tok[t].w, "one") && !strcmp(x->tok[t - 1].w, "by") && !strcmp(x->tok[t - 2].w, "one");
            const bool several = x->nplural >= 2 || toYou || asOne || byOne;
            for (int a = 0; a < x->cast->actorCount; a++)
                anyThey |= gender_is(x, a, PG_THEY) && !((narratorPlayer || several) && x->cast->actors[a].player);
            bool both = !strcmp(x->tok[c->head].w, "they_both");   /* (said of the two who came up last) */
            group = !anyThey || !strcmp(next, "both") || !strcmp(next, "all") || !strcmp(next, "together");
            /* "They bow to each other", "They kiss": it takes two */
            static const char *const MUTUAL[] = { "kiss", "hug", "embrace", "cuddle", NULL }, *const TRADE[] = { "clink", "exchange", "trade", "swap", NULL };
            static const char *const JOIN[] = { "shake", "join", "clasp", "link", "hold", "lock", NULL }, *const PAIR[] = { "hands", "eyes", "arms", "fingers", "gazes", NULL };
            bool mutual = both || asOne;
            for (int k = cl->sk[s] + 1; k < cl->c1; k++) mutual |= x->ch[k].nk == NK_GROUP && !strcmp(chunk_word(x, k), "each_other");
            int v = cl->sk[s] + 1;
            if (v < cl->c1 && x->ch[v].kind == 'w') {
                const Lemmas *l = &x->tok[x->ch[v].head].lem;
                mutual |= lem_in(l, TRADE) || (lem_in(l, JOIN) && v + 1 < cl->c1 && !x->ch[v + 1].ownerPg && in_list(chunk_word(x, v + 1), PAIR));
            }
            if (v < cl->c1 && x->ch[v].kind == 'w' && lem_in(&x->tok[x->ch[v].head].lem, MUTUAL)) {
                bool whom = false;
                for (int k = v + 1; k < cl->c1; k++) whom |= x->ch[k].kind == 'n';
                mutual |= !whom;
            }
            if (toYou && (mutual || group) && !x->nplural) {   /* (both of them look at you: not you) */
                for (int a = 0; a < x->cast->actorCount && n < MAX_SUBJ; a++)
                    if (a != x->you) out[n++] = a;
                continue;
            }
            if (mutual && !x->nplural && x->nrecent >= 2) {
                out[n++] = x->recent[1];
                if (n < MAX_SUBJ) out[n++] = x->recent[0];
                continue;
            }
            group |= mutual;
        }
        if (group) {
            /* everyone there; or the last group named; else everyone but the player (narrator) or
             * speaker and listener */
            const char *said = x->tok[c->head].w;
            bool every = !strcmp(said, "everyone") || !strcmp(said, "everybody");
            every |= !strcmp(said, "they") && c->t1 < x->ntok && !strcmp(x->tok[c->t1].w, "all") && x->nplural < 3;
            unsigned but = x->tok[c->head].but;
            /* ("everyone else laughs": all but whoever the text was on, or whose message it is) */
            if (every && c->t1 < x->ntok && !strcmp(x->tok[c->t1].w, "else")) {
                for (int i = 0; i < x->nsubj; i++) but |= 1u << x->subj[i];
                if (!x->nsubj && x->me >= 0) but |= 1u << x->me;
            }
            if (every && x->cast->speaker >= 0) {
                for (int a = 0; a < x->cast->actorCount && n < MAX_SUBJ; a++)
                    if (!(but >> a & 1u)) out[n++] = a;
            } else if (but) {   /* (a narrator's "everyone except Mira") */
                for (int a = 0; a < x->cast->actorCount && n < MAX_SUBJ; a++)
                    if (!(but >> a & 1u) && !x->cast->actors[a].player) out[n++] = a;
            } else if (x->nplural) {
                for (int i = 0; i < x->nplural && n < MAX_SUBJ; i++) out[n++] = x->plural[i];
            } else if (c->plural && cl->nsk == 1 && crowd_noun(said)) {
                cl->how = 'x';   /* "the guards grab William": nobody here */
            } else if (x->cast->speaker >= 0) {
                out[n++] = x->cast->speaker;
                if (x->you >= 0 && x->you != x->cast->speaker) out[n++] = x->you;
            } else {
                for (int a = 0; a < x->cast->actorCount && n < MAX_SUBJ; a++)
                    if (!x->cast->actors[a].player) out[n++] = a;
            }
            continue;
        }
        /* (whom the clause before took them for, as it had them: a stranger stays no one) */
        if (!cl->described) resolve_chunk(x, c, -1, true);
        else if (c->actor < 0) cl->how = 'x';
        /* "He gives William a coin", "She takes Mira's hand": someone else's doing, not William's own */
        if (c->nk == NK_ACTOR && (c->pg == PG_HE || c->pg == PG_SHE) && c->actor >= 0 && !cl->described) {
            bool named = false;
            for (int k = cl->sk[s] + 1; k < cl->c1 && !named; k++) {
                const Chunk *d = &x->ch[k];
                named = d->kind == 'n' && ((d->nk == NK_ACTOR && !d->pg && d->person < 0 && d->actor == c->actor) ||
                                           (d->nk == NK_PART && !d->ownerPg && d->ownerPerson < 0 && d->owner == c->actor));
            }
            if (named) {
                int who = -1;
                for (int i = 0; i < x->nrecent && who < 0; i++)
                    if (x->recent[i] != c->actor && gender_is(x, x->recent[i], c->pg)) who = x->recent[i];
                if (who < 0 && x->me >= 0 && x->me != c->actor && gender_is(x, x->me, c->pg)) who = x->me;
                for (int a = 0; a < x->cast->actorCount && who < 0; a++)
                    if (a != c->actor && gender_is(x, a, c->pg)) who = a;
                c->actor = who;
                if (who < 0) cl->how = 'x';
            }
        }
        if (c->actor >= 0) {
            bool dup = false;
            for (int i = 0; i < n; i++) dup |= out[i] == c->actor;
            if (!dup) out[n++] = c->actor;
        }
    }
    return n;
}

/* ------------------------------------------------------------------ cues */

/* "not only smiles but waves", "not just a smile": does token i deny nothing? */
static bool not_only(const Ctx *x, int i)
{
    static const char *const ONLY[] = { "only", "just", "merely", "simply", NULL };
    return i + 1 < x->ntok && !strcmp(x->tok[i].w, "not") && !x->tok[i + 1].punct && in_list(x->tok[i + 1].w, ONLY);
}

static void scan_cues(Ctx *x, int t0, int t1, Cues *cu)
{
    memset(cu, 0, sizeof *cu);
    cu->intensity = 1;
    cu->speed = 1;
    for (int i = t0; i < t1; i++) {
        const Tok *t = &x->tok[i];
        if (t->punct || t->poss) continue;
        if (t->neg && cu->nneg < 8) cu->neg[cu->nneg++] = i;
        if (in_list(t->w, BE) || t->be) {
            for (int j = i + 1; j < t1 && j <= i + 2; j++)
                if (!x->tok[j].punct && ends_with(x->tok[j].w, "ing")) cu->loop = true;
        }
        static const char *const BEGINS[] = { "start", "begin", "commence", "resume", NULL };
        if (i + 1 < t1 && lem_in(&t->lem, BEGINS) && (ends_with(x->tok[i + 1].w, "ing") || !strcmp(x->tok[i + 1].w, "to"))) cu->begins = true;
        for (int c = 0; LEX_CUES[c].w; c++) {
            const LexWord *q = &LEX_CUES[c];
            if (q->a == CUE_NEAR ? strcmp(t->w, q->w) != 0 : !lem_has(&t->lem, q->w)) continue;
            switch (q->a) {
            case CUE_INT: cu->intensity *= q->b / 100.0f; break;
            case CUE_SPEED: cu->speed *= q->b / 100.0f; break;
            case CUE_NEAR: if (!cu->near || q->b / 100.0f < cu->near) cu->near = q->b / 100.0f; break;
            case CUE_LOOP: cu->loop = true; break;
            case CUE_ONCE: cu->once = true; break;
            case CUE_HOLD: cu->hold = true; break;
            case CUE_COUNT: cu->count = q->b; break;
            case CUE_PAUSE: {
                cu->pause = true;
                float l = !strcmp(q->w, "for_a_long_moment") ? 1.4f : 0.8f;
                if (l > cu->pauseLen) cu->pauseLen = l;
                break;
            }
            case CUE_NEG:
                /* "I can't not look": they look */
                if (i > t0 && cu->nneg > 0 && x->tok[i - 1].neg) { cu->nneg--; break; }
                if (cu->nneg < 8 && !not_only(x, i)) cu->neg[cu->nneg++] = i;
                break;
            case CUE_STOP:
                if (i + 1 < t1 && ends_with(x->tok[i + 1].w, "ing")) cu->stop = true;
                break;
            default: break;
            }
        }
    }
}

static void merge_cues(Cues *a, const Cues *b)
{
    a->intensity *= b->intensity;
    a->speed *= b->speed;
    a->loop |= b->loop;
    a->once |= b->once;
    a->hold |= b->hold;
    a->stop |= b->stop;
    if (b->count) a->count = b->count;
    if (b->near && (!a->near || b->near < a->near)) a->near = b->near;
}

static bool repeatable(EmoteAction a)
{
    switch (a) {
    case EA_NOD: case EA_SHAKE_HEAD: case EA_WAVE: case EA_BECKON: case EA_CLAP: case EA_CHEER: case EA_LAUGH:
    case EA_TREMBLE: case EA_STOMP: case EA_TAP_FOOT: case EA_THINK: case EA_SCRATCH_HEAD: case EA_FIST:
    case EA_JUMP: case EA_SWAY: case EA_DRINK: case EA_PAT: case EA_STROKE: case EA_SHAKE: case EA_POKE:
    case EA_KNOCK: case EA_PACE: case EA_CIRCLE: case EA_POINT: case EA_TILT_HEAD:
        return true;
    default:
        return false;
    }
}

static bool shortenable(EmoteAction a)
{
    switch (a) {
    case EA_LOOK: case EA_LOOK_AWAY: case EA_LOWER_HEAD: case EA_RAISE_HEAD: case EA_EXPRESS: case EA_ARMS:
    case EA_PLACE: case EA_HOLD: case EA_LEAN: case EA_FIST: case EA_TURN_AWAY:
        return true;
    default:
        return false;
    }
}

/* a move that ends up by someone: how close it gets can be said ("steps in close") */
static bool moves_to(const EmoteCmd *c)
{
    return c->action == EA_APPROACH ||
           (c->action == EA_MOVE && (c->rel == EREL_TO || c->rel == EREL_NEXT_TO || c->rel == EREL_FRONT));
}

static void set_near(EmoteCmd *c, float near)
{
    if (near > 0 && moves_to(c) && (!c->near || near < c->near)) c->near = near;
}

static void apply_cues(EmoteCmd *c, const Cues *cu)
{
    set_near(c, cu->near);
    c->intensity *= cu->intensity;
    c->speed *= cu->speed;
    if (cu->count) c->count = cu->count;
    if (cu->stop) c->mode = EM_STOP;
    else if (cu->loop && repeatable(c->action) && c->mode == EM_ONCE) c->mode = EM_LOOP;
    else if (cu->begins && !cu->count && c->mode == EM_ONCE && (c->action == EA_STROKE || c->action == EA_TAP_FOOT || c->action == EA_SWAY || c->action == EA_CIRCLE))
        c->mode = EM_LOOP;
    else if (cu->once && c->mode == EM_HOLD && shortenable(c->action)) c->mode = EM_ONCE;
    else if (cu->hold && c->mode == EM_ONCE && (c->action == EA_EXPRESS || c->action == EA_LOOK)) c->mode = EM_HOLD;
    if (c->intensity < 0.2f) c->intensity = 0.2f;
    if (c->intensity > 2.5f) c->intensity = 2.5f;
    if (c->speed < 0.3f) c->speed = 0.3f;
    if (c->speed > 3.0f) c->speed = 3.0f;
}

/* ------------------------------------------------------------------ matching */

typedef struct Match {
    int pat;              /* LEX_PATTERNS index; -1 = "gives a nod" */
    int score, first, last;
    int bind[MAX_EL];
    int lvAct, lvTarget;
} Match;

typedef struct Search {
    Ctx *x;
    const Clause *cl;
    const bool *used;
    int pat;
    const PPat *pp;
    int subj;
    bool canInherit;
    int cover;            /* >= 0: only matches that take in this chunk (the clause's main verb) */
    EmotePart subjPart;   /* the clause is about a body part ("head dropping back"): EP_NONE if not */
    bool garment;         /* ...or about clothes or hair ("tunic shifting at her hips") */
    int thing;            /* ...or about something of theirs ("her voice drops", "her shadow falls"):
                           * that noun's chunk, -1 */
    Match cur;
    Match *best;
} Search;

static bool holdable(const Ctx *x, int prop)
{
    return prop >= 0 && prop < x->cast->propCount && (x->cast->props[prop].flags & (EMOTE_PROP_HOLD | EMOTE_PROP_CARRY));
}

/* "with a hand on his back", "with one arm over the table": a hand of the doer's, how they do it */
static bool with_part(const Ctx *x, const Chunk *c)
{
    return c->kind == 'n' && c->nk == NK_PART && (c->partFlags & 1) && c->t0 > 0 && !strcmp(x->tok[c->t0 - 1].w, "with");
}

/* a thing one could have in one's hands ("the ribbon", "an apple"), not "a chance", "her patience" */
static bool concrete(const Tok *t)
{
    static const char *const NOT[] = { "advantage", "advice", "air", "answer", "approach", "attempt", "attention", "balance", "blame", "bond", "breath",
        "care", "chance", "charm", "choice", "claim", "comfort", "command", "control", "cost", "courage", "curiosity", "danger", "day", "deal", "delight",
        "death", "defeat", "defense", "demand", "desire", "doubt", "dream", "edge", "effort", "emotion", "energy", "excuse", "faith", "fate", "fear",
        "feeling", "fight", "focus", "game", "ground", "grudge", "guard", "guilt", "habit", "heat", "help", "hint", "hope", "hour", "hunger", "idea",
        "interest", "joke", "joy", "judgment", "kind", "lead", "lie", "life", "line", "lot", "luck", "manner", "matter", "memory", "mind", "minute",
        "moment", "mood", "name", "need", "nerve", "night", "noise", "note", "offer", "opportunity", "order", "pace", "pain", "part", "patience",
        "peace", "place", "plan", "pleasure", "point", "power", "pressure", "pride", "problem", "promise", "question", "rage", "reason", "respect",
        "rest", "rhythm", "risk", "role", "room", "scene", "shade", "scent", "whiff", "smell", "creak", "rustle", "scrape", "scuff", "clink", "echo", "murmur", "gist", "drift", "thread", "second", "secret", "sense", "shadow", "shame", "sign", "silence", "sleep",
        "sound", "space", "speed", "spell", "stance", "state", "story", "strength", "stress", "subject", "suspicion", "sympathy", "temper", "tension",
        "thought", "threat", "time", "tone", "topic", "touch", "trust", "truth", "turn", "view", "voice", "warmth", "way", "weight", "will", "word",
        "words", "work", "world", "worry", "distance", "gap", "composure", "resolve", "grip", "hold", "smile", "laugh", "gaze", "gesture", "fashion",
        "bit", "side", "sort", "one", "two", "three", "everything", "something", "nothing", "anything", "thing", "things", "body", "corner", "party",
        "option", "consequence", "odds", "merit", "possibility", "implication", "table", "song", "tune", "melody", "bow", "nod", "step", "steps", "conversation", "argument", "crowd", "group", "people", "wind", "rain",
        "darkness", "light", "sky", "sun", "moon", "road", "path", "forest", "city", "town", "village", "street", "house", "building", NULL };
    static const char *const ENDS[] = { "ness", "tion", "sion", "ment", "ity", "ance", "ence", "ship", "ism", "hood", "ing", "dom", NULL };
    if (in_list(t->w, NOT) || lem_in(&t->lem, NOT)) return false;
    for (int i = 0; ENDS[i]; i++)
        if (strlen(t->w) >= strlen(ENDS[i]) + 2 && ends_with(t->w, ENDS[i])) return false;
    return true;
}

/* "shift over without rising", "without getting up": said in this sentence */
static bool without_rising(const Ctx *x)
{
    for (int t = x->ch[x->sentC0].t0; t + 1 < x->ntok && x->tok[t].punct != '.' && x->tok[t].punct != '!' && x->tok[t].punct != '?'; t++)
        if (!strcmp(x->tok[t].w, "without"))
            for (int u = t + 1; u < x->ntok && u <= t + 2; u++)
                if (in_list(x->tok[u].w, (const char *const[]){ "rising", "standing", "getting_up", "standing_up", "getting", "climbing", NULL }))
                    return true;
    return false;
}

/* "glances at your tail", "her head turns at your voice": someone's tail, wings, horns or voice,
 * which a look at them is a look at them */
static bool appendage(const Chunk *c, const Tok *t)
{
    return c->kind == 'n' && c->nk == NK_OTHER && c->actor >= 0 &&
           in_list(t->w, (const char *const[]){ "tail", "tails", "wing", "wings", "horn", "horns", "voice", NULL });
}

static bool slot_ok(const Ctx *x, char slot, const Chunk *c, int subj)
{
    if (c->kind == 'p') return false;
    const Tok *t = &x->tok[c->head];
    if (slot == 'D') {
        if (c->kind == 'w' && !c->noun) return word_exact(LEX_DIRS, t->w) != NULL;
        return c->kind == 'n' && (c->nk == NK_DIRNOUN || (c->nk == NK_SURFACE && c->dir > 0));
    }
    if (slot == 'X') return c->kind == 'w' && axis_of(t->w) != EX_NONE;
    if (!c->noun) return false;
    switch (slot) {
    case 'T':
        return (c->nk == NK_ACTOR && c->actor >= 0) || c->nk == NK_PART || (c->nk == NK_PROP && c->prop >= 0) ||
               c->nk == NK_SURFACE || (c->nk == NK_IT && c->prop >= 0) ||
               (c->nk == NK_GROUP && !strcmp(t->w, "each_other")) || appendage(c, t);
    case 'A':
        if (c->pc == PC_REFL) return false;   /* ("pushes himself up from the table" is getting up) */
        return (c->nk == NK_ACTOR && c->actor >= 0) || (c->nk == NK_GROUP && !strcmp(t->w, "each_other"));
    case 'P':
        return c->nk == NK_PART;
    case 'Q':
        /* "takes him by the hand", but "steadies him with a hand" ("with her left hand") is one of theirs */
        return c->nk == NK_PART && !(with_part(x, c) && (c->actor < 0 || (subj >= 0 && c->actor == subj)));
    case 'O':
        return (c->nk == NK_PROP && c->prop >= 0) || c->nk == NK_SURFACE || (c->nk == NK_IT && c->prop >= 0);
    case 'E':
        return c->nk == NK_PART && (c->partFlags & 1) && (c->actor < 0 || c->actor == subj);
    case 'N':
        return c->kind == 'n' && ((c->nk == NK_OTHER && c->ownerPerson < 0 && concrete(t)) || (c->nk == NK_PART && c->weapon));
    case 'H':
        return ((c->nk == NK_PROP || c->nk == NK_IT) && holdable(x, c->prop));
    default:
        return false;
    }
}

static bool el_match(const Search *s, const PEl *el, const Chunk *c)
{
    const Ctx *x = s->x;
    if (c->kind == 'p') return false;
    const Lemmas *l = &x->tok[c->head].lem;
    switch (el->kind) {
    case 'w':
        if (c->kind != 'w') return false;
        for (int i = 0; i < el->nalt; i++)
            if (lem_has(l, el->alt[i])) return true;
        return false;
    case 'n':
        /* ("keeps pacing" isn't keeping a pace) */
        if (c->kind == 'w' && ends_with(x->tok[c->head].w, "ing")) {
            for (int i = 0; i < el->nalt; i++)
                if (!strcmp(x->tok[c->head].w, el->alt[i])) return true;
            return false;
        }
        /* ("turns back to her": not her back) */
        if (c->kind == 'w' && !strcmp(x->tok[c->head].w, "back") && c > x->ch && c[-1].kind == 'w' && is_verbish(&x->tok[c[-1].head])) return false;
        for (int i = 0; i < el->nalt; i++)
            if (lem_has(l, el->alt[i])) return true;
        /* "the lid of the chest" is the chest, and its lid */
        if (c->kind == 'n' && c->nk == NK_PROP)
            for (int j = c->t0 + 1; j < c->t1; j++)
                if (!strcmp(x->tok[j].w, "of"))
                    for (int i = 0; i < el->nalt; i++)
                        if (lem_has(&x->tok[j - 1].lem, el->alt[i])) return true;
        /* "#it|them": the word itself ("lets it rest on his shoulder") */
        if (c->kind == 'n' && c->pg && c->head == c->t0)
            for (int i = 0; i < el->nalt; i++)
                if (!strcmp(x->tok[c->head].w, el->alt[i])) return true;
        /* "it" or "them" standing for a body part named just before: "closes her eyes, then opens them" */
        if (c->kind == 'n' && c->nk == NK_PART && pronoun(x->tok[c->head].w))
            for (int i = 0; i < el->nalt; i++) {
                const LexWord *pw = word_exact(LEX_PARTS, el->alt[i]);
                if (pw && (EmotePart)pw->a == c->part) return true;
            }
        return false;
    default:
        return slot_ok(x, el->slot, c, s->subj);
    }
}

static int el_score(const PEl *el)
{
    switch (el->kind) {
    case 'w': return el->opt ? 2 : 3;
    case 'n': return el->opt ? 3 : 5;
    /* (any thing at all: whatever else fits comes first) */
    default: return el->slot == 'N' ? 1 : el->opt ? 3 : 4;
    }
}

static bool body_moves(EmoteAction a)
{
    return a == EA_MOVE || a == EA_APPROACH || a == EA_RETREAT || a == EA_PACE || a == EA_CIRCLE || a == EA_SIT ||
           a == EA_KNEEL || a == EA_CROUCH || a == EA_LIE || a == EA_CRAWL || a == EA_STAND || a == EA_JUMP ||
           a == EA_SLUMP || a == EA_COWER;
}

/* a behaviour that takes someone out of the room */
static bool walks_out(const LexPattern *lp)
{
    return lp->action == EA_BEHAVIOUR && (lp->ext == emote_behaviour_find("go_out") || lp->ext == emote_behaviour_find("storm_out"));
}

static bool clause_has_any(const Ctx *x, const Clause *cl, const char *const *words)
{
    for (int k = cl->c0; k < cl->c1; k++)
        if (in_list(x->tok[x->ch[k].head].w, words)) return true;
    return false;
}

/* touches a hand can go on doing where it already is */
static bool touch_like(EmoteAction a)
{
    return a == EA_STROKE || a == EA_PAT || a == EA_TOUCH || a == EA_PLACE || a == EA_HOLD;
}

/* actions whose target is somewhere or someone else */
static bool aimed_elsewhere(EmoteAction a)
{
    switch (a) {
    case EA_MOVE: case EA_APPROACH: case EA_RETREAT: case EA_PACE: case EA_CIRCLE: case EA_LEAN: case EA_SIT:
    case EA_KNEEL: case EA_CROUCH: case EA_LIE: case EA_CRAWL: case EA_KISS: case EA_HUG: case EA_PUSH: case EA_PULL:
    case EA_TURN: case EA_STRIKE: case EA_KICK: case EA_HANDSHAKE: case EA_GIVE:
        return true;
    default:
        return false;
    }
}

/* body parts whose moving moves the whole body: "her knees hit the floor", "hips sink onto his lap" */
static bool part_carries(EmotePart p)
{
    return p == EP_BODY || p == EP_LEG || p == EP_KNEE || p == EP_FOOT || p == EP_HIP || p == EP_REAR || p == EP_LAP;
}


/* What the clause is about when it opens with a body part, clothes or some other thing of
 * someone's, and no one's doing ("the orange tunic shifting at her hips", "head dropping back",
 * "her voice comes out in a whisper", "her shadow falls across the bench") */
static void clause_part_subject(Ctx *x, const Clause *cl, EmotePart *part, bool *garment, int *thing)
{
    *part = EP_NONE;
    *garment = false;
    *thing = -1;
    int k = cl->c0;
    while (k < cl->c1 && (x->ch[k].kind == 'p' || skip_lead(x, &x->ch[k]))) k++;
    if (k + 1 >= cl->c1) return;
    const Chunk *c = &x->ch[k];
    /* "her shadow falls": "her" read as a person, then the thing as a word of its own */
    if (c->kind == 'n' && c->nk == NK_ACTOR && c->t1 == c->t0 + 1 && !strcmp(x->tok[c->t0].w, "her") &&
        k + 2 < cl->c1 && x->ch[k + 1].kind == 'w' && x->ch[k + 2].kind == 'w' && !is_verbish(&x->tok[x->ch[k + 1].head]) &&
        !in_list(x->tok[x->ch[k + 1].head].w, FUNC)) {
        *thing = k + 1;
        return;
    }
    if (c->kind != 'n' || !c->noun || x->ch[k + 1].kind != 'w') return;
    /* "a low groan escapes him", "a giggle leaves her": the sound does it, not anyone */
    if (c->nk == NK_ACTNOUN) {
        *thing = k;
        return;
    }
    if (c->nk == NK_PART) *part = c->part;
    if (c->nk == NK_PART || c->nk == NK_OTHER) {
        char w[WLEN];
        snprintf(w, sizeof w, "%s", x->tok[c->head].w);
        size_t n = strlen(w);
        if (n > 3 && w[n - 1] == 's' && w[n - 2] != 's') w[n - 1] = 0;   /* "locks", "sleeves" */
        *garment = in_list(x->tok[c->head].w, GARMENTS) || in_list(w, GARMENTS);
        static const char *const POSS[] = { "his", "her", "their", "its", "my", "your", "our", NULL };
        /* (or a name's: "Brann's tail sweeps across the floor" is no walk of Brann's) */
        /* "William's sword lies on the table", "her boots sink into the mud", "his boots sit by the door":
         * where the things are, not where he sits or lies */
        static const char *const SHOES[] = { "boots", "boot", "shoes", "shoe", "slippers", "sandals", "gloves", "glove", "mittens", "socks", NULL };
        static const char *const LIES[] = { "lie", "sit", "sink", "stand", "lean", "rest", "hang", "wait", "fall", "drop", "tumble", "roll", "land", "slide", NULL };
        if (c->nk == NK_PART && (c->weapon || in_list(x->tok[c->head].w, SHOES)) && lem_in(&x->tok[x->ch[k + 1].head].lem, LIES)) *thing = k;
        /* "his boot stays put between her knees": one foot kept where it was, not a walk */
        static const char *const STAYS[] = { "stay", "remain", NULL };
        if (c->nk == NK_PART && (c->part == EP_FOOT || in_list(x->tok[c->head].w, SHOES)) && !c->plural && !c->both &&
            lem_in(&x->tok[x->ch[k + 1].head].lem, STAYS))
            *thing = k;
        if (!*garment && c->nk == NK_OTHER &&
            (in_list(x->tok[c->t0].w, POSS) || (c->t1 - c->t0 >= 3 && !strcmp(x->tok[c->t0 + 1].w, "'s"))))
            *thing = k;
    }
}

static void leaf(Search *s, int score)
{
    const Ctx *x = s->x;
    const LexPattern *lp = &LEX_PATTERNS[s->pat];
    if (s->cover >= 0 && (s->cur.first > s->cover || s->cur.last < s->cover)) return;
    /* "watches your hand, then the space you've left on the floor": a verb of a clause about
     * the thing ("the space [that] you left"), nothing anyone does now */
    /* (not "all the time she smiles", "the moment you speak": when, not what) */
    if (s->cur.first - 2 >= s->cl->c0 && x->ch[s->cur.first].kind == 'w' && x->ch[s->cur.first - 1].kind == 'n' &&
        x->ch[s->cur.first - 1].nk == NK_ACTOR && x->ch[s->cur.first - 1].t1 - x->ch[s->cur.first - 1].t0 == 1 &&
        in_list(x->tok[x->ch[s->cur.first - 1].t0].w, (const char *const[]){ "i", "you", "he", "she", "they", "we", NULL }) &&
        x->ch[s->cur.first - 2].kind == 'n' && x->ch[s->cur.first - 2].nk == NK_OTHER && x->ch[s->cur.first - 2].head >= 0 &&
        in_list(x->tok[x->ch[s->cur.first - 2].t0].w, (const char *const[]){ "the", "every", "each", NULL }) &&
        !in_list(x->tok[x->ch[s->cur.first - 2].head].w, (const char *const[]){ "time", "moment", "instant", "second", "minute", "hour", "day",
                 "night", "morning", "evening", "while", "way", "week", "year", "times", "moments", "minutes", "seconds", NULL }) &&
        !(lp->flags & LX_NOTHING))
        return;
    /* (only a look takes someone's tail for them: "wraps her tail around your leg" isn't her) */
    if (lp->action != EA_LOOK && lp->action != EA_GLANCE)
        for (int e = 0; e < s->pp->n; e++)
            if (s->pp->el[e].kind == 's' && s->cur.bind[e] >= 0 && x->ch[s->cur.bind[e]].nk == NK_OTHER &&
                appendage(&x->ch[s->cur.bind[e]], &x->tok[x->ch[s->cur.bind[e]].head]))
                return;
    /* "the orange tunic shifting at her hips", "teal cape shifting behind him": clothes and hair
     * moving aren't their wearer doing anything */
    if (s->garment && !(lp->flags & LX_NOTHING)) return;
    /* "stands, steady despite the ache in her knees": how she stands, nothing she steadies */
    if (!strcmp(chunk_word(x, s->cur.first), "steady") && s->cur.first + 1 < s->cl->c1 && x->ch[s->cur.first + 1].kind != 'n' && s->cur.last > s->cur.first &&
        !(lp->flags & LX_NOTHING))
        return;
    /* "her voice drops near your ear", "her smugness returning in full force": the thing does
     * it, not its owner, so only a phrase about the thing itself ("her breath hitches") */
    /* (what it says about their face is still theirs: "her voice is warm" is a smile) */
    /* "tilts her chin up to meet his", "raises a hand to meet hers": a look meets a look and a hand
     * a hand; nobody walks over to a "hers" */
    if (lp->action == EA_MOVE)
        for (int e = 0; e < s->pp->n; e++) {
            static const char *const THEIRS[] = { "hers", "his", "theirs", "yours", "mine", NULL };
            int k = s->cur.bind[e];
            if (k > 0 && s->pp->el[e].kind == 's' && x->ch[k].t1 - x->ch[k].t0 == 1 && in_list(x->tok[x->ch[k].t0].w, THEIRS) &&
                x->ch[k - 1].kind == 'w' && lem_has(&x->tok[x->ch[k - 1].head].lem, "meet"))
                return;
        }
    if (s->thing >= 0 && !(lp->flags & LX_NOTHING) && s->cur.first != s->thing && lp->action != EA_EXPRESS &&
        lp->action != EA_SIGH && lp->action != EA_LAUGH && lp->action != EA_TREMBLE)
        return;
    /* "head dropping back against the stone": a head, a hand or a chest doesn't walk or sit
     * anyone down (legs, knees, hips and the body as a whole do) */
    /* (but a back landing on something is the body lying back on it: "his back hits the lid") */
    /* (a phrase that opens on the part says itself what comes of it: "her elbows on her knees") */
    if (s->subjPart != EP_NONE && s->pp->el[0].kind != 'n' && body_moves(lp->action) && !part_carries(s->subjPart) &&
        !(lp->action == EA_LIE && s->subjPart == EP_BACK))
        return;
    /* "her hand leaves the rail", "his foot leaves the ground", "the scratch her nails left", "the
     * welt the rope left on his wrist": nobody walks out */
    if (lp->action == EA_BEHAVIOUR && x->ch[s->cur.first].kind == 'w' && lem_has(&x->tok[x->ch[s->cur.first].head].lem, "leave") && walks_out(lp)) {
        if (s->subjPart != EP_NONE || x->handSubj || x->footSubj) return;
        /* ("her nails tap the post, leaving scratches", "leaves a mark on the wood": what's left there) */
        const Chunk *o = s->cur.last + 1 < s->cl->c1 && s->cur.last == s->cur.first ? &x->ch[s->cur.last + 1] : NULL;
        if (o && o->kind == 'n' && o->nk == NK_OTHER &&
            (ends_with(x->tok[x->ch[s->cur.first].head].w, "ing") || !is_det(x->tok[o->t0].w) || in_list(x->tok[o->t0].w, (const char *const[]){ "a", "an", "no", "some", NULL })))
            return;
        static const char *const AWAY[] = { "now", "again", "alone", "home", "town", "first", "last", "soon", "together", "tonight", "too", "then", NULL };
        if (o && o->kind == 'w' && ends_with(x->tok[x->ch[s->cur.first].head].w, "ing") && !is_func(x->tok[o->head].w) && !is_verbish(&x->tok[o->head]) &&
            !ends_with(x->tok[o->head].w, "ly") && !in_list(x->tok[o->head].w, AWAY) && !word_in(LEX_CUES, &x->tok[o->head].lem))
            return;
        const Chunk *by = s->cur.first > s->cl->c0 ? &x->ch[s->cur.first - 1] : NULL;
        if (by && by->kind == 'n' && (by->nk == NK_PART || by->nk == NK_PROP ||
                                      (by->nk == NK_OTHER && s->cur.first - 2 >= s->cl->c0 && by[-1].kind == 'n')))
            return;
    }
    /* "her fingers ..., slide down to grip your sleeve", "one hand drifts over her ribs, wandering
     * down to settle on ...": the hand rests, not him */
    if (x->handSubj && (body_moves(lp->action) || lp->action == EA_LEAN)) return;
    if (x->footSubj && (body_moves(lp->action) || lp->action == EA_LEAN)) return;
    /* "the bulge beneath her hand hardens against the cloth": the bulge, not him */
    if (s->subjPart == EP_GROIN && s->pp->el[0].kind != 'n' && (body_moves(lp->action) || lp->action == EA_LEAN)) return;
    /* "before she stops herself": stops herself, holds nothing; "bare chest catching the warm
     * glow", "his eyes catching the lamplight": the light, on them */
    if (x->ch[s->cur.first].kind == 'w' && lem_in(&x->tok[x->ch[s->cur.first].t0].lem, (const char *const[]){ "catch", NULL }) &&
        s->cur.first + 1 < s->cl->c1) {
        const Chunk *o = &x->ch[s->cur.first + 1];
        static const char *const SELF[] = { "herself", "himself", "themselves", "themself", "myself", "yourself", "itself", NULL };
        static const char *const LIGHT[] = { "glow", "light", "firelight", "torchlight", "lamplight", "candlelight", "sunlight", "moonlight",
                                             "gleam", "shine", "glint", "flame", "flames", "fire", "sun", "warmth", NULL };
        /* (but "catches himself on the table" has a hand on it) */
        if (o->kind == 'n' && o->nk == NK_ACTOR && in_list(x->tok[o->t0].w, SELF) &&
            !(s->cur.first + 2 < s->cl->c1 && x->ch[s->cur.first + 2].kind == 'w' &&
              in_list(x->tok[x->ch[s->cur.first + 2].t0].w, (const char *const[]){ "on", "against", "with", "by", NULL })))
            return;
        if (o->kind == 'n' && o->head >= 0 && in_list(x->tok[o->head].w, LIGHT)) return;
        /* ("her smile flashes, before she catches it behind a sharper look": the smile, held back) */
        if (o->kind == 'n' && o->nk == NK_IT)
            for (int k = s->cur.first - 1; k >= 0 && k >= s->cur.first - 10 && !(x->ch[k].kind == 'p' && x->tok[x->ch[k].head].punct == '.'); k--)
                if (x->ch[k].kind == 'n' && x->ch[k].nk == NK_ACTNOUN) return;
    }
    /* "a kettle hung over the fire", "a lantern hung from a hook": how a thing is, nobody's doing */
    if (x->ch[s->cur.first].kind == 'w' && s->cur.first > s->cl->c0 && !strcmp(x->tok[x->ch[s->cur.first].t0].w, "hung") &&
        x->ch[s->cur.first - 1].kind == 'n' && (x->ch[s->cur.first - 1].nk == NK_OTHER || x->ch[s->cur.first - 1].nk == NK_PROP))
        return;
    /* "from where the cord sat", "where the lamp hangs": the thing's doing, not the subject's */
    if (x->ch[s->cur.first].kind == 'w' && s->cur.first >= 1 && x->ch[s->cur.first - 1].kind == 'n' &&
        (x->ch[s->cur.first - 1].nk == NK_OTHER || x->ch[s->cur.first - 1].nk == NK_PROP) && x->ch[s->cur.first - 1].t0 >= 2 &&
        is_det(x->tok[x->ch[s->cur.first - 1].t0].w) && in_list(x->tok[x->ch[s->cur.first - 1].t0 - 1].w, (const char *const[]){ "where", "wherever", NULL }))
        return;
    /* "her tail twitching against her skirt": a tail's flick, no one pointing */
    if (lp->action == EA_POINT && s->cur.first > s->cl->c0 && x->ch[s->cur.first - 1].head >= 0 &&
        in_list(x->tok[x->ch[s->cur.first - 1].head].w, (const char *const[]){ "tail", "tails", "wing", "wings", "tip", "spade", NULL }))
        return;
    /* "tip my hand another inch toward the floor": an inch, as far as it goes, no one inching */
    if (x->ch[s->cur.first].kind == 'w' && x->ch[s->cur.first].t0 >= 1 && !strcmp(x->tok[x->ch[s->cur.first].t0].w, "inch") &&
        (is_det(x->tok[x->ch[s->cur.first].t0 - 1].w) ||
         in_list(x->tok[x->ch[s->cur.first].t0 - 1].w, (const char *const[]){ "another", "one", "last", "every", "final", "single", "half", NULL })))
        return;
    /* "after a long stretch I murmur", "for a long stretch, no one asks": a while, no one stretching */
    if (x->ch[s->cur.first].kind == 'w' && x->ch[s->cur.first].t0 >= 1 && !strcmp(x->tok[x->ch[s->cur.first].t0].w, "stretch")) {
        int t = x->ch[s->cur.first].t0 - 1;
        if (t >= 1 && in_list(x->tok[t].w, (const char *const[]){ "long", "short", "brief", "whole", "good", "quiet", "silent", "slow", "lazy", NULL })) t--;
        if (is_det(x->tok[t].w) || in_list(x->tok[t].w, (const char *const[]){ "another", "one", "last", "final", "long", NULL })) return;
    }
    /* "then stop just before the stone": the hand stopping above the floor; a walk goes to a place,
     * not to stone */
    if (lp->action == EA_MOVE)
        for (int k = s->cur.first; k < s->cl->c1 && k <= s->cur.last; k++)
            if (x->ch[k].kind == 'n' && x->ch[k].head >= 0 && in_list(x->tok[x->ch[k].head].w, (const char *const[]){ "stone", "stonework", NULL })) return;
    /* "on the other side of the line": only the other side is across from someone */
    static const char *const LINES[] = { "line", "mark", "circle", "chalk", "divide", "gap", "rope", "ring", "border", "boundary", "crack",
                                         "seam", NULL };
    if ((lp->flags & LX_CONTEXT) && (lp->action == EA_MOVE || lp->action == EA_KNEEL) && s->cur.last < s->cl->c1 &&
        x->ch[s->cur.last].kind == 'n' && x->ch[s->cur.last].nk == NK_OTHER && x->ch[s->cur.last].head >= 0 &&
        in_list(x->tok[x->ch[s->cur.last].head].w, LINES)) {
        bool other = false, side = false;
        for (int t = x->ch[s->cur.last].t0; t < x->ch[s->cur.last].t1; t++) {
            other |= in_list(x->tok[t].w, (const char *const[]){ "other", "far", "opposite", NULL });
            side |= !strcmp(x->tok[t].w, "side");
        }
        if (!other || !side) return;
    }
    /* "heads for the far arch", "a crumbling arch": a thing, not a back arched */
    if (x->ch[s->cur.first].kind == 'w' && x->ch[s->cur.first].t0 >= 1 && !strcmp(x->tok[x->ch[s->cur.first].t0].w, "arch")) {
        int t = x->ch[s->cur.first].t0 - 1;
        for (int k = 0; k < 3 && t >= 0 && !x->tok[t].punct && !is_det(x->tok[t].w); k++) t--;
        if (t >= 0 && is_det(x->tok[t].w)) return;
    }
    /* "his boots set flat on the floor", "her boots settle on the floor": feet on the
     * ground, nobody leaning */
    if (lp->action == EA_LEAN && s->cur.first > s->cl->c0 && x->ch[s->cur.first - 1].kind == 'n') {
        const Chunk *o = &x->ch[s->cur.first - 1];
        static const char *const SHOES[] = { "sandals", "boots", "shoes", "slippers", "heels", "soles", "toes", "sandal", "boot", "shoe", NULL };
        if ((o->nk == NK_PART && (o->part == EP_FOOT || o->part == EP_LEG)) || (o->head >= 0 && in_list(x->tok[o->head].w, SHOES))) return;
    }
    /* "straightens from where he leans against the crates": where he was, before this (but
     * "snorts from where she's kneeling" is where she still is) */
    if (s->cur.first >= s->cl->c0 + 4 && x->ch[s->cur.first - 1].kind == 'n' && x->ch[s->cur.first - 1].nk == NK_ACTOR &&
        x->ch[s->cur.first - 2].kind == 'w' && !strcmp(chunk_word(x, s->cur.first - 2), "where") &&
        x->ch[s->cur.first - 3].kind == 'w' && !strcmp(chunk_word(x, s->cur.first - 3), "from")) {
        const Chunk *v = &x->ch[s->cur.first - 4];
        static const char *const UP[] = { "straighten", "rise", "push", "stand", "get", "unfold", "peel", "spring", "jump", "climb", NULL };
        if (v->kind == 'w' && lem_in(&x->tok[v->t0].lem, UP)) return;
    }
    /* "watches with a still, blank face", "studies him with narrowed eyes": how they look,
     * not at what */
    if (lp->action == EA_LOOK)
        for (int e = 0; e < s->pp->n; e++) {
            int k = s->cur.bind[e];
            if (k <= s->cl->c0 || s->pp->el[e].kind != 's' || x->ch[k].kind != 'n' || x->ch[k].nk != NK_PART) continue;
            if (x->ch[k - 1].kind == 'w' && !strcmp(chunk_word(x, k - 1), "with") &&
                (x->ch[k].part == EP_FACE || x->ch[k].part == EP_EYES) && (x->ch[k].actor < 0 || x->ch[k].actor == s->subj))
                return;
        }
    /* "drops onto the stool Brann left", "walks to the bench you left": the seat someone got
     * up from, nobody leaving */
    if (s->cur.first >= 2 && x->ch[s->cur.first].kind == 'w' &&
        in_list(chunk_word(x, s->cur.first), (const char *const[]){ "left", "vacated", "abandoned", "quit", NULL }) &&
        x->ch[s->cur.first - 1].kind == 'n' && x->ch[s->cur.first - 1].nk == NK_ACTOR &&
        x->ch[s->cur.first - 2].kind == 'n' && x->ch[s->cur.first - 2].nk == NK_PROP)
        return;
    /* "moving her palm a little further", "slides his hand up her thigh": the hand goes somewhere,
     * which is no stroking (up and down, faster) of anyone */
    if (lp->action == EA_BEHAVIOUR && s->cur.last + 1 < s->cl->c1 && x->ch[s->cur.last].kind == 'n' && x->ch[s->cur.last].nk == NK_PART &&
        (x->ch[s->cur.last].part == EP_HAND || x->ch[s->cur.last].part == EP_FINGER)) {
        static const char *const WHERE[] = { "higher", "lower", "further", "up", "down", "along", "across", "over", "toward", "towards",
                                             "to", "onto", "a_little", "a_bit", "slightly", NULL };
        int k = s->cur.last + 1;
        if (k + 1 < s->cl->c1 && ends_with(chunk_word(x, k), "ly")) k++;   /* ("her hand slowly higher") */
        if (in_list(chunk_word(x, k), WHERE)) return;
    }
    if (x->groinSubj && !(lp->flags & LX_NOTHING) && lp->action != EA_EXPRESS && lp->action != EA_SIGH &&
        lp->action != EA_LAUGH && lp->action != EA_TREMBLE)
        return;
    /* "his tail flicks, then wraps round her ankle", "her wings shiver, then fold in": still the
     * tail, the wings, so only what's said of a thing ("then goes still") or of a face */
    /* (but a boot that stays planted, "pinning her to the wall", "holding him fast against the
     * crate": that pin is its owner's, done by its being there) */
    if (x->thingSubj && !(lp->flags & LX_NOTHING) && lp->action != EA_EXPRESS && lp->action != EA_SIGH &&
        lp->action != EA_LAUGH && lp->action != EA_TREMBLE && !(x->footSubj && lp->action == EA_PUSH))
        return;
    /* "his smile gone", not "his smile gone sharp": that's what it's turned to */
    if (s->cur.last >= 0 && lp->action == EA_EXPRESS && s->x->ch[s->cur.last].kind == 'w' && !strcmp(x->tok[x->ch[s->cur.last].head].w, "gone")) {
        int n = x->ch[s->cur.last].t1;
        if (n < x->ntok && !x->tok[n].punct && !is_func(x->tok[n].w) && strcmp(x->tok[n].w, "now") && !ends_with(x->tok[n].w, "ly")) return;
    }
    if ((lp->flags & LX_OWN) && !(lp->flags & LX_OTHER)) {
        /* "hands on her hips" said of someone else's hips is a touch, not an arm pose */
        for (int e = 0; e < s->pp->n; e++) {
            int k = s->cur.bind[e];
            if (k < 0 || s->pp->el[e].kind != 'n') continue;
            const Chunk *c = &x->ch[k];
            /* (a "his" that fits the subject as well can be his own: "laces his fingers together") */
            /* (but not when the text also calls the one it went to that: "baring her throat"
             * after tipping Ada's head back, Ada being a "her" here too) */
            if (c->noun && c->nk == NK_PART && c->actor >= 0 && c->actor != s->subj &&
                !(c->ownerPg && s->subj >= 0 && pron_fits(x, s->subj, c->ownerPg) &&
                  !(c->actor < EMOTE_MAX_ACTORS && x->alsoPg[c->actor] == c->ownerPg)))
                return;
        }
    }
    if (lp->flags & LX_OTHER) {
        /* "lifts your arm" moves someone else's; "lifts her arm" said of her own isn't this */
        /* (with own: the first part named is someone else's, "loops your arm over her shoulders") */
        bool other = false, both = (lp->flags & LX_OWN) != 0;
        for (int e = 0; e < s->pp->n && !other; e++) {
            int k = s->cur.bind[e];
            if (k < 0) continue;
            const Chunk *c = &x->ch[k];
            other = c->noun && c->nk == NK_PART && c->actor >= 0 && c->actor != s->subj;
            if (both && c->noun && c->nk == NK_PART) break;
        }
        if (!other) return;
    }
    if (lp->flags & LX_NEEDT) {
        bool has = false;
        for (int e = 0; e < s->pp->n && !has; e++) {
            int k = s->cur.bind[e];
            if (k < 0) continue;
            const PEl *el = &s->pp->el[e];
            if (el->kind == 's' && strchr("TAOHPQ", el->slot)) has = true;
            if (el->kind == 'n' && x->ch[k].noun && x->ch[k].actor >= 0 && x->ch[k].actor != s->subj &&
                (x->ch[k].nk == NK_PART || x->ch[k].nk == NK_ACTNOUN))
                has = true;
            if (el->kind == 'n' && x->ch[k].nk == NK_PROP && x->ch[k].prop >= 0 && lp->action == EA_SIT) has = true;
        }
        if (!has && (lp->flags & LX_RECIP) && s->cl->nsubj > 1) has = true;   /* "they kiss" */
        bool carry = !has && !s->canInherit && ((x->touchCarry && touch_like(lp->action)) || (lp->flags & LX_CONTEXT));
        if (!has && !s->canInherit && !carry) return;
        if (!has && !carry && !((lp->flags & LX_CONTEXT) && lp->action == EA_LOOK)) score -= 2;   /* ("sits on the crate, watching": someone) */
    }
    if (score > s->best->score) {
        *s->best = s->cur;
        s->best->score = score;
        s->best->pat = s->pat;
    }
}

/* what's done from where they are: "waves from the bench" isn't at the bench */
static bool from_where(EmoteAction a)
{
    return body_moves(a) || a == EA_WAVE || a == EA_NOD || a == EA_SHAKE_HEAD || a == EA_BOW || a == EA_POINT || a == EA_BECKON ||
           a == EA_EXPRESS || a == EA_LAUGH || a == EA_LOOK || a == EA_GLANCE || a == EA_SALUTE || a == EA_SHRUG || a == EA_TILT_HEAD;
}

static void search(Search *s, int ei, int ci, int score)
{
    const PPat *p = s->pp;
    if (ei == p->n) {
        if (s->cur.first >= 0) leaf(s, score);
        return;
    }
    const PEl *el = &p->el[ei];
    if (el->opt) {
        s->cur.bind[ei] = -1;
        search(s, ei + 1, ci, score);
    }
    int pen = 0;
    bool started = s->cur.first >= 0;
    for (int k = ci; k < s->cl->c1; k++) {
        if (s->used[k]) {
            if (started) break;
            continue;
        }
        const Chunk *c = &s->x->ch[k];
        /* "hops up from the bench" isn't sitting on it: a phrase that says nothing of a "from" can't
         * take what comes after one (a hand can: "wipes the dust from the table") */
        /* (nor is a wave, a nod or a look from the bench one at the bench) */
        if (el->kind == 's' && el->slot != 'E' && started && k > ci && s->x->ch[k - 1].kind == 'w' && from_where(LEX_PATTERNS[s->pat].action)) {
            static const char *const FROM[] = { "from", "out_of", "away_from", NULL };
            if (in_list(s->x->tok[s->x->ch[k - 1].head].w, FROM)) break;
        }
        /* "catches the faint rustle of her coat": the sound, not the coat */
        if (el->kind == 's' && started && k - 2 >= ci && s->x->ch[k - 1].kind == 'w' && !strcmp(s->x->tok[s->x->ch[k - 1].head].w, "of") &&
            s->x->ch[k - 2].kind == 'n' && s->x->ch[k - 2].nk == NK_OTHER) {
            static const char *const HEARD[] = { "sound", "noise", "creak", "rustle", "scrape", "scuff", "clink", "echo", "murmur", "scent", "smell",
                                                 "whiff", "hum", "jingle", "clatter", "crackle", "thud", "sight", "tread", "patter", "whisper", NULL };
            if (lem_in(&s->x->tok[s->x->ch[k - 2].head].lem, HEARD)) break;
        }
        /* "walks past William to the bench" isn't walking him there */
        if (el->kind == 's' && el->slot == 'A' && started && k > ci && s->x->ch[k - 1].kind == 'w' &&
            !strcmp(s->x->tok[s->x->ch[k - 1].head].w, "past"))
            break;
        /* "drawn by the warmth", "sharpened by the cold": what did it, not what's drawn or sharpened */
        if (el->kind == 's' && el->slot == 'N' && started && k > ci && s->x->ch[k - 1].kind == 'w' &&
            !strcmp(s->x->tok[s->x->ch[k - 1].head].w, "by"))
            break;
        if (el_match(s, el, c)) {
            int f = s->cur.first, l = s->cur.last;
            s->cur.bind[ei] = k;
            if (!started) s->cur.first = k;
            s->cur.last = k;
            search(s, ei + 1, k + 1, score + el_score(el) - pen);
            s->cur.bind[ei] = -1;
            s->cur.first = f;
            s->cur.last = l;
        }
        if (started) {
            /* skipping a person or a thing usually means the pattern is about something else */
            /* ("walks him back the two steps it takes to hit the bench": how far) */
            if (c->kind == 'n' && (c->nk == NK_ACTOR || c->nk == NK_PROP || c->nk == NK_IT) &&
                !(c->nk == NK_IT && word_at(s->x, k + 1, s->cl->c1, "takes")))
                break;
            /* ... or a body part it comes with: "sprawls back with one arm over the table" is the arm
             * over it (but "slides from her shoulder to his head" goes on past the shoulder) */
            if (c->kind == 'n' && c->nk == NK_PART && c->noun && c->t0 > 0 && !strcmp(s->x->tok[c->t0 - 1].w, "with")) break;
            /* ... and so does skipping "to give": "steps aside to give them room" isn't stepping to
             * them (but "guides it to rest on her waist" is the hand's resting: the object's) */
            if (c->kind == 'w' && c->t0 > 0 && (!strcmp(s->x->tok[c->t0 - 1].w, "to") || ends_with(s->x->tok[c->t0 - 1].w, "_to")) &&
                is_verbish(&s->x->tok[c->head])) {
                bool obj = false;
                /* (going somewhere to do it is two things: "crosses the room to sit on the bench") */
                /* ("tilts her head to kiss his cheek": her head, so kissing him is another thing she does) */
                EmoteAction does = LEX_PATTERNS[s->pat].action;
                bool head = does == EA_TILT_HEAD || does == EA_NOD || does == EA_LEAN || does == EA_TURN || does == EA_BOW || does == EA_RAISE_HEAD ||
                            does == EA_LOWER_HEAD;
                for (int e = 0; e < ei && !obj && !head && !body_moves(does); e++)
                    obj = s->cur.bind[e] >= 0 && s->x->ch[s->cur.bind[e]].kind == 'n';
                if (!obj) break;
            }
            pen += c->kind == 'n' ? 2 : 1;
            if (k - ci + 1 > MAX_GAP) break;
        }
    }
}

static void light_verb(Ctx *x, const Clause *cl, const bool *used, int subj, Match *best, int cover)
{
    for (int k = cl->c0; k < cl->c1; k++) {
        const Chunk *c = &x->ch[k];
        if (used[k] || c->kind != 'w' || (cover >= 0 && k != cover)) continue;
        bool lv = false;
        for (int i = 0; LEX_LIGHT_VERBS[i] && !lv; i++) lv = lem_has(&x->tok[c->head].lem, LEX_LIGHT_VERBS[i]);
        if (!lv) continue;
        int j = k + 1, ia = -1, an = -1, t = -1;
        if (j < cl->c1 && !used[j] && x->ch[j].kind == 'n' && x->ch[j].nk == NK_ACTOR && x->ch[j].actor >= 0) ia = j++;
        if (j < cl->c1 && !used[j] && x->ch[j].kind == 'n' && x->ch[j].nk == NK_ACTNOUN) an = j++;
        else continue;
        int last = j - 1;
        if (j + 1 < cl->c1 && !used[j] && !used[j + 1] && x->ch[j].kind == 'w' &&
            in_list(x->tok[x->ch[j].head].w, LOOK_PREPS) && slot_ok(x, 'T', &x->ch[j + 1], subj)) {
            t = j + 1;
            last = j + 1;
        }
        int score = 3 + 5 + (ia >= 0 ? 4 : 0) + (t >= 0 ? 7 : 0) + 1;
        if (score > best->score) {
            memset(best, 0, sizeof *best);
            for (int e = 0; e < MAX_EL; e++) best->bind[e] = -1;
            best->pat = -1;
            best->score = score;
            best->first = k;
            best->last = last;
            best->lvAct = an;
            /* ("gives him a push toward the bench" pushes him, "gives him a kiss on his cheek" the cheek) */
            best->lvTarget = t >= 0 && (ia < 0 || x->ch[t].nk == NK_PART) ? t : ia;
        }
    }
}

extern bool emote_debug_chunks;

/* The clause's main verb: the first verb after its subject ("He slowly reaches for...",
 * "Leaning against the pillar"), or -1 when there's none ("arms loose at his sides"). */
static int main_verb(Ctx *x, const Clause *cl)
{
    int k = cl->c0;
    while (k < cl->c1 && (x->ch[k].kind == 'p' || skip_lead(x, &x->ch[k]))) k++;
    for (; k < cl->c1; k++) {
        const Chunk *c = &x->ch[k];
        if (c->kind != 'w') continue;
        const Tok *t = &x->tok[c->head];
        if (is_func(t->w) || in_list(t->w, BE) || (ends_with(t->w, "ly") && !is_verbish(t))) continue;
        /* "You feel her hand on your shoulder", "sees him flinch": what's felt or seen is what happens */
        static const char *const PERCEIVE[] = { "feel", "sense", "notice", "see", "hear", "watch", "find", NULL };
        for (int i = 0; PERCEIVE[i]; i++)
            if (lem_has(&t->lem, PERCEIVE[i])) return -1;
        /* "I start slowly moving my hand", "keeps stroking", "begins to pace": the verb after it */
        static const char *const ASPECT[] = { "start", "begin", "keep", "continue", "resume", "try", "go_on", NULL };
        bool aspect = false;
        for (int i = 0; ASPECT[i] && !aspect; i++) aspect = lem_has(&t->lem, ASPECT[i]);
        if (aspect) {
            int j = k + 1;
            while (j < cl->c1 && x->ch[j].kind == 'w' && (ends_with(x->tok[x->ch[j].head].w, "ly") || !strcmp(x->tok[x->ch[j].head].w, "to"))) j++;
            if (j < cl->c1 && x->ch[j].kind == 'w' && is_verbish(&x->tok[x->ch[j].head])) {
                k = j - 1;
                continue;
            }
        }
        return is_verbish(t) ? k : -1;
    }
    return -1;
}

/* "eases back to reach up", "steps aside to give them room": a "to" before it makes a second
 * thing they do, not a description */
static bool infinitive(const Ctx *x, const Clause *cl, const Match *m)
{
    const Chunk *c = &x->ch[m->first];
    if (c->kind != 'w' || c->t0 <= x->ch[cl->c0].t0) return false;
    const char *w = x->tok[c->t0 - 1].w;
    /* "walks over_to pick it up" (not "guides it to rest on her waist": the object does that) */
    if ((!strcmp(w, "to") || ends_with(w, "_to")) && !(m->first - 2 >= cl->c0 && word_at(x, m->first - 2, cl->c1, "takes"))) {
        int k = m->first - 2;   /* before the "to" */
        if (k >= cl->c0) {
            const Chunk *o = &x->ch[k];
            /* ("stands on her toes to kiss him": her own toes, so it's still her) */
            bool own = o->nk == NK_PART && o->actor >= 0 && cl->nsubj > 0 && o->actor == cl->subj[0];
            /* ("steps past William to perch on the bench", "leans on him to reach the shelf": he's only
             * who they go by, not who's got to do it, as in "beckons to William to sit") */
            static const char *const BY[] = { "past", "by", "around", "behind", "beside", "after", "before", "over", "across", "beyond",
                                              "between", "on", "against", "from", "away_from", "next_to", "in_front_of", "with", "without", NULL };
            if (k - 1 >= cl->c0 && x->ch[k - 1].kind == 'w' && in_list(x->tok[x->ch[k - 1].head].w, BY)) return true;
            /* ("turns to William to hug him": it's done to him, so it isn't his to do) */
            if (o->nk == NK_ACTOR && o->actor >= 0)
                for (int j = m->first + 1; j <= m->last; j++)
                    if (x->ch[j].kind == 'n' && (x->ch[j].nk == NK_ACTOR || x->ch[j].nk == NK_PART) && x->ch[j].actor == o->actor) return true;
            if (o->kind == 'n' && (o->nk == NK_ACTOR || o->nk == NK_IT || (o->nk == NK_PART && !own)) && o->t1 == c->t0 - 1) return false;
        }
        return true;
    }
    /* "snorts from where she's kneeling by the crate": a subject of its own, so a clause of its own */
    if (m->first > cl->c0) {
        const Chunk *p = &x->ch[m->first - 1];
        if (p->kind == 'n' && p->nk == NK_ACTOR && p->pg && p->pc == PC_SUBJ) return true;   /* not "feeling him press" */
    }
    return false;
}


/* What a clause's leftover words may still say once its main verb is read: the face, the eyes,
 * the head, a sound, a pose of one's own body. Nothing that moves them, sits them down or puts a
 * hand on anyone. */
static bool aside_action(const Ctx *x, const Match *m, int subj)
{
    EmoteAction a;
    if (m->pat >= 0) {
        const LexPattern *lp = &LEX_PATTERNS[m->pat];
        if (lp->flags & LX_NOTHING) return true;
        a = lp->action;
    } else
        a = m->lvAct >= 0 ? (EmoteAction)LEX_ACTNOUNS[x->ch[m->lvAct].actnoun].a : EA_NONE;
    switch (a) {
    case EA_LOOK: case EA_GLANCE: case EA_LOOK_AWAY: case EA_NOD: case EA_SHAKE_HEAD: case EA_TILT_HEAD:
    case EA_LOWER_HEAD: case EA_RAISE_HEAD: case EA_EXPRESS: case EA_SIGH: case EA_LAUGH: case EA_TREMBLE:
    case EA_SHRUG: case EA_FLINCH: case EA_PIECE:
        return true;
    case EA_ARMS: case EA_BEHAVIOUR:
        /* their own arms ("arms crossed"), not a hold on someone else */
        if (m->pat < 0) return a == EA_ARMS;
        for (int e = 0; e < g_pats[m->pat].n; e++) {
            int k = m->bind[e];
            if (k < 0) continue;
            const Chunk *c = &x->ch[k];
            if (c->noun && (c->nk == NK_ACTOR || c->nk == NK_PART) && c->actor >= 0 && c->actor != subj) return false;
        }
        return true;
    default:
        return false;
    }
}

/* "looks down AT the hand on his breastplate": the reading after the main verb is what a
 * preposition of it is about, so description; "taps her fingers against her knee" reads the
 * verb's own object, so it's what's done */
static bool prep_between(const Ctx *x, int mv, int first)
{
    static const char *const PREPS[] = {
        "at", "to", "toward", "towards", "on", "upon", "onto", "into", "in", "over", "under", "across", "against",
        "with", "of", "from", "by", "near", "beside", "behind", "around", "through", "along", "for", "about",
        "after", "past", "between", "before", "like", "as", "down_at", "up_at", "back_at", "over_at", "toward",
        NULL
    };
    if (first <= mv) return false;
    for (int k = mv + 1; k < first; k++) {
        const Chunk *c = &x->ch[k];
        if (c->kind == 'w' && (in_list(x->tok[c->head].w, PREPS) || ends_with(x->tok[c->head].w, "_at"))) return true;
    }
    return false;
}

static void best_match(Ctx *x, const Clause *cl, const bool *used, int subj, bool canInherit, int cover,
                       EmotePart subjPart, bool garment, int thing, Match *best)
{
    memset(best, 0, sizeof *best);
    best->score = -1;
    Search s = { .x = x, .cl = cl, .used = used, .subj = subj, .canInherit = canInherit, .cover = cover,
                 .subjPart = subjPart, .garment = garment, .thing = thing, .best = best };
    for (int p = 0; p < LEX_PATTERN_COUNT; p++) {
        if (LEX_PATTERNS[p].action == EA_NONE && !(LEX_PATTERNS[p].flags & LX_NOTHING)) continue;   /* didn't resolve */
        if (LEX_PATTERNS[p].flags & LX_MANNER) continue;   /* only colours what was done */
        s.pat = p;
        s.pp = &g_pats[p];
        memset(&s.cur, 0, sizeof s.cur);
        for (int e = 0; e < MAX_EL; e++) s.cur.bind[e] = -1;
        s.cur.first = s.cur.last = -1;
        search(&s, 0, cl->c0, 0);
    }
    light_verb(x, cl, used, subj, best, cover);
}

/* Is the match something done, not description: it reads the clause's main verb, or a verb of
 * its own ("to reach up", "it to rest on her waist", "where she's kneeling") */
static bool predicate(const Ctx *x, const Clause *cl, const Match *m, int mv, int subj)
{
    if (mv >= 0 && m->first <= mv && mv <= m->last) return true;
    if (infinitive(x, cl, m)) return true;
    /* "steadies him with a hand on his back": the hand is how they do it */
    if (with_part(x, &x->ch[m->first]) && (x->ch[m->first].actor < 0 || x->ch[m->first].actor == subj)) return true;
    if (m->pat < 0) return false;
    const PPat *pp = &g_pats[m->pat];
    for (int e = 0; e < pp->n; e++) {
        int k = m->bind[e];
        if (k <= m->first || pp->el[e].kind != 'w') continue;
        const Chunk *c = &x->ch[k];
        if (!is_verbish(&x->tok[c->head]) || c->t0 < 1) continue;
        const char *w = x->tok[c->t0 - 1].w;
        if (!strcmp(w, "to") || ends_with(w, "_to")) return true;
    }
    return false;
}

/* where what's done by whoever a look watches starts ("watches you | sit"), or -1 */
/* can "her", "my" be the one doing it */
static bool pron_fits_own(const Ctx *x, int a, int pg)
{
    return pg == PG_I ? a == x->me : pg == PG_YOU ? a == x->you : gender_is(x, a, pg);
}

static int watched_from(const Ctx *x, const Clause *cl, const Match *m)
{
    if (m->pat < 0) return -1;
    EmoteAction a = LEX_PATTERNS[m->pat].action;
    int j = m->last + 1;
    const Chunk *o = &x->ch[m->last];
    /* ("turns his head just enough to brush her sleeve": his own head, and his own brushing) */
    if (o->kind == 'n' && o->nk == NK_PART && o->part == EP_HEAD &&
        (o->actor >= 0 ? cl->nsubj > 0 && o->actor == cl->subj[0] : o->ownerPg && cl->nsubj > 0 && pron_fits_own(x, cl->subj[0], o->ownerPg)))
        return -1;
    if ((a == EA_LOOK || a == EA_GLANCE) && j < cl->c1 && o->kind == 'n' && (o->nk == NK_ACTOR || o->nk == NK_PART) &&
        x->ch[j].kind == 'w' && is_verbish(&x->tok[x->ch[j].head]) && !is_func(x->tok[x->ch[j].head].w) &&
        !ends_with(x->tok[x->ch[j].head].w, "ly") && !ends_with(x->tok[x->ch[j].head].w, "ed"))   /* "looks at her, startled" */
        return j;
    return -1;
}

/* "lets him | guide me", "makes her | kneel", "forcing her to | meet his eyes": the chunk of whoever
 * is let or made to do what starts at chunk k, or -1 */
static int caused_by(const Ctx *x, const Clause *cl, int k)
{
    static const char *const BARE[] = { "let", "allow", "make", "have", "help", NULL };
    static const char *const TO[] = { "help", "force", "compel", "make", "get", "allow", "urge", "coax", "push", "drive", "goad", NULL };
    /* ("making me suddenly drop the cup": past an adverb) */
    if (k >= cl->c0 + 3 && x->ch[k - 1].kind == 'w' && x->ch[k - 1].t1 - x->ch[k - 1].t0 == 1 &&
        ends_with(x->tok[x->ch[k - 1].head].w, "ly") && x->ch[k - 2].kind == 'n')
        k--;
    if (k < cl->c0 + 2) return -1;
    int lv = k - 2, who = k - 1;
    bool to = x->ch[k - 1].kind == 'w' && !strcmp(x->tok[x->ch[k - 1].head].w, "to");
    if (to) {
        if (k < cl->c0 + 3) return -1;
        lv = k - 3;
        who = k - 2;
    }
    const Chunk *v = &x->ch[lv], *w = &x->ch[who];
    if (v->kind != 'w' || w->kind != 'n' || w->nk != NK_ACTOR) return -1;
    for (int q = 0; (to ? TO : BARE)[q]; q++)
        if (lem_has(&x->tok[v->head].lem, (to ? TO : BARE)[q])) return who;
    if (!to && (!strcmp(x->tok[v->head].w, "has") || !strcmp(x->tok[v->head].w, "had"))) return who;   /* ("has William kneel") */
    return -1;
}

static int find_matches(Ctx *x, const Clause *cl, int subj, bool canInherit, Match *out, int max, bool *aside)
{
    bool used[MAX_CHUNK];
    memset(used, 0, sizeof used);
    int n = 0;
    *aside = false;
    /* "lets the silence stretch", "lets her tunic pull taut", "lets that hang": whatever is let do
     * something isn't a body, so neither is what it does ("lets her eyes close" is) */
    for (int k = cl->c0; k + 1 < cl->c1; k++) {
        const Chunk *c = &x->ch[k];
        if (c->kind != 'w' || !(lem_has(&x->tok[c->head].lem, "let") || lem_has(&x->tok[c->head].lem, "allow"))) continue;
        const Chunk *d = &x->ch[k + 1];
        static const char *const things[] = {
            "that", "this", "it", "silence", "quiet", "moment", "pause", "word", "words", "question", "tension",
            "comment", "remark", "statement", "offer", "threat", "thought", "implication", "admission", "answer",
            "beat", "name", "joke", "promise", "warning", "sound", "noise", "tunic", "robe", "cloak", "dress",
            "skirt", "sash", "shirt", "coat", "cape", "hood", "blanket", "fabric", "cloth", NULL
        };
        bool thing = (d->kind == 'n' && (d->nk == NK_OTHER || (d->nk == NK_IT && d->prop < 0))) ||
                     (d->kind == 'w' && in_list(x->tok[d->head].w, things));
        /* clothes are listed as body parts too ("tunic" is the chest), but "lets her tunic pull taut"
         * is the cloth; "lets her eyes close" is her */
        for (int t = d->t0; t < d->t1 && !thing && d->nk != NK_ACTOR; t++) thing = in_list(x->tok[t].w, things);
        /* ("lowers her hand and lets it rest on his shoulder": that's the hand) */
        static const char *const RESTS[] = { "rest", "settle", "lie", "linger", NULL };
        if (thing && !strcmp(x->tok[d->head].w, "it") && k + 2 < cl->c1 && x->ch[k + 2].kind == 'w' && lem_in(&x->tok[x->ch[k + 2].head].lem, RESTS) &&
            x->ch[cl->c1 - 1].kind == 'n' && x->ch[cl->c1 - 1].nk == NK_PART)
            thing = false;
        /* ("lets her cloak fall from her shoulders": that's taking it off) */
        static const char *const OVER[] = { "cloak", "cape", "coat", "jacket", "shawl", "mantle", NULL };
        static const char *const FALLS[] = { "fall", "drop", "slip", "slide", "pool", NULL };
        if (thing && k + 2 < cl->c1 && in_list(x->tok[d->head].w, OVER) && x->ch[k + 2].kind == 'w' && lem_in(&x->tok[x->ch[k + 2].head].lem, FALLS) &&
            !word_at(x, k + 3, cl->c1, "open"))
            thing = false;
        if (!thing) continue;
        for (int j = k; j < cl->c1; j++) used[j] = true;
        *aside = true;
        break;
    }
    /* "feeling him press against her", "sees Mira flinch": what someone is seen or felt doing is
     * theirs, not the one feeling it (and who it's aimed at, from their side, isn't known); "I
     * feel myself slipping" is still mine */
    for (int k = cl->c0; k + 2 < cl->c1; k++) {
        const Chunk *c = &x->ch[k], *who = &x->ch[k + 1], *v = &x->ch[k + 2];
        if (c->kind != 'w' || !(lem_has(&x->tok[c->head].lem, "feel") || lem_has(&x->tok[c->head].lem, "sense") ||
                                lem_has(&x->tok[c->head].lem, "hear") || lem_has(&x->tok[c->head].lem, "notice") ||
                                lem_has(&x->tok[c->head].lem, "see")))
            continue;
        if (who->kind != 'n' || who->nk != NK_ACTOR || who->pc == PC_SUBJ || who->pc == PC_REFL || v->kind != 'w' || !is_verbish(&x->tok[v->head]) ||
            ends_with(x->tok[v->head].w, "ly"))
            continue;
        for (int j = k + 2; j < cl->c1; j++) used[j] = true;
        break;
    }
    /* "feels her shoulders get rubbed": someone else's doing, not hands of her own on them */
    for (int k = cl->c0; k + 3 < cl->c1; k++) {
        static const char *const GETS[] = { "get", "gets", "getting", "got", "being", NULL };
        const Tok *v = &x->tok[x->ch[k + 3].head];
        if (x->ch[k].kind != 'w' || !(lem_has(&x->tok[x->ch[k].head].lem, "feel") || lem_has(&x->tok[x->ch[k].head].lem, "sense")) ||
            x->ch[k + 1].kind != 'n' || !in_list(chunk_word(x, k + 2), GETS) || x->ch[k + 3].kind != 'w' || !(ends_with(v->w, "ed") || irregular(v->w)))
            continue;
        for (int j = k; j < cl->c1; j++) used[j] = true;
        break;
    }
    EmotePart subjPart;
    bool garment;
    int thing;
    clause_part_subject(x, cl, &subjPart, &garment, &thing);
    int mv = main_verb(x, cl);
    while (n < max) {
        Match best;
        best_match(x, cl, used, subj, canInherit && n == 0, -1, subjPart, garment, thing, &best);
        if (best.score < 3) break;
        bool own = predicate(x, cl, &best, mv, subj);
        /* the main verb's reading first, when what scores higher elsewhere is only description
         * ("looks down at the hand on his breastplate") */
        if (n == 0 && !own && mv >= 0 && !used[mv] && prep_between(x, mv, best.first)) {
            Match bm;
            best_match(x, cl, used, subj, canInherit, mv, subjPart, garment, thing, &bm);
            if (bm.score >= 3) {
                best = bm;
                own = true;
            }
        }
        /* What's left of a clause once its main verb has its words is mostly description: "the
         * orange tunic shifting at her hips", "the hand on his breastplate". Only what a face, eyes,
         * head or one's own arms do is read there, or a verb of its own ("eases back to reach up");
         * anything else would be a second action made of a scrap of description, and a wrong
         * action is worse than none. */
        if (n > 0 && !own && !aside_action(x, &best, subj) && caused_by(x, cl, best.first) < 0) {
            for (int k = best.first; k <= best.last; k++) used[k] = true;
            if (emote_debug_chunks) fprintf(stderr, "    (dropped: %s)\n", best.pat >= 0 ? emote_pattern_spec(best.pat) : "(light verb)");
            continue;
        }
        for (int k = best.first; k <= best.last; k++) used[k] = true;
        /* "watches you sit", "watches your lips meet the rim": the verb after whoever is
         * watched is what they do, not the watcher. Whatever was matched there first goes too
         * ("watches you cross the room toward Mira" isn't her crossing it) */
        int w = watched_from(x, cl, &best);
        if (w >= 0) {
            for (int j = w; j < cl->c1; j++) used[j] = true;
            int kept = 0;
            for (int i = 0; i < n; i++)
                if (out[i].first < w) out[kept++] = out[i];
            n = kept;
        }
        if (emote_debug_chunks) {
            fprintf(stderr, "    match %d score=%d [", n, best.score);
            for (int k = best.first; k <= best.last; k++)
                for (int t = x->ch[k].t0; t < x->ch[k].t1; t++) fprintf(stderr, "%s%s", k > best.first || t > x->ch[k].t0 ? " " : "", x->tok[t].w);
            fprintf(stderr, "]  %s\n", best.pat >= 0 ? emote_pattern_spec(best.pat) : "(light verb)");
        }
        out[n++] = best;
    }
    /* in the order they're written */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && out[j].first < out[j - 1].first; j--) {
            Match t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

/* ------------------------------------------------------------------ commands */

static void cmd_init(EmoteCmd *c, int actor, EmoteAction act, EmoteMode mode)
{
    memset(c, 0, sizeof *c);
    c->actor = actor;
    c->action = act;
    c->mode = mode;
    c->intensity = 1;
    c->speed = 1;
    c->clause = -1;
}

static const char *const WOOD[] = { "wood", "boards", "planks", "grain", "tabletop", NULL };
static EmoteRef ref_of(Ctx *x, const Chunk *c, int actor)
{
    EmoteRef r = { 0 };
    const Tok *t = &x->tok[c->head];
    if (c->kind == 'w' && !c->noun) {
        const LexWord *d = word_exact(LEX_DIRS, t->w);
        if (d) { r.kind = ER_DIR; r.id = d->a; }
        return r;
    }
    switch (c->nk) {
    case NK_ACTOR:
        if (c->actor >= 0) { r.kind = ER_ACTOR; r.id = c->actor; }
        break;
    case NK_GROUP:
        r.kind = ER_ACTOR;
        r.id = other_actor(x, actor);
        break;
    case NK_PART: {
        int o = c->actor;
        /* "leans back on one hand", "props herself up on an elbow": a hand no one owns that someone
         * leans or sits on is their own (but "guides one hand down" is someone else's, and "the hand
         * on his breastplate" one already there) */
        bool own = x->refOwnEff && (c->partFlags & 1) && !in_list(x->tok[c->t0].w, DEFINITE);
        if (o < 0) o = (c->partFlags & 2) || own ? actor : other_actor(x, actor);
        /* "glances to her right", "leans to his left": that way */
        if (o == actor && c->part == EP_WAIST && (!strcmp(t->w, "left") || !strcmp(t->w, "right"))) {
            r.kind = ER_DIR;
            r.id = !strcmp(t->w, "left") ? ED_LEFT : ED_RIGHT;
            break;
        }
        r.kind = ER_ACTOR;
        r.id = o;
        r.part = c->part;
        r.side = c->side ? c->side : (c->plural && pairable(c->part)) ? ES_BOTH : ES_ANY;
        break;
    }
    case NK_PROP:
    case NK_IT:
        if (c->prop >= 0) {
            r.kind = ER_PROP;
            r.id = c->prop;
            for (int i = c->t0; i < c->head && c->nk == NK_PROP; i++) r.other |= !strcmp(x->tok[i].w, "other");
        }
        break;
    case NK_OTHER:
        if (appendage(c, t)) {
            r.kind = ER_ACTOR;
            r.id = c->actor;
        }
        break;
    case NK_SURFACE:
        r.kind = ER_SURFACE;
        r.id = c->surface;
        /* "your palms press onto the rough wood": the table's they're on, or was just named */
        if (r.id == EMS_WALL && in_list(t->w, WOOD)) {
            int p = x->lastProp >= 0 && x->nsaid - x->lastPropSaid <= 1 ? x->lastProp : -1;
            if (actor >= 0 && actor < EMOTE_MAX_ACTORS && x->propOn[actor] >= 0 && p < 0) p = x->propOn[actor];
            if (p >= 0 && p < x->cast->propCount && !(x->cast->props[p].flags & EMOTE_PROP_HOLD)) { r.kind = ER_PROP; r.id = p; }
        }
        break;
    case NK_DIRNOUN:
        r.kind = ER_DIR;
        r.id = c->dir;
        break;
    default:
        break;
    }
    return r;
}

static int addressee_for(const Ctx *x, int actor)
{
    if (x->addressee >= 0 && x->addressee != actor) return x->addressee;
    if (x->you >= 0 && x->you != actor) return x->you;
    for (int a = 0; a < x->cast->actorCount; a++)
        if (a != actor && x->cast->actors[a].player) return a;
    return -1;
}

static bool has_gaze(const Ctx *x, int actor)
{
    for (int i = x->clauseCmd0; i < x->out->count; i++) {
        const EmoteCmd *c = &x->out->cmds[i];
        if (c->actor == actor && (c->action == EA_LOOK || c->action == EA_GLANCE || c->action == EA_LOOK_AWAY ||
                                  c->action == EA_TURN_AWAY))
            return true;
    }
    return false;
}

static bool posture(EmoteAction a)
{
    return a == EA_SIT || a == EA_LIE || a == EA_KNEEL || a == EA_CROUCH || a == EA_LEAN || a == EA_STAND ||
           a == EA_CRAWL;
}

/* Who's with whom: a touch, a kiss, a position, kneeling at someone's feet or sitting in their
 * lap pairs the two of them, for the pronouns of the messages after ("I kiss her" is whoever was
 * just with you). */
static void note_partners(Ctx *x, const EmoteCmd *c)
{
    /* "Brann steps aside": out of the position he was in, so a hand on the player after it
     * ("Dorian claps a hand on your shoulder") pairs them for the next "him" */
    if (!c->implied && c->mode != EM_STOP && c->actor >= 0 && c->actor < EMOTE_MAX_ACTORS && x->inPos[c->actor] &&
        (c->action == EA_RETREAT || ((c->action == EA_MOVE || c->action == EA_APPROACH) && !c->weak &&
                                     !(c->target.kind == ER_ACTOR && c->target.id == x->partner[c->actor])))) {
        int p = x->partner[c->actor];
        x->inPos[c->actor] = false;
        if (p >= 0 && p < EMOTE_MAX_ACTORS && x->partner[p] == c->actor) x->inPos[p] = false;
    }
    if (c->implied || c->mode == EM_STOP || c->target.kind != ER_ACTOR || c->actor < 0) return;
    int t = c->target.id;
    if (t < 0 || t == c->actor || t >= EMOTE_MAX_ACTORS || c->actor >= EMOTE_MAX_ACTORS) return;
    bool pairs = false;
    switch (c->action) {
    case EA_PLACE: case EA_TOUCH: case EA_PAT: case EA_STROKE: case EA_HOLD: case EA_SHAKE: case EA_PUSH:
    case EA_PULL: case EA_HUG: case EA_POKE: case EA_KISS: case EA_HANDSHAKE: case EA_SEX:
    case EA_KNEEL: case EA_SIT: case EA_LIE: case EA_TEMPO:
        pairs = true;
        break;
    case EA_BEHAVIOUR: {
        const EmoteBehaviour *b = emote_behaviour_get(c->ext);
        pairs = b && b->position;
        break;
    }
    case EA_MOVE: case EA_APPROACH:
        pairs = c->near > 0.0f && c->near < 0.6f;   /* right up to them */
        break;
    default:
        break;
    }
    if (!pairs) return;
    /* someone in a position stays paired with the one they're in it with: a hand on a bystander
     * ("I reach for Mira's hand" while kneeling for William) doesn't change whom "him" is */
    bool position = c->action == EA_SEX || (c->action == EA_BEHAVIOUR && emote_behaviour_get(c->ext)->position);
    if (!position && ((x->inPos[c->actor] && x->partner[c->actor] != t) || (x->inPos[t] && x->partner[t] != c->actor)))
        return;
    if (position) {
        for (int a = 0; a < EMOTE_MAX_ACTORS; a++)
            if (x->inPos[a] && (a == c->actor || a == t || x->partner[a] == c->actor || x->partner[a] == t)) x->inPos[a] = false;
        x->inPos[c->actor] = x->inPos[t] = true;
    }
    x->partner[c->actor] = t;
    x->partner[t] = c->actor;
}

static void emit(Ctx *x, EmoteCmd *c)
{
    EmoteScript *o = x->out;
    if (o->count >= EMOTE_MAX_CMDS) return;
    /* "presses into the adventurer's palm", "hips shifting into his grip": into someone's hand is
     * leaning into it, not walking over to it */
    if (c->action == EA_MOVE && c->target.kind == ER_ACTOR && c->target.id != c->actor &&
        (c->target.part == EP_HAND || c->target.part == EP_FINGER || c->target.part == EP_FIST)) {
        c->action = EA_LEAN;
        c->rel = EREL_NONE;
    }
    /* "watches with hooded eyes", "lifts her gaze": eyes look, they aren't looked at or held */
    if (c->target.kind == ER_ACTOR && c->target.id == c->actor && c->target.part == EP_EYES && c->mode != EM_STOP) {
        if (c->action == EA_HOLD || c->action == EA_TOUCH) return;
        if (c->action == EA_LOOK || c->action == EA_GLANCE) {
            c->target.kind = ER_NONE;
            c->target.id = -1;
            c->target.part = EP_NONE;
        }
    }
    /* looking at, holding or grabbing their whole self ("eyes fixed on the two of them" read as
     * himself, "catches herself"): a misreading, and acting it out is worse than nothing */
    if (c->target.kind == ER_ACTOR && c->target.id == c->actor && c->target.part == EP_NONE && c->mode != EM_STOP) {
        switch (c->action) {
        case EA_LOOK: case EA_GLANCE: case EA_HOLD: case EA_TOUCH: case EA_PAT: case EA_PLACE: case EA_PUSH:
        case EA_PULL: case EA_POKE: case EA_KISS: case EA_HUG: case EA_SHAKE: case EA_STRIKE: case EA_APPROACH:
        case EA_MOVE: case EA_HANDSHAKE:
            return;
        case EA_SIT: case EA_KNEEL: case EA_CROUCH: case EA_LIE: case EA_LEAN: case EA_STAND:
            /* "settles cross-legged beside them" read as beside himself: just the posture */
            c->target.kind = ER_NONE;
            c->target.id = -1;
            c->rel = EREL_NONE;
            break;
        default:
            break;
        }
    }
    /* "walks to the door to leave": there first, and then off; "walks over to him, stopping inches from
     * his face": that's how near the walk goes */
    for (int i = o->count - 1; i >= 0 && x->groupUsed && (c->action == EA_RETREAT || (c->action == EA_APPROACH && c->near > 0.0f)); i--) {
        EmoteCmd *p = &o->cmds[i];
        if (p->group != x->group || p->actor != c->actor || p->action != EA_MOVE || p->mode != EM_HOLD || p->implied) continue;
        if (c->action == EA_RETREAT && c->target.kind == ER_NONE && (p->target.kind == ER_PROP || p->target.kind == ER_SURFACE)) boundary(x);
        else if (c->action == EA_APPROACH && p->rel == EREL_TO && p->target.kind == ER_ACTOR && p->target.id == c->target.id) {
            p->near = c->near;
            return;
        }
        break;
    }
    /* "follows her to the bench and stops in front of her": behind her there, and then round to the front */
    for (int i = o->count - 1; i >= 0 && x->groupUsed && c->action == EA_MOVE && c->mode == EM_HOLD &&
         (c->rel == EREL_FRONT || c->rel == EREL_NEXT_TO); i--) {
        const EmoteCmd *p = &o->cmds[i];
        if (p->group != x->group || p->actor != c->actor || p->action != EA_MOVE || p->clause == c->clause) continue;
        if (p->rel == EREL_BEHIND && p->near > 0.0f && p->target.kind == c->target.kind && p->target.id == c->target.id) boundary(x);
        break;
    }
    /* the same thing said twice in one breath ("glares, jaw clenched"; "hops onto the table and sits") */
    if (x->groupUsed) {
        for (int i = 0; i < o->count; i++) {
            const EmoteCmd *p = &o->cmds[i];
            if (p->group != x->group || p->actor != c->actor || p->action != c->action || p->ext != c->ext) continue;
            bool sameTarget = p->target.kind == c->target.kind && p->target.id == c->target.id &&
                              p->target.part == c->target.part;
            if (sameTarget && p->expr == c->expr && p->arms == c->arms && p->mode == c->mode) return;
            if (posture(c->action) && c->target.kind == ER_NONE) return;
            /* ("Her hands settle over his, pressing them harder against her": still on his hands) */
            if (c->action == EA_PLACE && c->target.kind == ER_ACTOR && c->target.part == EP_NONE && p->target.kind == ER_ACTOR &&
                p->target.id == c->target.id && p->target.part == EP_HAND)
                return;
        }
        /* "lowers herself onto the mattress, moving carefully": how she sat down, not a step on */
        if (c->action == EA_MOVE && c->target.kind == ER_DIR && c->target.id == ED_FORWARD && c->mode == EM_ONCE)
            for (int i = 0; i < o->count; i++) {
                const EmoteCmd *p = &o->cmds[i];
                if (p->group == x->group && p->actor == c->actor && p->target.kind != ER_NONE &&
                    (p->action == EA_SIT || p->action == EA_KNEEL || p->action == EA_LIE))
                    return;
            }
        /* "walks over and kneels beside the chest", "drops to all fours and crawls to the door":
         * the bare step is part of the one that says where */
        if (c->target.kind != ER_NONE && (c->action == EA_MOVE || posture(c->action))) {
            for (int i = o->count - 1; i >= 0; i--) {
                const EmoteCmd *p = &o->cmds[i];
                /* ... and so is a step with nowhere said ("steps close behind him") */
                bool step = p->action == EA_MOVE && p->target.kind == ER_DIR && p->target.id == ED_FORWARD && p->mode == EM_ONCE;
                if (p->group != x->group || p->actor != c->actor || (p->target.kind != ER_NONE && !step)) continue;
                if (p->action != EA_APPROACH && !step && !(p->action == c->action && posture(c->action))) continue;
                memmove(&o->cmds[i], &o->cmds[i + 1], sizeof o->cmds[0] * (size_t)(o->count - i - 1));
                o->count--;
                if (x->clauseCmd0 > i) x->clauseCmd0--;
            }
        }
    }
    /* "sits down, stands up again": one after the other */
    if (x->groupUsed && posture(c->action) && c->mode == EM_HOLD)
        for (int i = x->sentCmd0; i < x->clauseCmd0; i++) {
            const EmoteCmd *p = &o->cmds[i];
            if (p->group != x->group || p->actor != c->actor || !posture(p->action) || p->mode != EM_HOLD ||
                p->action == EA_LEAN || c->action == EA_LEAN || (p->action == EA_STAND) == (c->action == EA_STAND))
                continue;
            boundary(x);
            break;
        }
    /* "picks up the box and walks to the table", "sets her mug down and sits on the bench": a
     * thing taken up or put down by someone who then goes somewhere, or sits, lies or kneels, is in
     * hand (or out of it) first; nobody walks off before they've got it, or sits still holding it */
    if (x->groupUsed && (posture(c->action) || c->action == EA_MOVE || c->action == EA_APPROACH ||
                         c->action == EA_RETREAT || c->action == EA_CRAWL)) {
        for (int i = 0; i < o->count; i++) {
            const EmoteCmd *p = &o->cmds[i];
            if (p->group != x->group || p->actor != c->actor) continue;
            bool small = p->target.kind == ER_PROP && p->target.id >= 0 && p->target.id < x->cast->propCount &&
                         (x->cast->props[p->target.id].flags & (EMOTE_PROP_HOLD | EMOTE_PROP_CARRY));
            if ((p->action == EA_HOLD && p->mode != EM_STOP && small) || (p->action == EA_RELEASE && p->obj.kind == ER_PROP)) {
                boundary(x);
                break;
            }
        }
    }
    open_group(x);
    c->group = x->group;
    c->clause = x->clauseIdx;
    o->cmds[o->count++] = *c;
    if (x->clauseIdx >= 0) o->clauses[x->clauseIdx].group = x->group;
    note_partners(x, c);
}

/* rewrites that read better as something else */
static void apply_rules(EmoteCmd *c, bool weapon)
{
    if (c->action == EA_LOOK && c->target.kind == ER_DIR && c->target.id == ED_AWAY) {
        c->action = EA_LOOK_AWAY;
        memset(&c->target, 0, sizeof c->target);
    }
    bool self = c->target.kind == ER_ACTOR && c->target.id == c->actor;
    EmotePart p = c->target.part;
    if ((c->action == EA_PLACE || c->action == EA_TOUCH || c->action == EA_HOLD || c->action == EA_STROKE) && self) {
        int arms = -1;
        if (p == EP_HIP && weapon) arms = EAR_HILT;
        else if ((p == EP_HIP || p == EP_WAIST) && c->action == EA_PLACE) arms = EAR_HIPS;
        else if (p == EP_CHEST && c->action != EA_STROKE) arms = EAR_HEART;
        if (arms >= 0) {
            c->action = EA_ARMS;
            c->arms = arms;
            c->mode = EM_HOLD;
            if (!c->effSide) c->effSide = c->target.side == ES_BOTH ? ES_ANY : ES_RIGHT;
            else if (c->effSide == ES_BOTH) c->effSide = ES_ANY;
            memset(&c->target, 0, sizeof c->target);
            c->eff = EP_NONE;
            return;
        }
    }
    if (c->action == EA_SHAKE && c->target.kind == ER_ACTOR && !self && p == EP_HAND) {
        c->action = EA_HANDSHAKE;
        c->mode = EM_ONCE;
        c->target.part = EP_NONE;
        c->target.side = ES_ANY;
        c->axis = EX_NONE;
        c->eff = EP_NONE;
    }
    if (c->action == EA_HUG && self) {
        c->action = EA_ARMS;
        c->arms = EAR_HUG_SELF;
        c->mode = EM_HOLD;
        memset(&c->target, 0, sizeof c->target);
    }
}

static bool wants_addressee(EmoteAction a)
{
    switch (a) {
    case EA_WAVE: case EA_BOW: case EA_CURTSY: case EA_SALUTE: case EA_NOD: case EA_BECKON: case EA_OFFER_HAND:
    case EA_HANDSHAKE: case EA_HUG: case EA_GIVE: case EA_SHRUG:
        return true;
    default:
        return false;
    }
}

static bool gaze_target(const EmoteCmd *c)
{
    return (c->target.kind == ER_ACTOR && c->target.id != c->actor) || c->target.kind == ER_PROP;
}

static void finish_cmd(Ctx *x, EmoteCmd *c, const Cues *cu, bool gaze, bool weapon)
{
    /* "her hand moves to her trousers, working the laces loose": a hand gone to its owner's
     * own hips works there, though it plays as a hand on the hip */
    if (c->action == EA_PLACE && c->target.kind == ER_ACTOR && c->target.id == c->actor && c->actor >= 0 &&
        c->actor < EMOTE_MAX_ACTORS && (c->target.part == EP_HIP || c->target.part == EP_WAIST))
        x->touchTarget[c->actor] = x->sentTarget = c->target;
    apply_rules(c, weapon);
    /* ("tilts her head back against the stone": what it rests on is no one to look at) */
    /* (nor "has gone still by the crate": where she is) */
    if ((c->action == EA_RAISE_HEAD || c->action == EA_FLINCH) && (c->target.kind == ER_SURFACE || c->target.kind == ER_PROP))
        c->target = (EmoteRef){ .id = -1 };
    /* "turns one of the dice over under her finger": a thing in the hand, looked over; not anyone */
    static int studyPiece = -2;
    if (studyPiece == -2) studyPiece = emote_piece_find("study_thing");
    if (c->action == EA_PIECE && c->ext == studyPiece && studyPiece >= 0 && c->target.kind == ER_ACTOR && c->target.id != c->actor)
        c->target = (EmoteRef){ .id = -1 };
    if (c->target.kind == ER_NONE && wants_addressee(c->action)) {
        int a = addressee_for(x, c->actor);
        if (a >= 0) {
            c->target.kind = ER_ACTOR;
            c->target.id = a;
            gaze = true;
        }
    }
    apply_cues(c, cu);
    emit(x, c);
    if (c->action == EA_HOLD && c->target.kind == ER_PROP && c->actor >= 0 && c->actor < EMOTE_MAX_ACTORS &&
        holdable(x, c->target.id))
        x->held[c->actor] = c->target.id;
    if ((c->action == EA_GIVE || c->action == EA_RELEASE || c->action == EA_THROW) && c->actor >= 0 &&
        c->actor < EMOTE_MAX_ACTORS) {
        if (c->action == EA_GIVE && c->target.kind == ER_ACTOR && c->target.id < EMOTE_MAX_ACTORS)
            x->held[c->target.id] = c->obj.kind == ER_PROP ? c->obj.id : x->held[c->actor];
        x->held[c->actor] = -1;
    }
    if (c->target.kind != ER_NONE && c->target.kind != ER_DIR) x->sentTarget = c->target;
    if ((touch_like(c->action) || c->action == EA_KISS) && c->mode != EM_STOP && c->actor >= 0 && c->actor < EMOTE_MAX_ACTORS &&
        c->target.kind == ER_ACTOR)
        x->touchTarget[c->actor] = c->target;
    if (gaze && gaze_target(c) && !has_gaze(x, c->actor) && !(x->noLook && c->target.kind == ER_ACTOR) && c->action != EA_LOOK && c->action != EA_GLANCE &&
        c->mode != EM_STOP) {
        EmoteCmd l;
        cmd_init(&l, c->actor, EA_LOOK, EM_HOLD);
        l.target = c->target;
        if (l.target.kind == ER_ACTOR) {
            l.target.part = EP_NONE;
            l.target.side = ES_ANY;
        }
        l.implied = true;
        emit(x, &l);
    }
}

/* "her thighs nearly brush your knees", "almost touching him": a touch that doesn't happen
 * (how near they are is said by the move) */
static bool nearly_touch(Ctx *x, const Match *m, int fromTok)
{
    static const char *const TOUCHW[] = { "brush", "touch", "graze", "bump", "kiss", "press", "rub", "meet", NULL };
    if (m->pat < 0) return false;
    EmoteAction a = LEX_PATTERNS[m->pat].action;
    bool touch = a == EA_STROKE || a == EA_TOUCH || a == EA_PAT || a == EA_PLACE || a == EA_KISS || a == EA_HOLD;
    for (int i = fromTok; i + 1 < x->ch[m->last].t1; i++) {
        if (strcmp(x->tok[i].w, "nearly") && strcmp(x->tok[i].w, "almost")) continue;
        if (touch && is_verbish(&x->tok[i + 1])) return true;
        for (int q = 0; TOUCHW[q]; q++)
            if (lem_has(&x->tok[i + 1].lem, TOUCHW[q])) return true;
    }
    return false;
}

/* "almost hugs him", "nearly falls": not quite, so not at all (but "almost smiles" shows) */
static bool contact_action(EmoteAction a);

static bool almost(const Ctx *x, const Match *m)
{
    if (m->pat < 0) return false;
    EmoteAction a = LEX_PATTERNS[m->pat].action;
    if (a == EA_EXPRESS || a == EA_LAUGH || a == EA_LOOK || a == EA_GLANCE || a == EA_MOVE || a == EA_APPROACH) return false;
    int t = x->ch[m->first].t0 - 1;
    if (t >= 0 && !x->tok[t].punct && (!strcmp(x->tok[t].w, "nearly") || !strcmp(x->tok[t].w, "almost")) && is_verbish(&x->tok[t + 1]))
        return true;
    /* "until they nearly graze the toe of her boot", "her fingers almost brush his": the hand
     * the phrase opens on, then "nearly" before what it does */
    if (x->ch[m->first].kind == 'n' && m->first + 1 <= m->last) {
        const Chunk *w = &x->ch[m->first + 1];
        static const char *const ALMOST[] = { "nearly", "almost", "not_quite", "barely_not", NULL };
        if (w->kind == 'w' && in_list(x->tok[w->t0].w, ALMOST) && contact_action(a)) return true;
    }
    /* "I let my fingers drift up until they nearly graze her boot": they only get nearly there */
    if (contact_action(a) || a == EA_BEHAVIOUR)
        for (int t2 = x->ch[m->last].t1; t2 < x->ntok && t2 < x->ch[m->last].t1 + 3 && !x->tok[t2].punct; t2++)
            if (!strcmp(x->tok[t2].w, "until") || !strcmp(x->tok[t2].w, "till"))
                for (int u = t2 + 1; u < x->ntok && u <= t2 + 3 && !x->tok[u].punct; u++)
                    if (!strcmp(x->tok[u].w, "nearly") || !strcmp(x->tok[u].w, "almost")) return true;
    return false;
}

static bool contact_action(EmoteAction a)
{
    switch (a) {
    case EA_PLACE: case EA_TOUCH: case EA_PAT: case EA_STROKE: case EA_HOLD: case EA_SHAKE: case EA_PUSH:
    case EA_PULL: case EA_POKE: case EA_STRIKE: case EA_KICK: case EA_KNOCK: case EA_WAVE: case EA_POINT:
    case EA_OPEN: case EA_CLOSE: case EA_POUR:
    case EA_OFFER_HAND: case EA_RAISE_HAND: case EA_FIST: case EA_LEAN: case EA_ARMS:
        return true;
    default:
        return false;
    }
}

/* how fast the verb walks: "runs to the door", "creeps toward it" (x the usual pace) */
static const struct { const char *w; float k; } GAITS[] = {
    { "run", 2.2f }, { "sprint", 2.8f }, { "dash", 2.6f }, { "race", 2.6f }, { "rush", 2.0f }, { "hurry", 1.6f },
    { "hasten", 1.6f }, { "jog", 1.7f }, { "bolt", 2.6f }, { "charge", 2.4f }, { "dart", 2.2f }, { "lope", 1.4f },
    { "scurry", 1.6f }, { "scamper", 1.7f }, { "stride", 1.25f }, { "march", 1.15f }, { "storm", 1.4f },
    { "flee", 2.4f }, { "hustle", 1.6f }, { "scramble", 1.5f }, { "trot", 1.5f }, { "barrel", 2.2f }, { "zip", 2.0f },
    { "stroll", 0.75f }, { "saunter", 0.7f }, { "amble", 0.7f }, { "wander", 0.7f }, { "mosey", 0.7f },
    { "meander", 0.65f }, { "creep", 0.45f }, { "tiptoe", 0.5f }, { "sneak", 0.55f }, { "sidle", 0.7f },
    { "edge", 0.6f }, { "inch", 0.4f }, { "shuffle", 0.6f }, { "trudge", 0.6f }, { "limp", 0.55f },
    { "stagger", 0.7f }, { "slink", 0.6f }, { "plod", 0.6f }, { "totter", 0.6f }, { "hobble", 0.5f },
    { "drag", 0.6f }, { "lumber", 0.7f }, { "prowl", 0.7f }, { "glide", 0.85f }, { "drift", 0.7f }, { "pad", 0.85f },
};

static float gait_speed(Ctx *x, const PPat *pp, const Match *m)
{
    for (int e = 0; e < pp->n; e++) {
        if (pp->el[e].kind != 'w' || m->bind[e] < 0) continue;
        const Tok *t = &x->tok[x->ch[m->bind[e]].head];
        for (size_t i = 0; i < sizeof GAITS / sizeof GAITS[0]; i++)
            if (lem_has(&t->lem, GAITS[i].w)) return GAITS[i].k;
        return 1.0f;   /* only the verb */
    }
    return 1.0f;
}

/* "limps to the door": the piece that walks like that (walk=limp|hobble), over the walk */
static void gait_style(Ctx *x, const PPat *pp, const Match *m, int actor)
{
    for (int e = 0; e < pp->n; e++) {
        if (pp->el[e].kind != 'w' || m->bind[e] < 0) continue;
        const Tok *t = &x->tok[x->ch[m->bind[e]].head];
        for (int i = 0; i < emote_piece_count(); i++) {
            const EmotePiece *pc = emote_piece_get(i);
            for (const char *s = pc->walk; *s;) {
                char w[WLEN];
                size_t n = strcspn(s, "|");
                snprintf(w, sizeof w, "%.*s", (int)(n < WLEN ? n : WLEN - 1), s);
                if (w[0] && lem_has(&t->lem, w)) {
                    EmoteCmd g;
                    cmd_init(&g, actor, EA_PIECE, EM_LOOP);
                    g.ext = i;
                    g.implied = true;
                    emit(x, &g);
                    return;
                }
                s += n + (s[n] == '|');
            }
        }
        return;   /* only the verb */
    }
}

/* "carries the box to the table": picks it up (unless it's in hand), takes it there, and puts it
 * down on it, or hands it over to someone. One after the other. */
static void emit_carry(Ctx *x, const Match *m, int actor, const Cues *cu)
{
    const PPat *pp = &g_pats[m->pat];
    int hk = -1, dk = -1;
    for (int e = 0; e < pp->n; e++) {
        int k = m->bind[e];
        if (k < 0 || pp->el[e].kind != 's') continue;
        if (pp->el[e].slot == 'H') hk = k;
        else if (strchr("TAOP", pp->el[e].slot)) dk = k;
    }
    bool mine = actor >= 0 && actor < EMOTE_MAX_ACTORS;
    EmoteRef what = { 0 }, where = { 0 };
    if (hk >= 0) what = ref_of(x, &x->ch[hk], actor);
    else if (mine && x->held[actor] >= 0) {
        what.kind = ER_PROP;
        what.id = x->held[actor];
    }
    if (dk >= 0) where = ref_of(x, &x->ch[dk], actor);
    EmoteCmd c;
    if (what.kind == ER_PROP && !(mine && x->held[actor] == what.id)) {
        cmd_init(&c, actor, EA_HOLD, EM_HOLD);
        c.target = what;
        finish_cmd(x, &c, cu, false, false);
        boundary(x);
    }
    if (where.kind == ER_NONE || (where.kind == ER_PROP && where.id == what.id)) return;
    if (what.kind == ER_PROP) boundary(x);   /* "picks up the box and carries it over": once it's in hand */
    cmd_init(&c, actor, EA_MOVE, EM_HOLD);
    c.target = where;
    c.rel = EREL_TO;
    c.speed *= 0.85f * gait_speed(x, pp, m);   /* a load slows them */
    finish_cmd(x, &c, cu, true, false);
    if (what.kind != ER_PROP) return;
    boundary(x);
    bool surface = (where.kind == ER_PROP && where.id >= 0 && where.id < x->cast->propCount &&
                    (x->cast->props[where.id].flags & (EMOTE_PROP_SURFACE | EMOTE_PROP_SEAT))) ||
                   (where.kind == ER_SURFACE && where.id == EMS_FLOOR);
    if (where.kind == ER_ACTOR && where.id != actor) {
        cmd_init(&c, actor, EA_GIVE, EM_ONCE);
        c.target = where;
        c.target.part = EP_NONE;
        c.obj = what;
        finish_cmd(x, &c, cu, true, false);
    } else if (surface) {
        cmd_init(&c, actor, EA_RELEASE, EM_ONCE);
        c.target = where;
        c.obj = what;
        finish_cmd(x, &c, cu, false, false);
    }
}

static EmoteMatchHook g_matchHook;
static void *g_matchUser;
void emote_set_match_hook(EmoteMatchHook fn, void *user)
{
    g_matchHook = fn;
    g_matchUser = user;
}

/* the word each choice of the phrase matched (emote_set_match_hook) */
static void report_match(const Ctx *x, const Clause *cl, const Match *m)
{
    const PPat *pp = &g_pats[m->pat];
    const char *words[MAX_EL];
    static char nouns[MAX_EL][WLEN + 1];
    int n = 0;
    for (int e = 0; e < pp->n; e++) {
        const PEl *el = &pp->el[e];
        if (el->kind == 's' || el->nalt < 2) continue;
        const char *got = "-";
        int k = m->bind[e];
        if (k >= 0) {
            const Tok *t = &x->tok[x->ch[k].head];
            got = t->w;
            for (int a = 0; a < el->nalt; a++)
                if (!strcmp(t->w, el->alt[a]) || lem_has(&t->lem, el->alt[a])) { got = el->alt[a]; break; }
        }
        if (el->kind == 'n' && k >= 0) {   /* a noun's choice: "#hand" */
            snprintf(nouns[n], sizeof nouns[n], "#%s", got);
            got = nouns[n];
        }
        words[n++] = got;
    }
    int a = x->tok[x->ch[cl->c0].t0].start, b = x->tok[x->ch[cl->c1 - 1].t1 - 1].end;
    g_matchHook(m->pat, n, words, x->text + a, b - a, g_matchUser);
}

/* "to your side", "to the left side of him", "on Mira's right": beside whoever chunk k is (or is
 * part of), and on which side of theirs, if said */
static bool at_side(const Ctx *x, const Clause *cl, int k, EmoteSide *side)
{
    const Chunk *c = &x->ch[k];
    *side = ES_ANY;
    if (c->nk == NK_PART) {
        const char *h = x->tok[c->head].w;
        if (strcmp(h, "side") && strcmp(h, "left") && strcmp(h, "right")) return false;
        *side = c->side == ES_LEFT || c->side == ES_RIGHT ? c->side : ES_ANY;
        return true;
    }
    if (c->nk != NK_ACTOR) return false;
    static const char *const LR[] = { "left", "right" };
    for (int t = c->t0; t + 1 < c->t1; t++)   /* ("the left side of Mira") */
        if (!strcmp(x->tok[t + 1].w, "side"))
            for (int i = 0; i < 2; i++)
                if (!strcmp(x->tok[t].w, LR[i])) { *side = i ? ES_RIGHT : ES_LEFT; return true; }
    bool poss = c->pc == PC_POSS || c->pc == PC_SUBJOBJ || !strcmp(x->tok[c->t1 - 1].w, "'s");
    if (poss && k + 1 < cl->c1 && x->ch[k + 1].kind == 'w' && (k + 2 >= cl->c1 || x->ch[k + 2].kind != 'n'))
        for (int i = 0; i < 2; i++)
            if (!strcmp(x->tok[x->ch[k + 1].head].w, LR[i])) { *side = i ? ES_RIGHT : ES_LEFT; return true; }
    if (k - 2 >= cl->c0 && x->ch[k - 1].kind == 'w' && !strcmp(x->tok[x->ch[k - 1].head].w, "of"))
        for (int t = x->ch[k - 2].t0; t < x->ch[k - 2].t1; t++)
            for (int i = 0; i < 2; i++)
                if (!strcmp(x->tok[t].w, LR[i])) { *side = i ? ES_RIGHT : ES_LEFT; return true; }
    return false;
}

static void emit_pattern(Ctx *x, const Clause *cl, const Match *m, int actor, const Cues *cu)
{
    const LexPattern *lp = &LEX_PATTERNS[m->pat];
    if (g_matchHook) report_match(x, cl, m);
    if (lp->flags & LX_NOTHING) return;
    if (lp->flags & LX_CARRY) {
        emit_carry(x, m, actor, cu);
        return;
    }
    const PPat *pp = &g_pats[m->pat];
    /* "watches William's blush spread", "watches a flush creep up his neck": he blushes, and he's
     * who's watched */
    if (lp->action == EA_EXPRESS && pp->n && pp->el[0].kind == 'n' && m->bind[0] > cl->c0 && x->ch[m->bind[0]].nk == NK_ACTNOUN) {
        int whose = -1;
        for (int e = 0; e < pp->n && whose < 0; e++) {
            const Chunk *o = m->bind[e] >= 0 ? &x->ch[m->bind[e]] : NULL;
            if (!o || o->kind != 'n' || (o->nk != NK_ACTNOUN && o->nk != NK_PART)) continue;
            EmoteRef r = o->nk == NK_PART ? ref_of(x, o, actor) : (EmoteRef){ .kind = ER_ACTOR, .id = o->owner >= 0 ? o->owner : o->actor };
            if (r.kind == ER_ACTOR) whose = r.id;
        }
        if (whose >= 0 && whose != actor) {
            for (int i = x->clauseCmd0; i < x->out->count; i++) {
                EmoteCmd *p = &x->out->cmds[i];
                if (p->actor == actor && (p->action == EA_LOOK || p->action == EA_GLANCE) && p->target.kind == ER_ACTOR) p->target.id = whose;
            }
            actor = whose;
        }
    }
    EmoteCmd c;
    cmd_init(&c, actor, lp->action, lp->mode);
    c.weak = (lp->flags & LX_WEAK) != 0;
    c.ext = lp->ext;
    /* "presses her back into his chest": she leans on him; "her shoulders into his hands": his hands
     * are on them, hers aren't on anything */
    if (c.action == EA_HOLD && cl->c1 - cl->c0 >= 4) {
        for (int k = cl->c0 + 1; k + 2 < cl->c1; k++) {
            static const char *const LEANS[] = { "press", "push", "lean", "arch", "sink", "nestle", "settle", "mold", NULL };
            const Chunk *own = &x->ch[k], *on = &x->ch[k + 2];
            if (own->kind != 'n' || own->nk != NK_PART || (own->part != EP_BACK && own->part != EP_SHOULDER) || on->kind != 'n') continue;
            if (strcmp(chunk_word(x, k + 1), "into") && strcmp(chunk_word(x, k + 1), "against")) continue;
            if (!lem_in(&x->tok[x->ch[k - 1].head].lem, LEANS) && !(k > cl->c0 + 1 && lem_in(&x->tok[x->ch[k - 2].head].lem, LEANS))) continue;
            EmoteRef mine = ref_of(x, own, actor), them = ref_of(x, on, actor);
            if (mine.kind != ER_ACTOR || mine.id != actor || them.kind != ER_ACTOR || them.id == actor) continue;
            if (them.part == EP_HAND || them.part == EP_FINGER || them.part == EP_ARM) return;
            EmoteCmd l;
            cmd_init(&l, actor, EA_LEAN, EM_HOLD);
            l.target = them;
            finish_cmd(x, &l, cu, false, false);
            return;
        }
    }
    /* "his hand is warm and pale", "her boots are white with dust": how those are, not how they feel */
    if (c.action == EA_EXPRESS && x->partIs == x->clauseNo) return;
    /* "bares the back of her neck": the head bowed, not tipped back */
    for (int e = 0; e < pp->n && c.action == EA_RAISE_HEAD; e++)
        if (m->bind[e] >= 0 && x->ch[m->bind[e]].kind == 'n' && x->ch[m->bind[e]].part == EP_NECK)
            for (int t = x->ch[m->bind[e]].t0; t < x->ch[m->bind[e]].t1; t++)
                if (!strcmp(x->tok[t].w, "back") || !strcmp(x->tok[t].w, "nape")) c.action = EA_LOWER_HEAD;
    /* "isn't behind him any more", "is no longer beside her" */
    static const char *const BEING[] = { "is", "was", "are", "were", "am", "be", NULL };
    static const char *const NOR_THERE[] = { "not", "never", "no", "hardly", "nowhere", NULL };
    if (c.action == EA_MOVE && m->first >= 0 && in_list(chunk_word(x, m->first), BEING))
        for (int t = x->ch[m->first].t0; t < x->ch[cl->c1 - 1].t1; t++)
            if (x->tok[t].neg || in_list(x->tok[t].w, NOR_THERE)) return;
    /* "steps aside, giving you room": that's how */
    static const char *const GIVING[] = { "giving", "allowing", "granting", "leaving", NULL };
    if (c.action == EA_RETREAT && c.weak && m->first > 0 && in_list(chunk_word(x, m->first), GIVING))
        for (int i = x->sentCmd0; i < x->out->count; i++)
            if (x->out->cmds[i].actor == actor && !x->out->cmds[i].implied &&
                (posture(x->out->cmds[i].action) || x->out->cmds[i].action == EA_MOVE || x->out->cmds[i].action == EA_RETREAT ||
                 x->out->cmds[i].action == EA_BEHAVIOUR || x->out->cmds[i].action == EA_PIECE || x->out->cmds[i].action == EA_SWAY || x->out->cmds[i].action == EA_TURN))
                return;
    c.expr = lp->expr;
    c.arms = lp->arms;
    c.rel = lp->rel;
    c.axis = lp->axis;
    if (lp->intensity > 0) c.intensity = c.action == lp->action ? lp->intensity : 0.6f;
    if (lp->speed > 0) c.speed = lp->speed;
    if (lp->count > 0) c.count = lp->count;
    c.near = lp->near;
    int q = -1, otherHand = -1;
    bool weapon = false, recip = false, slotted = false, heldTarget = false;
    for (int e = 0; e < pp->n; e++) slotted |= pp->el[e].kind == 's' && strchr("TAOPHQ", pp->el[e].slot) != NULL;
    x->refOwnEff = posture(lp->action);
    for (int e = 0; e < pp->n; e++) {
        int k = m->bind[e];
        if (k < 0) continue;
        const PEl *el = &pp->el[e];
        const Chunk *ch = &x->ch[k];
        const Tok *t = &x->tok[ch->head];
        if (el->kind == 's') {
            switch (el->slot) {
            case 'T': case 'A': case 'O': case 'P':
                /* "takes the bottle from the table": the bottle is what's taken, the table only
                 * where it was */
                if (el->slot == 'O' && heldTarget) break;
                /* "walks past him to the table": the table's where they're going */
                if (el->slot == 'O' && c.action == EA_MOVE && c.rel == EREL_PAST && c.target.kind != ER_NONE) {
                    c.target = ref_of(x, ch, actor);
                    c.rel = EREL_TO;
                    c.mode = EM_HOLD;
                    break;
                }
                /* "drinks from the neck": the bottle's, not anyone's (a part nobody's named as
                 * owning, to drink from) */
                if (c.action == EA_DRINK && ch->kind == 'n' && ch->nk == NK_PART && ch->owner < 0 && ch->ownerPerson < 0 &&
                    !ch->ownerPg)
                    break;
                if (el->slot == 'O' && c.target.kind == ER_ACTOR && c.target.id != actor) {
                    /* "pushes her against the wall": she's the target, the wall is where */
                    if (c.obj.kind == ER_NONE) c.obj = ref_of(x, ch, actor);
                    /* ("presses his back against the wall": his, so it's him that's put there) */
                    if (c.action == EA_LEAN && c.target.part == EP_NONE) c.action = EA_PUSH, c.rel = EREL_AGAINST;
                    break;
                }
                /* "she holds him tight against her": the second "her" is herself (it'd be
                 * "herself" only as the object), so he's still the one held */
                if (c.target.kind == ER_ACTOR && c.target.id != actor && ch->kind == 'n' && ch->nk == NK_ACTOR &&
                    ch->pg != PG_NONE && ch->pc == PC_OBJ && gender_is(x, actor, ch->pg))
                    break;
                c.target = ref_of(x, ch, actor);
                /* "lowers herself onto the warmest stretch of stone": the stone floor, not a wall */
                /* (and "one hand braced on the warm stone": on the floor under it) */
                if (c.target.kind == ER_SURFACE && c.target.id == EMS_WALL && ch->kind == 'n' && ch->t0 >= 1) {
                    const char *pre = x->tok[ch->t0 - 1].w;
                    bool down = in_list(pre, (const char *const[]){ "onto", "on", "upon", "down_on", NULL });
                    if (((c.action == EA_SIT || c.action == EA_LIE || c.action == EA_KNEEL) && (down || !strcmp(pre, "to"))) ||
                        (c.action == EA_LIE && in_list(pre, (const char *const[]){ "along", "across", "into", NULL })) ||
                        (c.action == EA_PLACE && down && in_list(x->tok[ch->head].w, (const char *const[]){ "stone", "stones", "flagstone", "flagstones", "flags", NULL })))
                        c.target.id = EMS_FLOOR;
                }
                /* "sits with his back to the barrel by Mira": the barrel by her, of the two */
                if ((c.action == EA_SIT || c.action == EA_LEAN) && c.target.kind == ER_PROP && c.obj.kind == ER_NONE && ch->kind == 'n') {
                    int k = (int)(ch - x->ch);
                    if (k + 2 < x->nch && x->ch[k + 1].kind == 'w' &&
                        in_list(chunk_word(x, k + 1), (const char *const[]){ "near", "by", "beside", "next_to", "closest_to", NULL }) &&
                        x->ch[k + 2].kind == 'n' && x->ch[k + 2].nk == NK_ACTOR && x->ch[k + 2].actor >= 0 && x->ch[k + 2].actor != actor)
                        c.obj = (EmoteRef){ .kind = ER_ACTOR, .id = x->ch[k + 2].actor };
                }
                /* "I shift over without rising ... as I stop beside her leg": along the floor, still
                 * sitting, to sit beside her */
                if (c.action == EA_MOVE && (c.target.kind == ER_ACTOR || c.target.kind == ER_PROP) &&
                    (c.rel == EREL_NEXT_TO || c.rel == EREL_TO || c.rel == EREL_NONE) && without_rising(x)) {
                    c.action = EA_SIT;
                    c.rel = EREL_NEXT_TO;
                    if (c.target.kind == ER_ACTOR) c.target.part = EP_NONE, c.target.side = ES_ANY;
                }
                /* "returns to the crate, but this time she sits at the end closest to the fire":
                 * the crate's end, the fire only says which */
                if (c.action == EA_SIT && ch->kind == 'n' && ch->t0 >= 3 && !strcmp(x->tok[ch->t0 - 1].w, "to") &&
                    in_list(x->tok[ch->t0 - 2].w, (const char *const[]){ "closest", "nearest", "closer", "nearer", "next", NULL })) {
                    int k = (int)(ch - x->ch) - 1;
                    while (k >= 0 && x->ch[k].kind != 'n') k--;
                    if (k >= 0 && x->ch[k].nk == NK_OTHER && x->ch[k].head >= 0 &&
                        in_list(x->tok[x->ch[k].head].w, (const char *const[]){ "end", "edge", "side", "corner", "half", "seat", "spot", NULL }))
                        for (int j = k - 1; j >= x->sentC0; j--)
                            if (x->ch[j].kind == 'n' && x->ch[j].nk == NK_PROP && x->ch[j].prop >= 0) {
                                if (!(c.target.kind == ER_PROP && c.target.id == x->ch[j].prop))
                                    c.target = (EmoteRef){ .kind = ER_PROP, .id = x->ch[j].prop };
                                break;
                            }
                }
                /* ("makes him meet her eyes": a look, he needn't come any nearer) */
                if (c.action == EA_MOVE && c.target.part == EP_EYES && !strcmp(x->tok[x->ch[m->first].head].w, "meet")) {
                    c.action = EA_LOOK;
                    c.rel = EREL_NONE;
                    break;
                }
                EmoteSide by;
                if (((c.action == EA_MOVE && (c.rel == EREL_TO || c.rel == EREL_NEXT_TO || c.rel == EREL_NONE)) || c.action == EA_SIT) &&
                    c.target.kind == ER_ACTOR && c.target.id != actor && at_side(x, cl, k, &by)) {
                    c.rel = EREL_NEXT_TO;
                    c.target.part = EP_NONE;
                    c.target.side = by;
                }
                weapon = ch->nk == NK_PART && ch->weapon;
                if (ch->nk == NK_GROUP) recip = true;
                break;
            case 'H':
                if (c.action == EA_HOLD) c.target = ref_of(x, ch, actor), heldTarget = true;
                else c.obj = ref_of(x, ch, actor);
                break;
            case 'Q': q = k; break;
            case 'E':
                c.eff = ch->part;
                c.effSide = ch->side ? ch->side : (ch->plural && pairable(ch->part)) ? ES_BOTH : ES_ANY;
                break;
            case 'D': c.target = ref_of(x, ch, actor); break;
            case 'X': c.axis = axis_of(t->w); break;
            }
        } else if (el->kind == 'n' && ch->noun) {
            /* "hands #it back to her": the thing, if it's known which */
            if (ch->nk == NK_IT && c.action == EA_GIVE) {
                if (holdable(x, ch->prop)) c.obj = ref_of(x, ch, actor);
                continue;
            }
            /* "sprawled across the #crate": what they sit on, said by name */
            if (ch->nk == NK_PROP && ch->prop >= 0 && (c.action == EA_SIT || c.action == EA_LIE) && c.target.kind == ER_NONE) {
                c.target = ref_of(x, ch, actor);
                continue;
            }
            /* (what strokes isn't the shoulder her hair goes over, nor what takes the place it's taken from) */
            bool where = (c.action == EA_STROKE && (ch->part == EP_SHOULDER || ch->part == EP_BACK || ch->part == EP_EAR)) ||
                         (k > 0 && x->ch[k - 1].kind == 'w' && !strcmp(x->tok[x->ch[k - 1].head].w, "from"));
            /* ("eases the loosened boot from her foot": a boot that's off, no one's foot doing it) */
            if (ch->nk == NK_PART && !ch->ownerPg && ch->owner < 0 && ch->ownerPerson < 0 && in_list(x->tok[ch->t0].w, DEFINITE) &&
                in_list(x->tok[ch->head].w, (const char *const[]){ "boot", "boots", "shoe", "shoes", "sandal", "sandals", "slipper", "slippers",
                                                                   "sock", "socks", "stocking", "glove", "gloves", "gauntlet", NULL }))
                where = true;
            if (ch->nk == NK_PART && (ch->partFlags & 1) && (ch->actor < 0 || ch->actor == actor) && c.eff == EP_NONE &&
                contact_action(c.action) && ch->part != EP_HEAD && !where) {
                if (c.action == EA_ARMS) {
                    /* arm poses use both arms unless the text says one: "a hand on her hip" */
                    if (!c.effSide) c.effSide = ch->side ? ch->side : (ch->plural || ch->both) ? ES_ANY : ES_RIGHT;
                } else {
                    c.eff = ch->part;
                    c.effSide = ch->side ? ch->side : (ch->plural && pairable(ch->part)) ? ES_BOTH : ES_ANY;
                }
            }
            /* "pressing his palm against her sash", "puts your hand on her chest": someone else's
             * hand put somewhere is that person's touch (she only guides it) */
            bool handish = ch->nk == NK_PART && (ch->part == EP_HAND || ch->part == EP_FINGER || ch->part == EP_FIST);
            /* ... but "William places his hand on your sash" is his own, though "his" fits you too */
            bool ownByPronoun = handish && ch->ownerPerson < 0 && ch->ownerPg && ch->ownerPg != PG_YOU && gender_is(x, actor, ch->ownerPg);
            if (c.action == EA_PLACE && handish && (ch->partFlags & 1) && ch->actor >= 0 && ch->actor != actor &&
                !ownByPronoun && otherHand < 0) {
                otherHand = k;
                continue;
            }
            if (c.action == EA_PLACE && ownByPronoun && c.eff == EP_NONE) {
                c.eff = ch->part;
                c.effSide = ch->side ? ch->side : (ch->plural && pairable(ch->part)) ? ES_BOTH : ES_ANY;
                continue;
            }
            /* (a phrase about one's own body, with a "her" that fits them: "resting one elbow on
             * her thigh" is her own, however many other women the room has) */
            bool ownPart = (lp->flags & LX_OWN) && ch->ownerPg && pron_fits(x, actor, ch->ownerPg);
            /* ("shakes her head", "lowers her head": a head someone shakes or nods is their own) */
            if ((c.action == EA_NOD || c.action == EA_SHAKE_HEAD || c.action == EA_TILT_HEAD || c.action == EA_LOWER_HEAD ||
                 c.action == EA_RAISE_HEAD || c.action == EA_SCRATCH_HEAD || c.action == EA_SHRUG) &&
                ch->nk == NK_PART && ch->ownerPg && pron_fits(x, actor, ch->ownerPg) &&
                (ch->part == EP_HEAD || ch->part == EP_SHOULDER || ch->part == EP_CHIN || ch->part == EP_FACE))
                ownPart = true;
            if ((ch->nk == NK_PART || ch->nk == NK_ACTNOUN) && ch->actor >= 0 && ch->actor != actor &&
                c.target.kind == ER_NONE && !ownPart) {
                c.target.kind = ER_ACTOR;   /* "meets his gaze" */
                c.target.id = ch->actor;
            }
            /* "unlaces her trousers", "loosens my sash": a touch with no slot for where is on the
             * part it names, whoever's it is (not the hand doing it) */
            bool handles = c.action == EA_STROKE || c.action == EA_TOUCH || c.action == EA_HOLD || c.action == EA_PULL ||
                           c.action == EA_PAT || c.action == EA_PLACE || c.action == EA_PUSH;
            if (ch->nk == NK_PART && ch->actor >= 0 && handles && !slotted && !(lp->flags & LX_SELF) && !ownPart &&
                (c.target.kind == ER_NONE || (c.target.kind == ER_ACTOR && c.target.id == ch->actor && !c.target.part)) &&
                !(ch->actor == actor && (ch->partFlags & 1))) {
                c.target.kind = ER_ACTOR;
                c.target.id = ch->actor;
                c.target.part = ch->part;
                c.target.side = ch->side ? ch->side : (ch->plural && pairable(ch->part)) ? ES_BOTH : ES_ANY;
            }
            if (ch->nk == NK_PART && ch->weapon) weapon = true;
            /* "drops to one knee" kneels on one; "falls to her knees" (and plain kneeling) on both */
            if (c.action == EA_KNEEL && ch->nk == NK_PART && ch->part == EP_KNEE && !ch->plural && !ch->both &&
                (ch->actor < 0 || ch->actor == actor)) {
                c.eff = EP_KNEE;
                c.effSide = ch->side ? ch->side : ES_RIGHT;
            }
            /* pieces are written for the right side: "pumps her left fist" mirrors it */
            if (c.action == EA_PIECE && ch->nk == NK_PART && ch->side && (ch->actor < 0 || ch->actor == actor) && !c.effSide)
                c.effSide = ch->side;
        } else if (el->kind == 'w') {
            int r = rel_of(t->w);
            if (r && c.rel == EREL_NONE &&
                (c.action == EA_KNEEL || c.action == EA_CROUCH || c.action == EA_SIT || c.action == EA_STAND ||
                 c.action == EA_CRAWL || c.action == EA_COWER || c.action == EA_MOVE))
                c.rel = r;
        }
    }
    x->refOwnEff = false;
    /* "puts an arm around her" is one arm, round the shoulders, where they are; "puts his arms
     * around her" is a hug */
    if (c.action == EA_HUG && !recip && c.target.kind == ER_ACTOR && c.target.id != actor && c.target.part == EP_NONE)
        for (int e = 0; e < pp->n; e++) {
            const Chunk *ch = m->bind[e] >= 0 ? &x->ch[m->bind[e]] : NULL;
            if (!ch || ch->kind != 'n' || ch->nk != NK_PART || ch->part != EP_ARM || ch->plural || ch->both ||
                strcmp(x->tok[ch->head].w, "arm")) continue;
            c.action = EA_PLACE;
            c.mode = EM_HOLD;
            c.eff = EP_ARM;
            c.effSide = ch->side ? ch->side : ES_ANY;
            c.target.part = EP_SHOULDER;
            break;
        }
    /* "pushes her shoulder back": a push, not a shoulder held up (as a head tipped back is) */
    if (c.action == EA_HOLD && c.rel == EREL_UP && c.target.kind == ER_ACTOR &&
        (c.target.part == EP_SHOULDER || c.target.part == EP_CHEST || c.target.part == EP_STOMACH || c.target.part == EP_BACK)) {
        static const char *const PUSHES[] = { "push", "ease", "guide", NULL };
        bool back = false, push = false;
        for (int k = cl->c0; k < cl->c1; k++) {
            back |= word_at(x, k, cl->c1, "back");
            push |= x->ch[k].kind == 'w' && lem_in(&x->tok[x->ch[k].head].lem, PUSHES);
        }
        if (back && push) {
            c.action = EA_PUSH;
            c.rel = EREL_NONE;
            c.mode = EM_ONCE;
        }
    }
    /* ("takes one of Mira's hands from her lap": where it was, not what's taken hold of) */
    if (q > 0 && c.target.kind != ER_NONE && x->ch[q - 1].kind == 'w' && !strcmp(x->tok[x->ch[q - 1].head].w, "from")) q = -1;
    /* "pats his shoulder": the part alone says whose */
    if (q >= 0 && c.target.kind == ER_NONE && x->ch[q].actor >= 0 && x->ch[q].actor != actor) {
        c.target.kind = ER_ACTOR;
        c.target.id = x->ch[q].actor;
    }
    if (q >= 0 && c.target.kind == ER_ACTOR) {
        const Chunk *qc = &x->ch[q];
        if (qc->actor >= 0) c.target.id = qc->actor;
        c.target.part = qc->part;
        c.target.side = qc->side ? qc->side : (qc->plural && pairable(qc->part)) ? ES_BOTH : ES_ANY;
    }
    if (c.target.kind == ER_NONE && lp->dir) {
        c.target.kind = ER_DIR;
        c.target.id = lp->dir;
    }
    if (c.target.kind == ER_NONE && (lp->flags & LX_SELF)) {
        c.target.kind = ER_ACTOR;
        c.target.id = actor;
        c.target.part = lp->part;
        for (int k = m->first; k < cl->c1; k++) {
            const Chunk *o = &x->ch[k];
            /* (a "his" that fits the one doing it is their own: "wipes his mouth") */
            if (o->kind == 'n' && (o->nk == NK_PART || o->nk == NK_ACTOR) && o->actor >= 0 && o->actor != actor &&
                !(o->nk == NK_PART && o->ownerPg && pron_fits(x, actor, o->ownerPg))) {
                c.target.id = o->actor;
                break;
            }
        }
    }
    if (c.target.kind == ER_ACTOR && c.target.part == EP_NONE && lp->tpart) c.target.part = lp->tpart;
    /* (a face or a gaze is tilted up by the chin) */
    if (c.action == EA_HOLD && c.target.kind == ER_ACTOR && c.rel == EREL_UP && (c.target.part == EP_EYES || c.target.part == EP_FACE))
        c.target.part = EP_CHIN;
    /* "forces her to her knees in front of you": where she kneels (posture_props) */
    if ((c.action == EA_PUSH || c.action == EA_PULL) && c.rel == EREL_DOWN && c.target.kind == ER_ACTOR && c.obj.kind == ER_NONE)
        for (int k = m->first; k + 2 < cl->c1; k++)
            if (x->ch[k].kind == 'n' && x->ch[k].nk == NK_PART && x->ch[k].part == EP_KNEE && x->ch[k + 1].kind == 'w' &&
                (word_at(x, k + 1, cl->c1, "in_front_of") || word_at(x, k + 1, cl->c1, "before")) && x->ch[k + 2].kind == 'n' &&
                x->ch[k + 2].nk == NK_ACTOR && x->ch[k + 2].actor >= 0 && x->ch[k + 2].actor != c.target.id)
                c.obj = ref_of(x, &x->ch[k + 2], actor);
    /* "lifts the lid", "slams the lid shut": the lid's thing (a chest's) is what opens */
    if ((c.action == EA_OPEN || c.action == EA_CLOSE) && c.target.kind == ER_NONE)
        for (int e = 0; e < pp->n; e++) {
            int k = m->bind[e];
            if (k >= 0 && pp->el[e].kind == 'n' && x->ch[k].nk == NK_PROP && x->ch[k].prop >= 0) {
                c.target = ref_of(x, &x->ch[k], actor);
                break;
            }
        }
    /* "pours a drink", "pours her mug": a cup is what it goes into, not what it comes from */
    if (c.action == EA_POUR && c.obj.kind == ER_PROP && c.target.kind != ER_PROP && c.obj.id >= 0 &&
        c.obj.id < x->cast->propCount) {
        static const char *const cups[] = { "mug", "cup", "goblet", "glass", "tankard", "bowl", "chalice", "horn", NULL };
        if (in_list(x->cast->props[c.obj.id].name, cups)) {
            c.target = c.obj;
            memset(&c.obj, 0, sizeof c.obj);
        }
    }
    if (otherHand >= 0) {
        const Chunk *h = &x->ch[otherHand];
        if (!(c.target.kind == ER_ACTOR && c.target.id == h->actor)) {
            c.actor = h->actor;
            c.eff = h->part;
            c.effSide = h->side ? h->side : (h->plural && pairable(h->part)) ? ES_BOTH : ES_ANY;
        }
    }
    /* "hooks one leg around his hip": a leg reaches with its foot */
    if ((c.eff == EP_NONE || c.eff == EP_LEG || c.eff == EP_KNEE) && (lp->flags & LX_FOOT)) c.eff = EP_FOOT;
    if (lp->flags & LX_ONE) {
        if (c.action == EA_KNEEL) c.eff = EP_KNEE;
        if (c.effSide == ES_ANY || c.effSide == ES_BOTH) c.effSide = ES_RIGHT;
    }
    if (c.eff == EP_NONE && lp->part && !(lp->flags & LX_SELF)) c.eff = lp->part;
    /* "takes the other stool": a seat that is only a seat (not a crate someone might carry off,
     * nor a bench or a table to put things on) is sat on */
    if (c.action == EA_HOLD && c.target.kind == ER_PROP && c.target.id >= 0 && c.target.id < x->cast->propCount &&
        !holdable(x, c.target.id) && (x->cast->props[c.target.id].flags & (EMOTE_PROP_SEAT | EMOTE_PROP_SURFACE)) == EMOTE_PROP_SEAT && pp->n > 0 && m->bind[0] >= 0 &&
        (lem_has(&x->tok[x->ch[m->bind[0]].head].lem, "take") || lem_has(&x->tok[x->ch[m->bind[0]].head].lem, "claim"))) {
        c.action = EA_SIT;
        c.mode = EM_HOLD;
    }
    if (c.target.kind == ER_NONE && (lp->flags & LX_RECIP) && cl->nsubj > 1)   /* "they kiss": each the other */
        for (int i = 0; i < cl->nsubj; i++)
            if (cl->subj[i] == actor) {
                c.target.kind = ER_ACTOR;
                c.target.id = cl->subj[(i + 1) % cl->nsubj];
                if (lp->tpart) c.target.part = lp->tpart;   /* "they hold hands": each other's */
                break;
            }
    /* "I look over at Mira's necklace", whatever it is we don't know: at her */
    if (c.target.kind == ER_NONE && (c.action == EA_LOOK || c.action == EA_GLANCE))
        for (int k = cl->c0 + 1; k < cl->c1 && c.target.kind == ER_NONE; k++) {
            const Chunk *d = &x->ch[k], *p = &x->ch[k - 1];
            if (d->kind != 'n' || d->nk != NK_OTHER || p->kind != 'w') continue;
            static const char *const AT[] = { "at", "toward", "towards", "on", "upon", "over_at", "up_at", "down_at",
                                              "across_at", NULL };
            if (!in_list(x->tok[p->t1 - 1].w, AT)) continue;
            int who = d->owner >= 0 ? d->owner
                    : d->ownerPerson >= 0 ? resolve_person(x, d->ownerPerson, actor, false)
                    : d->ownerPg && d->ownerPg != PG_IT ? resolve_pron(x, d->ownerPg, PC_POSS, actor, false) : -1;
            if (who >= 0 && who != actor) {
                c.target.kind = ER_ACTOR;
                c.target.id = who;
            }
        }
    /* "his boot slides until it hooks the stool's rim": the boot does the catching */
    if (x->footSubj && c.eff == EP_NONE && c.target.kind == ER_PROP &&
        (c.action == EA_HOLD || c.action == EA_PLACE || c.action == EA_TOUCH || c.action == EA_PUSH))
        c.eff = EP_FOOT, c.action = c.action == EA_HOLD ? EA_PLACE : c.action;
    if (c.target.kind == ER_NONE && (lp->flags & LX_NEEDT)) {
        c.target = x->sentTarget;
        /* ("his gaze falls to her chest and comes back up": to his face) */
        if (c.action == EA_LOOK && (lp->flags & LX_CONTEXT) && lp->tpart && c.target.kind == ER_ACTOR && c.target.id != actor)
            c.target.part = lp->tpart;
    }
    if (c.target.kind == ER_NONE && (lp->flags & LX_NEEDT) && x->touchCarry && touch_like(c.action) && actor >= 0 &&
        actor < EMOTE_MAX_ACTORS)
        c.target = x->touchTarget[actor];
    /* "pulls a flask from her belt and offers it": to someone, not to the flask or the belt */
    if ((lp->flags & LX_CONTEXT) && c.action == EA_GIVE && (c.target.kind != ER_ACTOR || c.target.id == actor)) c.target = (EmoteRef){ .id = -1 };
    /* "pushes off the crate and closes the distance", "... between us": to someone, not the crate or
     * themselves (approach_targets finds who) */
    bool closing = c.action == EA_APPROACH && (lp->flags & LX_CONTEXT);
    if (closing && (c.target.kind != ER_ACTOR || c.target.id == actor)) c.target = (EmoteRef){ .id = -1 };
    /* "sits on the crate, watching": someone, not the crate */
    if (c.action == EA_LOOK && (lp->flags & LX_CONTEXT) && (c.target.kind == ER_PROP || c.target.kind == ER_SURFACE))
        for (int i = x->out->count - 1; i >= 0; i--) {
            const EmoteCmd *q = &x->out->cmds[i];
            if (q->actor != actor || q->target.kind != c.target.kind || q->target.id != c.target.id) continue;
            if (q->action == EA_SIT || q->action == EA_LEAN || q->action == EA_LIE || q->action == EA_KNEEL || q->action == EA_STAND ||
                q->action == EA_MOVE)
                c.target = (EmoteRef){ .id = -1 };
            break;
        }
    /* "my hand slides lower", "the other drifts up": a hand moving on with nothing named is on
     * whatever it last touched, or (the start of a message) whoever they're with */
    /* ("watching the spoon go round", "watches the flames": a thing named, not someone) */
    bool thingNext = c.action == EA_LOOK && m->last + 1 < cl->c1 && x->ch[m->last + 1].kind == 'n' && x->ch[m->last + 1].nk == NK_OTHER &&
                     x->ch[m->last + 1].det;
    if (c.target.kind == ER_NONE && !closing && !thingNext && (lp->flags & LX_CONTEXT) && actor >= 0 && actor < EMOTE_MAX_ACTORS) {
        if (touch_like(c.action) || c.action == EA_KISS) c.target = x->touchTarget[actor];
        /* ("squeezes his knee, then runs her hand slowly up": stroking him, the one her
         * hand's on, not whoever she spoke to last) */
        if (c.action == EA_BEHAVIOUR && lp->ext == emote_behaviour_find("stroking") && x->touchTarget[actor].kind == ER_ACTOR &&
            x->touchTarget[actor].id != actor) {
            c.target = x->touchTarget[actor];
            c.target.part = lp->tpart;
            c.target.side = ES_ANY;
        }
        /* (or, nothing touched yet this message, where the last one left the hand: "I grip tighter") */
        if (c.target.kind == ER_NONE && touch_like(c.action) && x->touchOn[actor].kind == ER_ACTOR && x->handOn[actor] < 0)
            c.target = x->touchOn[actor];   /* (a hand on someone's groin: handOn, below, has it) */
        /* a kiss isn't on your own mouth: "his lips pressing softly" after he kisses you */
        if (c.action == EA_KISS && c.target.kind == ER_ACTOR && c.target.id == actor) c.target.kind = ER_NONE;
        if (c.target.kind == ER_NONE) {
            /* in a position: the one they're in it with */
            int a = x->inPos[actor] && x->partner[actor] >= 0 && x->partner[actor] != actor ? x->partner[actor]
                                                                                          : addressee_for(x, actor);
            if (a >= 0) {
                c.target.kind = ER_ACTOR;
                c.target.id = a;
                if (lp->tpart) c.target.part = lp->tpart;
            }
        }
    }
    /* "I work the knot with my fingers": a hand at it with nothing named isn't on the one doing it */
    if ((lp->flags & LX_CONTEXT) && !(lp->flags & LX_SELF) && c.target.kind == ER_ACTOR && c.target.id == actor &&
        c.target.part == EP_NONE) {
        int a = addressee_for(x, actor);
        c.target.kind = a >= 0 ? ER_ACTOR : ER_NONE;
        c.target.id = a;
        if (a >= 0 && lp->tpart) c.target.part = lp->tpart;
        /* (on whatever the hand was left on, if anything: "I grip tighter") */
        if (touch_like(c.action) && x->touchOn[actor].kind == ER_ACTOR && x->handOn[actor] < 0 &&
            (x->touchTarget[actor].kind == ER_NONE || (x->touchTarget[actor].kind == ER_ACTOR && x->touchTarget[actor].id == actor)))
            c.target = x->touchOn[actor];
    }
    (void)recip;
    /* "William and Mira turn at once": to whoever has just come in, not each to the wall behind */
    if (c.action == EA_TURN && c.target.kind == ER_DIR && c.target.id == ED_AROUND && lp->count <= 1 && x->nsubj > 1 && c.count <= 1) {
        int a = addressee_for(x, actor);
        for (int i = 0; i < x->nsubj; i++)
            if (x->subj[i] == a) a = -1;
        if (a >= 0) c.target = (EmoteRef){ .kind = ER_ACTOR, .id = a };
    }
    /* "her hand comes to his back, thumb pressing a circle through the vest": the vest of whoever the hand's on */
    if (touch_like(c.action) && c.target.kind == ER_ACTOR && c.target.id == actor && m->first >= 0 && x->ch[m->first].kind == 'n' &&
        x->ch[m->first].nk == NK_PART && m->first > 0 && x->ch[m->first - 1].kind == 'p' && x->tok[x->ch[m->first - 1].t0].punct == ',')
        for (int e = 0; e < pp->n; e++) {
            const Chunk *on = m->bind[e] > m->first ? &x->ch[m->bind[e]] : NULL;
            if (!on || on->kind != 'n' || on->nk != NK_PART || on->owner >= 0 || on->ownerPerson >= 0 || on->ownerPg || strcmp(x->tok[on->t0].w, "the")) continue;
            for (int i = x->out->count - 1; i >= 0; i--) {
                const EmoteCmd *q = &x->out->cmds[i];
                if (q->actor != actor || !touch_like(q->action)) continue;
                bool same = q->clause >= 0 && q->clause < x->out->clauseCount;
                for (int j = x->ch[m->first].t0 - 1; same && j >= 0 && x->tok[j].start >= x->out->clauses[q->clause].start; j--)
                    same = !(x->tok[j].punct && strchr(".!?", x->tok[j].punct));
                if (same && q->target.kind == ER_ACTOR && q->target.id != actor) c.target.id = q->target.id;
                break;
            }
            break;
        }
    /* "gives her a kiss on the lips", whoever's: not one's own */
    if (c.action == EA_KISS && c.target.kind == ER_ACTOR && c.target.id == actor)
        for (int e = 0; e < pp->n; e++) {
            const Chunk *on = m->bind[e] >= 0 ? &x->ch[m->bind[e]] : NULL;
            if (!on || on->kind != 'n' || on->nk != NK_PART || on->owner >= 0 || on->ownerPerson >= 0 || on->ownerPg) continue;
            int a = addressee_for(x, actor);
            if (a >= 0 && a != actor) c.target.id = a;
        }
    if (c.action == EA_MOVE || c.action == EA_APPROACH || c.action == EA_RETREAT || c.action == EA_PACE ||
        c.action == EA_CIRCLE || c.action == EA_CRAWL)
        c.speed *= gait_speed(x, pp, m);
    /* nobody walks to, leans on, kisses or hugs a part of their own body ("shifting at her hips",
     * "props her chin on her hand", "licks his bottom lip"): the words are read, and nothing is
     * played (another reading of them, or a touch carried over, would be a guess) */
    if (c.target.kind == ER_ACTOR && c.target.id == c.actor && c.target.part != EP_NONE && aimed_elsewhere(c.action) &&
        !(lp->flags & (LX_SELF | LX_OWN))) {
        /* ... though "leans back on one hand" still leans back */
        bool back = false;
        for (int e = 0; e < pp->n && c.action == EA_LEAN; e++)
            back |= m->bind[e] >= 0 && pp->el[e].kind == 'w' && (lem_has(&x->tok[x->ch[m->bind[e]].head].lem, "back") ||
                                                                lem_has(&x->tok[x->ch[m->bind[e]].head].lem, "backward"));
        if (!back) return;
        memset(&c.target, 0, sizeof c.target);
        c.target.kind = ER_DIR;
        c.target.id = ED_BACK;
    }
    int before = x->out->count;
    finish_cmd(x, &c, cu, (lp->flags & LX_GAZE) != 0, weapon);
    if ((c.action == EA_MOVE || c.action == EA_APPROACH || c.action == EA_PACE || c.action == EA_CIRCLE) && c.mode != EM_STOP && x->out->count > before)
        gait_style(x, pp, m, c.actor);
    if (lp->also) {
        EmoteCmd a;
        cmd_init(&a, actor, lp->also, (lp->also == EA_EXPRESS || lp->also == EA_SLUMP || lp->also == EA_THINK) && c.mode == EM_HOLD ? EM_HOLD : EM_ONCE);
        a.expr = lp->alsoExpr;
        a.ext = lp->alsoExt;
        if (lp->also == EA_PIECE) a.mode = emote_piece_get(a.ext)->mode;
        apply_cues(&a, cu);
        emit(x, &a);
    }
    /* "pours a drink and hands it over", "opens the chest and gasps": done before what follows */
    if (c.action == EA_POUR || c.action == EA_THROW || c.action == EA_OPEN || c.action == EA_CLOSE) boundary(x);
}

/* "nods, amused", "Embarrassed, she looks away": one word for how someone is, set off by commas */
static bool said_apart(const Ctx *x, const Clause *cl, int k)
{
    /* (these say as much about a thing, or how something's done) */
    static const char *const VAGUE[] = { "hard", "cold", "warm", "white", "green", "bright", "cross", "tight", "kind", "sweet", "worn", "spent", NULL };
    const Chunk *c = &x->ch[k];
    if (c->t1 - c->t0 != 1 || in_list(x->tok[c->t0].w, VAGUE)) return false;
    int before = c->t0 - 1, after = c->t1;
    bool first = k == cl->c0, last = after >= x->ntok || x->tok[after].punct;
    bool comma = before >= 0 && x->tok[before].punct == ',';
    /* ("startled and pale", "clearly amused") */
    if (!comma && before >= 1 && k > cl->c0 && x->tok[before - 1].punct == ',' && ends_with(x->tok[before].w, "ly")) comma = true;
    /* ("on the stool, | wide-eyed and tense", either of the two) */
    if (comma && !last && !strcmp(x->tok[after].w, "and") && (after + 2 >= x->ntok || x->tok[after + 2].punct)) last = true;
    if (!comma && before >= 2 && !strcmp(x->tok[before].w, "and") && x->tok[before - 2].punct == ',') comma = true;
    /* "looks up confused", "nods embarrassed": how they are as they do it, with no comma (not "makes
     * him angry", "is tired", "doesn't look surprised") */
    static const char *const SEEMING[] = { "be", "is", "are", "was", "were", "am", "look", "seem", "feel", "get", "become", "grow", "sound",
                                           "appear", "act", "stay", "remain", "keep", "go", "turn", "make", "not", "never", "no", "less",
                                           "as", "than", "like", "how", "if", "too", "so", "a", "an", "the", "and", "or", "but", "mock",
                                           "in", "of", "with", "from", "for", "by", "to", "at", NULL };
    if (last && !comma && !first && k > cl->c0 + 1 && x->ch[k - 1].kind == 'w' && x->tok[before].punct == 0 &&
        !lem_in(&x->tok[x->ch[k - 1].head].lem, SEEMING) && !in_list(x->tok[before].w, SEEMING)) {
        comma = true;
        for (int t = x->ch[cl->c0].t0; t < c->t0 && comma; t++) comma = !x->tok[t].neg && strcmp(x->tok[t].w, "not") && strcmp(x->tok[t].w, "never");
    }
    return last && (comma || (first && after < x->ntok && x->tok[after].punct == ','));
}

/* "waves happily", "walks angrily to the door": a feeling adverb on something done shows on the
 * face too, from the "manner" lines (adjectives there: "happily" is looked up as "happy") */
static void manner_face(Ctx *x, const Clause *cl, const int *subj, int ns, bool alone)
{
    for (int k = cl->c0; k < cl->c1; k++) {
        const Chunk *c = &x->ch[k];
        if (c->kind != 'w') continue;
        const char *w = x->tok[c->head].w;
        size_t L = strlen(w);
        static const char *const notManner[] = { "hardly", "barely", "nearly", "really", "only", "early", "likely",
                                                 "simply", "merely", "fairly", "rarely", "scarcely", "lately",
                                                 "shortly", "directly", "closely", "mostly", "fully", "wholly",
                                                 "deadly", "hourly", "lonely", NULL };
        bool apart = !ends_with(w, "ly") && (alone || said_apart(x, cl, k));
        if (L < 3 || L >= WLEN || (!apart && (L < 5 || !ends_with(w, "ly"))) || in_list(w, notManner)) continue;
        char cand[4][WLEN];
        int nc = 0;
        if (apart) snprintf(cand[nc++], WLEN, "%s", w);
        else {
        snprintf(cand[nc++], WLEN, "%.*s", (int)(L - 2), w);                                     /* calmly */
        snprintf(cand[nc++], WLEN, "%.*sle", (int)(L - 2), w);                                   /* gently */
        if (ends_with(w, "ily")) snprintf(cand[nc++], WLEN, "%.*sy", (int)(L - 3), w);           /* happily */
        if (ends_with(w, "ically")) snprintf(cand[nc++], WLEN, "%.*s", (int)(L - 4), w);         /* stoically */
        }
        int pat = -1;
        for (int p = 0; p < LEX_PATTERN_COUNT && pat < 0; p++) {
            if (!(LEX_PATTERNS[p].flags & LX_MANNER) || LEX_PATTERNS[p].action == EA_NONE) continue;
            const PPat *pp = &g_pats[p];
            if (pp->n < 1 || pp->el[0].kind != 'w') continue;
            for (int a = 0; a < pp->el[0].nalt && pat < 0; a++)
                for (int q = 0; q < nc && pat < 0; q++)
                    if (!strcmp(pp->el[0].alt[a], cand[q])) pat = p;
        }
        if (pat < 0) continue;
        Cues plain;
        memset(&plain, 0, sizeof plain);
        plain.intensity = plain.speed = 1;
        for (int s = 0; s < ns; s++) {
            /* a face already said ("smiles warmly", "glares coldly") */
            bool face = false;
            /* (or by the word before: "wide-eyed | and tense") */
            int from = x->clauseCmd0;
            if (apart && c->t0 > 0 && !strcmp(x->tok[c->t0 - 1].w, "and") && x->out->count >= 2 && from > x->out->count - 2) from = x->out->count - 2;
            for (int i = from; i < x->out->count && !face; i++) {
                const EmoteCmd *e = &x->out->cmds[i];
                face = e->actor == subj[s] && (e->action == EA_EXPRESS || e->action == EA_BEHAVIOUR ||
                                               e->action == EA_LAUGH || e->action == EA_SIGH);
            }
            if (face) continue;
            Match mm;
            memset(&mm, 0, sizeof mm);
            for (int e = 0; e < MAX_EL; e++) mm.bind[e] = -1;
            mm.pat = pat;
            mm.bind[0] = mm.first = mm.last = k;
            emit_pattern(x, cl, &mm, subj[s], &plain);
        }
        return;
    }
}

static void emit_actnoun(Ctx *x, const Chunk *an, int target, int actor, const Cues *cu, int other)
{
    const LexWord *w = &LEX_ACTNOUNS[an->actnoun];
    EmoteAction act = (EmoteAction)w->a;
    EmoteCmd c;
    cmd_init(&c, actor, act, emote_action_default_mode(act));
    if (act == EA_EXPRESS) c.expr = w->b;
    if (target >= 0) c.target = ref_of(x, &x->ch[target], actor);
    else if (other >= 0) {                              /* "they exchange a glance" */
        c.target.kind = ER_ACTOR;
        c.target.id = other;
    } else if (an->actor >= 0 && an->actor != actor) {   /* "returns his smile" */
        c.target.kind = ER_ACTOR;
        c.target.id = an->actor;
    }
    if (act == EA_LOOK && c.target.kind == ER_NONE) c.mode = EM_ONCE;
    /* the adjectives inside the noun phrase ("a small smile", "a slow nod") are in the clause cues */
    finish_cmd(x, &c, cu, true, false);
    if (act == EA_LOOK && w->b) {
        EmoteCmd e;
        cmd_init(&e, actor, EA_EXPRESS, EM_HOLD);
        e.expr = w->b;
        apply_cues(&e, cu);
        emit(x, &e);
    }
}

/* ------------------------------------------------------------------ clauses */

static bool negated(const Cues *cu, int fromTok, int toTok)
{
    for (int i = 0; i < cu->nneg; i++)
        if (cu->neg[i] >= fromTok && cu->neg[i] < toTok) return true;
    return false;
}

/* "her smile doesn't falter", "his hand never rests on her arm": the "not" comes after the part
 * the phrase opens on, before what it does */
static bool part_doesnt(const Ctx *x, const Match *m, const Cues *cu)
{
    /* (a bare "eyes never leaving your face" too) */
    if (!cu->nneg || (x->ch[m->first].kind != 'n' && x->ch[m->first].nk != NK_PART)) return false;
    for (int k = m->first + 1; k <= m->last; k++) {
        const Chunk *c = &x->ch[k];
        if (c->kind != 'w') return false;
        if (negated(cu, c->t0, c->t1)) return true;
        const char *w = x->tok[c->head].w;
        if (!is_func(w) && !ends_with(w, "ly")) return false;
    }
    return false;
}

/* "slow and steady", "heavy-lidded": how the clause before was done, nothing of its own */
static bool only_describes(const Ctx *x, const Clause *cl)
{
    if (cl->how || cl->nsk > 0) return false;
    for (int k = cl->c0; k < cl->c1; k++) {
        const Chunk *c = &x->ch[k];
        if (c->kind == 'n') return false;
        if (c->kind == 'p') continue;
        const char *w = x->tok[c->head].w;
        static const char *const ADJ[] = { "slow", "steady", "sure", "calm", "still", "quiet", "open", "warm", "cool", "narrow", "clear", "idle",
                                           "smooth", "gentle", "tender", "light", "even", "dry", "heavy", "easy", NULL };   /* (verbs too) */
        if (is_func(w) || ends_with(w, "ly") || in_list(w, ADJ) || word_in(LEX_CUES, &x->tok[c->head].lem)) continue;
        if (is_verbish(&x->tok[c->head]) && !ends_with(w, "ed") && !ends_with(w, "ing")) return false;
    }
    return true;
}

/* Can the eyes of the clause before be what this one is about ("her eyes drop to his boots and
 * rise again", "his gaze leaves her face and settles on the door")? It's something eyes do, in
 * their number (eyes "rise", she "rises"), and not up from a seat or onto her feet. */
static bool eyes_go_on(const Ctx *x, const Clause *cl, const Chunk *eyes)
{
    static const char *const GO[] = { "rise", "lift", "climb", "settle", "drop", "fall", "sink", "return", "come", "go", "move", "travel",
                                      "slide", "drift", "wander", "leave", "rest", "land", "linger", "sweep", NULL };
    int k = cl->c0;
    while (k < cl->c1 && (x->ch[k].kind == 'p' || skip_lead(x, &x->ch[k]))) k++;
    if (k >= cl->c1 || x->ch[k].kind != 'w' || !lem_in(&x->tok[x->ch[k].head].lem, GO)) return false;
    const char *w = x->tok[x->ch[k].head].w;
    if (eyes->plural && ends_with(w, "s")) return false;
    for (int j = k + 1; j < cl->c1; j++) {
        const Chunk *c = &x->ch[j];
        if (c->kind == 'w' && (!strcmp(chunk_word(x, j), "from") || !strcmp(chunk_word(x, j), "off") || !strcmp(chunk_word(x, j), "out_of"))) return false;
        if (c->kind == 'n' && c->nk == NK_PART && c->part == EP_FOOT && c->ownerPg == eyes->ownerPg) return false;
    }
    return true;
}

/* "her hands shoot out, one grabs your arm, the other slaps against the wall": one hand,
 * then the other, of whoever's hands came up */
static void hand_subject(Ctx *x, Clause *cl)
{
    if (x->handOwner < 0 || (cl->how && cl->how != 'a')) return;
    int k = cl->c0;
    while (k < cl->c1 && skip_lead(x, &x->ch[k])) k++;
    if (k + 1 >= cl->c1) return;
    Chunk *c = &x->ch[k];
    const char *w0 = x->tok[c->t0].w;
    bool one = c->kind == 'w' && !strcmp(w0, "one") && x->ch[k + 1].kind == 'w' && is_verbish(&x->tok[x->ch[k + 1].head]);
    bool other = c->kind == 'n' && !strcmp(w0, "the") && c->t1 - c->t0 >= 2 && !strcmp(x->tok[c->t0 + 1].w, "other") &&
                 (c->t1 - c->t0 == 2 || (c->t1 - c->t0 == 3 && !strcmp(x->tok[c->t0 + 2].w, "one"))) && x->ch[k + 1].kind == 'w';
    if (!one && !other) return;
    if (cl->how == 'a' && !(cl->nsk == 1 && cl->sk[0] == k)) return;
    const LexWord *lw = word_exact(LEX_PARTS, "hand");
    int head = c->head;
    chunk_clear(c);
    c->kind = 'n';
    c->noun = true;
    c->nk = NK_PART;
    c->part = EP_HAND;
    c->partFlags = lw ? lw->b : 1;
    c->owner = c->actor = x->handOwner;
    c->t0 = x->ch[k].t0;
    c->t1 = head + 1;
    c->head = head;
    lemmas("hand", &x->tok[head].lem);
    cl->how = 'p';
    cl->nsk = 1;
    cl->sk[0] = k;
}

/* "glances at the door, then back at you", "his eyes drop to your boots, then back to your
 * face", "then at William": no verb, only where to. *tk: the target chunk (-1: "then back") */
static bool elliptic(Ctx *x, const Clause *cl, int *tk)
{
    int k = cl->c0;
    while (k < cl->c1 && skip_lead(x, &x->ch[k])) k++;
    if (k >= cl->c1 || x->ch[k].kind != 'w') return false;
    const char *w = x->tok[x->ch[k].head].w;
    bool back = !strcmp(w, "back") || !strncmp(w, "back_", 5);
    if (!back && !in_list(w, LOOK_PREPS)) return false;
    *tk = -1;
    for (int j = k + 1; j < cl->c1; j++) {
        const Chunk *d = &x->ch[j];
        if (d->kind == 'p') continue;
        if (d->kind == 'w') {
            const char *v = x->tok[d->head].w;
            if (in_list(v, LOOK_PREPS) || is_func(v) || !strcmp(v, "back") || ends_with(v, "ly") ||
                word_in(LEX_CUES, &x->tok[d->head].lem))
                continue;
            return false;   /* a verb of its own */
        }
        if (*tk < 0) *tk = j;
    }
    return back || *tk >= 0;
}

static bool repeat_elliptic(Ctx *x, const Clause *cl, int s0, const Cues *cu, int start, int end)
{
    int tk;
    if (s0 < 0 || !elliptic(x, cl, &tk)) return false;
    /* "her eyes drop, not to his face, but to his chest" */
    if (tk >= 0 && negated(cu, x->ch[cl->c0].t0 - 1, x->ch[tk].t0)) {
        x->clauseIdx = record_clause(x, start, end, ECS_NEGATED, s0);
        return true;
    }
    /* the last thing they did, said in full */
    const EmoteCmd *pc = NULL;
    for (int i = x->out->count - 1; i >= 0 && !pc; i--)
        if (x->out->cmds[i].actor == s0 && !x->out->cmds[i].implied) pc = &x->out->cmds[i];
    if (!pc) return false;
    EmoteRef r;
    memset(&r, 0, sizeof r);
    if (tk >= 0) {
        if (!slot_ok(x, 'T', &x->ch[tk], s0)) return false;
        r = ref_of(x, &x->ch[tk], s0);
    } else {
        /* "then back": to whoever they were on before */
        for (int i = x->out->count - 1; i >= 0 && r.kind == ER_NONE; i--) {
            const EmoteCmd *q = &x->out->cmds[i];
            if (q->actor == s0 && q != pc && q->target.kind == ER_ACTOR && q->target.id != s0 &&
                !(pc->target.kind == ER_ACTOR && pc->target.id == q->target.id)) {
                r.kind = ER_ACTOR;
                r.id = q->target.id;
            }
        }
        if (r.kind == ER_NONE) {
            int a = addressee_for(x, s0);
            if (a < 0) a = other_actor(x, s0);
            if (a < 0) return false;
            r.kind = ER_ACTOR;
            r.id = a;
        }
    }
    EmoteAction act = pc->action;
    bool same = act == EA_LOOK || act == EA_GLANCE || act == EA_POINT || act == EA_NOD || act == EA_MOVE ||
                act == EA_APPROACH || act == EA_TURN || act == EA_WAVE || act == EA_BECKON;
    if (!same) act = EA_LOOK;
    x->clauseIdx = record_clause(x, start, end, ECS_MATCHED, s0);
    x->clauseCmd0 = x->out->count;
    EmoteCmd c;
    cmd_init(&c, s0, act, same ? (pc->mode == EM_LOOP ? EM_ONCE : pc->mode) : EM_HOLD);
    if (act == EA_MOVE) c.rel = EREL_TO;
    c.target = r;
    finish_cmd(x, &c, cu, act != EA_LOOK && act != EA_GLANCE, false);
    return true;
}

/* "William steps in closer, chest nearly flush with yours", "she moves in, close enough to touch":
 * how close says where the move before it in the sentence ends up, and the person it names is
 * who it was toward, when it didn't say */
/* began after the "that" of "close enough that ...": a clause about that thing (enough_that) */
static bool after_enough(const Ctx *x, const Clause *cl)
{
    if (cl->sw < 1 || strcmp(x->tok[x->ch[cl->sw].head].w, "that")) return false;
    const Chunk *e = &x->ch[cl->sw - 1];
    return e->kind == 'w' && (!strcmp(x->tok[e->head].w, "enough") || !strcmp(x->tok[e->head].w, "just_enough"));
}

static void near_back(Ctx *x, const Clause *cls, int n, int ci, int s0, float near)
{
    EmoteScript *o = x->out;
    int sentStart = x->tok[x->ch[cls[0].c0].t0].start;
    for (int i = o->count - 1; i >= 0; i--) {
        EmoteCmd *c = &o->cmds[i];
        if (c->clause < 0 || o->clauses[c->clause].start < sentStart) break;
        if (c->actor != s0 || !moves_to(c)) continue;
        set_near(c, near);
        if (c->target.kind == ER_NONE) {
            const Clause *cl = &cls[ci];
            /* (and the clause after "close enough that": "her warmth presses against Ada's space") */
            int end = ci + 1 < n && after_enough(x, &cls[ci + 1]) ? cls[ci + 1].c1 : cl->c1;
            for (int k = cl->c0; k < end && c->target.kind == ER_NONE; k++) {
                const Chunk *h = &x->ch[k];
                if (h->noun && (h->nk == NK_ACTOR || h->nk == NK_PART) && h->actor >= 0 && h->actor != s0) {
                    c->target.kind = ER_ACTOR;
                    c->target.id = h->actor;
                }
            }
        }
        return;
    }
}

/* began after "as", "while", "when", "because", "though": hangs off another clause */
static bool subordinate(const Ctx *x, const Clause *cl)
{
    static const char *const SUB[] = { "as", "while", "whilst", "when", "because", "though", "although", NULL };
    return cl->sw >= 0 && in_list(x->tok[x->ch[cl->sw].head].w, SUB);
}

/* the actor a chunk names outright ("Mira", "the adventurer", "the adventurer's hair"), -1 */
/* a bare "one hand ...ing", "an arm slung ..." hung after a comma on what someone (was) does earlier in
 * the same sentence, with no finite verb of its own */
static bool absolute_hand(const Ctx *x, const Clause *cls, int ci, int hk, int was)
{
    const Clause *cl = &cls[ci];
    const Chunk *sc = &x->ch[hk];
    if (ci < 1 || hk != cl->c0 || hk < 1 || x->tok[x->ch[hk - 1].t0].punct != ',') return false;
    if (sc->part != EP_HAND && sc->part != EP_FINGER && sc->part != EP_ARM && sc->part != EP_FIST) return false;
    int j = ci - 1;
    while (j > 0 && !cls[j].how && cls[j].nsubj == 1 && cls[j].subj[0] == was) j--;
    if (cls[j].how != 'a' || cls[j].nsubj != 1 || cls[j].subj[0] != was) return false;
    for (int k = hk + 1; k < cl->c1; k++) {
        const Chunk *v = &x->ch[k];
        if (v->kind != 'w' || !is_verbish(&x->tok[v->head])) continue;
        const char *w = x->tok[v->head].w;
        return ends_with(w, "ing") || ends_with(w, "ed") || irregular(w);
    }
    return false;
}

static int named_actor(const Chunk *d)
{
    if (!d->noun || d->pg || d->ownerPg) return -1;
    if (d->nk == NK_ACTOR && d->person < 0) return d->actor;
    if (d->owner >= 0) return d->owner;
    return -1;
}

/* "I stroke her harder, and him harder too": after "and", someone named and only how (no verb
 * of their own) is what the clause before did, done to them too, by the same one */
static bool gapped(Ctx *x, Clause *cls, int ci, int start, int end)
{
    static const char *const GAPW[] = { "harder", "too", "also", "as", "well", "again", "faster", "softer", "firmer",
                                        "more", "gently", "slowly", "both", "then", NULL };
    const Clause *cl = &cls[ci];
    if (ci == 0 || cl->sw < 0 || x->ch[cl->sw].kind != 'w' || strcmp(x->tok[x->ch[cl->sw].head].w, "and") ||
        cl->c1 - cl->c0 < 2 || cls[ci - 1].nsubj != 1)
        return false;
    const Chunk *n = &x->ch[cl->c0];
    if (n->kind != 'n' || n->nk != NK_ACTOR || n->actor < 0 || n->pg || n->plural) return false;
    for (int k = cl->c0 + 1; k < cl->c1; k++)
        if (x->ch[k].kind != 'w' || !in_list(x->tok[x->ch[k].head].w, GAPW)) return false;
    int doer = cls[ci - 1].subj[0];
    if (doer < 0 || doer == n->actor) return false;
    const EmoteCmd *pc = NULL;
    for (int i = x->out->count - 1; i >= 0 && !pc; i--) {
        const EmoteCmd *q = &x->out->cmds[i];
        if (q->clause != x->clauseIdx) break;   /* (the clause before's own) */
        if (q->actor == doer && !q->implied && q->target.kind == ER_ACTOR && q->target.id != doer && q->target.id != n->actor)
            pc = q;
    }
    if (!pc) return false;
    EmoteCmd c = *pc;
    Cues cu;
    scan_cues(x, x->ch[cl->c0].t0, x->ch[cl->c1 - 1].t1, &cu);
    x->clauseIdx = record_clause(x, start, end, ECS_MATCHED, doer);
    x->clauseCmd0 = x->out->count;
    c.target.id = n->actor;
    c.clause = -1;
    c.group = 0;
    finish_cmd(x, &c, &cu, true, false);
    push_recent(x, n->actor);
    return true;
}

/* "rubs his shoulder with her left hand, and yours with her right", "touches the table with one hand
 * and the wall with the other": what the verb before it does, with that hand, to that */
static bool hand_each(Ctx *x, Clause *cls, int ci, int start, int end)
{
    const Clause *cl = &cls[ci];
    if (ci == 0 || cl->sw < 0 || x->ch[cl->sw].kind != 'w' || strcmp(chunk_word(x, cl->sw), "and") || cl->c1 - cl->c0 < 3 ||
        cls[ci - 1].nsubj != 1)
        return false;
    const Chunk *on = &x->ch[cl->c0], *by = &x->ch[cl->c0 + 2];
    if (on->kind != 'n' || !(on->nk == NK_ACTOR || on->nk == NK_PART || on->nk == NK_PROP || on->nk == NK_SURFACE) ||
        !word_at(x, cl->c0 + 1, cl->c1, "with"))
        return false;
    /* the hand: "my right hand", "her right", "the other" */
    int last = x->ch[cl->c1 - 1].t1 - 1;
    const char *w = x->tok[last].w;
    bool hand = by->kind == 'n' && by->nk == NK_PART && (by->part == EP_HAND || by->part == EP_FINGER || by->part == EP_FIST) && cl->c1 == cl->c0 + 3;
    bool other = !strcmp(w, "other") || (hand && by->t1 - by->t0 > 1 && !strcmp(x->tok[by->head - 1].w, "other"));
    if (last - by->t0 > 2 || !(hand || other || !strcmp(w, "left") || !strcmp(w, "right"))) return false;
    int doer = cls[ci - 1].subj[0];
    const EmoteCmd *pc = NULL;
    for (int i = x->out->count - 1; i >= 0 && !pc; i--) {
        const EmoteCmd *q = &x->out->cmds[i];
        if (q->clause != x->clauseIdx) break;
        if (q->actor == doer && !q->implied && contact_action(q->action)) pc = q;
    }
    if (doer < 0 || !pc) return false;
    EmoteCmd c = *pc;
    resolve_chunk(x, &x->ch[cl->c0], doer, false);
    EmoteRef to = ref_of(x, on, doer);
    if (to.kind == ER_NONE) return false;
    static const char *const THEIRS[] = { "hers", "his", "theirs", "yours", "mine", NULL };
    if (to.kind == ER_ACTOR && !to.part && pc->target.kind == ER_ACTOR && pc->target.part) {   /* ("and yours": your shoulder) */
        const char *whose = x->tok[on->head].w;
        if (in_list(whose, THEIRS) || (on->t1 > on->head + 1 && x->tok[on->t1 - 1].poss)) to.part = pc->target.part, to.side = ES_ANY;
    }
    Cues cu;
    scan_cues(x, x->ch[cl->c0].t0, x->ch[cl->c1 - 1].t1, &cu);
    x->clauseIdx = record_clause(x, start, end, ECS_MATCHED, doer);
    x->clauseCmd0 = x->out->count;
    c.target = to;
    c.eff = hand ? by->part : EP_HAND;
    c.effSide = !strcmp(w, "left") ? ES_LEFT : !strcmp(w, "right") ? ES_RIGHT : hand && by->side ? by->side
                : other && pc->effSide == ES_LEFT ? ES_RIGHT : other && pc->effSide == ES_RIGHT ? ES_LEFT : ES_ANY;
    c.clause = -1;
    c.group = 0;
    finish_cmd(x, &c, &cu, true, false);
    if (c.target.kind == ER_ACTOR) push_recent(x, c.target.id);
    return true;
}

static void process_clause(Ctx *x, Clause *cls, int n, int ci)
{
    Clause *cl = &cls[ci];
    int t0 = x->ch[cl->c0].t0, t1 = x->ch[cl->c1 - 1].t1;
    int start = x->tok[t0].start, end = x->tok[t1 - 1].end;
    if (cl->saidFrom >= 0) start = cl->saidFrom;
    if (cl->saidTo >= 0) end = cl->saidTo;
    if ((cl->how == 'a' && gapped(x, cls, ci, start, end)) || hand_each(x, cls, ci, start, end)) {
        cl->how = 0;
        cl->nsubj = cls[ci - 1].nsubj;
        memcpy(cl->subj, cls[ci - 1].subj, sizeof cl->subj);
        return;
    }
    hand_subject(x, cl);
    x->handSubj = x->footSubj = x->thingSubj = x->groinSubj = false;
    if (!cl->how && ci > 0 && cls[ci - 1].how == 'p' && cls[ci - 1].nsk > 0 && !after_enough(x, &cls[ci - 1])) {
        EmotePart hp = x->ch[cls[ci - 1].sk[0]].part;
        x->handSubj = hp == EP_HAND || hp == EP_FINGER || hp == EP_FIST || hp == EP_ARM;
        x->footSubj = hp == EP_FOOT;
        x->groinSubj = hp == EP_GROIN && x->ch[cls[ci - 1].sk[0]].nk == NK_PART;
        x->thingSubj = x->ch[cls[ci - 1].sk[0]].nk == NK_OTHER;
        /* "his boot stays planted between her feet, pinning her to the wall": the
         * boot does that by being there */
        for (int k = cls[ci - 1].c0; x->footSubj && k < cls[ci - 1].c1; k++)
            if (x->ch[k].kind == 'w' && (lem_has(&x->tok[x->ch[k].head].lem, "stay") || lem_has(&x->tok[x->ch[k].head].lem, "remain")))
                x->thingSubj = true;
    }
    int bareHand = -1;   /* the chunk of a hand that's no one's by name, still what this is about */
    /* ("the bulge firms, pressing ...": no one's named as its owner) */
    if (!cl->how && ci > 0 && !cls[ci - 1].how && !after_enough(x, &cls[ci - 1])) {
        EmotePart gp;
        bool gg;
        int gt;
        clause_part_subject(x, &cls[ci - 1], &gp, &gg, &gt);
        if (gp == EP_GROIN) x->groinSubj = true;
        /* ("one hand leaves the rail and slides to the lamp": that hand, not her) */
        int v = cls[ci - 1].c0, w = cl->c0;
        while (v < cls[ci - 1].c1 && x->ch[v].kind != 'w') v++;
        while (w < cl->c1 && (x->ch[w].kind == 'p' || skip_lead(x, &x->ch[w]))) w++;
        if ((gp == EP_HAND || gp == EP_FINGER || gp == EP_FIST) && v < cls[ci - 1].c1 && is_verbish(&x->tok[x->ch[v].head]) &&
            ends_with(x->tok[x->ch[v].head].w, "s") && w < cl->c1 && x->ch[w].kind == 'w' && ends_with(x->tok[x->ch[w].head].w, "s")) {
            x->handSubj = true;
            bareHand = v - 1;
        }
    }
    /* "his fingers slide down, trailing along the base of your skull, then withdraw": past the
     * "-ing" clause, still the fingers (not him backing off) */
    if (!cl->how && !x->handSubj && !x->footSubj) {
        int j = ci - 1;
        /* (and past a "not away", "not quite": "her boot shifts, not away, just enough to catch the bench") */
        while (j > 0 && !cls[j].how && x->ch[cls[j].c0].kind == 'w' &&
               (ends_with(x->tok[x->ch[cls[j].c0].t0].w, "ing") || (!strcmp(x->tok[x->ch[cls[j].c0].t0].w, "not") && cls[j].c1 - cls[j].c0 <= 3) ||
                only_describes(x, &cls[j])))
            j--;
        if (j >= 0 && j < ci - 1 && cls[j].how == 'p' && cls[j].nsk > 0 && !after_enough(x, &cls[j])) {
            EmotePart hp = x->ch[cls[j].sk[0]].part;
            x->handSubj = hp == EP_HAND || hp == EP_FINGER || hp == EP_FIST || hp == EP_ARM;
            x->footSubj = hp == EP_FOOT;
        }
    }
    /* "his tail slides along her arm, the tip brushing her wrist, then pulls away": "the tip"
     * (no one's named) is the tail's, so what comes after is still the tail's */
    for (int j = ci - 1; !cl->how && !x->thingSubj && j > 0 && (cls[j].how == 'p' || !cls[j].how); j--) {
        const Chunk *c = &x->ch[cls[j].nsk > 0 ? cls[j].sk[0] : cls[j].c0];
        if (c->kind != 'n' || c->nk != NK_PART || c->owner >= 0 || c->ownerPerson >= 0 || c->ownerPg > 0 || strcmp(x->tok[c->t0].w, "the")) break;
        x->thingSubj = cls[j - 1].how == 'p' && cls[j - 1].nsk > 0 && x->ch[cls[j - 1].sk[0]].nk == NK_OTHER;
    }
    /* (", then pulls away, leaving her wrist bare": still the tail) */
    if (!cl->how && ci > 0 && x->thingPrev && !cls[ci - 1].how && x->ch[cl->c0].kind == 'w' &&
        ends_with(x->tok[x->ch[cl->c0].t0].w, "ing"))
        x->thingSubj = true;
    x->thingPrev = x->thingSubj;
    /* "her gloved fingers rise to his belt": a hand rising isn't its owner getting up */
    if (cl->how == 'p' && cl->nsk > 0) {
        EmotePart hp = x->ch[cl->sk[0]].part;
        x->handSubj |= hp == EP_HAND || hp == EP_FINGER || hp == EP_FIST || hp == EP_ARM;
    }

    /* who */
    int subj[MAX_SUBJ], ns = 0;
    /* "Dorran laughs as the adventurer's arm hooks around him, his shoulders shaking": the
     * "his" trailing after an as/while clause is the sentence's main subject's */
    if (cl->how == 'p' && cl->sw < 0 && cl->nsk == 1 && x->ch[cl->sk[0]].ownerPg && ci > 0 && subordinate(x, &cls[ci - 1])) {
        for (int j = ci - 2; j >= 0; j--) {
            if (subordinate(x, &cls[j]) || !cls[j].nsubj || !(cls[j].how == 'a' || cls[j].how == 'p')) continue;
            x->nsubj = 1;
            x->subj[0] = cls[j].subj[0];
            break;
        }
    }
    /* "while both mouths explore him": two people's, and which two isn't said (their own clauses say
     * what each does): nobody's in particular */
    if ((cl->how == 'p' && cl->nsk == 1) || (!cl->how && x->ch[cl->c0].kind == 'n' && x->ch[cl->c0].nk == NK_PART)) {
        const Chunk *sc = &x->ch[cl->how ? cl->sk[0] : cl->c0];
        if (sc->both && sc->owner < 0 && sc->ownerPerson < 0 && !sc->ownerPg &&
            (sc->part == EP_MOUTH || sc->part == EP_HEAD || sc->part == EP_FACE || sc->part == EP_BODY)) {
            cl->how = 'x';
            cl->nsubj = 0;
            return;
        }
    }
    if (cl->how == 'a' || cl->how == 'p' || cl->how == 'n') ns = subject_actors(x, cl, subj);
    if (cl->again) ns = cl->nsubj, memcpy(subj, cl->subj, sizeof subj);
    /* "He fists a hand in the adventurer's hair": a "he" isn't someone the same clause goes on
     * to name (they'd be "himself"), so it's whoever else fits, the latest doer first */
    if (ns == 1 && cl->nsk == 1 && (cl->how == 'a' || cl->how == 'p')) {
        Chunk *sc = &x->ch[cl->sk[0]];
        int pg = sc->nk == NK_ACTOR ? sc->pg : sc->ownerPg;
        bool named = false;
        if ((pg == PG_HE || pg == PG_SHE) && !(sc->nk == NK_ACTOR && sc->pc == PC_REFL))
            for (int k = cl->sk[0] + 1; k < cl->c1 && !named; k++) named = named_actor(&x->ch[k]) == subj[0];
        if (named) {
            int alt = -1;
            for (int i = 0; i < x->nsubjHist && alt < 0; i++)
                if (x->subjHist[i] != subj[0] && pron_fits(x, x->subjHist[i], pg)) alt = x->subjHist[i];
            for (int i = 0; i < x->nrecent && alt < 0; i++)
                if (x->recent[i] != subj[0] && pron_fits(x, x->recent[i], pg)) alt = x->recent[i];
            for (int a = 0; a < x->cast->actorCount && alt < 0; a++)
                if (a != subj[0] && pron_fits(x, a, pg)) alt = a;
            if (alt >= 0) subj[0] = sc->actor = alt;
        }
    }
    /* "One hand drifts over her ribs": a hand nobody's named as whose, on her, is someone else's
     * (her own would be "her hand") */
    /* (a clause opening on "one hand" can come with no subject of its own: the last one's) */
    int hk = cl->how == 'p' && cl->nsk == 1 ? cl->sk[0] : !cl->how && x->ch[cl->c0].kind == 'n' && x->ch[cl->c0].nk == NK_PART ? cl->c0 : -1;
    if ((ns == 1 || (ns == 0 && x->nsubj == 1)) && hk >= 0) {
        Chunk *sc = &x->ch[hk];
        bool whose = sc->ownerPg || sc->owner >= 0 || sc->ownerPerson >= 0;
        int was = ns ? subj[0] : x->subj[0], pg = 0;
        /* ("one hand flat on his own knee": his hand, on himself) */
        for (int k = hk + 1; k < cl->c1 && !whose; k++)
            for (int t = x->ch[k].t0; t < x->ch[k].t1 && x->ch[k].kind == 'n'; t++) whose |= !strcmp(x->tok[t].w, "own");
        /* "Mira paces, hands clasped behind her back", "Mira smiles, one hand on her hip": hung on what
         * she does with nothing of its own going on, it's how she does it ("One hand drifts over her
         * ribs" is somebody's doing) */
        if (!whose && ci > 0 && hk == cl->c0 && hk > 0 && x->tok[x->ch[hk - 1].t0].punct == ',' && cls[ci - 1].how == 'a' &&
            cls[ci - 1].nsubj == 1 && cls[ci - 1].subj[0] == was) {
            static const char *const HELD[] = { "clasped", "folded", "laced", "linked", "crossed", "joined", "planted", "propped", NULL };
            /* (and one resting on a hip, or on the hilt of a sword: that's where one's own rests) */
            bool goes = false, rests = false;
            for (int k = hk + 1; k < cl->c1; k++) rests |= x->ch[k].nk == NK_PART && (x->ch[k].weapon || x->ch[k].part == EP_HIP || x->ch[k].part == EP_WAIST);
            for (int k = hk + 1; k < cl->c1; k++)
                goes |= x->ch[k].kind == 'w' && !in_list(chunk_word(x, k), HELD) && !(rests && !strcmp(chunk_word(x, k), "resting")) &&
                        verb_at(x, k, hk + 1) != SV_NONE;
            whose = !goes;
        }
        /* "William grins, one hand rubbing the back of his neck", "Mira slumps back, an arm slung over
         * her eyes": how he grins and how she slumps, so the hand's theirs, and so is the neck. But when
         * they've just gone up to someone, or have hold of them, it's that one's: "William steps in close,
         * one hand finding his chest" */
        if (!whose && was >= 0 && was < EMOTE_MAX_ACTORS && !x->inPos[was] && absolute_hand(x, cls, ci, hk, was)) {
            static const char *const RUBS[] = { "rub", "scratch", "ruffle", "rake", "massage", "knead", "prop", "shade", "pinch", NULL };
            bool rubs = false, held = false;
            for (int k = hk + 1; k < cl->c1; k++) rubs |= x->ch[k].kind == 'w' && lem_in(&x->tok[x->ch[k].head].lem, RUBS);
            int near = -1, sent = x->tok[x->ch[cls[0].c0].t0].start;
            for (int i = 0; i < x->out->count; i++) {
                const EmoteCmd *q = &x->out->cmds[i];
                bool sees = q->action == EA_LOOK || q->action == EA_GLANCE || q->action == EA_EXPRESS || q->action == EA_NOD || q->action == EA_WAVE ||
                            q->action == EA_LAUGH || q->action == EA_POINT || q->action == EA_BECKON || q->action == EA_BOW || q->action == EA_TURN ||
                            q->action == EA_SHAKE_HEAD || q->action == EA_SHRUG || q->action == EA_TILT_HEAD || q->action == EA_RETREAT;
                if (sees || q->target.kind != ER_ACTOR || q->mode == EM_STOP) continue;
                held |= q->actor != was && q->target.id == was;
                if (q->actor == was && q->target.id != was && q->clause >= 0 && q->clause < x->out->clauseCount && x->out->clauses[q->clause].start >= sent)
                    near = q->target.id;
            }
            if (rubs || (!held && near < 0)) whose = true;
            else if (!held && near >= 0)
                for (int k = hk + 1; k < cl->c1; k++) {
                    Chunk *d = &x->ch[k];
                    if (d->kind != 'n' || d->nk != NK_PART || !d->ownerPg || !pron_fits_text(x, was, d->ownerPg)) continue;
                    /* (if it can be theirs at all: "steps up to Mira, one hand in his hair" is his own) */
                    if (!gender_is(x, near, PG_HE) && !gender_is(x, near, PG_SHE)) d->actor = near;
                    else if (gender_is(x, near, d->ownerPg)) d->actor = near;
                    whose = true;
                    break;
                }
        }
        /* "Mira stops there. One hand rests on her sash", "she waits, arms folding under her chest":
         * where one's own hand rests and one's own arms fold, unless the other one is holding her */
        if (!whose && was >= 0) {
            static const char *const FOLDS[] = { "fold", "folds", "folding", "folded", "cross", "crosses", "crossing", "crossed", NULL };
            static const char *const RESTS[] = { "rest", "rests", "resting", "settle", "settles", "settling", NULL };
            bool on = false, rests = false, held = false;
            for (int k = hk + 1; k < cl->c1; k++) {
                const Chunk *d = &x->ch[k];
                on |= d->nk == NK_PART && (d->weapon || d->part == EP_HIP || d->part == EP_WAIST);
                if (d->kind != 'w') continue;
                whose |= sc->part == EP_ARM && in_list(chunk_word(x, k), FOLDS);
                rests |= in_list(chunk_word(x, k), RESTS);
            }
            for (int i = 0; i < x->out->count && !held; i++) {
                const EmoteCmd *q = &x->out->cmds[i];
                held = q->actor != was && q->target.kind == ER_ACTOR && q->target.id == was && q->action != EA_LOOK && q->action != EA_GLANCE;
            }
            whose |= on && rests && !held;
            /* "she waits, one hand pressing to her chest", "a hand flying to her mouth": her own */
            static const char *const PRESS[] = { "pressing", "pressed", "flying", "rising", "clutching", "going", "lifting", "coming", "held", "splayed", NULL };
            for (int k = hk + 1; k + 2 < cl->c1 && !held && !whose; k++) {
                const Chunk *d = &x->ch[k + 2];
                whose = in_list(chunk_word(x, k), PRESS) && word_at(x, k + 1, cl->c1, "to") && d->nk == NK_PART &&
                        (d->part == EP_CHEST || d->part == EP_MOUTH || d->part == EP_NECK || d->part == EP_STOMACH || d->part == EP_FOREHEAD || d->part == EP_HEAD);
                /* "William relaxes, one hand dropping to his belt": down where his own hangs */
                static const char *const DROPS[] = { "dropping", "falling", "going", "flying", "straying", NULL };
                whose |= in_list(chunk_word(x, k), DROPS) && word_at(x, k + 1, cl->c1, "to") && d->nk == NK_PART &&
                         (d->weapon || d->part == EP_HIP || d->part == EP_WAIST);
            }
        }
        for (int k = hk + 1; k < cl->c1 && !pg && !whose; k++) {
            const Chunk *d = &x->ch[k];
            if (d->nk == NK_PART && (d->ownerPg == PG_HE || d->ownerPg == PG_SHE) && was >= 0 &&
                was < EMOTE_MAX_ACTORS && pron_fits_text(x, was, d->ownerPg))
                pg = d->ownerPg;
        }
        if (pg && ns == 0) subj[0] = was;
        /* (only when "his" can't be the other one's: two men, it's anyone's guess) */
        /* (two men, the other one just named: "Brann stands over the adventurer, one hand
         * tangled in his hair" is anyone's guess, so still Brann's) */
        bool guess = false;
        for (int i = 0; i < x->nrecent && i < 2 && pg && !guess; i++)
            guess = x->recent[i] != was && pron_fits_text(x, x->recent[i], pg);
        if (pg && !guess && (sc->part == EP_HAND || sc->part == EP_FINGER || sc->part == EP_ARM || sc->part == EP_FIST)) {
            int alt = -1;
            for (int i = 0; i < x->nsubjHist && alt < 0; i++)
                if (x->subjHist[i] != subj[0] && !pron_fits_text(x, x->subjHist[i], pg)) alt = x->subjHist[i];
            for (int i = 0; i < x->nrecent && alt < 0; i++)
                if (x->recent[i] != subj[0] && !pron_fits_text(x, x->recent[i], pg)) alt = x->recent[i];
            if (alt >= 0) {
                subj[0] = sc->actor = alt;
                ns = 1;
                /* (the hand's the subject: what it goes on to do is the hand's too) */
                if (!cl->how) {
                    cl->how = 'p';
                    cl->sk[0] = hk;
                    cl->nsk = 1;
                }
            }
        }
    }
    /* "the iron bars shudder and sink into the floor": still the bars, not whoever came up last
     * (but "he steps back, mug in hand, and turns" is still him) */
    if (ns == 0 && !cl->how && ci > 0 && cls[ci - 1].how == 'x' && cl->about < 0) {
        bool someone = false, verb = false;
        /* (someone else's doings before "and" are over: "she waves at the door, and the bars rattle,
         * then slide down": the bars again) */
        int from = 0;
        for (int j = 1; j < ci; j++)
            if (cls[j].how == 'x' && cls[j - 1].how != 'x' &&
                (word_at(x, cls[j].c0 - 1, cls[j].c0, "and") ||
                 /* ("as he speaks, the bars shudder, then sink into the floor") */
                 (j == 1 && subordinate(x, &cls[0])) ||
                 /* ("the door, where the bars rattle and rise": the bars; but "..., and he sits" isn't) */
                 ((word_at(x, cls[j].c0, cls[j].c1, "where") || word_at(x, cls[j].c0 - 1, cls[j].c0, "where") || word_at(x, cls[j].c0 - 1, cls[j].c0, "which")) &&
                  cl->c0 > 1 && word_at(x, cl->c0 - 1, cl->c0, "and") && x->ch[cl->c0 - 2].kind != 'p'))) from = j;
        /* ("he points at the door as the bars rattle and sink": theirs, it isn't "sinks") */
        if (ci > 1 && cl->c0 > 0 && word_at(x, cl->c0 - 1, cl->c0, "and") && cls[ci - 1].c0 > 0 &&
            (word_at(x, cls[ci - 1].c0 - 1, cls[ci - 1].c0, "as") || word_at(x, cls[ci - 1].c0 - 1, cls[ci - 1].c0, "while") ||
             word_at(x, cls[ci - 1].c0, cls[ci - 1].c1, "as") || word_at(x, cls[ci - 1].c0, cls[ci - 1].c1, "while"))) {
            const char *one = "", *here = x->ch[cl->c0].kind == 'w' ? chunk_word(x, cl->c0) : "";
            for (int k = cls[ci - 2].c0; k < cls[ci - 2].c1 && !*one; k++)
                if (x->ch[k].kind == 'w' && verb_at(x, k, cls[ci - 2].c0) != SV_NONE) one = chunk_word(x, k);
            if (*here && !ends_with(here, "s") && !ends_with(here, "ing") && !ends_with(here, "ed") && !ends_with(here, "ly") && ends_with(one, "s"))
                from = ci - 1;
        }
        for (int j = from; j < ci; j++) someone |= cls[j].how == 'a' || cls[j].how == 'p' || cls[j].how == 'n';
        for (int k = cls[ci - 1].c0 + 1; k < cls[ci - 1].c1; k++) verb |= x->ch[k].kind == 'w';   /* not just "The cool," */
        /* ("the candle gutters, bows and rises") */
        verb |= ci > 1 && cls[ci - 2].how == 'x' && x->ch[cls[ci - 1].c0].kind == 'w' &&
                (ends_with(chunk_word(x, cls[ci - 1].c0), "s") || verb_at(x, cls[ci - 1].c0, cls[ci - 1].c0) != SV_NONE);
        if (!someone && verb) cl->how = 'x';
    }
    /* "the iron bars rattle as they sink back into the floor": they, the bars */
    if (ci > 0 && cls[ci - 1].how == 'x' && cl->nsk == 1 && x->ch[cl->sk[0]].pg == PG_THEY && x->ch[cl->sk[0]].nk == NK_ACTOR) {
        bool people = false;
        for (int j = 0; j < ci; j++) people |= cls[j].how == 'a' || cls[j].how == 'p';
        /* ("she lifts a hand, and the iron gates grind as they sink into the stone": the gates, she's only one) */
        if (people && cl->sw >= 0 && (word_at(x, cl->sw, cl->c1, "as") || word_at(x, cl->sw, cl->c1, "before") || word_at(x, cl->sw, cl->c1, "until"))) {
            bool many = false, several = false;
            for (int k = cls[ci - 1].c0; k < cls[ci - 1].c1 && x->ch[k].kind != 'p'; k++)
                if (x->ch[k].kind == 'n') {
                    many = x->ch[k].nk != NK_ACTOR && x->ch[k].nk != NK_PART && ends_with(chunk_word(x, k), "s");
                    break;
                }
            for (int j = 0; j < ci; j++) several |= cls[j].nsubj > 1;
            if (many && !several) people = false;
        }
        if (!people) {
            cl->how = 'x';
            ns = 0;
        }
    }
    /* who the tree says: the one the clause before named for it ("tells William to sit", "the man
     * who"), or whoever does the clause it hangs from ("Without looking at him, she ...") */
    if (ns == 0 && !cl->how && cl->about >= 0) {
        const Chunk *who = &x->ch[cl->about];
        int a = who->actor;   /* (a "her" in a clause no one does, "The noise makes her", isn't anyone yet) */
        if (a < 0 && who->pg && ci > 0) a = resolve_pron(x, who->pg, PC_OBJ, cls[ci - 1].how == 'a' && cls[ci - 1].nsubj == 1 ? cls[ci - 1].subj[0] : -1, false);
        if (a >= 0) subj[ns++] = a;
    }
    if (ns == 0 && !cl->how && cl->from >= 0 && cl->from != ci - 1) {
        Clause *f = &cls[cl->from];
        if (f->nsubj > 0) {
            ns = f->nsubj;
            memcpy(subj, f->subj, sizeof subj);
        } else if (cl->from > ci && (f->how == 'a' || f->how == 'p')) {
            ns = subject_actors(x, f, subj);
        }
    }
    if (ns == 0 && cl->how != 'x') {
        /* "eyes trace your throat as you swallow, then lift to meet yours": past the "as" clause,
         * back to what the sentence was about */
        if (cl->seq && ci > 1 && subordinate(x, &cls[ci - 1]) && cls[ci - 2].nsubj > 0) {
            ns = cls[ci - 2].nsubj;
            memcpy(subj, cls[ci - 2].subj, sizeof subj);
        } else if (ci > 1 && after_enough(x, &cls[ci - 1]) && cls[ci - 2].nsubj > 0) {
            /* "stops close, close enough that her warmth reaches him, and tilts his chin up": past
             * the "that" clause, back to the one who stopped */
            ns = cls[ci - 2].nsubj;
            memcpy(subj, cls[ci - 2].subj, sizeof subj);
        } else if (ci > 0 && cls[ci - 1].nsubj > 0) {
            ns = cls[ci - 1].nsubj;
            memcpy(subj, cls[ci - 1].subj, sizeof subj);
        } else if (ci == 0 && !part_first(x, cl)) {
            /* (not "Amber eyes trace your throat as you swallow": those eyes are no one named yet,
             * not the one in the clause after) */
            for (int j = ci + 1; j < n && !ns; j++)   /* "Smiling, she waves" */
                if (cls[j].how == 'a' || cls[j].how == 'p') ns = subject_actors(x, &cls[j], subj);
        }
        if (!ns && x->nsubj) {
            ns = x->nsubj;
            memcpy(subj, x->subj, sizeof subj);
        }
        if (!ns && x->deflt >= 0) subj[ns++] = x->deflt;
    }
    cl->nsubj = ns;
    memcpy(cl->subj, subj, sizeof subj);
    int s0 = ns ? subj[0] : -1;
    int keptSubj[MAX_SUBJ], nkept = x->nsubj;
    memcpy(keptSubj, x->subj, sizeof keptSubj);
    /* "She turns, so you can see the old scar across her ribs. Her hand ...", "near enough that
     * he could smell the rain on her": what someone would see or feel, after so or that, is no
     * one's doing (they're told what they'd see, not shown doing it), and what comes after it
     * ("the steady rise and fall of her breath") goes on with the subject before */
    bool result = false;
    {
        static const char *const MAY[] = { "must", "can", "could", "would", "cannot", "can't", NULL };
        static const char *const SENSE[] = { "see", "feel", "hear", "notice", "smell", "taste", "watch", NULL };
        int so = -1, may = -1;
        if (cl->sw >= 0 && x->ch[cl->sw].kind == 'w' &&
            (!strcmp(x->tok[x->ch[cl->sw].head].w, "so") || !strcmp(x->tok[x->ch[cl->sw].head].w, "that")))
            so = t0;
        for (int i = t0; i < t1 && !result; i++) {
            if (so < 0 && (!strcmp(x->tok[i].w, "so") || !strcmp(x->tok[i].w, "that"))) so = i;
            else if (so >= 0 && may < 0 && in_list(x->tok[i].w, MAY)) may = i;
            else if (may >= 0)
                for (int q = 0; SENSE[q] && !result; q++) result = lem_has(&x->tok[i].lem, SENSE[q]);
        }
    }
    if (result) {
        cl->unreal = true;
        if (cl->how == 'a' && nkept > 0) {
            cl->nsubj = nkept;
            memcpy(cl->subj, keptSubj, sizeof keptSubj);
        }
    }
    /* "William exhales, and you catch the faintest huff, barely a laugh": a sound or a look someone
     * catches, hears or notices, nobody's said to be its owner, is the one the story was about
     * (and so is what comes after it) */
    if (!result && cl->how == 'a' && ns == 1 && nkept == 1 && keptSubj[0] != subj[0] && keptSubj[0] >= 0 && cl->nsk == 1) {
        int v = cl->sk[0] + 1;
        while (v < cl->c1 && x->ch[v].kind == 'w' && ends_with(x->tok[x->ch[v].head].w, "ly")) v++;
        if (v + 1 < cl->c1 && x->ch[v].kind == 'w' &&
            lem_in(&x->tok[x->ch[v].head].lem, (const char *const[]){ "catch", "hear", "notice", "glimpse", "spot", "detect", NULL }) &&
            x->ch[v + 1].kind == 'n' && x->ch[v + 1].nk == NK_ACTNOUN && x->ch[v + 1].owner < 0 && x->ch[v + 1].ownerPerson < 0 &&
            !x->ch[v + 1].ownerPg) {
            cl->unreal = true;
            ns = cl->nsubj = 1;
            subj[0] = cl->subj[0] = keptSubj[0];
            result = true;
        }
    }
    /* "Mira watches the adventurer step closer. She doesn't move away": what's seen, done by
     * the one seen, and the story goes on with the one watching */
    bool seen = cl->about > 0 && x->ch[cl->about].kind == 'n' && x->ch[cl->about].nk == NK_ACTOR && x->ch[cl->about - 1].kind == 'w' &&
                lem_in(&x->tok[x->ch[cl->about - 1].head].lem, (const char *const[]){ "watch", "see", "observe", "notice", "spot", "glimpse", NULL }) &&
                x->nsubj > 0;
    if (ns && !(result && cl->how == 'a') && !seen) {
        x->nsubj = ns;
        memcpy(x->subj, subj, sizeof subj);
        /* "she looks at the two of you, Mira settling onto the mattress": a name with a bare
         * "-ing" after it is what's seen, not who the story goes on with ("Then she turns") */
        bool absolute = false;
        if (cl->how == 'a' && cl->nsk == 1 && cl->sk[0] + 1 < cl->c1) {
            const Chunk *v = &x->ch[cl->sk[0] + 1];
            absolute = v->kind == 'w' && ends_with(x->tok[v->head].w, "ing") && v->t0 == v->head;
        }
        if ((cl->how == 'a' || cl->how == 'p' || cl->how == 'n') && !absolute) {
            int k = 0, keep[4];
            keep[k++] = subj[0];
            for (int i = 0; i < x->nsubjHist && k < 4; i++)
                if (x->subjHist[i] != subj[0]) keep[k++] = x->subjHist[i];
            memcpy(x->subjHist, keep, sizeof keep);
            x->nsubjHist = k;
        }
        if (ns > 1) {
            x->nplural = ns;
            memcpy(x->plural, subj, sizeof subj);
        }
    }

    /* the subject was resolved as one ("William steps closer, his hand on your chest": his is
     * William's); again as a possessive it would skip the subject and find the other "he" */
    for (int k = cl->c0; k < cl->c1; k++) {
        bool isSubj = false;
        for (int s = 0; s < cl->nsk; s++) isSubj |= cl->sk[s] == k && (cl->how == 'a' || cl->how == 'p' || cl->how == 'n');
        if (!isSubj) resolve_chunk(x, &x->ch[k], s0, false);
        /* "from the adventurer's shoulder to the back of his neck": once named, the player is the
         * "he" just mentioned, for the rest of the clause too */
        const Chunk *c = &x->ch[k];
        if (x->you >= 0 && c->noun && c->actor == x->you && !c->pg && !c->ownerPg && !says_you(x, c) &&
            (c->nk == NK_ACTOR || ((c->nk == NK_PART || c->nk == NK_OTHER) && c->owner >= 0)) && c->actor != s0) {
            x->youNamed = x->youNamedHere = true;
            x->youNamedClause = x->clauseNo;
            push_recent(x, x->you);
        }
    }
    /* "her hand moves from Brann's arm to her collar", "her fingers run over Brann's arm, then
     * into her hair", "twists a fist in Brann's hair to pull her head back": a hand going on from
     * someone's body goes on on that body, not on its owner's. "From Brann's arm to her collar"
     * says so even when the text gets Brann's pronoun wrong: it's taken as what the text calls
     * Brann from then on. ("Presses Brann's hand to her cheek" is still her own cheek: the hand
     * there is what's moved, not where.) */
    if (s0 >= 0)
        for (int k = cl->c0; k < cl->c1; k++) {
            Chunk *c = &x->ch[k];
            int pg = c->ownerPg;
            if (c->nk != NK_PART || c->actor < 0 || !(pg == PG_HE || pg == PG_SHE) || c->part == EP_HAND ||
                c->part == EP_FINGER || c->part == EP_FIST || c->part == EP_ARM || c->part == EP_FOREARM ||
                c->part == EP_FOOT || c->part == EP_BODY)
                continue;
            bool own = false;
            for (int t = c->t0; t < c->t1 && !own; t++) own = !strcmp(x->tok[t].w, "own");
            if (own) continue;
            int other = -1;
            bool from = false;
            for (int j = cl->c0; j < k; j++) {
                const Chunk *d = &x->ch[j];
                if (d->nk == NK_PART && d->actor >= 0 && d->actor != s0 && !d->ownerPg && d->t0 > 0 &&
                    in_list(x->tok[d->t0 - 1].w, PATH_PREPS)) {
                    other = d->actor;
                    from = !strcmp(x->tok[d->t0 - 1].w, "from");
                }
            }
            /* ("Wren smiles. His hand slides from Mira's hip to the small of her back": nor Wren's) */
            if (c->actor != s0) {
                if (from && other >= 0 && other < EMOTE_MAX_ACTORS && pron_fits_text(x, other, pg)) c->actor = other;
                continue;
            }
            if (other < 0 && ci > 0)
                for (int j = cls[ci - 1].c0; j < cls[ci - 1].c1; j++) {
                    const Chunk *d = &x->ch[j];
                    if (d->nk == NK_PART && d->actor >= 0 && d->actor != s0 && !d->ownerPg && d->t0 > 0 &&
                        in_list(x->tok[d->t0 - 1].w, PATH_PREPS))
                        other = d->actor;
                }
            if (other < 0 || other >= EMOTE_MAX_ACTORS) continue;
            if (pron_fits_text(x, other, pg)) c->actor = other;
            else if (from && !gender_is(x, other, pg)) {
                c->actor = other;
                x->alsoPg[other] = pg;
            }
        }
    /* "pushing her hand towards Mira's cup": a "her" isn't whoever the same clause goes on to
     * name (that'd be "her own"), so it's the other one */
    for (int k = cl->c0; k < cl->c1; k++) {
        Chunk *c = &x->ch[k];
        int pg = c->nk == NK_ACTOR ? c->pg : c->ownerPg;
        if (!c->noun || c->actor < 0 || !(pg == PG_HE || pg == PG_SHE) || (c->nk == NK_ACTOR && c->pc == PC_REFL)) continue;
        bool named = false;
        for (int j = k + 1; j < cl->c1 && !named; j++) {
            const Chunk *d = &x->ch[j];
            named = d->noun && d->actor == c->actor && !d->pg && !d->ownerPg &&
                    (d->nk == NK_ACTOR || d->owner >= 0 || d->ownerPerson >= 0);
        }
        if (!named) continue;
        int alt = -1;
        for (int i = 0; i < x->nrecent && alt < 0; i++)
            if (x->recent[i] != c->actor && x->recent[i] != s0 && pron_fits(x, x->recent[i], pg)) alt = x->recent[i];
        for (int a = 0; a < x->cast->actorCount && alt < 0; a++)
            if (a != c->actor && a != s0 && pron_fits(x, a, pg)) alt = a;
        if (alt >= 0) c->actor = alt;
    }
    /* "arms braced behind him", "hands clasped behind his back", "wings spread behind her": a
     * body part held somehow (no verb of its own, so no one else's doing) is placed about its
     * owner, and a "him" or "his" after behind, beside or at is the owner (as in "looks behind him") */
    if (s0 >= 0) {
        int k = cl->c0;
        while (k < cl->c1 && (x->ch[k].kind == 'p' || skip_lead(x, &x->ch[k]))) k++;
        const Chunk *lead = k + 1 < cl->c1 ? &x->ch[k] : NULL;
        const Tok *pt = lead ? &x->tok[x->ch[k + 1].head] : NULL;
        bool held = lead && lead->kind == 'n' && lead->nk == NK_PART && (lead->actor < 0 || lead->actor == s0) &&
                    x->ch[k + 1].kind == 'w' && (ends_with(pt->w, "ed") || ends_with(pt->w, "ing") || in_list(pt->w, HELD_WORDS));
        for (int j = k + 2; held && j < cl->c1; j++) {
            Chunk *c = &x->ch[j];
            int pg = c->nk == NK_ACTOR ? c->pg : c->ownerPg;
            if (!c->noun || c->actor < 0 || c->actor == s0 || !(c->nk == NK_ACTOR || c->nk == NK_PART) || !pg ||
                !gender_is(x, s0, pg) || c->t0 < 1 || (c->nk == NK_ACTOR && c->pc != PC_OBJ))
                continue;
            /* (in my own words a "her" isn't me: "my hand floating above her hip") */
            if (x->firstPerson && s0 == x->me) continue;
            if (in_list(x->tok[c->t0 - 1].w, BESIDE_WORDS)) c->actor = s0;
        }
    }
    /* "the adventurer", "the adventurer's hip": from here on "he" may be the player */
    for (int k = cl->c0; k < cl->c1 && x->you >= 0; k++) {
        const Chunk *c = &x->ch[k];
        if (c->noun && c->actor == x->you && !c->pg && !c->ownerPg && !says_you(x, c) &&
            (c->nk == NK_ACTOR || ((c->nk == NK_PART || c->nk == NK_OTHER) && c->owner >= 0)))   /* (named, not just worked out) */
            x->youNamed = x->youNamedHere = true;
        /* ... and once the narrator says "you" again in a later message, "he" is someone else
         * again (until it next says "the adventurer"; in the message that named them, "your sash"
         * doesn't undo it: "...behind the adventurer ... your sash ... her focus is all on him") */
        else if (c->noun && c->actor == x->you && x->cast->speaker < 0 && says_you(x, c) && !x->youNamedHere)
            x->youNamed = false;
    }

    /* "if he moves", "she could hug him", "wants to", a question: told, not acted */
    if (cl->unreal || cl->undone) {
        record_clause(x, start, end, cl->unreal ? ECS_UNREAL : ECS_NEGATED, s0);
        for (int s = ns - 1; s >= 0; s--) push_recent(x, subj[s]);
        for (int k = cl->c0; k < cl->c1; k++) {
            const Chunk *c = &x->ch[k];
            if (c->noun && (c->nk == NK_ACTOR || c->nk == NK_PART) && c->actor >= 0 && c->actor != s0) push_recent(x, c->actor);
        }
        return;
    }

    if (cl->how == 'p' && cl->nsk == 1 && cl->sk[0] + 1 < cl->c1 && x->ch[cl->sk[0]].nk == NK_PART && x->ch[cl->sk[0] + 1].kind == 'w' && in_list(chunk_word(x, cl->sk[0] + 1), BE)) {
        int p = x->ch[cl->sk[0]].part;
        if (!(p == EP_NONE || p == EP_HEAD || p == EP_FACE || p == EP_FOREHEAD || p == EP_CHEEK || p == EP_CHIN || p == EP_MOUTH || p == EP_EYES))
            x->partIs = x->clauseNo + 1;
    } else if (!cl->how && x->ch[cl->c0].kind == 'w' && verb_at(x, cl->c0, cl->c0) != SV_FINITE && ci > 0 && x->partIs == x->clauseNo && x->partIs > 0) {
        x->partIs++;   /* ("... | and pale") */
    }

    Cues cu;
    scan_cues(x, t0, t1, &cu);
    if (cl->really) cu.nneg = 0;
    if (x->hasPendingCues) {
        merge_cues(&cu, &x->pendingCues);
        x->hasPendingCues = false;
    }
    if (cu.near > 0 && ci > 0) near_back(x, cls, n, ci, s0 >= 0 ? s0 : cls[ci - 1].nsubj ? cls[ci - 1].subj[0] : -1, cu.near);
    if (cu.pause) {
        boundary(x);
        x->pending += cu.pauseLen;
    }

    if (cl->how == 'x') {
        /* ("As the door creaks open, they turn to look at it") */
        const Chunk *it = &x->ch[cl->c0];
        if (it->kind == 'n' && it->nk == NK_SURFACE && it->surface == EMS_DOOR) {
            x->lastSurface = it->surface;
            x->lastPropSaid = x->nsaid;
            x->lastPartActor = -1;
        }
        names_come_up(x, cl->c0, cl->c1, s0);
        record_clause(x, start, end, ECS_NO_ACTOR, -1);
        return;
    }
    /* "as if testing how trapped he is", "like a man settling in to talk": how, not what */
    {
        const char *w0 = x->tok[t0].w;
        if (!strcmp(w0, "if") || !strcmp(w0, "though") || !strcmp(w0, "like")) {
            record_clause(x, start, end, ECS_NO_ACTOR, -1);
            return;
        }
    }
    if (!cl->how && repeat_elliptic(x, cl, s0, &cu, start, end)) return;
    /* "his voice sends a shiver down your spine", "sending a jolt racing through her": theirs */
    for (int k = cl->c0; k + 2 < cl->c1; k++) {
        if (x->ch[k].kind != 'w' || !lem_has(&x->tok[x->ch[k].head].lem, "send") || x->ch[k + 1].kind != 'n' || x->ch[k + 1].nk != NK_ACTNOUN) continue;
        const Chunk *an = &x->ch[k + 1];
        int who = -1;
        for (int j = k + 2; j < cl->c1 && who < 0; j++) {
            const Chunk *d = &x->ch[j];
            if (d->kind == 'p') break;
            if (d->kind != 'n') continue;
            who = d->actor >= 0 ? d->actor : d->nk == NK_ACTOR && d->pg ? resolve_pron(x, d->pg, PC_OBJ, -1, false)
                : d->nk == NK_PART && d->ownerPg ? resolve_pron(x, d->ownerPg, PC_POSS, s0, false) : -1;
            break;
        }
        if (who < 0) break;
        x->clauseIdx = record_clause(x, start, end, ECS_MATCHED, who);
        emit_actnoun(x, an, -1, who, &cu, -1);
        return;
    }

    bool canInherit = x->sentTarget.kind != ER_NONE;
    x->clauseNo++;
    /* "rests a hand on her shoulder. His thumb brushes once": the hand still there touches it
     * again, and so does "I keep stroking" */
    x->touchCarry = false;
    if (!canInherit && s0 >= 0 && s0 < EMOTE_MAX_ACTORS && x->touchTarget[s0].kind != ER_NONE) {
        bool hand = x->handSubj;
        if (cl->how == 'p' && cl->nsk > 0) {
            const Chunk *sc = &x->ch[cl->sk[0]];
            hand |= sc->actor == s0 && (sc->part == EP_HAND || sc->part == EP_FINGER || sc->part == EP_FIST);
        }
        for (int i = t0; i < t1 && !hand; i++)
            hand = !x->tok[i].punct && (lem_has(&x->tok[i].lem, "keep") || lem_has(&x->tok[i].lem, "continue"));
        x->touchCarry = hand;
    }
    Match ms[4];
    bool aside = false;
    int nm = find_matches(x, cl, s0, canInherit, ms, 4, &aside);
    /* "his voice breaks apart", "her tone falls flat": it's the voice doing it, not them (a
     * line of speech, as "her voice drops" is) */
    for (int k = cl->c0; k < cl->c1 && nm > 0; k++) {
        const Chunk *c = &x->ch[k];
        if (c->kind == 'p') continue;
        if (c->kind == 'n' && k + 1 < cl->c1 && x->ch[k + 1].kind == 'w' && set_has_lem(&g_voice, &x->tok[c->head].lem)) nm = 0;
        break;
    }
    /* "her hips shift, then roll toward your hands": the hips do the rolling too. The body part
     * the clause before was about stands in (in the separator's slot) for this clause's own. */
    Clause vcl;
    int vk = -1;
    Chunk vsaved;
    /* (a hand or a foot goes on even when the clause reads on its own too: "his foot slides
     * closer, pressing into her" is the foot pressing, "one hand drifts over her ribs before
     * wandering down to settle on her" the hand resting) */
    bool ingOn = false;   /* (the clause goes on with "pressing", "before trailing": not "and sinks") */
    for (int t = t0; t < t1 && t < t0 + 4; t++) {
        const Tok *u = &x->tok[t];
        if (u->punct || ends_with(u->w, "ly") || !strcmp(u->w, "before") || !strcmp(u->w, "then") || !strcmp(u->w, "while")) continue;
        ingOn = ends_with(u->w, "ing") && strlen(u->w) > 4;
        break;
    }
    /* "her eyes moved to you first, lingering a heartbeat too long, then returned to Mira": the
     * eyes again, past what they did on the way */
    int pj = ci - 1;
    while (pj > 0 && only_describes(x, &cls[pj])) pj--;   /* (", slow and steady,") */
    if (pj > 0 && !cls[pj].how && ends_with(x->tok[x->ch[cls[pj].c0].t0].w, "ing")) pj--;
    bool eyesOn = pj >= 0 && cls[pj].how == 'p' && cls[pj].nsk > 0 && x->ch[cls[pj].sk[0]].part == EP_EYES &&
                  (cl->seq || ingOn);
    /* "her eyes travel down his coat and rise again", "her eyes leave his face and settle on the
     * door": the eyes do that too, rather than her getting up or sitting on the door */
    bool eyesGo = pj >= 0 && !cl->how && cls[pj].how == 'p' && cls[pj].nsk > 0 && x->ch[cls[pj].sk[0]].part == EP_EYES && nm > 0 &&
                  ms[0].pat >= 0 && (body_moves(LEX_PATTERNS[ms[0].pat].action) || walks_out(&LEX_PATTERNS[ms[0].pat])) &&
                  eyes_go_on(x, cl, &x->ch[cls[pj].sk[0]]);
    eyesOn |= eyesGo;
    if (!eyesOn) pj = ci - 1;
    if ((nm == 0 || ((x->footSubj || x->handSubj) && ingOn) || eyesOn) && !aside && !cl->how && ci > 0 &&
        ((cls[pj].how == 'p' && cls[pj].nsk > 0) || (bareHand >= 0 && nm == 0)) && cls[ci - 1].c1 < cl->c0) {
        vk = cl->c0 - 1;
        vsaved = x->ch[vk];
        x->ch[vk] = x->ch[cls[pj].how == 'p' && cls[pj].nsk > 0 ? cls[pj].sk[0] : bareHand];
        vcl = *cl;
        vcl.c0 = vk;
        vcl.how = 'p';
        vcl.sk[0] = vk;
        vcl.nsk = 1;
        nm = find_matches(x, &vcl, s0, canInherit, ms, 4, &aside);
        if (nm > 0 && ms[0].first == vk) cl = &vcl;
        else {
            x->ch[vk] = vsaved;
            vk = -1;
            nm = eyesGo ? 0 : find_matches(x, cl, s0, canInherit, ms, 4, &aside);
        }
    }
    /* "she's furious", "Mira is very pale", "her eyes are sad": how someone is reads the way
     * how they look does, so "is" (or the 's on "she's") stands in as "seems" for a second try */
    int bk = -1;
    Chunk bchSaved;
    Tok btSaved;
    if (nm == 0 && !aside && vk < 0) {
        for (int k = cl->c0; k + 1 < cl->c1 && bk < 0; k++) {
            const Chunk *c = &x->ch[k];
            const Tok *t = &x->tok[c->head];
            if ((c->kind == 'w' && in_list(t->w, BE)) || (c->kind == 'n' && t->be && c->head == c->t1 - 1)) bk = k;
        }
        if (bk >= 0) {
            bchSaved = x->ch[bk];
            btSaved = x->tok[bchSaved.head];
            Tok *t = &x->tok[bchSaved.head];
            snprintf(t->w, WLEN, "seem");
            memset(&t->lem, 0, sizeof t->lem);
            t->lem.n = 1;
            snprintf(t->lem.w[0], WLEN, "seem");
            t->be = false;
            Chunk *c = &x->ch[bk];
            c->kind = 'w';
            c->noun = false;
            c->nk = NK_NONE;
            c->t0 = c->head;
            nm = find_matches(x, cl, s0, canInherit, ms, 4, &aside);
            if (nm == 0) {
                x->ch[bk] = bchSaved;
                x->tok[bchSaved.head] = btSaved;
                bk = -1;
                aside = false;
            }
        }
    }
    bool actnoun = false;   /* "half a laugh", "almost a sigh" are something */
    for (int k = cl->c0; k < cl->c1; k++) actnoun |= x->ch[k].kind == 'n' && x->ch[k].nk == NK_ACTNOUN;
    if (nm == 0 && !cl->how && !actnoun) {
        /* "more to herself than to you", "From the shadows beside the far archway", "lets that hang" */
        int k = cl->c0;
        while (k < cl->c1 && x->ch[k].kind == 'p') k++;
        const char *w0 = k < cl->c1 ? x->tok[x->ch[k].t0].w : "";
        if (aside || in_list(w0, ASIDE_LEADS) || (is_func(w0) && strcmp(w0, "back"))) {
            names_come_up(x, cl->c0, cl->c1, s0);
            record_clause(x, start, end, ECS_NO_ACTOR, -1);
            return;
        }
    }
    if (nm == 0 && aside && !actnoun) {
        names_come_up(x, cl->c0, cl->c1, s0);
        record_clause(x, start, end, ECS_NO_ACTOR, s0);
        return;
    }
    if (cl->how == 'n') {
        /* "a smile tugs at her lips": the verb belongs to the smile, so only patterns about the
         * smile itself count ("her smile widens") */
        int an = cl->c0;
        while (an < cl->c1 && x->ch[an].kind != 'n') an++;
        int k = 0;
        for (int i = 0; i < nm; i++)
            if (ms[i].first == an && ms[i].pat >= 0) ms[k++] = ms[i];
        nm = k;
    }
    if (nm == 0 && bk >= 0) {
        x->ch[bk] = bchSaved;
        x->tok[bchSaved.head] = btSaved;
        bk = -1;
    }

    x->clauseIdx = -1;
    x->clauseCmd0 = x->out->count;
    bool fragment = false;
    if (nm == 0 && !cl->how && cl->c1 - cl->c0 <= 3) {
        fragment = !cl->acts && !cl->governs;
        for (int k = cl->c0; k < cl->c1; k++) {
            const Chunk *c = &x->ch[k];
            if (c->kind == 'n' && (c->nk == NK_ACTOR || c->nk == NK_PART || c->nk == NK_PROP || c->nk == NK_SURFACE ||
                                   c->nk == NK_ACTNOUN))
                fragment = false;
            /* "His voice drops." opening a sentence: how they sound (later in one, "she breathes,
             * voice catching" goes with the clause before) */
            if (ci == 0 && c->kind != 'p' && set_has_lem(&g_voice, &x->tok[c->head].lem)) fragment = false;
        }
    }
    if (fragment) {
        /* "warm and genuine", "slowly": colours the clause next to it, in this sentence (the one
         * recorded last may be a sentence before, when this one's first clause wasn't recorded) */
        EmoteScript *o = x->out;
        int sentStart = x->tok[x->ch[cls[0].c0].t0].start;
        bool prevInSentence = ci > 0 && o->clauseCount > 0 && o->clauses[o->clauseCount - 1].start >= sentStart;
        if (prevInSentence) {
            EmoteClause *pc = &o->clauses[o->clauseCount - 1];
            if (end > pc->start + pc->len && pc->status != ECS_SPEECH) pc->len = end - pc->start;
            Cues c2 = cu;
            c2.nneg = 0;
            for (int i = 0; i < o->count; i++)
                if (o->cmds[i].clause == o->clauseCount - 1 && !o->cmds[i].implied) {
                    EmoteCmd *c = &o->cmds[i];
                    /* ("drops onto the bench, a little closer than a stranger might": sitting is sitting) */
                    if (c->action != EA_SIT && c->action != EA_LIE && c->action != EA_KNEEL && c->action != EA_STAND) c->intensity *= c2.intensity;
                    c->speed *= c2.speed;
                    if (c2.loop && repeatable(c->action) && c->mode == EM_ONCE) c->mode = EM_LOOP;
                    /* ("knocks once, twice, three times") */
                    if (c2.count > c->count && (c->count > 0 || repeatable(c->action)) && c->mode == EM_ONCE) c->count = c2.count;
                }
        } else if (!cu.pause) {
            x->pendingCues = cu;
            x->hasPendingCues = true;
        }
        if (cu.pause && !prevInSentence) record_clause(x, start, end, ECS_MATCHED, s0);
        /* "nods, amused", "Embarrassed, she looks away" (a face the clause before gave already stays) */
        if (ns == 1 && s0 >= 0 && !cu.nneg && (!prevInSentence || (cls[ci - 1].how != 'x' && cls[ci - 1].how != 'n' && !cls[ci - 1].unreal))) {
            int at = o->count;
            while (prevInSentence && at > 0 && o->cmds[at - 1].clause == o->clauseCount - 1) at--;
            x->clauseCmd0 = at;
            manner_face(x, cl, subj, ns, false);
        }
        return;
    }

    x->clauseIdx = record_clause(x, start, end, ECS_UNKNOWN, s0);
    int made = 0, negs = 0, firstPat = -2, matched = 0;
    int prevEnd = t0;
    bool usedChunk[MAX_CHUNK];
    memset(usedChunk, 0, sizeof usedChunk);
    for (int i = 0; i < nm; i++) {
        const Match *m = &ms[i];
        for (int k = m->first; k <= m->last; k++) usedChunk[k] = true;
        int mt0 = x->ch[m->first].t0;
        /* (a step that ends there ends close: "steps around you, his wing nearly brushing your
         * shoulder"; but "leans in until his lips nearly brush her ear" still brings him there) */
        bool nearly = false;
        if (ns > 0 && !negated(&cu, prevEnd, mt0) && nearly_touch(x, m, prevEnd))
            for (int i = x->out->count - 1; i >= x->sentCmd0; i--) {
                EmoteCmd *q = &x->out->cmds[i];
                if (q->actor != subj[0] || (q->action != EA_MOVE && q->action != EA_APPROACH && q->action != EA_CIRCLE)) continue;
                if (q->near <= 0.0f) q->near = 0.45f;
                nearly = true;
                break;
            }
        if (nearly || negated(&cu, prevEnd, mt0) || almost(x, m) || part_doesnt(x, m, &cu)) {
            negs++;
            prevEnd = x->ch[m->last].t1;
            /* "her eyes never leave his face", "doesn't look away from him": on him they stay */
            if (LEX_PATTERNS[m->pat].action == EA_LOOK_AWAY && x->ch[m->last].kind == 'n' && ns > 0) {
                EmoteRef r = ref_of(x, &x->ch[m->last], subj[0]);
                if ((r.kind == ER_ACTOR && r.id != subj[0] && r.part != EP_EYES) || r.kind == ER_PROP || r.kind == ER_SURFACE)
                    for (int s = 0; s < ns; s++) {
                        EmoteCmd c;
                        cmd_init(&c, subj[s], EA_LOOK, EM_HOLD);
                        c.target = r;
                        finish_cmd(x, &c, &cu, false, false);
                        matched++;
                    }
            }
            continue;
        }
        prevEnd = x->ch[m->last].t1;
        matched++;
        if (firstPat == -2) firstPat = m->pat;
        /* "I let him guide me", "letting her get close", "makes him kneel", "forcing her to meet
         * his eyes": whoever is let or made to do it does it */
        int letActor = -1;
        int wk = caused_by(x, cl, m->first);
        if (wk >= 0) {
            const Chunk *who = &x->ch[wk];
            int a = who->actor >= 0 ? who->actor : who->pg ? resolve_pron(x, who->pg, PC_OBJ, ns == 1 ? subj[0] : -1, false) : -1;
            if (a >= 0 && !(ns == 1 && a == subj[0])) letActor = a;
        }
        for (int s = 0; s < ns; s++) {
            int a = letActor >= 0 ? letActor : subj[s];
            if (letActor >= 0 && s > 0) break;
            /* "her hand finds his shoulder": the hand's owner does it */
            if (m->pat >= 0 && ns == 1) {
                const PPat *pp = &g_pats[m->pat];
                int k0 = m->bind[0];
                if (k0 >= 0 && pp->el[0].kind == 'n' && x->ch[k0].kind == 'n' && x->ch[k0].nk == NK_PART &&
                    x->ch[k0].actor >= 0)
                    a = x->ch[k0].actor;
            }
            int before = x->out->count;
            if (m->pat >= 0) emit_pattern(x, cl, m, a, &cu);
            else {
                static const char *const mutual[] = { "exchange", "share", "trade", "swap", "lock", "meet", NULL };
                int other = -1;
                if (ns > 1 && m->lvTarget < 0) {
                    const Lemmas *l = &x->tok[x->ch[m->first].head].lem;
                    for (int q = 0; mutual[q]; q++)
                        if (lem_has(l, mutual[q])) other = subj[(s + 1) % ns];
                }
                emit_actnoun(x, &x->ch[m->lvAct], m->lvTarget, a, &cu, other);
            }
            made += x->out->count - before;
        }
    }
    /* "with a smile", "a smile tugs at her lips", "returns his smile" */
    int caught = -1;   /* whose grin the subject caught ("catches Wren's grin with a cool glance") */
    for (int k = cl->c0; k < cl->c1; k++) {
        const Chunk *c = &x->ch[k];
        if (usedChunk[k] || c->kind != 'n' || c->nk != NK_ACTNOUN) continue;
        if (aside && nm == 0) break;   /* "lets the silence stretch" */
        if (negated(&cu, t0, c->t0)) { negs++; continue; }
        /* "the grin never arrives", "the laugh never comes": none ("a smile that doesn't reach
         * her eyes" is still one) */
        {
            static const char *const COMES[] = { "come", "appear", "form", "arrive", "show", "follow", "surface", "materialize", "materialise", NULL };
            bool none = false;
            for (int t = c->t1; t < x->ntok && t < c->t1 + 3 && !x->tok[t].punct && !none; t++)
                none = lem_in(&x->tok[t].lem, COMES) && (x->tok[t].neg || (t > c->t1 && (!strcmp(x->tok[t - 1].w, "never") ||
                                                                                          x->tok[t - 1].neg)));
            if (none) { negs++; continue; }
        }
        /* ("At the sound of his laugh, she smiles") */
        static const char *const HEARD[] = { "sound", "sight", "thought", "memory", "mention", "idea", NULL };
        if (k - 2 >= cl->c0 && word_at(x, k - 1, cl->c1, "of") && in_list(x->tok[x->ch[k - 2].head].w, HEARD)) continue;
        /* ("after a long stretch I murmur", "for a long stretch, no one asks": a while) */
        if (!strcmp(x->tok[c->head].w, "stretch") && c->t0 >= 1 &&
            in_list(x->tok[c->t0 - 1].w, (const char *const[]){ "after", "for", "during", "in", "over", "within", NULL }))
            continue;
        EmoteAction act = (EmoteAction)LEX_ACTNOUNS[c->actnoun].a;
        if (act != EA_EXPRESS && act != EA_NOD && act != EA_SIGH && act != EA_LAUGH && act != EA_SHRUG &&
            act != EA_GLANCE && act != EA_LOOK && act != EA_TREMBLE && act != EA_STRETCH) {
            /* "leaves with a wave", "greets him with a hug" */
            bool with = k > cl->c0 && word_at(x, k - 1, cl->c1, "with") && c->owner < 0 && !c->ownerPg && strcmp(x->tok[c->t0].w, "the");
            for (int i = x->clauseCmd0; i < x->out->count; i++)   /* ("gestures at the bench with a wave of her hand") */
                if (x->out->cmds[i].action == EA_POINT || x->out->cmds[i].action == EA_BECKON) with = false;
            if (!with || !(act == EA_WAVE || act == EA_BOW || act == EA_CURTSY || act == EA_SALUTE || act == EA_TILT_HEAD ||
                           act == EA_SHAKE_HEAD || act == EA_HUG))
                continue;
        }
        if (firstPat == -2) firstPat = -1;
        matched++;
        /* "watches the adventurer's blush spread", "sees William's smile fade": the one looked at
         * blushes ("returns his smile" is still the subject's own) */
        if (c->actor >= 0 && (c->owner >= 0 || c->ownerPerson >= 0) && !(ns == 1 && c->actor == subj[0])) {
            bool looked = false;
            for (int i = 0; i < x->out->count; i++) {
                const EmoteCmd *p = &x->out->cmds[i];
                looked |= p->clause == x->clauseIdx && (p->action == EA_LOOK || p->action == EA_GLANCE) &&
                          p->target.kind == ER_ACTOR && p->target.id == c->actor;
            }
            /* "catches Sela's grin", "ignores William's frown": named as someone else's, it's
             * theirs (but "returns / mirrors Mira's smile" is the subject's too) */
            bool echo = false;
            for (int i = t0; i < t1 && !echo; i++)
                echo = lem_has(&x->tok[i].lem, "return") || lem_has(&x->tok[i].lem, "mirror") ||
                       lem_has(&x->tok[i].lem, "match") || lem_has(&x->tok[i].lem, "answer") || lem_has(&x->tok[i].lem, "share");
            if (looked || (c->owner >= 0 && !echo)) {
                int before = x->out->count;
                emit_actnoun(x, c, -1, c->actor, &cu, -1);
                made += x->out->count - before;
                if (c->owner >= 0) caught = c->actor;
                continue;
            }
        }
        /* "a giggle leaves her", "a shiver runs through him": no one's, opening the clause,
         * it's whoever it leaves or runs through */
        if (c->owner < 0 && c->ownerPerson < 0 && !c->ownerPg) {
            int lead = cl->c0;
            while (lead < cl->c1 && (x->ch[lead].kind == 'p' || skip_lead(x, &x->ch[lead]))) lead++;
            int who = -1;
            for (int j = k + 1; j < cl->c1 && lead == k && who < 0; j++) {
                const Chunk *d = &x->ch[j];
                if (d->kind != 'n') continue;
                if (d->nk != NK_ACTOR) break;
                /* (whoever the last sentence was about: "Mira nods. A shiver runs through her") */
                who = d->pg && s0 >= 0 && pron_fits(x, s0, d->pg) ? s0
                    : d->actor >= 0 ? d->actor : d->pg ? resolve_pron(x, d->pg, PC_OBJ, -1, false) : -1;
            }
            if (who >= 0) {
                int before = x->out->count;
                emit_actnoun(x, c, -1, who, &cu, -1);
                made += x->out->count - before;
                continue;
            }
        }
        for (int s = 0; s < ns; s++) {
            int before = x->out->count;
            /* (the glance it's caught with is at them) */
            bool at = (act == EA_GLANCE || act == EA_LOOK) && caught >= 0 && caught != subj[s] && !c->ownerPg && c->owner < 0;
            emit_actnoun(x, c, -1, subj[s], &cu, at ? caught : -1);
            made += x->out->count - before;
        }
    }

    /* "leads her to the table", "pulls him toward the door": both of them go there. "carries him to
     * the bed": the one carrying does, once he's up in their arms; "... onto the bed", "lifts him onto
     * the table": and puts him down on it */
    if (made > 0 || matched > 0) {
        int pullAt = -1, liftAt = -1, dest = -1;
        for (int i = x->clauseCmd0; i < x->out->count; i++) {
            const EmoteCmd *q = &x->out->cmds[i];
            if (q->target.kind != ER_ACTOR || q->target.id == q->actor || q->actor < 0 || q->mode == EM_STOP) continue;
            if (q->action == EA_PULL) pullAt = i;
            if (q->action == EA_HOLD && q->rel == EREL_UP && (q->target.part == EP_NONE || q->target.part == EP_BODY)) liftAt = i;
        }
        /* "picks him up and carries him to the door": he's up already */
        static const char *const CARRY[] = { "carry", "bear", "bring", "take", "lug", "haul", NULL };
        for (int i = x->out->count - 1; i >= 0 && liftAt < 0 && ns > 0; i--) {
            const EmoteCmd *q = &x->out->cmds[i];
            if (q->action != EA_HOLD || q->rel != EREL_UP || q->mode == EM_STOP || q->actor != subj[0] || q->target.kind != ER_ACTOR ||
                q->target.id == q->actor || q->target.part != EP_NONE) continue;
            for (int t = t0; t < t1 && liftAt < 0; t++)
                for (int k = 0; CARRY[k]; k++) if (lem_has(&x->tok[t].lem, CARRY[k])) liftAt = i;
        }
        bool lead = false, haul = false, drag = false, onto = false, across = false;
        for (int i = t0; i < t1 && pullAt >= 0; i++) {
            across |= !strcmp(x->tok[i].w, "across") || !strcmp(x->tok[i].w, "along");
            static const char *const LEAD[] = { "lead", "guide", "usher", "steer", "walk", "take", "bring", "escort", NULL };
            static const char *const HAUL[] = { "pull", "drag", "draw", "tug", "haul", "tow", "march", "urge", NULL };
            for (int k = 0; LEAD[k] && !lead; k++) lead = lem_has(&x->tok[i].lem, LEAD[k]);
            for (int k = 0; HAUL[k] && !haul; k++) haul = lem_has(&x->tok[i].lem, HAUL[k]);
            drag |= lem_has(&x->tok[i].lem, "drag") || lem_has(&x->tok[i].lem, "haul");
        }
        for (int k = cl->c0 + 1; k < cl->c1 && (lead || haul || liftAt >= 0) && dest < 0; k++) {
            const Chunk *c = &x->ch[k];
            bool door = c->kind == 'n' && c->nk == NK_SURFACE && c->surface == EMS_DOOR;
            if ((!door && !(c->kind == 'n' && c->nk == NK_PROP && c->prop >= 0)) || c->t0 < 1) continue;
            const char *w = x->tok[c->t0 - 1].w;
            bool on = !strcmp(w, "into") || !strcmp(w, "onto") || (liftAt >= 0 && (!strcmp(w, "on") || !strcmp(w, "in") || !strcmp(w, "upon")));
            if (!strcmp(w, "to") || !strcmp(w, "toward") || !strcmp(w, "towards") || !strcmp(w, "over_to") ||
                !strcmp(w, "up_to") || !strcmp(w, "back_to") || !strcmp(w, "across_to") || (on && (lead || liftAt >= 0))) {
                dest = k;
                onto = on && !door && (x->cast->props[c->prop].flags & EMOTE_PROP_SEAT);
            }
        }
        if (dest >= 0 && liftAt >= 0) {
            EmoteCmd *up = &x->out->cmds[liftAt], q;
            memset(&up->obj, 0, sizeof up->obj);
            up->obj.id = -1;
            q = *up;
            EmoteCmd m;
            cmd_init(&m, q.actor, EA_MOVE, EM_HOLD);
            m.rel = EREL_TO;
            m.target = ref_of(x, &x->ch[dest], q.actor);
            m.clause = q.clause;
            boundary(x);
            emit(x, &m);
            if (onto) {
                const EmotePropDef *on = &x->cast->props[x->ch[dest].prop];
                bool lie = (on->flags & EMOTE_PROP_LIE) && !strstr(on->name, "table") && !strstr(on->name, "desk") && !strstr(on->name, "counter");
                cmd_init(&m, q.target.id, lie ? EA_LIE : EA_SIT, EM_HOLD);
                m.target = ref_of(x, &x->ch[dest], q.target.id);
                m.clause = q.clause;
                boundary(x);
                emit(x, &m);
            }
        } else if (dest >= 0) {
            /* (a hand on them first, then off they go together) */
            EmoteCmd q = x->out->cmds[pullAt];
            int who[2] = { q.actor, q.target.id };
            boundary(x);
            for (int j = 0; j < 2; j++) {
                EmoteCmd m;
                cmd_init(&m, who[j], EA_MOVE, EM_HOLD);
                m.rel = EREL_TO;
                m.target = ref_of(x, &x->ch[dest], who[j]);
                m.clause = q.clause;
                m.implied = true;
                emit(x, &m);
            }
        } else if (drag && across && pullAt >= 0) {
            /* "drags him across the floor": backing off with him, him after them */
            EmoteCmd q = x->out->cmds[pullAt], m;
            boundary(x);
            cmd_init(&m, q.actor, EA_RETREAT, EM_ONCE);
            m.intensity = 1.5f;
            m.clause = q.clause;
            m.implied = true;
            emit(x, &m);
            cmd_init(&m, q.target.id, EA_MOVE, EM_HOLD);
            m.rel = EREL_TO;
            m.near = 0.6f;
            m.target.kind = ER_ACTOR;
            m.target.id = q.actor;
            m.clause = q.clause;
            m.implied = true;
            emit(x, &m);
        }
    }
    /* "pulls him to his feet": up he gets */
    for (int k = cl->c0 + 1; k < cl->c1 && made > 0; k++) {
        if (!word_at(x, k - 1, cl->c1, "to") || x->ch[k].kind != 'n' || x->ch[k].nk != NK_PART || strcmp(chunk_word(x, k), "feet")) continue;
        for (int i = x->clauseCmd0; i < x->out->count; i++) {
            EmoteCmd *q = &x->out->cmds[i], up;
            if (q->action != EA_PULL || q->target.kind != ER_ACTOR || q->target.part != EP_FOOT || q->target.id == q->actor) continue;
            q->target.part = EP_HAND;
            q->target.side = ES_ANY;
            cmd_init(&up, q->target.id, EA_STAND, EM_HOLD);
            up.clause = q->clause;
            emit(x, &up);
            break;
        }
    }
    /* "motions for him to sit", "waves for her to stop": not come here, but the hand patting the
     * air down */
    if (made > 0 && t1 + 1 < x->ntok && !strcmp(x->tok[t1].w, "to")) {
        static const char *const STAY[] = { "sit", "sit_down", "kneel", "settle", "calm", "calm_down", "lower", "relax", "stay", "wait", "stop", "lie", NULL };
        int down = lem_in(&x->tok[t1 + 1].lem, STAY) ? emote_piece_find("press_down") : -1;
        for (int i = x->clauseCmd0; i < x->out->count && down >= 0; i++) {
            EmoteCmd *q = &x->out->cmds[i];
            if (q->action != EA_BECKON || q->mode == EM_STOP) continue;
            q->action = EA_PIECE;
            q->ext = down;
        }
    }
    if (made > 0) manner_face(x, cl, subj, ns, false);
    else if (nm == 0 && cl->how == 'a' && ci > 0 && cl->c1 - cl->c0 <= 3 && x->ch[cl->c1 - 1].kind == 'w' && !negs && !cu.nneg) {
        /* "Mira, furious, storms out", "William, still angry, sits down": only how they are */
        static const char *const STILL[] = { "still", "now", "all", "so", "very", "quite", "suddenly", "rather", "too", "almost", NULL };
        bool only = true;
        for (int k = cl->c0; k < cl->c1 - 1; k++) {
            const char *w = x->tok[x->ch[k].head].w;
            only &= x->ch[k].kind == 'p' || (x->ch[k].kind == 'n' && k == cl->sk[0]) || ends_with(w, "ly") || in_list(w, STILL);
        }
        int was = x->out->count;
        if (only) manner_face(x, cl, subj, ns, true);
        if (x->out->count > was) matched++;
    }

    /* "leans on the wall by the chest": that part of it */
    for (int i = x->clauseCmd0; i < x->out->count && made > 0; i++) {
        static const char *const BY[] = { "by", "near", "beside", "next_to", "above", "over", NULL };
        EmoteCmd *q = &x->out->cmds[i];
        /* ("plants a hand on the wall beside her head": there, with her between him and it) */
        bool hand = q->action == EA_PLACE && q->target.id == EMS_WALL;
        /* ("grips the bench's end near his shoulder": that end of it, by him) */
        /* ("sets a foot on the crate between her knees") */
        bool onProp = (q->action == EA_PLACE || q->action == EA_HOLD) && q->target.kind == ER_PROP && q->obj.kind == ER_NONE;
        if (onProp) {
            static const char *const LEGS[] = { "legs", "thighs", "knees", NULL };
            for (int k = cl->c0 + 1; k + 1 < cl->c1; k++) {
                const Chunk *by = &x->ch[k + 1];
                bool between = !strcmp(chunk_word(x, k), "between") && in_list(x->tok[by->head].w, LEGS);
                if (x->ch[k - 1].kind != 'n' || x->ch[k - 1].nk != NK_PROP || x->ch[k - 1].prop != q->target.id || x->ch[k].kind != 'w' ||
                    (!in_list(chunk_word(x, k), BY) && !between) || by->kind != 'n' || by->nk != NK_PART || by->actor < 0 || by->actor == q->actor)
                    continue;
                q->obj = ref_of(x, by, q->actor);
                break;
            }
            continue;
        }
        if ((q->action != EA_LEAN && q->action != EA_SLUMP && !hand) || q->target.kind != ER_SURFACE || q->obj.kind != ER_NONE) continue;
        for (int k = cl->c0 + 1; k + 1 < cl->c1; k++) {
            const Chunk *by = &x->ch[k + 1];
            if (x->ch[k - 1].kind != 'n' || x->ch[k - 1].nk != NK_SURFACE || x->ch[k].kind != 'w' || !in_list(chunk_word(x, k), BY) ||
                by->kind != 'n' || (by->nk != NK_PROP && by->nk != NK_SURFACE && !(hand && by->actor >= 0 && by->actor != q->actor)))
                continue;
            q->obj = ref_of(x, by, q->actor);
            break;
        }
    }

    /* "his hand finds hers", "covers his hand with hers": hand to hand */
    for (int k = cl->c0; k < cl->c1 && made > 0; k++) {
        static const char *const THEIRS[] = { "hers", "his", "theirs", "yours", "mine", NULL };
        static const char *const HANDS[] = { "hand", "hands", "fingers", "palm", NULL };
        if (x->ch[k].kind != 'n' || x->ch[k].nk != NK_ACTOR || !in_list(chunk_word(x, k), THEIRS)) continue;
        if (!clause_has_any(x, cl, HANDS)) break;
        for (int i = x->clauseCmd0; i < x->out->count; i++) {
            EmoteCmd *q = &x->out->cmds[i];
            if (touch_like(q->action) && q->target.kind == ER_ACTOR && q->target.id == x->ch[k].actor && q->target.part == EP_NONE)
                q->target.part = EP_HAND;
        }
        break;
    }
    /* "They lock eyes", "their eyes meet": each other's */
    if (ns == 2 && subj[0] != subj[1] && clause_has_any(x, cl, (const char *const[]){ "lock", "locks", "locked", NULL }))
        for (int i = x->clauseCmd0; i < x->out->count; i++) {
            EmoteCmd *q = &x->out->cmds[i];
            if (q->action != EA_LOOK || q->target.kind != ER_NONE) continue;
            q->target.kind = ER_ACTOR;
            q->target.id = q->actor == subj[0] ? subj[1] : subj[0];
        }

    /* "She offers him her hand. He takes it": it's her hand he takes */
    if (made == 1 && x->out->cmds[x->out->count - 1].action == EA_TREMBLE && ns == 1 && s0 >= 0 && s0 < EMOTE_MAX_ACTORS)
        for (int k = cl->c0; k + 1 < cl->c1; k++)   /* ("shakes it": not what's shaking) */
            if (x->ch[k].kind == 'w' && lem_has(&x->tok[x->ch[k].head].lem, "shake") && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_IT) {
                x->out->count--;
                made--;
                break;
            }
    if (made == 0 && negs == 0 && ns == 1 && s0 >= 0 && s0 < EMOTE_MAX_ACTORS) {
        static const char *const TAKES[] = { "take", "accept", "grasp", "clasp", "grab", "grip", "clutch", "seize", NULL };
        int by = -1;
        for (int i = x->out->count - 1; i >= 0 && i >= x->out->count - 6 && by < 0; i--) {
            const EmoteCmd *q = &x->out->cmds[i];
            if (q->action == EA_OFFER_HAND && q->actor != s0) by = q->actor;
            else if (q->actor == s0 && body_moves(q->action)) break;
        }
        for (int k = cl->c0; k + 1 < cl->c1 && by >= 0; k++) {
            bool shake = lem_has(&x->tok[x->ch[k].head].lem, "shake");
            if (x->ch[k].kind != 'w' || !(shake || lem_in(&x->tok[x->ch[k].head].lem, TAKES)) || x->ch[k + 1].kind != 'n' || x->ch[k + 1].nk != NK_IT) continue;
            EmoteCmd m;
            cmd_init(&m, s0, shake ? EA_HANDSHAKE : EA_HOLD, shake ? EM_ONCE : EM_HOLD);
            m.target.kind = ER_ACTOR;
            m.target.id = by;
            if (!shake) m.target.part = EP_HAND;
            boundary(x);
            emit(x, &m);
            made++;
            break;
        }
    }
    /* "She waves him over, and he comes": to her */
    if (made == 0 && negs == 0 && ns == 1 && s0 >= 0 && s0 < EMOTE_MAX_ACTORS) {
        static const char *const COMES[] = { "come", "obey", "comply", "approach", NULL };
        int by = -1;
        for (int i = x->out->count - 1; i >= 0 && by < 0; i--) {
            const EmoteCmd *q = &x->out->cmds[i];
            if (q->actor == s0 && body_moves(q->action)) break;   /* (went somewhere since) */
            if (q->action == EA_BECKON && q->target.kind == ER_ACTOR && q->target.id == s0) by = q->actor;
        }
        for (int k = cl->c0; k < cl->c1 && by >= 0; k++) {
            if (x->ch[k].kind != 'w' || !lem_in(&x->tok[x->ch[k].head].lem, COMES)) continue;
            EmoteCmd m;
            cmd_init(&m, s0, EA_MOVE, EM_HOLD);
            m.rel = EREL_TO;
            m.target.kind = ER_ACTOR;
            m.target.id = by;
            boundary(x);
            emit(x, &m);
            made++;
            break;
        }
    }
    EmoteClauseStatus st = ECS_UNKNOWN;
    if (made > 0 || matched > 0 || (cu.pause && nm == 0)) st = ECS_MATCHED;
    else if (negs > 0) st = ECS_NEGATED;
    else {
        for (int k = cl->c0; k < cl->c1; k++)
            if (x->ch[k].kind == 'w' && set_has_lem(&g_speech, &x->tok[x->ch[k].head].lem)) st = ECS_SPEECH;
        /* ("she whispers nervously": the face she says it with) */
        if (st == ECS_SPEECH && ns > 0 && !cu.nneg && !cl->unreal) manner_face(x, cl, subj, ns, false);
        /* "I step closer as she tells me, taking her hand": the one taking is still me */
        if (st == ECS_SPEECH && cl->sw >= 0 && nkept > 0) {
            const char *w = x->tok[x->ch[cl->sw].head].w;
            if (!strcmp(w, "as") || !strcmp(w, "while") || !strcmp(w, "when") || !strcmp(w, "because")) {
                x->nsubj = nkept;
                memcpy(x->subj, keptSubj, sizeof keptSubj);
                /* and what comes after it ("...as he says and straddle her knees") is still mine */
                cl->nsubj = nkept;
                memcpy(cl->subj, keptSubj, sizeof keptSubj);
            }
        }
        /* "his gaze flicks to the crate, the sack, the bench": each in turn */
        if (st == ECS_UNKNOWN && ci > 0 && !cl->how && x->out->count > 0) {
            const Chunk *one = NULL;
            bool only = true;
            for (int k = cl->c0; k < cl->c1 && only; k++) {
                const Chunk *c = &x->ch[k];
                if (c->kind == 'p' || (c->kind == 'w' && (!strcmp(x->tok[c->head].w, "and") || !strcmp(x->tok[c->head].w, "then")))) continue;
                only = c->kind == 'n' && !one && (c->nk == NK_PROP || c->nk == NK_SURFACE);
                one = c;
            }
            const EmoteCmd *l = &x->out->cmds[x->out->count - 1];
            if (only && one && l->action == EA_LOOK && l->mode != EM_STOP && !l->implied && (l->target.kind == ER_PROP || l->target.kind == ER_SURFACE) &&
                l->clause >= x->out->clauseCount - 2) {
                EmoteCmd c = *l;
                c.target = ref_of(x, one, c.actor);
                if (c.target.kind != ER_NONE) {
                    boundary(x);
                    emit(x, &c);
                    st = ECS_MATCHED;
                }
            }
        }
        /* "her voice drops", "his tone is dry", "a low sound escapes her" */
        for (int k = cl->c0; k < cl->c1 && st == ECS_UNKNOWN; k++)
            if (x->ch[k].kind != 'p' && set_has_lem(&g_voice, &x->tok[x->ch[k].head].lem)) st = ECS_SPEECH;
        /* "she stays on the bench a moment longer", "he holds there", "doesn't move": a beat */
        int v = cl->c0;
        while (v < cl->c1 && x->ch[v].kind != 'w') v++;
        bool still = v < cl->c1 && set_has_lem(&g_stay, &x->tok[x->ch[v].head].lem);
        for (int k = cl->c0; k < cl->c1 && cu.nneg > 0 && !still; k++)
            still = x->ch[k].kind == 'w' && set_has_lem(&g_stillNeg, &x->tok[x->ch[k].head].lem);
        if (st == ECS_UNKNOWN && still) {
            st = ECS_MATCHED;
            boundary(x);
            x->pending += 0.6f;
        }
        /* "his lips are red", "you're close enough", "he's utterly still": how someone is, not
         * something they do (stillness is a beat) */
        int be = -1;
        for (int i = t0; i < t1 && be < 0 && st == ECS_UNKNOWN; i++)
            if (!x->tok[i].punct && (in_list(x->tok[i].w, BE) || x->tok[i].be)) be = i;
        if (be >= 0) {
            int j = be + 1;
            while (j < t1 && !x->tok[j].punct && (ends_with(x->tok[j].w, "ly") || in_list(x->tok[j].w, DEGREE))) j++;
            const char *w = j < t1 && !x->tok[j].punct ? x->tok[j].w : "";
            if (!ends_with(w, "ing")) {
                st = ECS_MATCHED;
                if (in_list(w, STILL_WORDS)) {
                    boundary(x);
                    x->pending += 0.6f;
                }
            }
        }
        /* "Her eyes," left hanging, "his beard faintly damp", "violet eyes unreadable", "old
         * parchment": no verb, so no one does anything (a body part is described) */
        if (st == ECS_UNKNOWN && cl->how != 'a') {
            bool verbless = true;
            for (int k = cl->c0; k < cl->c1 && verbless; k++) {
                const Chunk *c = &x->ch[k];
                if (c->kind != 'w') continue;
                const Tok *t = &x->tok[c->head];
                if (is_func(t->w) || in_list(t->w, DEGREE) || (ends_with(t->w, "ly") && strlen(t->w) > 4)) continue;
                /* the pattern words are adjectives too ("damp", "hot"), so it takes a verb's ending */
                bool irregular = false;
                for (int i = 0; LEX_IRREGULAR[i][0] && !irregular; i++) irregular = !strcmp(t->w, LEX_IRREGULAR[i][0]);
                /* "lips sealed", "her breath ragged", "teeth bared": said of a body part, an -ed
                 * word is how it is (the prose is in the present tense) */
                bool participle = cl->how == 'p' && !irregular && ends_with(t->w, "ed");
                if (!participle && (irregular || ends_with(t->w, "s") || ends_with(t->w, "ed") || ends_with(t->w, "ing"))) verbless = false;
            }
            if (verbless) st = cl->how == 'p' ? ECS_MATCHED : ECS_NO_ACTOR;
        }
    }
    /* "Ysolde, from across the room, gives a chuckle", "then Ysolde": only someone named, who
     * does what the next clause says (or nothing) */
    if (st == ECS_UNKNOWN && cl->how == 'a') {
        bool named = true;
        for (int k = cl->c0; k < cl->c1 && named; k++) {
            const Chunk *c = &x->ch[k];
            if (c->kind == 'p') continue;
            if (c->kind == 'n' && c->nk == NK_ACTOR) continue;
            named = c->kind == 'w' && (!strcmp(x->tok[c->head].w, "then") || !strcmp(x->tok[c->head].w, "and") ||
                                       !strcmp(x->tok[c->head].w, "or") || !strcmp(x->tok[c->head].w, "too"));
        }
        if (named) st = ECS_MATCHED;
    }
    /* "remembers | hugging him", "says | that he sat": all there is to it is the clause under it */
    if (st == ECS_UNKNOWN && cl->governs) st = ECS_MATCHED;
    /* "he doesn't resist", "I don't rush it": whatever it is, it isn't happening */
    if (st == ECS_UNKNOWN && negated(&cu, t0, t1)) st = ECS_NEGATED;
    if (x->clauseIdx >= 0) {
        x->out->clauses[x->clauseIdx].status = st;
        x->out->clauses[x->clauseIdx].pattern = firstPat >= 0 ? firstPat : -1;
    }

    /* remember who came up */
    for (int s = ns - 1; s >= 0; s--) push_recent(x, subj[s]);
    for (int k = cl->c0; k < cl->c1; k++)   /* ("distracted by Mira's smile") */
        if (x->ch[k].nk == NK_ACTNOUN && k > cl->c0 && x->ch[k - 1].kind == 'w' && !strcmp(x->tok[x->ch[k - 1].head].w, "by"))
            names_come_up(x, k, k + 1, s0);
    /* someone else doing something now ("Brann stands at his head, ... one hand in his hair"):
     * whose hands came up last is no longer the question */
    if (ns > 0 && subj[0] >= 0 && x->handOwner >= 0 && subj[0] != x->handOwner) x->handOwner = -1;
    for (int k = cl->c0; k < cl->c1; k++) {
        const Chunk *c = &x->ch[k];
        if (!c->noun) continue;
        if ((c->nk == NK_ACTOR || c->nk == NK_PART) && c->actor >= 0 && c->actor != s0) push_recent(x, c->actor);
        if (c->nk == NK_OTHER && c->kind == 'n' && !pronoun(x->tok[c->head].w) && ends_with(x->tok[c->head].w, "s") &&
            !ends_with(x->tok[c->head].w, "ss") && !ends_with(x->tok[c->head].w, "us"))
            x->thingsClause = x->clauseNo;
        if (c->nk == NK_ACTOR || c->nk == NK_GROUP) x->thingsClause = -9;
        /* ("takes one of his hands from the table and presses it to her cheek": the hand) */
        bool from = k > cl->c0 && x->ch[k - 1].kind == 'w' && !strcmp(x->tok[x->ch[k - 1].head].w, "from") &&
                    x->lastPartActor >= 0 && x->lastPartActor != s0 && x->partClause == x->clauseNo &&
                    (x->lastPart == EP_HAND || x->lastPart == EP_FINGER || x->lastPart == EP_FIST);
        if ((c->nk == NK_PROP) && c->prop >= 0) {
            x->lastProp = c->prop;
            x->lastSurface = EMS_NONE;
            x->lastPropBy = s0;
            x->lastPropSaid = x->nsaid;
            if (!from) x->lastPartActor = -1;
        }
        if (c->nk == NK_SURFACE && c->kind == 'n' && c->surface != EMS_FLOOR && c->surface != EMS_NONE && !pronoun(x->tok[c->head].w)) {
            x->lastSurface = c->surface;
            x->lastPropBy = s0;
            x->lastPropSaid = x->nsaid;
            if (!from) x->lastPartActor = -1;
        }
        if (c->nk == NK_PART && (c->part == EP_HAND || c->part == EP_FIST || c->part == EP_FINGER)) {
            /* "braces one hand beside your head, the other...": a hand no one owns is the subject's */
            if (c->actor >= 0) x->handOwner = c->actor;
            else if (s0 >= 0) x->handOwner = s0;
        }
        if (c->nk == NK_PART && c->actor >= 0 && c->actor == s0 && (c->plural || c->part == EP_EYES) && c->part != EP_BODY) {
            x->ownPartActor = c->actor;
            x->ownPart = c->part;
            x->ownPartSide = ES_BOTH;
            x->ownPartClause = x->clauseNo;
        }
        if ((c->nk == NK_ACTOR && c->plural) || c->nk == NK_GROUP) x->ownPartActor = x->lastPartActor = -1;
        /* someone else's part, or one of theirs that others get their hands on ("his chest is cold,
         * and I start rubbing it") */
        bool touchable = c->part == EP_GROIN || c->part == EP_REAR || c->part == EP_CHEST;
        if (c->nk == NK_PART && c->actor >= 0 && (c->actor != s0 || touchable) && c->part != EP_BODY && !from) {
            x->partClause = x->clauseNo;
            x->lastPartActor = c->actor;
            x->lastPart = c->part;
            x->lastPartSide = c->side ? c->side : (c->plural && pairable(c->part)) ? ES_BOTH : ES_ANY;
        }
    }
    if (vk >= 0) x->ch[vk] = vsaved;
    if (bk >= 0) {
        x->ch[bk] = bchSaved;
        x->tok[bchSaved.head] = btSaved;
    }
}

/* set to print every sentence's chunks to stderr (the test's --chunks) */
bool emote_debug_chunks = false;

static void dump_chunks(Ctx *x, int c0, int c1)
{
    static const char *const nk[] = { "-", "actor", "part", "prop", "surface", "actnoun", "it", "dir", "group", "other" };
    for (int k = c0; k < c1; k++) {
        const Chunk *c = &x->ch[k];
        fprintf(stderr, "  %c [", c->kind);
        for (int t = c->t0; t < c->t1; t++) fprintf(stderr, "%s%s", t > c->t0 ? " " : "", x->tok[t].w);
        fprintf(stderr, "]");
        if (c->noun) fprintf(stderr, " %s actor=%d part=%d prop=%d pg=%d", nk[c->nk], c->actor, c->part, c->prop, c->pg ? c->pg : c->ownerPg);
        fputc('\n', stderr);
    }
}

static bool quote_mark(const char *t, int i, int e)
{
    const unsigned char *u = (const unsigned char *)t;
    if (u[i] == '"') return true;
    return i + 2 < e && u[i] == 0xE2 && u[i + 1] == 0x80 && (u[i + 2] == 0x9C || u[i + 2] == 0x9D);
}

/* Does text[ps, pe) of the sentence just read name actor a, one of their parts, or a pronoun
 * that fits them? */
static bool mentioned(const Ctx *x, int ps, int pe, int a)
{
    for (int k = 0; k < x->nch; k++) {
        const Chunk *c = &x->ch[k];
        int s = x->tok[c->t0].start;
        if (s >= ps && s < pe && c->noun && (c->nk == NK_ACTOR || c->nk == NK_PART) && c->actor == a) return true;
    }
    for (int i = 0; i < x->ntok; i++) {
        const Tok *t = &x->tok[i];
        const Pron *p = t->start >= ps && t->start < pe ? pronoun(t->w) : NULL;
        if (p && pron_fits(x, a, p->pg)) return true;
    }
    return false;
}

/* One piece of a sentence's description, text[ps, pe) (no quotes in it), as something to tell:
 * with the groups its own clauses made, or on its own before what comes next. */
static void add_narration(Ctx *x, int ps, int pe, int sentEnd, int clause0, int cmd0)
{
    EmoteScript *o = x->out;
    const char *t = x->text;
    if (o->narrCount >= EMOTE_MAX_NARR) return;
    while (ps < pe && (isspace((unsigned char)t[ps]) || strchr(",;:-", t[ps]) || quote_mark(t, ps, pe)))
        ps += quote_mark(t, ps, pe) && t[ps] != '"' ? 3 : 1;
    while (pe > ps && (isspace((unsigned char)t[pe - 1]) || t[pe - 1] == '"')) pe--;
    while (pe - ps >= 3 && quote_mark(t, pe - 3, pe) && t[pe - 3] != '"') pe -= 3;
    /* a speech tag in front ("he says, leaning against the wall"): the words have told that */
    for (;;) {
        const EmoteClause *first = NULL, *next = NULL;
        for (int k = clause0; k < o->clauseCount; k++) {
            const EmoteClause *cl = &o->clauses[k];
            if (cl->said || cl->start < ps || cl->start >= pe) continue;
            if (!first || cl->start < first->start) { next = first; first = cl; }
            else if (!next || cl->start < next->start) next = cl;
        }
        if (!first || !next || first->status != ECS_SPEECH || first->start + first->len > next->start) break;
        ps = next->start;
    }
    int letters = 0;
    for (int i = ps; i < pe; i++) letters += isalnum((unsigned char)t[i]) ? 1 : 0;
    if (letters == 0) return;

    bool tagsOnly = true, anyClause = false;
    for (int k = clause0; k < o->clauseCount; k++) {
        const EmoteClause *cl = &o->clauses[k];
        if (cl->said || cl->start < ps || cl->start >= pe) continue;
        anyClause = true;
        if (cl->status != ECS_SPEECH) tagsOnly = false;
    }
    int gmin = EMOTE_MAX_CLAUSES, gmax = -1, cmds = 0, after = EMOTE_MAX_CLAUSES;
    for (int i = cmd0; i < o->count; i++) {
        int ci = o->cmds[i].clause;
        if (ci < 0 || ci >= o->clauseCount) continue;
        int cs = o->clauses[ci].start;
        if (cs >= ps && cs < pe) {
            cmds++;
            if (o->cmds[i].group < gmin) gmin = o->cmds[i].group;
            if (o->cmds[i].group > gmax) gmax = o->cmds[i].group;
        } else if (cs >= pe && cs < sentEnd && o->cmds[i].group < after) {
            after = o->cmds[i].group;
        }
    }
    /* nothing but a speech tag ("she says."): the words tell it already */
    if (tagsOnly && anyClause && cmds == 0 && letters <= 20) return;
    for (int k = clause0; k < o->clauseCount; k++)   /* words said after it, in this sentence */
        if (o->clauses[k].said && o->clauses[k].start >= pe && o->clauses[k].start < sentEnd && o->clauses[k].group < after)
            after = o->clauses[k].group;

    EmoteNarration *nr = &o->narr[o->narrCount++];
    nr->start = ps;
    nr->len = pe - ps;
    nr->with = gmax >= 0;
    nr->group = nr->with ? gmin : after < EMOTE_MAX_CLAUSES ? after : x->group;
    nr->lastGroup = nr->with ? gmax : nr->group;
    /* who it shows: everyone acting in it is one person (the implied commands count only when
     * there's nothing else) */
    nr->actor = -1;
    for (int pass = 0; pass < 2 && nr->actor < 0; pass++) {
        int who = -1;
        bool one = true;
        for (int i = cmd0; i < o->count; i++) {
            int ci = o->cmds[i].clause;
            if (ci < 0 || ci >= o->clauseCount || o->clauses[ci].start < ps || o->clauses[ci].start >= pe) continue;
            if (o->cmds[i].implied != (pass == 1)) continue;
            if (who < 0) who = o->cmds[i].actor;
            else if (o->cmds[i].actor != who) one = false;
        }
        if (one) nr->actor = who;
    }
    /* no one acting in it: whoever it's about, if it names them or says "he" or "her" for them
     * ("His voice drops, rough at the edges"; not "the only sound is a torch's crackle") */
    if (nr->actor < 0 && cmds == 0) {
        int who = -1;
        bool one = true;
        for (int k = clause0; k < o->clauseCount; k++) {
            const EmoteClause *cl = &o->clauses[k];
            if (cl->said || cl->start < ps || cl->start >= pe || cl->actor < 0 || cl->status == ECS_NO_ACTOR) continue;
            if (who < 0) who = cl->actor;
            else if (cl->actor != who) one = false;
        }
        if (one && who >= 0 && !x->cast->actors[who].player && mentioned(x, ps, pe, who)) nr->actor = who;
    }
}

/* The sentence just read (chunks c0..c1, c1 its full stop if there is one), as something to
 * tell: in pieces, cut where it quotes someone ("She stands, \"I'm done,\" and walks off": the
 * standing is told, then said, then the walking off is told). */
static void record_narration(Ctx *x, int c0, int c1, int clause0, int cmd0)
{
    EmoteScript *o = x->out;
    if (c1 <= c0) return;
    int start = x->tok[x->ch[c0].t0].start;
    const Chunk *last = &x->ch[c1 < x->nch ? c1 : c1 - 1];
    int end = x->tok[last->t1 - 1].end;
    if (end <= start) return;
    int ps = start;
    for (int k = clause0; k < o->clauseCount; k++) {
        const EmoteClause *cl = &o->clauses[k];
        if (!cl->said || cl->start < ps || cl->start >= end) continue;
        add_narration(x, ps, cl->start, end, clause0, cmd0);
        ps = cl->start + cl->len;
    }
    add_narration(x, ps, end, end, clause0, cmd0);
}

/* ------------------------------------------------------------------ what isn't happening */

static bool lem_in(const Lemmas *l, const char *const *list)
{
    for (int i = 0; list[i]; i++)
        if (lem_has(l, list[i])) return true;
    return false;
}

static const char *const MODALS[] = { "could", "would", "might", "may", "should", "shall", "will", "can", NULL };
/* "wants to hug him", "means to leave": wanted, not done */
static const char *const INTENT_VERBS[] = {
    "want", "wish", "long", "mean", "intend", "plan", "hope", "yearn", "need", "desire", "crave", "itch", "ache",
    "aim", "dream", "threaten", "promise", "offer", "refuse", NULL
};
/* "tells William to sit", "motions for him to come closer": the one asked hasn't done it */
static const char *const REQUEST_VERBS[] = {
    "tell", "ask", "order", "command", "beg", "urge", "invite", "want", "need", "expect", "dare", "beckon", "motion",
    "gesture", "signal", "wave", "nod", "warn", "instruct", "encourage", "challenge", "bid", "implore", "plead",
    "remind", "advise", "beseech", "entreat",
    "wait", "allow", "let", "permit", "forbid", NULL
};
/* "checks if the door is locked": the if is "whether", the checking happens */
static const char *const WHETHER_VERBS[] = {
    "check", "see", "wonder", "ask", "know", "test", "decide", "notice", "judge", "gauge", "learn", "find", "guess",
    "care", "watch", "look", "listen", "feel", "glance", "study", "search", "doubt", NULL
};

/* "can't stop | smiling", "never stops | pacing": is token t a stop that isn't one? */
static bool keeps_on(const Ctx *x, int t)
{
    static const char *const STOPS[] = { "stop", "cease", "quit", NULL };
    if (t < 1 || t + 1 >= x->ntok || !lem_in(&x->tok[t].lem, STOPS) || x->tok[t].punct || !ends_with(x->tok[t + 1].w, "ing")) return false;
    for (int j = t - 1; j >= 0 && j >= t - 2 && !x->tok[j].punct; j--)
        if (x->tok[j].neg || !strcmp(x->tok[j].w, "not") || !strcmp(x->tok[j].w, "never")) return true;
    return false;
}

/* a modal, "wants to <verb>", "is going to / about to <verb>" in tokens [t0, t1) */
static bool unreal_words(Ctx *x, int t0, int t1)
{
    static const char *const notModal[] = { "the", "her", "his", "my", "your", "their", "its", "a", "own", "free",
                                            "'s", "of", "with", "against", "good", NULL };
    static const char *const poised[] = { "going", "about", "ready", "set", "poised", "eager", "desperate", "tempted",
                                          "dying", NULL };
    /* "seems caught between hiding behind his hood and running for the door", "torn between
     * laughing and crying": neither, yet (and the "and fleeing" after it neither) */
    static const char *const TORN[] = { "caught", "torn", "split", "stuck", "hovering", "wavering", "trapped", NULL };
    for (int i = t0; i < t1; i++)
        if (i + 2 < x->ntok && in_list(x->tok[i].w, TORN) && !strcmp(x->tok[i + 1].w, "between") && ends_with(x->tok[i + 2].w, "ing"))
            return true;
    if (t0 > 0 && t0 < t1 && ends_with(x->tok[t0].w, "ing") && !strcmp(x->tok[t0 - 1].w, "and"))
        for (int j = t0 - 2; j >= 1 && j >= t0 - 14 && x->tok[j].punct != '.' && x->tok[j].punct != '!' && x->tok[j].punct != '?'; j--)
            if (!strcmp(x->tok[j].w, "between") && in_list(x->tok[j - 1].w, TORN) && ends_with(x->tok[j + 1].w, "ing")) return true;
    for (int i = t0; i < t1; i++) {
        const Tok *t = &x->tok[i];
        if (t->punct) continue;
        /* ("can't help laughing": laughs) */
        bool could = t->modal || in_list(t->w, MODALS);
        if (keeps_on(x, i + 1) || keeps_on(x, i + 2)) continue;
        if (t->neg && (!strcmp(t->w, "wo") || !strcmp(t->w, "won"))) return true;   /* won't */
        if (could && ((i + 1 < t1 && !strcmp(x->tok[i + 1].w, "help")) ||
                      (i + 2 < t1 && !strcmp(x->tok[i + 1].w, "not") && !strcmp(x->tok[i + 2].w, "help"))))
            continue;
        if (t->modal) return true;
        if (in_list(t->w, MODALS) && !t->entEnd && !(i > t0 && in_list(x->tok[i - 1].w, notModal))) return true;
        /* ("on the verge of crying") */
        static const char *const VERGE[] = { "verge", "brink", "point", "edge", "cusp", NULL };
        if (i + 2 < t1 && in_list(t->w, VERGE) && !strcmp(x->tok[i + 1].w, "of") && ends_with(x->tok[i + 2].w, "ing")) return true;
        const Tok *v = i + 2 < t1 ? &x->tok[i + 2] : NULL;
        if (v && !strcmp(x->tok[i + 1].w, "to") && !v->punct && !v->entEnd && !is_func(v->w) && !in_list(v->w, DETS) &&
            is_verbish(v)) {
            if (lem_in(&t->lem, INTENT_VERBS)) return true;
            bool be = i > t0 && (in_list(x->tok[i - 1].w, BE) || x->tok[i - 1].be || !strcmp(x->tok[i - 1].w, "been"));
            if (be && in_list(t->w, poised)) return true;
        }
    }
    return false;
}

static bool cond_word(Ctx *x, int k, int c0)
{
    const Chunk *c = &x->ch[k];
    if (c->kind != 'w') return false;
    const char *w = x->tok[c->head].w;
    if (strcmp(w, "if") && strcmp(w, "unless")) return false;
    /* "as if nothing happened", "like if": how, not when (that's the aside path) */
    if (k > c0 && x->ch[k - 1].kind == 'w' && (!strcmp(x->tok[x->ch[k - 1].head].w, "as") ||
                                               !strcmp(x->tok[x->ch[k - 1].head].w, "like")))
        return false;
    /* "If anything, she leans closer", "if so", "if not": an aside, and what follows happens */
    if (!strcmp(w, "if") && k + 2 < x->nch && x->ch[k + 2].kind == 'p') {
        const char *n = x->tok[x->ch[k + 1].head].w;
        if (!strcmp(n, "anything") || !strcmp(n, "so") || !strcmp(n, "anyway")) return false;
    }
    return true;
}

/* "motions for William to sit", "tells him to leave": k is the "to" */
static bool request_to(Ctx *x, int k, int start, int c1)
{
    int w = k > start && x->ch[k - 1].kind == 'w' && !strcmp(x->tok[x->ch[k - 1].head].w, "not") ? k - 2 : k - 1;   /* ("tells him not to") */
    if (w - 1 < start || k + 1 >= c1) return false;
    const Chunk *to = &x->ch[k], *who = &x->ch[w], *v = &x->ch[w - 1], *next = &x->ch[k + 1];
    if (to->kind != 'w' || strcmp(x->tok[to->head].w, "to")) return false;
    if (!actorish(who)) return false;
    if (next->kind != 'w' || !is_verbish(&x->tok[next->head])) return false;
    if (v->kind != 'w') return false;
    const Tok *vt = &x->tok[v->head];
    return !strcmp(vt->w, "for") || lem_in(&vt->lem, REQUEST_VERBS);
}

/* "bids you kneel": a request without the "to"; k is the verb asked for */
static bool request_bare(Ctx *x, int k, int start, int c1)
{
    if (k - 2 < start || k >= c1) return false;
    const Chunk *v = &x->ch[k - 2], *who = &x->ch[k - 1], *asked = &x->ch[k];
    if (v->kind != 'w' || who->kind != 'n' || who->nk != NK_ACTOR || who->pc == PC_POSS) return false;
    if (asked->kind != 'w' || !is_verbish(&x->tok[asked->head]) || is_func(x->tok[asked->head].w)) return false;
    return lem_has(&x->tok[v->head].lem, "bid");
}

static bool only_leads(Ctx *x, int a, int b)
{
    for (int k = a; k < b; k++)
        if (!skip_lead(x, &x->ch[k])) return false;
    return true;
}

/* "from one to the other", k at the "to" (or at the "and" of "between one and the other"). 1: eyes
 * go there, so it's a look at the one and then a look at the other, and k starts the second. 2:
 * anything else, where only the place it ends up matters: the first is put out of the way
 * ("walks from the bench to the door"). 0: neither. */
static int from_to(Ctx *x, int k, int start, int c1)
{
    static const char *const EYES[] = { "look", "glance", "gaze", "stare", "peer", NULL };
    if (k - 3 < start || k + 1 >= c1 || x->ch[k + 1].kind != 'n' || x->ch[k - 1].kind != 'n') return 0;
    bool between = word_at(x, k - 2, c1, "between") && word_at(x, k, c1, "and");
    if (!between && !(word_at(x, k - 2, c1, "from") && word_at(x, k, c1, "to"))) return 0;
    Chunk *one = &x->ch[k - 1];
    bool eyes = x->ch[k - 3].kind == 'w' && lem_in(&x->tok[x->ch[k - 3].head].lem, EYES) && x->ch[k - 3].nk != NK_NONE;
    eyes |= x->ch[k - 3].kind == 'w' && x->ch[start].kind == 'n' && x->ch[start].nk == NK_PART && x->ch[start].part == EP_EYES;
    if (eyes) {
        for (int j = k - 2; j <= k; j += 2) {
            Tok *t = &x->tok[x->ch[j].head];
            strcpy(t->w, "to");
            lemmas("to", &t->lem);
        }
        return 1;
    }
    if (between || (one->nk != NK_PROP && one->nk != NK_SURFACE)) return 0;
    Tok *f = &x->tok[x->ch[k - 2].head], *o = &x->tok[one->head];
    strcpy(f->w, "now");
    strcpy(o->w, "now");
    lemmas("now", &f->lem);
    lemmas("now", &o->lem);
    o->entEnd = 0;
    one->kind = 'w';
    one->noun = false;
    one->nk = NK_NONE;
    one->prop = -1;
    one->t0 = one->head;
    return 2;
}

/* a clause that is only where the next one happens, put first: "On one," (of the things just
 * named), "On the crate,", "Atop the barrel,": that thing (a prop), else -1 */
static int fronted_place(Ctx *x, const Clause *cl)
{
    static const char *const ON[] = { "on", "upon", "atop", "onto", NULL };
    if (cl->how || cl->c1 - cl->c0 != 2) return -1;
    const Chunk *p = &x->ch[cl->c0], *o = &x->ch[cl->c0 + 1];
    if (p->kind != 'w' || !in_list(x->tok[p->head].w, ON)) return -1;
    if (o->kind == 'n' && o->nk == NK_PROP) return o->prop;
    const char *w = x->tok[o->t0].w;
    if (o->t1 - o->t0 != 1 || (strcmp(w, "one") && strcmp(w, "another"))) return -1;
    for (int k = cl->c0 - 1; k >= 0; k--)   /* "Two barrels stand by the wall. On one, ..." */
        if (x->ch[k].kind == 'n' && x->ch[k].nk == NK_PROP && x->ch[k].prop >= 0) return x->ch[k].prop;
    return x->lastProp;
}

/* ------------------------------------------------------------------ the tree of clauses */

static const char *chunk_word(const Ctx *x, int k) { return x->tok[x->ch[k].head].w; }
static bool word_at(const Ctx *x, int k, int c1, const char *w)
{
    return k >= 0 && k < c1 && x->ch[k].kind == 'w' && !strcmp(chunk_word(x, k), w);
}

static bool irregular(const char *w)
{
    for (int i = 0; LEX_IRREGULAR[i][0]; i++)
        if (!strcmp(w, LEX_IRREGULAR[i][0])) return true;
    return false;
}

/* the verb chunk k is, if it's one: by its ending, and what comes right before it */
static SynForm verb_at(const Ctx *x, int k, int c0)
{
    static const char *const AUX[] = { "is", "are", "was", "were", "am", "has", "have", "had", "does", "do", "did", NULL };
    static const char *const NOT_ING[] = { "something", "nothing", "anything", "everything", "during", "morning", "evening",
                                           "ceiling", "willing", "unwilling", "wedding", "clothing", "according", "ring", "king",
                                           "wing", "string", "spring", NULL };
    const Chunk *c = &x->ch[k];
    if (c->kind != 'w') return SV_NONE;
    const Tok *t = &x->tok[c->head];
    if (in_list(t->w, AUX) || in_list(t->w, MODALS)) return SV_FINITE;
    if (t->neg && (!strcmp(t->w, "wo") || !strcmp(t->w, "ca") || !strcmp(t->w, "sha"))) return SV_FINITE;   /* won't, can't */
    /* ("he left": not the side) */
    if (!strcmp(t->w, "left") && k > c0 && x->ch[k - 1].kind == 'n' && x->ch[k - 1].nk == NK_ACTOR) return SV_FINITE;
    /* (a thing's name is one, but for right after who does it: "her hand cups his jaw") */
    if (is_func(t->w) || is_det(t->w) || (t->entEnd && !(k > c0 && x->ch[k - 1].kind == 'n'))) return SV_NONE;
    size_t L = strlen(t->w);
    if (L > 4 && ends_with(t->w, "ing")) {
        /* ("a slow, evaluating stare": what the stare's like) */
        bool of = k + 1 < x->nch && x->ch[k + 1].kind == 'w' && x->ch[k + 1].nk == NK_ACTNOUN && !ends_with(x->tok[x->ch[k + 1].head].w, "s");
        return of || in_list(t->w, NOT_ING) ? SV_NONE : SV_ING;
    }
    static const char *const LY[] = { "reply", "apply", "rally", "bully", "rely", "imply", "supply", "fly", NULL };
    if (ends_with(t->w, "ly") && !in_list(t->w, LY)) return SV_NONE;
    if (irregular(t->w)) return SV_FINITE;
    bool verb = is_verbish(t);
    if (L > 3 && ends_with(t->w, "ed")) return SV_FINITE;
    if (L > 2 && ends_with(t->w, "s") && !ends_with(t->w, "ss")) {
        /* ("the man arrives": a word we don't know, right where the verb goes) */
        int p = k - 1;
        while (p >= c0 && x->ch[p].kind == 'w' && ends_with(chunk_word(x, p), "ly")) p--;
        return verb || (p >= c0 && x->ch[p].kind == 'n') ? SV_FINITE : SV_NONE;
    }
    return verb ? SV_BASE : SV_NONE;
}

/* The verb a clause under it could hang from: the nearest before chunk k, over a person, an adverb
 * or a little word in between ("tells William |", "thinks of |", "keeps him from |"). *obj: the
 * person, or -1. */
static const LexFrame *governor(const Ctx *x, int k, int start, int takes, int *obj)
{
    *obj = -1;
    for (int j = k - 1; j >= start && j >= k - 5; j--) {
        const Chunk *c = &x->ch[j];
        if (c->kind == 'n') {
            if (*obj >= 0 || c->nk != NK_ACTOR) return NULL;
            *obj = j;
            continue;
        }
        if (c->kind != 'w') return NULL;
        const Tok *t = &x->tok[c->head];
        for (int f = 0; LEX_FRAMES[f].verb; f++)
            if ((LEX_FRAMES[f].takes & takes) && lem_has(&t->lem, LEX_FRAMES[f].verb)) return &LEX_FRAMES[f];
        static const char *const OVER[] = { "of", "about", "for", "from", "back", "to", NULL };
        if (!in_list(t->w, OVER) && !ends_with(t->w, "ly") && !skip_lead(x, c)) return NULL;
    }
    return NULL;
}

typedef struct Cut {     /* what's known of the next piece before it's cut */
    SynSeg seg;
    bool seq, described, does;
    int sw, about, gap, on, said;
} Cut;

static void cut_reset(Cut *q)
{
    memset(q, 0, sizeof *q);
    q->sw = q->about = q->gap = q->on = q->said = -1;
}

/* does chunks [a, b) say it isn't so, and nothing else? "Not once | does she look" */
static bool only_denies(const Ctx *x, int a, int b)
{
    static const char *const DENY[] = { "not", "never", "nor", "neither", "no_longer", NULL };
    bool deny = false;
    for (int k = a; k < b; k++) {
        if (x->ch[k].kind != 'w') return false;
        deny |= in_list(chunk_word(x, k), DENY) && !not_only(x, x->ch[k].t0);
    }
    return deny;
}

/* is there another verb from k on, before a comma or an "and"? */
static bool verb_after(Ctx *x, int k, int c0, int c1)
{
    char sk = 0;
    for (; k < c1 && x->ch[k].kind != 'p' && !splitter(x, k, c0, c1, &sk); k++)
        if (verb_at(x, k, k) == SV_FINITE && !(k > c0 && in_list(chunk_word(x, k - 1), BE))) return true;
    return false;
}

static bool holds_verb(const Ctx *x, const Clause *cl)
{
    for (int k = cl->c0; k < cl->c1; k++)
        if (verb_at(x, k, cl->c0) != SV_NONE) return true;
    return false;
}

/* Is what follows "when" something that happens (rather than how things are at the time)? */
static bool when_done(Ctx *x, int k, int c1)
{
    for (; k < c1 && x->ch[k].kind != 'p'; k++) {
        const Chunk *c = &x->ch[k];
        if (x->tok[c->t1 - 1].be) return false;
        if (c->kind != 'w') continue;
        const char *w = chunk_word(x, k);
        if (in_list(w, BE) || !strcmp(w, "had") || !strcmp(w, "has") || !strcmp(w, "have") || ends_with(w, "ing")) return false;
        if (verb_at(x, k, k) == SV_FINITE) return true;
    }
    return false;
}

/* The sentence in pieces with a verb each at most, and how each one starts. A piece ends at a comma,
 * at "and", "while", "before"..., and where a clause inside it opens or closes. */
static int cut_sentence(Ctx *x, int c0, int c1, Clause *cls, SynSeg *seg)
{
    bool question = c1 < x->nch && x->ch[c1].kind == 'p' && x->tok[x->ch[c1].head].punct == '?';
    int n = 0, start = c0;
    Cut q;
    cut_reset(&q);
    bool verb = false;     /* the piece has had its verb */
    bool aux = false;      /* ... which is still to come after "is", "had", "could" */
    bool sooner = false;   /* "No sooner has he sat down": what comes of it is still to come */
#define PIECE(b)                                                                                   \
    do {                                                                                           \
        if ((b) > start && n < MAX_CLAUSE_PER_SENT) {                                              \
            memset(&cls[n], 0, sizeof cls[n]);                                                     \
            cls[n].c0 = start;                                                                     \
            cls[n].c1 = (b);                                                                       \
            cls[n].seq = q.seq;                                                                    \
            cls[n].sw = q.sw;                                                                      \
            cls[n].described = q.described;                                                        \
            cls[n].about = q.about;                                                                \
            cls[n].gap = q.gap;                                                                    \
            cls[n].gapOn = q.on;                                                                   \
            cls[n].does = q.does;                                                                  \
            cls[n].saidFrom = q.said;                                                              \
            cls[n].from = cls[n].saidTo = -1;                                                      \
            seg[n] = q.seg;                                                                        \
            seg[n].gap = q.gap >= 0;                                                               \
            n++;                                                                                   \
            cut_reset(&q);                                                                         \
        }                                                                                          \
        verb = aux = false;                                                                        \
    } while (0)
    int fromTo = -1;
    for (int k = c0; k < c1; k++) {
        const Chunk *c = &x->ch[k];
        const char *w = c->kind == 'w' ? chunk_word(x, k) : "";
        char sk = 0;
        if (c->kind == 'p') {
            PIECE(k);
            q.seg.comma = true;
            q.sw = -1;
            start = k + 1;
            continue;
        }
        int obj = -1;
        const LexFrame *f;
        /* "halts close enough that you must look up", "says that he sat" */
        if (k > start && that_clause(x, k, c1)) {
            f = governor(x, k, start, VT_THAT, &obj);
            /* ("the chest | that William points at", "It is Mira | that he hugs") */
            bool about = !f && x->ch[k - 1].kind == 'n' && !x->ch[k - 1].pg && !strcmp(x->tok[c->t0].w, "that");
            PIECE(k);
            if (f || (!about && x->ch[k - 1].kind == 'w')) cls[n - 1].governs = true;   /* ("sees that William ...") */
            q.seg.lead = about ? EL_WHO : EL_THAT;
            if (about) q.gap = k - 1;
            q.seg.frame = f ? (SynFate)f->fate : SF_HAPPENS;
            start = k;
            continue;
        }
        if (k > start && enough_that(x, k, c1)) {
            PIECE(k);
            q.sw = k;
            q.seg.lead = EL_THAT;
            start = k + 1;
            continue;
        }
        if (described_actor(x, k, start, c1)) {
            PIECE(k);
            q.described = true;
            q.seg.lead = EL_WHO;
            start = k;
            verb = true;
            continue;
        }
        if (k > start && request_bare(x, k, start, c1)) {
            PIECE(k);
            cls[n - 1].governs = true;
            q.seg.lead = EL_TO;
            q.seg.frame = SF_TOLD;
            q.seg.ofObject = true;
            q.about = k - 1;
            start = k;
            verb = true;
            continue;
        }
        /* "Now that he has sat down, ...", "Not until he bows does she smile" */
        if (k == start && k + 3 < c1 && x->ch[k + 2].kind == 'n' && (word_at(x, k + 1, c1, "that") || word_at(x, k + 1, c1, "until")) &&
            !strcmp(w, word_at(x, k + 1, c1, "that") ? "now" : "not") && verb_at(x, k + 3, k + 2) == SV_FINITE) {
            q.seg.lead = EL_AFTER;
            q.said = x->tok[c->t0].start;
            start = k + 2;
            k++;
            continue;
        }
        /* "Had William bowed, ...", "Were he to kneel", "Should he stand": if he had */
        if (k == start && k + 2 < c1 && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR && x->ch[k + 1].pc != PC_OBJ && (n > 0 || !question)) {
            SynForm v = verb_at(x, k + 2, k + 2);
            if ((!strcmp(w, "had") && v == SV_FINITE) || (!strcmp(w, "should") && v == SV_BASE) ||
                (!strcmp(w, "were") && (v == SV_ING || word_at(x, k + 2, c1, "to")))) {
                q.seg.lead = EL_IF;
                q.said = x->tok[c->t0].start;
                start = k + 1;
                continue;
            }
        }
        /* "With William watching her, she stretches" */
        if (!strcmp(w, "with") && k + 2 < c1 && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR && x->ch[k + 1].pc != PC_REFL &&
            verb_at(x, k + 2, k + 2) == SV_ING) {
            PIECE(k);
            q.seg.lead = EL_WHILE;
            q.about = k + 1;
            start = k + 2;
            k++;
            continue;
        }
        /* "sits | with William beside her": where he is, not what she does with him */
        static const char *const ABOUT[] = { "beside", "behind", "next_to", "near", "opposite", "between", "at", "in_front_of", "before", "above",
                                             "below", "beneath", "under", "by", NULL };
        if (k > start && !strcmp(w, "with") && k + 3 < c1 && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR &&
            x->ch[k + 2].kind == 'w' && in_list(chunk_word(x, k + 2), ABOUT) && x->ch[k + 3].kind == 'n' &&
            (x->ch[k + 3].pg == PG_HE || x->ch[k + 3].pg == PG_SHE || x->ch[k + 3].ownerPg == PG_HE || x->ch[k + 3].ownerPg == PG_SHE)) {
            PIECE(k);
            q.seg.lead = EL_WHERE;
            q.about = k + 1;
            start = k + 2;
            k += 3;
            continue;
        }
        /* "bows lower | than he did" */
        if (k > start && !strcmp(w, "than") && k + 1 < c1 && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR && !sooner) {
            PIECE(k);
            q.seg.lead = EL_WHERE;
            start = k + 1;
            k++;
            continue;
        }
        /* "He is so angry | that he stomps his foot" */
        if (k > start && !strcmp(w, "that") && k + 2 < c1 && x->ch[k + 1].kind == 'n' && verb_at(x, k + 2, k + 1) == SV_FINITE) {
            bool so = false;
            for (int t = x->ch[start].t0; t < c->t0; t++) so |= !strcmp(x->tok[t].w, "so") || !strcmp(x->tok[t].w, "such");
            if (so) {
                PIECE(k);
                q.seg.lead = EL_THAT;
                start = k + 1;
                continue;
            }
        }
        /* "asks | who bowed", "knows | how to bow" */
        static const char *const HOWS[] = { "how", "where", "when", "what", "whether", "who", "whom", NULL };
        if (k > start && in_list(w, HOWS) && k + 1 < c1 && x->ch[k - 1].kind != 'p') {
            bool how = word_at(x, k + 1, c1, "to") && k + 2 < c1 && verb_at(x, k + 2, k + 2) == SV_BASE;
            bool asks = !strcmp(w, "who") && x->ch[k - 1].kind == 'w' && lem_in(&x->tok[x->ch[k - 1].head].lem, WHETHER_VERBS) &&
                        verb_at(x, k + 1, k + 1) == SV_FINITE;
            if (how || asks) {
                PIECE(k);
                cls[n - 1].governs = true;
                q.seg.lead = how ? EL_TO : EL_THAT;
                q.seg.frame = SF_TOLD;
                start = how ? k + 2 : k + 1;
                if (how) k++;
                continue;
            }
        }
        /* "Since he is sitting, ..." */
        if (!strcmp(w, "since") && k + 2 < c1 && x->ch[k + 1].kind == 'n' && verb_at(x, k + 2, k + 1) == SV_FINITE) {
            PIECE(k);
            q.seg.lead = n == 0 ? EL_WHY : EL_WHERE;
            start = k + 1;
            continue;
        }
        /* "No sooner has he sat down than she stands", "Hardly had he sat when she stood" */
        if (k == start && c->kind == 'w' && !sooner) {
            static const char *const HARDLY[] = { "hardly", "scarcely", "barely", NULL };
            int h = !strcmp(w, "no") && word_at(x, k + 1, c1, "sooner") ? k + 2 : in_list(w, HARDLY) ? k + 1 : -1;
            if (h > 0 && h + 2 < c1 && (word_at(x, h, c1, "has") || word_at(x, h, c1, "had") || word_at(x, h, c1, "have")) &&
                x->ch[h + 1].kind == 'n') {
                sooner = true;
                q.seg.lead = EL_AFTER;
                q.said = x->tok[c->t0].start;
                start = h + 1;
                k = h;
                continue;
            }
        }
        if (k > start && sooner && (!strcmp(w, "than") || !strcmp(w, "when") || !strcmp(w, "before"))) {
            PIECE(k);
            q.seg.comma = true;
            start = k + 1;
            sooner = false;
            continue;
        }
        if (k == start && q.seg.lead == EL_AS_IF && !strcmp(w, "though")) {
            start = k + 1;
            continue;
        }
        if (cond_word(x, k, c0)) {
            bool even = k > c0 && word_at(x, k - 1, c1, "even");
            bool whether = false;
            for (int j = start; j < k && !strcmp(w, "if") && !whether; j++)
                whether = x->ch[j].kind == 'w' && lem_in(&x->tok[x->ch[j].head].lem, WHETHER_VERBS);
            if (!only_leads(x, start, k)) PIECE(k);
            q.seg.lead = EL_IF;
            q.seg.whether = whether || even || !strcmp(w, "unless");
            q.sw = -1;
            start = k + 1;
            continue;
        }
        if (k > start && !strcmp(w, "to") && k + 1 < c1 && x->ch[k + 1].kind == 'w' && !is_func(chunk_word(x, k + 1)) &&
            is_verbish(&x->tok[x->ch[k + 1].head])) {
            /* "tells him to leave", "refuses to kneel", "too tired to stand" */
            bool req = request_to(x, k, start, c1), too = false;
            for (int j = k - 1; j >= start && j >= k - 3 && !too; j--) too = word_at(x, j, c1, "too");
            /* ("what she wants is to hug him") */
            bool what = k - 1 > start && x->ch[k - 1].kind == 'w' && in_list(chunk_word(x, k - 1), BE) &&
                        (word_at(x, start, c1, "what") || word_at(x, start, c1, "all"));
            f = governor(x, what ? k - 1 : k, start, VT_TO, &obj);
            /* ("is told to kneel", "is supposed to wait") */
            static const char *const MEANT[] = { "supposed", "meant", "expected", "due", "told", "bid", "bidden", NULL };
            static const char *const GOT[] = { "is", "are", "was", "were", "gets", "got", "been", "being", NULL };
            if (k - 2 >= start && x->ch[k - 1].kind == 'w' &&
                (in_list(chunk_word(x, k - 1), MEANT) || (ends_with(chunk_word(x, k - 1), "ed") && lem_in(&x->tok[x->ch[k - 1].head].lem, REQUEST_VERBS)))) {
                int b = k - 2;
                while (b > start && x->ch[b].kind == 'w' && skip_lead(x, &x->ch[b])) b--;
                if ((x->ch[b].kind == 'w' && in_list(chunk_word(x, b), GOT)) || x->tok[x->ch[b].t1 - 1].be) {
                    PIECE(k);
                    cls[n - 1].governs = true;
                    q.seg.lead = EL_TO;
                    q.seg.frame = SF_TOLD;
                    start = k + 1;
                    continue;
                }
            }
            /* ("It takes her a moment | to stand") */
            if (word_at(x, start, c1, "it") || (x->ch[start].kind == 'n' && !strcmp(chunk_word(x, start), "it"))) {
                int v = start + 1;
                while (v < k && x->ch[v].kind == 'w' && skip_lead(x, &x->ch[v])) v++;
                if (v + 1 < k && x->ch[v].kind == 'w' && lem_has(&x->tok[x->ch[v].head].lem, "take") && x->ch[v + 1].kind == 'n' && x->ch[v + 1].nk == NK_ACTOR) {
                    PIECE(k);
                    cls[n - 1].governs = true;
                    q.seg.lead = EL_TO;
                    q.seg.ofObject = true;
                    q.about = v + 1;
                    start = k + 1;
                    continue;
                }
            }
            if (req || too || (f && (obj < 0 || f->fate == SF_TOLD))) {
                bool dont = req && word_at(x, k - 1, c1, "not");
                PIECE(dont ? k - 1 : k);
                cls[n - 1].governs = true;
                q.seg.lead = EL_TO;
                q.seg.frame = req ? SF_TOLD : too ? SF_NOT : (SynFate)f->fate;
                if (req || obj >= 0) {
                    q.seg.ofObject = true;
                    q.about = dont ? k - 2 : req ? k - 1 : obj;
                }
                start = k + 1;
                continue;
            }
        }
        if (k > start && c->kind == 'w' && verb_at(x, k, start) == SV_ING && !x->tok[c->t0].entEnd) {
            /* "remembers hugging him", "thinks of leaving", "keeps from laughing", "for forgetting" */
            bool from = word_at(x, k - 1, c1, "from");
            f = governor(x, k, start, from ? VT_FROM : VT_ING, &obj);
            /* ("imagines him kneeling"; but "avoids him, kneeling" is her) */
            if (f && (from || obj < 0 || f->fate != SF_NOT)) {
                PIECE(k);
                cls[n - 1].governs = true;
                q.seg.lead = EL_TO;
                q.seg.frame = (SynFate)f->fate;
                if (obj >= 0 && x->ch[obj].pc != PC_REFL) {
                    q.seg.ofObject = true;
                    q.about = obj;
                }
                start = k;
                verb = true;
                continue;
            }
            /* "can't stop smiling": smiles on */
            if (keeps_on(x, x->ch[k - 1].t1 - 1)) {
                PIECE(k);
                cls[n - 1].governs = true;
                q.seg.lead = EL_TO;
                start = k;
                verb = true;
                continue;
            }
            if (verb && word_at(x, k - 1, c1, "for")) {
                PIECE(k);
                q.seg.lead = EL_WHY;
                q.seg.had = true;
                start = k;
                verb = true;
                continue;
            }
        }
        /* "watches William kneel", "finds him sitting there": what's seen is done */
        static const char *const SEES[] = { "see", "watch", "hear", "notice", "spot", "find", "catch", "glimpse", "observe", "feel", NULL };
        static const char *const SENDS[] = { "send", "leave", NULL };   /* "sending her stumbling back" */
        bool sends = k - 2 >= start && x->ch[k - 2].kind == 'w' && lem_in(&x->tok[x->ch[k - 2].head].lem, SENDS);
        /* ("sending a puff of green smoke curling toward the ceiling": the smoke's doing) */
        if (!sends && k - 4 >= start && verb_at(x, k, k) == SV_ING) {
            int j = k - 1;
            bool of = false;
            while (j > start && ((x->ch[j].kind == 'n' && (x->ch[j].nk == NK_OTHER || x->ch[j].nk == NK_PROP)) ||
                                 (x->ch[j].kind == 'w' && !lem_in(&x->tok[x->ch[j].head].lem, SENDS)))) {
                of |= word_at(x, j, c1, "of");
                j--;
            }
            if (of && j >= start && x->ch[j].kind == 'w' && x->ch[j + 1].kind == 'n' && lem_in(&x->tok[x->ch[j].head].lem, SENDS)) {
                PIECE(k);
                cls[n - 1].governs = true;
                q.seg.lead = EL_TO;
                q.seg.ofObject = true;
                q.seg.frame = SF_TOLD;
                q.about = k - 1;
                start = k;
                verb = true;
                continue;
            }
        }
        if (k - 2 >= start && x->ch[k - 1].kind == 'n' && x->ch[k - 1].nk == NK_ACTOR && x->ch[k - 1].pc != PC_REFL &&
            x->ch[k - 2].kind == 'w' && (sends || lem_in(&x->tok[x->ch[k - 2].head].lem, SEES))) {
            SynForm v = verb_at(x, k, k);
            if ((v == SV_BASE && !sends) || v == SV_ING) {
                PIECE(k);
                cls[n - 1].governs = true;
                q.seg.lead = EL_TO;
                q.seg.ofObject = true;
                q.about = k - 1;
                start = k;
                verb = true;
                continue;
            }
        }
        /* "watches the cat jump", "feels the wind lift her hair": the cat's and the wind's doing, and
         * not a thing anyone here does (but "feels the floor and kneels" is) */
        if (k - 2 >= start && x->ch[k - 1].kind == 'n' && (x->ch[k - 1].nk == NK_OTHER || x->ch[k - 1].nk == NK_PROP || x->ch[k - 1].nk == NK_SURFACE || x->ch[k - 1].nk == NK_IT) &&
            x->ch[k - 2].kind == 'w' && ((lem_in(&x->tok[x->ch[k - 2].head].lem, SEES) && verb_at(x, k, k) == SV_BASE) ||
                                         (sends && verb_at(x, k, k) == SV_ING))) {   /* ("sending the smoke curling up") */
            /* (watching it is looking at it; feeling it move isn't touching it) */
            int from = lem_has(&x->tok[x->ch[k - 2].head].lem, "feel") ? k - 1 : k;
            PIECE(from);
            cls[n - 1].governs = true;
            q.seg.lead = EL_TO;
            q.seg.ofObject = true;
            q.seg.frame = SF_TOLD;
            q.about = k - 1;
            start = from;
            verb = true;
            continue;
        }
        if (k > start && !strcmp(w, "with") && q.seg.lead == EL_TO && q.seg.ofObject && q.seg.frame == SF_HAPPENS && k + 1 < c1 &&
            x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTNOUN) {
            PIECE(k);
            q.seg.with = true;
            start = k;
            continue;
        }
        /* "The noise makes her laugh": hers. "He lets her pull him up": her pulling, and he's the "him" */
        static const char *const MAKES[] = { "make", "let", "have", "help", NULL };
        /* (who: "makes Wren | promptly kneel", past an adverb) */
        int mw = k - 1;
        if (k - 3 >= start && x->ch[k - 1].kind == 'w' && x->ch[k - 1].t1 - x->ch[k - 1].t0 == 1 &&
            ends_with(x->tok[x->ch[k - 1].head].w, "ly") && x->ch[k - 2].kind == 'n')
            mw = k - 2;
        if (mw - 1 >= start && x->ch[mw].kind == 'n' && x->ch[mw].nk == NK_ACTOR && x->ch[mw].pc != PC_REFL &&
            x->ch[mw - 1].kind == 'w' && lem_in(&x->tok[x->ch[mw - 1].head].lem, MAKES) && verb_at(x, k, k) == SV_BASE) {
            bool someone = false, thing = n > 0 && q.seg.lead == EL_MAIN && seg[n - 1].lead == EL_WHO;
            for (int j = start; j < mw - 1; j++)
                if (x->ch[j].kind == 'n') *(x->ch[j].nk == NK_ACTOR || x->ch[j].nk == NK_PART ? &someone : &thing) = true;
            thing |= word_at(x, start, c1, "which");   /* ("..., which only makes him laugh harder") */
            bool him = k + 1 < c1 && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR && x->ch[k + 1].pc == PC_OBJ;
            if ((thing && !someone) || him) {
                PIECE(k);
                cls[n - 1].governs = true;
                q.seg.lead = EL_TO;
                q.seg.ofObject = true;
                q.about = mw;
                start = k;
                verb = true;
                continue;
            }
        }
        /* "What William does is laugh" */
        if (k > start && word_at(x, start, c1, "what") && x->ch[k - 1].kind == 'w' && in_list(chunk_word(x, k - 1), BE) &&
            (word_at(x, k - 2, c1, "does") || word_at(x, k - 2, c1, "did")) && verb_at(x, k, k) == SV_BASE &&
            x->ch[start + 1].kind == 'n') {
            int by = start + 1;
            PIECE(k);
            cls[n - 1].governs = true;
            q.seg.lead = EL_TO;
            q.seg.ofObject = true;
            q.about = by;
            start = k;
            verb = true;
            continue;
        }
        /* "It is only when he bows | that she smiles" */
        if (k > start && start > c0 && !strcmp(w, "that") && x->ch[c0].kind == 'n' && !strcmp(chunk_word(x, c0), "it") &&
            x->ch[c0 + 1].kind == 'w' && in_list(chunk_word(x, c0 + 1), BE) && k + 2 < c1 && x->ch[k + 1].kind == 'n' &&
            verb_at(x, k + 2, k + 1) == SV_FINITE) {
            PIECE(k);
            q.seg.comma = true;
            start = k + 1;
            continue;
        }
        /* "The harder he laughs, the more she smiles" */
        if (k == start && c->kind == 'n' && c->nk == NK_OTHER && k + 2 < c1 && !strcmp(x->tok[c->t0].w, "the") &&
            (ends_with(chunk_word(x, k), "er") || !strcmp(chunk_word(x, k), "more") || !strcmp(chunk_word(x, k), "less")) &&
            x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR && verb_at(x, k + 2, k + 1) == SV_FINITE) {
            if (n == 0) q.seg.lead = EL_WHILE;
            q.said = x->tok[c->t0].start;
            start = k + 1;
            continue;
        }
        /* "can't help but laugh" */
        if (k > start && k + 1 < c1 && !strcmp(w, "but") && word_at(x, k - 1, c1, "help")) {
            PIECE(k);
            cls[n - 1].governs = true;
            q.seg.lead = EL_TO;
            start = k + 1;
            continue;
        }
        /* "tells William, who had fallen, | to stand" */
        if (k == start && q.seg.comma && !strcmp(w, "to") && n > 1 && seg[n - 1].lead == EL_WHO && k + 1 < c1 &&
            verb_at(x, k + 1, k + 1) == SV_BASE) {
            int last = cls[n - 2].c1;
            f = governor(x, last, cls[n - 2].c0, VT_TO, &obj);
            for (int j = last - 1; j >= cls[n - 2].c0 && obj < 0; j--)
                if (actorish(&x->ch[j])) obj = j;
            bool asked = false;
            for (int j = cls[n - 2].c0; j < last && !asked; j++)
                asked = x->ch[j].kind == 'w' && lem_in(&x->tok[x->ch[j].head].lem, REQUEST_VERBS);
            q.seg.lead = EL_TO;
            q.seg.frame = asked ? SF_TOLD : f ? (SynFate)f->fate : SF_HAPPENS;
            q.seg.ofObject = obj >= 0;
            q.about = obj;
            start = k + 1;
            continue;
        }
        /* "without looking", "instead of sitting", "rather than sit": the word stays with it */
        if ((!strcmp(w, "without") || !strcmp(w, "instead_of") || !strcmp(w, "rather_than")) && k + 1 < c1) {
            SynForm v = verb_at(x, k + 1, k + 1);
            if (v == SV_ING || (v == SV_BASE && !strcmp(w, "rather_than"))) {
                PIECE(k);
                q.seg.lead = EL_WITHOUT;
                start = k;
                continue;
            }
        }
        /* "asks him to bow, | which he does", "and to her surprise | he does" */
        static const char *const FEELS[] = { "surprise", "delight", "relief", "horror", "dismay", "annoyance", "amusement", "shock",
                                             "credit", "astonishment", NULL };
        bool does = k + 2 < c1 && !strcmp(w, "which") && x->ch[k + 1].kind == 'n' &&
                    (word_at(x, k + 2, c1, "does") || word_at(x, k + 2, c1, "did"));
        bool to = k == start && k + 2 < c1 && !strcmp(w, "to") && x->ch[k + 1].kind == 'n' && x->ch[k + 2].kind == 'n' &&
                  x->ch[k + 2].nk == NK_ACTOR && in_list(chunk_word(x, k + 1), FEELS);
        if (does || to) {
            PIECE(k);
            q.said = x->tok[c->t0].start;
            start = to ? k + 2 : k + 1;
            if (to) k++;
            continue;
        }
        /* "the woman who had hugged him", "William, whom she had slapped": about the one before */
        bool who = !strcmp(w, "who") || !strcmp(w, "whom") || !strcmp(w, "which");
        /* ("the mug that he holds", "It is Mira that he hugs"; not "so tired that he sits", "tells Mira that he ...") */
        bool that = !strcmp(w, "that") && k > start && k + 2 < c1 && x->ch[k - 1].kind == 'n' && !x->ch[k - 1].pg &&
                    x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR && verb_at(x, k + 2, k + 1) == SV_FINITE &&
                    !governor(x, k, start, VT_THAT, &obj);
        for (int t = x->ch[start].t0; that && t < c->t0; t++) that = strcmp(x->tok[t].w, "so") && strcmp(x->tok[t].w, "such");
        if (who || that || (!strcmp(w, "that") && k > start && k + 1 < c1 && x->ch[k - 1].kind == 'n' && x->ch[k - 1].nk == NK_ACTOR &&
                    !x->ch[k - 1].pg && verb_at(x, k + 1, k + 1) == SV_FINITE)) {
            int a = k - 1;
            while (a >= c0 && x->ch[a].kind == 'p') a--;
            /* ("the bench on which he sits") */
            int on = -1;
            if (a == k - 1 && a > start && prep_at(x, a) && strcmp(w, "who") && x->ch[a - 1].kind == 'n' && k + 1 < c1 && x->ch[k + 1].kind == 'n') on = a--;
            if (a >= c0 && x->ch[a].kind == 'n' && (who || a == k - 1)) {
                PIECE(on >= 0 ? on : k);
                q.on = on;
                q.seg.lead = EL_WHO;
                /* (someone else does it: "whom she had slapped") */
                bool other = k + 1 < c1 && x->ch[k + 1].kind == 'n' && x->ch[k + 1].nk == NK_ACTOR;
                if (other) q.gap = a;
                else q.about = a;
                start = other || strcmp(w, "who") ? k + 1 : k;
                continue;
            }
        }
        /* "William, whose arms are crossed": his arms */
        if (!strcmp(w, "whose") && k + 1 < c1 && x->ch[k + 1].kind == 'n') {
            int a = k - 1;
            while (a >= c0 && x->ch[a].kind == 'p') a--;
            if (a >= c0 && x->ch[a].kind == 'n' && x->ch[a].nk == NK_ACTOR) {
                PIECE(k);
                q.seg.lead = EL_WHO;
                x->ch[k + 1].owner = x->ch[a].actor;
                x->ch[k + 1].ownerPerson = x->ch[a].person;
                x->ch[k + 1].ownerPg = x->ch[a].pg;
                if (x->ch[k + 1].nk == NK_PART) x->ch[k + 1].actor = x->ch[a].actor;
                start = k + 1;
                continue;
            }
        }
        /* "The woman sitting on the crate | stands", "The way he looks at her | makes her smile": about the
         * one before, who still has a verb to come */
        if (k > start && !verb && x->ch[k - 1].kind == 'n' && !x->ch[k - 1].pg && x->ch[k - 1].nk != NK_PART &&
            only_leads(x, start, k - 1) && verb_after(x, k + 1, c0, c1)) {
            static const char *const PUT[] = { "seated", "perched", "sprawled", "slumped", "crouched", "hunched", "curled", "huddled", "propped",
                                               "stretched", "dressed", "clad", "bound", "tied", "wrapped", NULL };
            bool sitting = x->ch[k - 1].nk == NK_ACTOR && (verb_at(x, k, start) == SV_ING || in_list(w, PUT));
            bool hers = subject_pronoun(c) && k + 1 < c1 && verb_at(x, k + 1, k) == SV_FINITE && verb_after(x, k + 2, c0, c1);
            if (sitting || hers) {
                PIECE(k);
                q.seg.lead = EL_WHO;
                if (sitting) q.about = k - 1;
                else if (x->ch[k - 1].nk != NK_OTHER) q.gap = k - 1;   /* (not "the way he looks at her") */
                start = k;
                verb = sitting;
                continue;
            }
        }
        /* "the woman he had kissed": the same, with no word for it */
        if (k > start && subject_pronoun(c) && x->ch[k - 1].kind == 'n' && !x->ch[k - 1].pg && x->ch[k - 1].nk != NK_PART &&
            (verb || x->ch[k - 1].nk == NK_ACTOR) &&
            (word_at(x, k + 1, c1, "had") || (k + 2 < c1 && x->ch[k + 1].kind == 'w' && in_list(chunk_word(x, k + 1), BE) &&
                                              verb_at(x, k + 2, k + 2) == SV_ING))) {
            PIECE(k);
            q.seg.lead = EL_WHO;
            q.gap = k - 1;
            start = k;
            continue;
        }
        /* "says he sat", "tells William that she'll wait" */
        if (k > start && c->kind == 'n' && c->nk == NK_ACTOR && (subject_pronoun(c) || !c->pg) && k + 1 < c1 &&
            (verb_at(x, k + 1, k) == SV_FINITE || x->tok[c->t1 - 1].modal || x->tok[c->t1 - 1].be)) {
            int b = word_at(x, k - 1, c1, "that") ? k - 1 : k;
            f = governor(x, b, start, VT_THAT, &obj);
            if (f && b > start) {
                PIECE(b);
                cls[n - 1].governs = true;
                q.seg.lead = EL_THAT;
                q.seg.frame = (SynFate)f->fate;
                start = b;
                verb = x->tok[c->t1 - 1].be;
                continue;
            }
        }
        /* "sits where he had been sitting", "shows him how she bowed" (but "walks to where he is"
         * is going to him) */
        if (k > start && verb && (!strcmp(w, "where") || !strcmp(w, "how") || !strcmp(w, "why") || !strcmp(w, "what")) &&
            k + 2 < c1 && x->ch[k + 1].kind == 'n' && verb_at(x, k + 2, k + 1) == SV_FINITE &&
            /* ("where she is": a place) */
            !(in_list(chunk_word(x, k + 2), BE) && (k + 3 >= c1 || x->ch[k + 3].kind == 'p' || splitter(x, k + 3, c0, c1, &sk))) &&
            !(x->ch[k - 1].kind == 'w' && is_func(chunk_word(x, k - 1)) && strcmp(chunk_word(x, k - 1), "down"))) {
            PIECE(k);
            q.seg.lead = EL_WHERE;
            start = k + 1;
            continue;
        }
        /* "Once she's seated, ...", "... as soon as he sits" */
        if ((k == start || !strcmp(w, "as_soon_as")) && (!strcmp(w, "once") || !strcmp(w, "as_soon_as")) && k + 2 < c1 &&
            x->ch[k + 1].kind == 'n' && (actorish(&x->ch[k + 1]) || x->ch[k + 1].nk == NK_PART)) {
            PIECE(k);
            q.seg.lead = EL_AFTER;
            q.seq = true;
            start = k + 1;
            continue;
        }
        int ft = from_to(x, k, start, c1);
        if (ft == 1) {
            PIECE(k);
            q.seq = q.seg.then = q.seg.conj = true;
            start = k;
            fromTo = k;
            continue;
        }
        if (fromTo >= 0 && k == fromTo + 2 && !strcmp(w, "and") && word_at(x, k + 1, c1, "back")) {   /* ("... and back again") */
            PIECE(k);
            q.seq = q.seg.then = q.seg.conj = true;
            start = k + 1;
            continue;
        }
        if (splitter(x, k, c0, c1, &sk)) {
            bool inverted = !strcmp(w, "does") || !strcmp(w, "did");
            /* "Not once | does she look", "so | does he": one clause, with what's in front of it */
            int front = k > start ? start : q.sw >= 0 ? q.sw : k;
            bool denied = inverted && front < k && only_denies(x, front, k);
            if (inverted && front < k && (denied || (k == front + 1 && word_at(x, front, c1, "so")))) {
                q.said = x->tok[x->ch[front].t0].start;
                start = k;
            }
            PIECE(k);
            q.does = inverted;
            q.sw = k;
            if (sk == 's') q.seq = true;
            if (denied || !strcmp(w, "nor")) q.seg.nots = true;
            if (!strcmp(w, "then") || !strncmp(w, "afterward", 9)) q.seg.then = q.seg.conj = true;
            else if (!strcmp(w, "before")) q.seg.lead = EL_BEFORE;
            else if (!strcmp(w, "after")) q.seg.lead = EL_AFTER;
            else if (!strcmp(w, "until") || !strcmp(w, "till")) q.seg.lead = EL_UNTIL;
            /* "when he sits, she stands": he sits, and then she stands ("when he is sitting" is a while) */
            else if ((!strcmp(w, "when") || !strcmp(w, "whenever")) && when_done(x, k + 1, c1)) q.seg.lead = EL_AFTER;
            else if (!strcmp(w, "as") || !strncmp(w, "whil", 4) || !strcmp(w, "whereas") || !strcmp(w, "when") || !strcmp(w, "whenever"))
                q.seg.lead = word_at(x, k + 1, c1, "if") || word_at(x, k + 1, c1, "though") ? EL_AS_IF : EL_WHILE;
            else if (!strcmp(w, "because") || !strcmp(w, "though") || !strcmp(w, "although")) q.seg.lead = EL_WHY;
            else if (!strcmp(w, "so") && word_at(x, k + 1, c1, "that")) q.seg.lead = EL_WHY;
            else if (!inverted) q.seg.conj = true;
            start = k + 1;
            continue;
        }
        SynForm v = verb_at(x, k, start);
        if (v == SV_NONE) continue;
        /* "The woman who had hugged William | sits down": a second verb closes the clause about her,
         * when she's still waiting for hers, and whatever is in that one ("The woman who hugged William
         * before he left | smiles") */
        bool in = n > 0 && !q.described && (q.seg.lead != EL_MAIN || (q.seg.conj && !q.seg.comma));
        if (v == SV_FINITE && verb && !aux && k > start && in && !word_at(x, k - 1, c1, "to")) {
            int her = n - 1;
            EmoteLink under = q.seg.lead;
            while (her > 0 && (seg[her].lead != EL_MAIN || (seg[her].conj && !seg[her].comma))) {
                if (seg[her - 1].lead == EL_MAIN || seg[her].lead == EL_WHO) under = seg[her].lead;
                if (seg[her].lead == EL_WHO && !holds_verb(x, &cls[her - 1])) break;
                her--;
            }
            if (seg[her].lead == EL_WHO && her > 0) her--;
            bool waiting = under == EL_WHO && !holds_verb(x, &cls[her]);
            if (waiting) {
                PIECE(k);
                start = k;
            }
        }
        verb = true;
        aux = in_list(w, BE) || in_list(w, MODALS) || !strcmp(w, "wo") || !strcmp(w, "ca") || !strcmp(w, "sha") || !strcmp(w, "had") || !strcmp(w, "has") || !strcmp(w, "have") ||
              !strcmp(w, "been") || !strcmp(w, "does") || !strcmp(w, "did") || !strcmp(w, "do");
    }
    PIECE(c1);
#undef PIECE
    return n;
}

/* he, she or they: what whoever that is goes by (0: it doesn't say) */
static int called(const Ctx *x, const Chunk *c)
{
    if (c->nk != NK_ACTOR) return 0;
    if (c->pg) return c->pg;
    EmoteGender g = c->actor >= 0 && c->actor < x->cast->actorCount ? x->cast->actors[c->actor].gender
                    : c->person >= 0 ? (EmoteGender)LEX_PERSONS[c->person].a : (EmoteGender)-1;
    return g == EMOTE_HE ? PG_HE : g == EMOTE_SHE ? PG_SHE : g == EMOTE_THEY ? PG_THEY : 0;
}

/* what the tree needs to know of each piece: its verb, and whether that's a could, a had, an -ing */
static void read_verbs(Ctx *x, Clause *cls, SynSeg *seg, int n)
{
    for (int i = 0; i < n; i++) {
        Clause *cl = &cls[i];
        SynSeg *g = &seg[i];
        g->subject = cl->how != 0;
        g->form = cl->does ? SV_FINITE : SV_NONE;
        for (int k = cl->c0; k < cl->c1 && g->form == SV_NONE; k++) {
            g->form = verb_at(x, k, cl->c0);
            /* ("she's sitting", "he'll wait": the verb's in with the name) */
            if (g->form == SV_NONE && x->ch[k].kind == 'n' && (x->tok[x->ch[k].t1 - 1].be || x->tok[x->ch[k].t1 - 1].modal)) g->form = SV_FINITE;
            if (g->form == SV_NONE) continue;
            /* ("a slow, evaluating stare", "..., smile wide": the noun, where no verb could be bare) */
            if (g->form == SV_BASE && !g->subject && g->lead == EL_MAIN && !x->firstPerson && x->ch[k].nk == NK_ACTNOUN) {
                bool bare = false;
                for (int j = 0; j < i; j++) bare |= seg[j].modal || seg[j].neg || seg[j].form == SV_BASE;
                if (!bare) {
                    g->form = SV_NONE;
                    continue;
                }
            }
            if (g->form == SV_BASE && (g->subject || (g->lead == EL_MAIN && x->firstPerson))) g->form = SV_FINITE;
            if (k > cl->c0 && word_at(x, k - 1, cl->c1, "to")) g->form = SV_BASE;
            const char *w = x->ch[k].kind == 'w' ? chunk_word(x, k) : "";
            /* ("Arms crossed, William leans on the wall": how he leans) */
            const Chunk *arms = &x->ch[cl->c0];
            if (i == 0 && k == cl->c0 + 1 && ends_with(w, "ed") && arms->kind == 'n' && arms->nk == NK_PART && !arms->det && arms->owner < 0 &&
                arms->ownerPerson < 0 && !arms->ownerPg) {
                g->form = SV_NONE;
                g->subject = false;
                break;
            }
            g->past = !strcmp(w, "was") || !strcmp(w, "were") || !strcmp(w, "had") || !strcmp(w, "did") ||
                      (g->form == SV_FINITE && (ends_with(w, "ed") || (irregular(w) && !in_list(w, BE) && strcmp(w, "has"))));
            if (!strcmp(w, "having")) g->had = true;
            bool be = x->ch[k].kind == 'n' ? x->tok[x->ch[k].t1 - 1].be : in_list(w, BE);
            for (int j = k + 1; be && j < cl->c1 && x->ch[j].kind == 'w' && !g->going; j++) {
                SynForm v = verb_at(x, j, j);
                if (v != SV_NONE && v != SV_ING) break;
                g->going = v == SV_ING;
            }
            bool has = !strcmp(w, "has") || !strcmp(w, "have");
            if (!strcmp(w, "had") || (has && g->lead == EL_WHO)) {
                int j = k + 1;
                while (j < cl->c1 && x->ch[j].kind == 'w' && (skip_lead(x, &x->ch[j]) || in_list(chunk_word(x, j), DEGREE))) j++;
                /* ("who has gone very still": still is) */
                static const char *const LASTS[] = { "go", "grow", "become", "turn", "fall", "sit", "stand", "kneel", "lie",
                                                     "stop", "freeze", "lean", "settle", NULL };
                if (has && j < cl->c1 && lem_in(&x->tok[x->ch[j].head].lem, LASTS)) break;
                if (j < cl->c1 && x->ch[j].kind == 'w' &&
                    (word_at(x, j, cl->c1, "been") || ends_with(chunk_word(x, j), "ed") || irregular(chunk_word(x, j))))
                    g->had = true;
            }
        }
        /* ("With a shake of her head, she stands": not her head's doing) */
        if (i == 0 && n > 1 && g->form == SV_NONE && (cl->how == 'p' || cl->how == 'x') && word_at(x, cl->c0, cl->c1, "with")) {
            g->subject = false;
            cl->how = 0;
            cl->nsk = 0;
        }
        for (int t = x->ch[cl->c0].t0; t < x->ch[cl->c1 - 1].t1; t++) {
            if (x->tok[t].neg || !strcmp(x->tok[t].w, "never") || (!strcmp(x->tok[t].w, "not") && !not_only(x, t))) g->neg = true;
            if (!strcmp(x->tok[t].w, "help") || keeps_on(x, t)) g->neg = false;   /* "can't help | laughing" */
        }
        /* "doesn't close his eyes | or lean back", "won't sit | and cross his arms": the same "not" */
        if (i > 0 && !g->neg && !g->subject && seg[i - 1].neg && g->form != SV_NONE && g->form != SV_ING) {
            bool or = false, and = false, but = false;
            for (int k = cls[i - 1].c1 - 1; k <= cl->c0 + 1 && k < cl->c1; k++) {
                or |= word_at(x, k, x->nch, "or") || word_at(x, k, x->nch, "nor");
                and |= word_at(x, k, x->nch, "and");
                but |= word_at(x, k, x->nch, "but") || word_at(x, k, x->nch, "yet") || (x->ch[k].kind == 'p' && strchr(";:", x->tok[x->ch[k].t0].punct));
            }
            g->neg = !but && ((or && (g->form == SV_BASE || x->firstPerson)) || (and && !x->firstPerson && g->form == SV_BASE));
            g->nots |= g->neg;
        }
        g->modal = unreal_words(x, x->ch[cl->c0].t0, x->ch[cl->c1 - 1].t1);
        /* ("having waited for hours", "having been told") */
        static const char *const SPANS[] = { "hour", "hours", "night", "day", "days", "while", "age", "ages", "minutes", "years", "morning", "evening", "been", NULL };
        for (int t = x->ch[cl->c0].t0; t < x->ch[cl->c1 - 1].t1; t++) g->lasting |= in_list(x->tok[t].w, SPANS);
        if (cl->about >= 0 || (cl->how == 'a' && cl->nsk == 1)) g->doer = called(x, &x->ch[cl->about >= 0 ? cl->about : cl->sk[0]]);
        for (int k = cl->c0; k < cl->c1 && !g->other; k++) {
            const Chunk *c = &x->ch[k];
            if (c->kind == 'n' && c->nk == NK_ACTOR && c->pc == PC_OBJ && (c->pg == PG_HE || c->pg == PG_SHE)) g->other = c->pg;
        }
    }
}

/* The clause piece i goes on with: "The woman | who hugged him | sits down" */
static int whole_of(const SynSeg *seg, int i)
{
    while (seg[i].link == EL_ON && seg[i].parent >= 0) i = seg[i].parent;
    return i;
}

/* Makes clause cl of the chunks in span[0..m), one after the other, wherever they're from: copies them
 * past the sentence's own words, so that it reads as if it had been written so. Its own words stay the
 * ones it had. */
static bool splice(Ctx *x, Clause *cl, int span[][2], int m)
{
    int c0 = x->nch > x->joinC ? x->nch : x->joinC, c = c0, t = x->ntok > x->joinT ? x->ntok : x->joinT;
    for (int h = 0; h < m; h++)
        for (int k = span[h][0]; k < span[h][1]; k++) {
            int len = x->ch[k].t1 - x->ch[k].t0;
            if (c >= MAX_CHUNK || t + len > MAX_TOK) return false;
            x->ch[c] = x->ch[k];
            memcpy(&x->tok[t], &x->tok[x->ch[k].t0], (size_t)len * sizeof *x->tok);
            x->ch[c].t0 = t;
            x->ch[c].t1 = t + len;
            x->ch[c].head = t + x->ch[k].head - x->ch[k].t0;
            t += len;
            c++;
        }
    if (c == c0) return false;
    x->joinC = c;
    x->joinT = t;
    if (cl->saidFrom < 0) cl->saidFrom = x->tok[x->ch[cl->c0].t0].start;
    if (cl->saidTo < 0) cl->saidTo = x->tok[x->ch[cl->c1 - 1].t1 - 1].end;
    cl->c0 = c0;
    cl->c1 = c;
    return true;
}

/* "On the bench sits William", "Beside her kneels William", "Down he sits": where it is, put first.
 * Read in the usual order ("William sits on the bench"). */
static void uninvert(Ctx *x, Clause *cl)
{
    static const char *const LEADS[] = { "there", "here", "and", "then", "but", "so", NULL };
    static const char *const WAYS[] = { "up", "down", "off", "away", "back", "in", "out", "over", "forward", NULL };
    static const char *const PLACES[] = { "on", "in", "at", "by", "beside", "behind", "near", "next_to", "in_front_of", "against", "before",
                                          "under", "beneath", "between", "atop", "opposite", "across", "through", "over", "around", NULL };
    int a = cl->c0;
    while (a < cl->c1 && x->ch[a].kind == 'w' && in_list(chunk_word(x, a), LEADS)) a++;
    if (a + 2 >= cl->c1 || x->ch[a].kind != 'w') return;
    const Chunk *b = &x->ch[a + 1];
    if (in_list(chunk_word(x, a), WAYS) && subject_pronoun(b) && verb_at(x, a + 2, a + 1) == SV_FINITE &&
        (a + 3 >= cl->c1 || x->ch[a + 3].kind == 'w')) {
        int span[4][2] = { { a + 1, a + 2 }, { a + 2, a + 3 }, { a, a + 1 }, { a + 3, cl->c1 } };
        splice(x, cl, span, 4);
        return;
    }
    /* ("Up jumps William", "In walks Mira") */
    if (in_list(chunk_word(x, a), WAYS) && verb_at(x, a + 1, a) == SV_FINITE && x->ch[a + 2].kind == 'n' && x->ch[a + 2].nk == NK_ACTOR &&
        !x->ch[a + 2].pg && (a + 3 >= cl->c1 || verb_at(x, a + 3, a + 2) != SV_FINITE)) {
        int span[4][2] = { { a + 2, a + 3 }, { a + 1, a + 2 }, { a, a + 1 }, { a + 3, cl->c1 } };
        splice(x, cl, span, 4);
        return;
    }
    if (!in_list(chunk_word(x, a), PLACES) || b->kind != 'n') return;
    int v = a + 2;
    while (v < cl->c1 && x->ch[v].kind == 'w' && skip_lead(x, &x->ch[v])) v++;
    if (v + 1 >= cl->c1 || verb_at(x, v, a) != SV_FINITE || in_list(chunk_word(x, v), BE)) return;
    const Chunk *who = &x->ch[v + 1];
    /* (someone, or a thing: "On the crate sits a mug") */
    static const char *const RESTS[] = { "sit", "stand", "lie", "hang", "rest", "lean", NULL };
    bool thing = who->kind == 'n' && (who->nk == NK_PROP || who->nk == NK_OTHER) && lem_in(&x->tok[x->ch[v].head].lem, RESTS);
    if (!thing && (who->kind != 'n' || who->nk != NK_ACTOR || who->pc == PC_OBJ || who->pc == PC_POSS || who->pc == PC_REFL)) return;
    if (v + 2 < cl->c1 && x->ch[v + 2].kind == 'w' && verb_at(x, v + 2, v + 1) == SV_FINITE) return;
    int span[4][2] = { { v + 1, v + 2 }, { v, v + 1 }, { a, v }, { v + 2, cl->c1 } };
    splice(x, cl, span, 4);
}

/* "William is hugged by Mira": Mira does the hugging, so it's read that way round ("Mira hugged
 * William"). With nobody named ("William is pushed to the floor") it waits for done_to(). */
static void passive_swap(Ctx *x, Clause *cl)
{
    static const char *const getBe[] = { "gets", "got", "get", "getting", "been", "being", NULL };
    static const char *const DONE_TO[] = {
        "push", "shove", "pull", "drag", "haul", "yank", "hug", "embrace", "kiss", "slap", "punch", "hit", "kick", "strike", "poke", "prod",
        "nudge", "tap", "pat", "stroke", "caress", "grab", "seize", "lift", "hoist", "throw", "tackle", "knock", "pin", "help", "lead",
        "guide", "carry", "tickle", "squeeze", NULL
    };
    int a = cl->c0;
    while (a < cl->c1 && skip_lead(x, &x->ch[a])) a++;
    if (a + 1 >= cl->c1) return;
    /* ("the man | who is hugged by Mira") */
    int whom = word_at(x, a, cl->c1, "who") && cl->about >= 0 ? cl->about : a;
    const Chunk *ca = &x->ch[whom];
    if (ca->kind != 'n' || ca->nk != NK_ACTOR || (whom == a && (ca->pc == PC_OBJ || ca->pc == PC_POSS))) return;
    int k = a + 1;
    bool be = false;
    while (k < cl->c1 && x->ch[k].kind == 'w' && (in_list(x->tok[x->ch[k].head].w, BE) ||
                                                  in_list(x->tok[x->ch[k].head].w, getBe) ||
                                                  skip_lead(x, &x->ch[k]))) {
        be |= !skip_lead(x, &x->ch[k]);
        k++;
    }
    if (whom == a && !be && x->tok[ca->t1 - 1].be) be = true;   /* "he's hugged by her" */
    if (!be || k >= cl->c1 || x->ch[k].kind != 'w') return;
    const Tok *v = &x->tok[x->ch[k].head];
    if (!(ends_with(v->w, "ed") || irregular(v->w) || !strcmp(v->w, "hit")) || !is_verbish(v)) return;
    int by = k + 1;
    while (by < cl->c1 && !word_at(x, by, cl->c1, "by") && !(x->ch[by].kind == 'n' && x->ch[by].nk == NK_ACTOR)) by++;   /* ("pushed to the floor by Mira") */
    if (by + 1 >= cl->c1 || !word_at(x, by, cl->c1, "by") || x->ch[by + 1].kind != 'n' || x->ch[by + 1].nk != NK_ACTOR) {
        if (whom == a && lem_in(&v->lem, DONE_TO)) cl->handled = k;
        return;
    }
    /* Mira | hugged | William | ... */
    int span[6][2] = { { cl->c0, a }, { by + 1, by + 2 }, { k, k + 1 }, { whom, whom + 1 }, { k + 1, by }, { by + 2, cl->c1 } };
    if (!splice(x, cl, span, 6)) return;
    Chunk *does = &x->ch[cl->c0 + a - span[0][0]], *has = does + 2;
    if (does->pg) does->pc = PC_SUBJ;
    if (has->pg) has->pc = PC_OBJ;
    cl->about = -1;
}

/* "William is pushed to the floor": by whoever the story was about, if that's someone else, or the one
 * telling it; else it's nobody's doing */
static void done_to(Ctx *x, Clause *cl)
{
    if (!cl->handled || cl->how != 'a' || cl->unreal || cl->undone) return;
    int whom[MAX_SUBJ], n = subject_actors(x, cl, whom), k = cl->handled, by = -1;
    if (n != 1) return;
    if (x->nsubj == 1 && x->subj[0] != whom[0]) by = x->subj[0];
    else if (x->nsubj == 0 && x->me >= 0 && x->me != whom[0]) by = x->me;
    int s = cl->sk[0], span[4][2] = { { s, s + 1 }, { k, k + 1 }, { s, s + 1 }, { k + 1, cl->c1 } };
    if (by < 0 || !splice(x, cl, span, 4)) {
        cl->how = 'x';
        return;
    }
    Chunk *c = &x->ch[cl->c0];
    c->actor = by;
    c->person = -1;
    c->pg = c->pc = 0;
    c[2].actor = whom[0];
    c[2].pc = c[2].pg ? PC_OBJ : 0;
    cl->how = 'a';
    cl->sk[0] = cl->c0;
    cl->nsk = 1;
}

/* "Her hand, which had been resting on his shoulder, | drops": the clause's two halves together again
 * ("Her hand drops") */
static void join_on(Ctx *x, const Clause *first, Clause *cl)
{
    int span[2][2] = { { first->c0, first->c1 }, { cl->c0, cl->c1 } };
    if (splice(x, cl, span, 2)) detect_subject(x, cl);
}

static bool prep_at(const Ctx *x, int k)
{
    static const char *const PREPS[] = { "at", "to", "toward", "towards", "on", "onto", "into", "in", "with", "over", "past",
                                         "beside", "behind", "from", "against", "around", "by", "next_to", "in_front_of", NULL };
    return x->ch[k].kind == 'w' && in_list(chunk_word(x, k), PREPS);
}

/* "the woman | he is kissing", "the chest | that William points at": what it's about goes back in where
 * it was left out ("he is kissing the woman") */
static void fill_gap(Ctx *x, Clause *cl)
{
    int v = cl->c0;
    while (v < cl->c1 && verb_at(x, v, cl->c0) == SV_NONE) v++;
    while (v + 1 < cl->c1 && x->ch[v + 1].kind == 'w' && verb_at(x, v + 1, v + 1) != SV_NONE) v++;   /* (is kissing) */
    if (v >= cl->c1) return;
    int at = prep_at(x, cl->c1 - 1) ? cl->c1 : v + 1 >= cl->c1 || x->ch[v + 1].kind != 'n' ? v + 1 : -1;
    int span[4][2] = { { cl->c0, at }, { cl->gapOn, cl->gapOn >= 0 ? cl->gapOn + 1 : -1 }, { cl->gap, cl->gap + 1 }, { at, cl->c1 } };
    if (at >= 0 && splice(x, cl, span, 4)) detect_subject(x, cl);
}

/* "She kisses his cheek, | then his neck", "gives William a mug and | you a book", "bows to William, then
 * | to you", "William bows, then | Mira": the clause before over again, with these in the place of the
 * ones like them. */
/* a way of getting about */
static bool goes_somewhere(const Lemmas *l)
{
    static const char *const GO[] = { "walk", "step", "slip", "stride", "run", "rush", "dash", "stalk", "storm", "march", "stroll", "saunter", "wander", "crawl",
                                      "climb", "creep", "sneak", "hurry", "hop", "jump", "leap", "go", "move", "pass", "brush", "push", "head", "stumble",
                                      "stagger", "limp", "sweep", "glide", "slink", "sidle", "edge", "squeeze", "duck", "cross", "bolt", "sprint", "trudge", NULL };
    return lem_in(l, GO);
}

static void same_again(Ctx *x, const Clause *cls, const SynSeg *seg, int n, Clause *cl, int i)
{
    /* ("his cheek, | his jaw, | and then his neck") */
    bool list = i + 1 < n && seg[i + 1].conj && seg[i + 1].form == SV_NONE && seg[i + 1].link == EL_BIT && cl->c1 == cl->c0 + 1 &&
                cls[i + 1].c1 == cls[i + 1].c0 + 1 && x->ch[cl->c0].kind == 'n' && x->ch[cls[i + 1].c0].nk == x->ch[cl->c0].nk;
    if (!(seg[i].conj || list) || seg[i].form != SV_NONE || seg[i].link != EL_BIT) return;
    int b = seg[i].parent;
    while (b >= 0 && seg[b].link == EL_BIT) b = seg[b].parent;
    if (b < 0 || seg[b].form == SV_NONE || cls[b].nsubj <= 0 || cls[b].unreal || cls[b].undone) return;
    const Clause *was = &cls[b];
    int c0 = was->c0;
    if (was->how == 'a') c0 = was->sk[was->nsk - 1] + 1;
    int v = c0;
    while (v < was->c1 && verb_at(x, v, was->c0) == SV_NONE) v++;
    if (v >= was->c1) return;
    /* ("smiles at him, and he | at her", "takes the mug, and William | the book": someone new does it) */
    int by = -1;
    const Chunk *first = &x->ch[cl->c0];
    if (was->how == 'a' && cl->c1 - cl->c0 > 1 && first->kind == 'n' && first->nk == NK_ACTOR && first->pc != PC_OBJ && first->pc != PC_POSS) {
        bool someone = false;
        for (int k = v + 1; k < was->c1; k++) someone |= x->ch[k].kind == 'n' && x->ch[k].nk == NK_ACTOR;
        if (subject_pronoun(first) || prep_at(x, cl->c0 + 1) || !someone) by = cl->c0;
    }
    int own = by >= 0 ? cl->c0 + 1 : cl->c0;
    /* "slips past him | and out the door", "strides across the room | and up to William": gone on with */
    static const char *const WAYS[] = { "out", "out_of", "through", "into", "past", "over", "onto", "up", "down", "back", "across", "along",
                                        "around", "toward", "towards", "to", "away", "off", "inside", "outside", "up_to", "over_to", "down_to", "back_to",
                                        "out_to", "in_to", "down_into", "up_onto", "back_into", NULL };
    if (own < cl->c1 && x->ch[own].kind == 'w' && in_list(chunk_word(x, own), WAYS) && goes_somewhere(&x->tok[x->ch[v].head].lem)) {
        bool same = false;
        for (int j = v + 1; j < was->c1; j++) same |= x->ch[j].kind == 'w' && !strcmp(chunk_word(x, j), chunk_word(x, own));
        if (!same || !prep_at(x, own)) {
            int span[2][2] = { { c0, v + 1 }, { own, cl->c1 } }, subj[MAX_SUBJ], ns = was->nsubj;
            memcpy(subj, was->subj, sizeof subj);
            if (by >= 0) span[0][0] = v;
            if (!splice(x, cl, span, 2)) return;
            cl->how = 0;
            cl->nsk = 0;
            cl->sw = cl->about = cl->from = -1;
            cl->nsubj = ns;
            memcpy(cl->subj, subj, sizeof subj);
            cl->again = true;
            return;
        }
    }
    /* ("then the chest again") */
    static const char *const AGAIN[] = { "again", "too", "instead", "once_more", NULL };
    while (cl->c1 - own > 1 && x->ch[cl->c1 - 1].kind == 'w' && in_list(chunk_word(x, cl->c1 - 1), AGAIN)) cl->c1--;
    int prep = prep_at(x, own) ? 1 : 0, k0 = own + prep, nn = cl->c1 - k0;
    if (nn < 1 || nn > 2 || (prep && nn > 1)) return;
    for (int k = k0; k < cl->c1; k++)
        if (x->ch[k].kind != 'n' || x->ch[k].nk == NK_ACTNOUN) return;
    int span[6][2], m = 0, at = c0;
    if (by >= 0) span[m][0] = by, span[m++][1] = by + 1;
    if (prep) {
        int j = v + 1;
        while (j < was->c1 && !(prep_at(x, j) && !strcmp(chunk_word(x, j), chunk_word(x, own)))) j++;
        if (j >= was->c1) return;
        span[m][0] = c0, span[m++][1] = j;
        span[m][0] = own, span[m++][1] = cl->c1;
    } else {
        for (int k = k0; k < cl->c1; k++) {
            int j = at > v ? at : v + 1, any = -1;
            for (; j < was->c1; j++) {
                if (x->ch[j].kind != 'n') continue;
                if (any < 0) any = j;
                if (x->ch[j].nk == x->ch[k].nk) break;
            }
            /* ("raises an eyebrow, then her mug") */
            /* (and "looks at the chest, then her", "points at Mira, then the door": aimed at anything) */
            static const char *const AIMED[] = { "eye", "study", "watch", "regard", "survey", "examine", "inspect", "consider", NULL };
            bool aimed = any > 0 && (word_at(x, any - 1, any, "at") || word_at(x, any - 1, any, "toward") || word_at(x, any - 1, any, "towards") ||
                                     lem_in(&x->tok[x->ch[v].head].lem, AIMED));
            if (j >= was->c1 && any >= 0 && seg[i].then && nn == 1 && (x->ch[k].nk != NK_ACTOR || aimed)) j = any;
            if (j >= was->c1) {
                /* ("bows, then Mira": no one it's done to, so she does it) */
                if (by >= 0 || any >= 0 || nn > 1 || x->ch[k].nk != NK_ACTOR || was->how != 'a') return;
                span[0][0] = k, span[0][1] = k + 1;
                span[1][0] = c0, span[1][1] = was->c1;
                if (splice(x, cl, span, 2)) detect_subject(x, cl);
                return;
            }
            span[m][0] = at, span[m++][1] = j;
            span[m][0] = k, span[m++][1] = k + 1;
            at = j + 1;
        }
        span[m][0] = at, span[m++][1] = was->c1;
    }
    int subj[MAX_SUBJ], ns = was->nsubj;
    memcpy(subj, was->subj, sizeof subj);
    if (!splice(x, cl, span, m)) return;
    cl->how = 0;
    cl->nsk = 0;
    cl->sw = cl->about = cl->from = -1;
    if (by >= 0 || (was->how != 'a' && was->how)) {   /* ("her hand strokes his cheek, then his neck") */
        detect_subject(x, cl);
        return;
    }
    cl->nsubj = ns;
    memcpy(cl->subj, subj, sizeof subj);
    cl->again = true;
}

/* "He does", "so does Mira", "and William does too": the words are the ones just before it, done by
 * them. Makes the clause that one, with its own doer. */
static void does_so(Ctx *x, Clause *cls, const SynSeg *seg, int i)
{
    static const char *const DOES[] = { "does", "did", "do", "obeys", "complies", "follows", NULL };
    static const char *const TOO[] = { "so", "too", "as_well", "likewise", "the_same", "suit", NULL };
    static const char *const JUST[] = { "just", "that", "exactly", "and", "which", "soon", "after", "shortly", "later", "quickly", "slowly",
                                        "reluctantly", "immediately", "then", NULL };
    Clause *cl = &cls[i];
    if (cl->how != 'a' || seg[i].fate != SF_HAPPENS) return;
    bool does = false, too = false, follows = false, later = false, whom = false;
    for (int k = cl->c0 - 1; k < cl->c1; k++) {
        if (k >= cl->c0 && k < cl->sk[0]) continue;   /* ("to her surprise he does") */
        bool cut = k == cl->c0 - 1;   /* (the "does" of "so does he" is what cut it) */
        if (k < 0 || (cut && k != cl->sw)) continue;
        const Chunk *c = &x->ch[k];
        whom |= does && c->kind == 'n' && c->nk == NK_ACTOR;
        if (c->kind == 'n' && c->nk == NK_ACTOR) continue;
        static const char *const WHILES[] = { "moment", "second", "beat", "heartbeat", "instant", NULL };
        if (does && c->kind == 'n' && in_list(x->tok[c->head].w, WHILES)) continue;   /* ("follows a moment after") */
        const LexWord *cue = does && c->kind == 'w' ? word_in(LEX_CUES, &x->tok[c->head].lem) : NULL;
        if (cue && cue->a == CUE_PAUSE) { later = true; continue; }   /* ("follows a moment later") */
        const char *w = c->kind == 'n' && !strcmp(x->tok[c->t0].w, "the") && !strcmp(x->tok[c->head].w, "same") ? "the_same"
                        : c->kind == 'w' ? chunk_word(x, k) : "";
        if (in_list(w, DOES)) does = true, follows |= !strcmp(w, "follows");
        else if (in_list(w, TOO)) too = true;
        else if (!cut && !in_list(w, JUST)) return;
        if (x->tok[c->head].neg) return;
    }
    if (!does) return;
    /* ("sits down on the bench. Brann follows and steps between her knees": after her, and what
     * he does there is said) */
    if (follows && !too) {
        static const char *const THERE[] = { "step", "walk", "come", "go", "stop", "stand", "kneel", "crouch", "drop", "halt", "move", "settle", "sit",
                                             "take", "lean", "pause", "linger", "hover", NULL };
        int k = cl->c1;
        while (k < x->nch && (x->ch[k].kind == 'p' ? x->tok[x->ch[k].t0].punct == ',' : word_at(x, k, x->nch, "and") || word_at(x, k, x->nch, "then"))) k++;
        if (k > cl->c1 && k < x->nch && x->ch[k].kind == 'w' && lem_in(&x->tok[x->ch[k].head].lem, THERE)) return;
    }
    for (int k = cl->c0 - 1; k >= x->sentC0 && x->ch[k].kind == 'w'; k--) too |= !strcmp(chunk_word(x, k), "so");
    /* "William kneels, and Mira follows": what he did, if it's a thing two can do ("opens the door
     * and she follows" isn't another door) */
    for (int j = x->out->count - 1; j >= 0 && follows && !too; j--) {
        const EmoteCmd *q = &x->out->cmds[j];
        if (q->actor != x->didBy || q->action == EA_LOOK) continue;
        if (!body_moves(q->action) && q->action != EA_BOW && q->action != EA_CURTSY) return;
        /* ("sits on the bench. William follows her": there, not onto it) */
        if (whom && (q->action == EA_SIT || q->action == EA_LIE || q->action == EA_KNEEL || q->action == EA_CROUCH || q->action == EA_STAND)) return;
        too = true;
    }
    int subj[MAX_SUBJ], ns = subject_actors(x, cl, subj);
    if (!ns) return;
    /* ("She beckons to him. He obeys": he goes to her, see process_clause) */
    for (int j = x->out->count - 1; j >= 0; j--) {
        const EmoteCmd *q = &x->out->cmds[j];
        if (q->action == EA_LOOK) continue;
        if (q->action == EA_BECKON && q->target.kind == ER_ACTOR && q->target.id == subj[0]) return;
        break;
    }
    int a0 = x->askedC0, a1 = x->askedC1;
    if (too || a1 <= a0) {
        a0 = x->didC0, a1 = x->didC1;
        if (ns == 1 && subj[0] == x->didBy) return;
    }
    if (a1 <= a0) return;
    int span[1][2] = { { a0, a1 } };
    if (!splice(x, cl, span, 1)) return;
    if (later) {
        boundary(x);
        x->pending += 0.6f;
    }
    cl->how = 0;
    cl->nsk = 0;
    cl->sw = cl->about = cl->from = -1;
    cl->nsubj = ns;
    memcpy(cl->subj, subj, sizeof cl->subj);
    cl->again = true;
    x->askedC0 = x->askedC1 = 0;
}

/* after clause cl: what "he does" would mean now */
static void note_done(Ctx *x, const Clause *cl, const SynSeg *g)
{
    int k = cl->c0;
    if (cl->how == 'a') k = cl->sk[cl->nsk - 1] + 1;
    while (k < cl->c1 && (skip_lead(x, &x->ch[k]) || (x->ch[k].kind == 'w' && in_list(chunk_word(x, k), MODALS)))) k++;
    if (k >= cl->c1 || g->form == SV_NONE || cl->again) return;
    if (cl->unreal && (g->link == EL_TO || g->modal)) {
        x->askedC0 = k;
        x->askedC1 = cl->c1;
    } else if (!cl->unreal && !cl->undone && !cl->governs && cl->nsubj > 0) {
        x->didC0 = k;
        x->didC1 = cl->c1;
        x->didBy = cl->subj[0];
    }
}

/* does it say somebody doesn't look at someone? "without looking at him", "never meets his eyes"
 * (but "not looking up" is still looking at what they're doing) */
static bool says_no_look(Ctx *x, const Clause *cls, const SynSeg *seg, int n)
{
    static const char *const LOOKS[] = { "look", "glance", "gaze", "peek", "meet", "face", NULL };
    for (int i = 0; i < n; i++) {
        bool denied = seg[i].fate == SF_NOT;
        int neg = -9;
        for (int k = cls[i].c0; k < cls[i].c1; k++) {
            const Tok *u = &x->tok[x->ch[k].head];
            if (u->neg || !strcmp(u->w, "never") || !strcmp(u->w, "not")) neg = k;
            if (x->ch[k].kind != 'w' || !lem_in(&u->lem, LOOKS) || !(denied || k - neg <= 3)) continue;
            for (int j = k + 1; j < cls[i].c1 && j <= k + 3; j++)
                if (x->ch[j].kind == 'n' && (x->ch[j].nk == NK_ACTOR || x->ch[j].nk == NK_PART)) return true;
        }
    }
    return false;
}

/* Puts what's written in another order than it's done into the order it's done: "Before leaving, she
 * waves" is a wave, then the leaving. g0/g1: the groups each clause's commands went in. */
static void in_order(Ctx *x, const SynSeg *seg, const int *g0, const int *g1, int n, int cmd0, int clause0)
{
    bool turned = false;
    for (int i = 1; i < n; i++) turned |= seg[i].step < seg[i - 1].step;
    if (!turned) return;
    EmoteScript *o = x->out;
    int map[EMOTE_MAX_CLAUSES], base = g0[0], top = 0, last = base;
    for (int g = 0; g < EMOTE_MAX_CLAUSES; g++) map[g] = g;
    for (int i = 0; i < n; i++) top = seg[i].step > top ? seg[i].step : top;
    for (int s = 0; s <= top; s++) {
        int len = 0;
        for (int i = 0; i < n;) {
            if (seg[i].step != s) { i++; continue; }
            int from = g0[i], to = g1[i];
            for (i++; i < n && seg[i].step == s; i++) to = g1[i];
            if (to < from) continue;   /* (nothing done in it) */
            for (int g = from; g <= to && g < EMOTE_MAX_CLAUSES; g++) map[g] = base + g - from;
            if (to - from + 1 > len) len = to - from + 1;
        }
        base += len;
        if (len) last = base - 1;
    }
    float delay[EMOTE_MAX_CLAUSES];
    memcpy(delay, o->delay, sizeof delay);
    for (int g = g0[0]; g <= last && g < EMOTE_MAX_CLAUSES; g++) delay[g] = 0.0f;
    for (int g = g0[0]; g <= x->group && g < EMOTE_MAX_CLAUSES; g++)
        if (o->delay[g] > 0.0f) delay[map[g]] = o->delay[g];
    memcpy(o->delay, delay, sizeof delay);
    for (int i = cmd0; i < o->count; i++) o->cmds[i].group = map[o->cmds[i].group];
    for (int i = clause0; i < o->clauseCount; i++) o->clauses[i].group = map[o->clauses[i].group];
    for (int i = cmd0 + 1; i < o->count; i++) {
        EmoteCmd c = o->cmds[i];
        int j = i;
        for (; j > cmd0 && o->cmds[j - 1].group > c.group; j--) o->cmds[j] = o->cmds[j - 1];
        o->cmds[j] = c;
    }
    x->group = last;
    o->groups = last + 1;
    x->groupUsed = true;
}

static void process_sentence(Ctx *x, int c0, int c1)
{
    if (emote_debug_chunks) dump_chunks(x, c0, c1);
    x->sentC0 = c0;
    Clause cls[MAX_CLAUSE_PER_SENT];
    SynSeg seg[MAX_CLAUSE_PER_SENT];
    int n = cut_sentence(x, c0, c1, cls, seg);
    boundary(x);
    memset(&x->sentTarget, 0, sizeof x->sentTarget);
    int clause0 = x->out->clauseCount, cmd0 = x->out->count;
    x->sentCmd0 = cmd0;
    for (int i = 0; i < n; i++) {
        uninvert(x, &cls[i]);
        passive_swap(x, &cls[i]);
    }
    for (int i = 0; i < n; i++) {
        detect_subject(x, &cls[i]);
        if (seg[i].ofObject && cls[i].about >= 0) cls[i].how = 0, cls[i].nsk = 0;   /* ("makes her | smile": she's named) */
        listed_subjects(x, cls, i);
    }
    read_verbs(x, cls, seg, n);
    syn_tree(seg, n);
    /* "The one who bows | is William": William bows */
    for (int i = 0; i < n; i++) {
        int a = cls[i].c1 - 1;
        if (seg[i].form == SV_NONE || !(word_at(x, cls[i].c0, c1, "is") || word_at(x, cls[i].c0, c1, "was")) || a != cls[i].c0 + 1 ||
            x->ch[a].kind != 'n' || x->ch[a].nk != NK_ACTOR || seg[i].parent < 0)
            continue;
        for (int j = 0; j < i; j++)
            if (seg[j].link == EL_WHO && seg[j].parent == seg[i].parent) {
                cls[j].about = a;
                cls[j].how = 0;
                cls[j].nsk = 0;
                if (word_at(x, cls[j].c0, c1, "who")) cls[j].c0++;
            }
    }
    bool question = c1 < x->nch && x->ch[c1].kind == 'p' && x->tok[x->ch[c1].head].punct == '?';
    for (int i = 0; i < n; i++) {
        cls[i].from = seg[i].from;
        if (seg[i].link == EL_AS_IF && word_at(x, cls[i].c0, c1, "if") && !question) continue;   /* (a likeness: said to be about no one) */
        cls[i].unreal = question || seg[i].fate == SF_TOLD || seg[i].fate == SF_PAST;
        cls[i].undone = seg[i].fate == SF_NOT;
        cls[i].really = seg[i].really;
        /* "but stays", "then stops": set against what's before it, not more about it */
        cls[i].acts = seg[i].form == SV_FINITE && cls[i].sw >= 0 &&
                      (word_at(x, cls[i].sw, c1, "but") ||
                       (word_at(x, cls[i].sw, c1, "then") && set_has_lem(&g_stay, &x->tok[x->ch[cls[i].c0].head].lem)));
        if (seg[i].link == EL_ON) join_on(x, &cls[whole_of(seg, i)], &cls[i]);
    }
    x->noLook = says_no_look(x, cls, seg, n);
    int rec[MAX_CLAUSE_PER_SENT], g0[MAX_CLAUSE_PER_SENT], g1[MAX_CLAUSE_PER_SENT];
    for (int i = 0; i < n; i++) {
        flush_quotes(x, x->tok[x->ch[cls[i].c0].t0].start);
        done_to(x, &cls[i]);
        does_so(x, cls, seg, i);
        same_again(x, cls, seg, n, &cls[i], i);
        if (cls[i].gap >= 0 && !cls[i].unreal && !cls[i].undone) fill_gap(x, &cls[i]);
        if (i > 0 && seg[i].step != seg[i - 1].step) boundary(x);
        int before = x->out->count, clausesBefore = x->out->clauseCount;
        g0[i] = x->group;
        /* "She looks at William, who nods": to her */
        int was = x->addressee, over = i;
        while (over >= 0 && seg[over].link != EL_WHO) over = seg[over].link == EL_AND ? seg[over].parent : -1;
        if (over >= 0) over = seg[over].parent;
        if (was < 0 && over >= 0 && over < i && cls[over].nsubj == 1) x->addressee = cls[over].subj[0];
        process_clause(x, cls, n, i);
        x->addressee = was;
        /* ("She hugs him. Having hugged him, she steps back": once is enough) */
        for (int j = before; j < x->out->count && seg[i].had; j++) {
            const EmoteCmd *c = &x->out->cmds[j];
            bool twice = false;
            for (int q = 0; q < before && !twice; q++) {
                const EmoteCmd *d = &x->out->cmds[q];
                twice = d->actor == c->actor && d->action == c->action && d->expr == c->expr && d->target.kind == c->target.kind && d->target.id == c->target.id;
            }
            if (!twice) continue;
            memmove(&x->out->cmds[j], &x->out->cmds[j + 1], sizeof x->out->cmds[0] * (size_t)(x->out->count - j - 1));
            x->out->count--;
            j--;
        }
        g1[i] = x->groupUsed ? x->group : x->group - 1;
        rec[i] = x->out->clauseCount > clausesBefore ? x->out->clauseCount - 1 : -1;
        note_done(x, &cls[i], &seg[i]);
        int on = i > 0 ? fronted_place(x, &cls[i - 1]) : -1;
        /* "On one, Brann lies back", "On the bench, she curls up": the posture is on that */
        for (int j = before; j < x->out->count && on >= 0; j++) {
            EmoteCmd *c = &x->out->cmds[j];
            if ((c->action == EA_SIT || c->action == EA_LIE || c->action == EA_KNEEL || c->action == EA_CROUCH) &&
                c->target.kind == ER_NONE && c->mode != EM_STOP && !c->implied) {
                c->target.kind = ER_PROP;
                c->target.id = on;
            }
        }
    }
    for (int i = 0; i < n; i++) {
        if (rec[i] < 0) continue;
        int p = seg[i].parent;
        while (p >= 0 && rec[p] < 0) p = seg[p].parent;
        x->out->clauses[rec[i]].parent = p >= 0 ? rec[p] : -1;
        x->out->clauses[rec[i]].link = p >= 0 ? seg[i].link : EL_MAIN;
    }
    in_order(x, seg, g0, g1, n, cmd0, clause0);
    /* "reaches out, pressing her boot against him", "reaches out to cup his face": the reach is
     * the hand (or foot) going to it, not a hand held out on its own first */
    for (int i = cmd0; i < x->out->count; i++) {
        const EmoteCmd *c = &x->out->cmds[i];
        if (c->action != EA_OFFER_HAND || c->implied) continue;
        bool then = false;
        for (int j = i + 1; j < x->out->count && !then; j++) {
            const EmoteCmd *d = &x->out->cmds[j];
            then = d->actor == c->actor && !d->implied && d->target.kind != ER_NONE && d->target.kind != ER_DIR &&
                   (d->action == EA_PLACE || d->action == EA_TOUCH || d->action == EA_STROKE || d->action == EA_HOLD ||
                    d->action == EA_PAT || d->action == EA_KISS);
        }
        if (!then) continue;
        memmove(&x->out->cmds[i], &x->out->cmds[i + 1], sizeof x->out->cmds[0] * (size_t)(x->out->count - i - 1));
        x->out->count--;
        i--;
    }
    /* "her fingers tight in his hair, enough to keep him near": the hand already holding a part
     * of him is what keeps him there, not a second hold of all of him (which would pull them
     * chest to chest) */
    for (int i = cmd0; i < x->out->count; i++) {
        const EmoteCmd *c = &x->out->cmds[i];
        if (c->action != EA_HOLD || c->implied || c->target.kind != ER_ACTOR || c->target.id == c->actor ||
            (c->target.part != EP_NONE && c->target.part != EP_BODY) || c->eff != EP_NONE)
            continue;
        bool part = false;
        for (int j = cmd0; j < i && !part; j++) {
            const EmoteCmd *d = &x->out->cmds[j];
            part = d->actor == c->actor && !d->implied && d->mode != EM_STOP && d->target.kind == ER_ACTOR &&
                   d->target.id == c->target.id && d->target.part != EP_NONE && d->target.part != EP_BODY &&
                   (d->action == EA_HOLD || d->action == EA_PLACE);
        }
        if (!part) continue;
        int cl = c->clause, who = c->actor;
        memmove(&x->out->cmds[i], &x->out->cmds[i + 1], sizeof x->out->cmds[0] * (size_t)(x->out->count - i - 1));
        x->out->count--;
        for (int j = i; j < x->out->count; j++)   /* (and the look that went with it) */
            if (x->out->cmds[j].implied && x->out->cmds[j].actor == who && x->out->cmds[j].clause == cl &&
                x->out->cmds[j].action == EA_LOOK) {
                memmove(&x->out->cmds[j], &x->out->cmds[j + 1], sizeof x->out->cmds[0] * (size_t)(x->out->count - j - 1));
                x->out->count--;
                break;
            }
        i--;
    }
    record_narration(x, c0, c1, clause0, cmd0);
}

static void process_action(Ctx *x, int s, int e)
{
    x->ntok = 0;
    x->nquote = x->quoteNext = 0;
    tokenize(x, s, e);
    apply_joins(x);
    join_middle(x);
    everyone_but(x);
    own_what(x);
    thing_in_hand(x);
    reword(x);
    for (int i = 0; i < x->ntok; i++) lemmas(x->tok[i].w, &x->tok[i].lem);
    /* "dodges to the left", "turns left": the side, no one leaves */
    for (int i = 1; i < x->ntok; i++) {
        static const char *const SIDE_OF[] = { "the", "his", "her", "your", "my", "their", "to", "on", "from", "further", "hard", "sharp", "slightly", NULL };
        const Tok *was = &x->tok[i - 1];
        if (strcmp(x->tok[i].w, "left") || was->punct) continue;
        bool theOne = i + 1 < x->ntok && !x->tok[i + 1].punct && (is_det(x->tok[i + 1].w) || pronoun(x->tok[i + 1].w));   /* ("then left the room") */
        if (in_list(was->w, SIDE_OF) || (!theOne && !is_func(was->w) && !pronoun(was->w) && is_verbish(was) && ends_with(was->w, "s")))
            x->tok[i].lem.n = 1;
    }
    mark_entities(x);
    build_chunks(x);
    for (int k = 1; k + 2 < x->nch; k++) {   /* "with a shake of her head": a headshake */
        Chunk *c = &x->ch[k];
        if (c->kind != 'n' || c->nk != NK_OTHER || strcmp(x->tok[c->head].w, "shake") || !word_at(x, k - 1, x->nch, "with") ||
            !word_at(x, k + 1, x->nch, "of") || x->ch[k + 2].kind != 'n' || x->ch[k + 2].nk != NK_PART)
            continue;
        int h = 0;
        while (LEX_ACTNOUNS[h].w && LEX_ACTNOUNS[h].a != EA_SHAKE_HEAD) h++;
        if (!LEX_ACTNOUNS[h].w || strncmp(x->tok[x->ch[k + 2].head].w, "head", 4)) continue;
        c->nk = NK_ACTNOUN;
        c->actnoun = h;
    }
    x->joinC = x->joinT = 0;
    x->askedC0 = x->askedC1 = x->didC0 = x->didC1 = 0;   /* (chunks of the last action) */
    boundary(x);
    int c = 0;
    while (c < x->nch) {
        int c1 = c;
        while (c1 < x->nch && !(x->ch[c1].kind == 'p' && strchr(".!?", x->tok[x->ch[c1].head].punct))) c1++;
        if (c1 > c) process_sentence(x, c, c1);
        c = c1 + 1;
    }
    flush_quotes(x, e + 1);
}

/* ------------------------------------------------------------------ who says it */

/* Something in text[a, b) that separates a quote from the clause next to it: a word, or a new
 * line (a new paragraph is usually someone else). */
static bool apart(const char *t, int a, int b)
{
    for (int i = a; i < b; i++)
        if (isalnum((unsigned char)t[i]) || t[i] == '\n') return true;
    return false;
}

static bool new_line_between(const char *t, int a, int b)
{
    for (int i = a; i < b; i++)
        if (t[i] == '\n') return true;
    return false;
}

/* A narrator's quotes belong to someone: the tag next to them ("...," Dorran says / Mira asks,
 * "..."), else whoever the paragraph was about just before ("Dorran grunts. \"Took you long
 * enough.\""), else just after. The adventurer only speaks when a tag says so. */
static void attribute_quotes(const char *text, const EmoteCast *cast, EmoteScript *out)
{
    int n = out->clauseCount, ord[EMOTE_MAX_CLAUSES];
    for (int i = 0; i < n; i++) {
        int j = i;
        while (j > 0 && out->clauses[ord[j - 1]].start > out->clauses[i].start) { ord[j] = ord[j - 1]; j--; }
        ord[j] = i;
    }
    for (int k = 0; k < n; k++) {
        EmoteClause *q = &out->clauses[ord[k]];
        if (!q->said || q->actor >= 0) continue;
        int qs = q->start, qe = q->start + q->len;
        const EmoteClause *prev = NULL, *next = NULL;
        for (int j = k - 1; j >= 0 && !prev; j--)
            if (!out->clauses[ord[j]].said) prev = &out->clauses[ord[j]];
        for (int j = k + 1; j < n && !next; j++)
            if (!out->clauses[ord[j]].said) next = &out->clauses[ord[j]];
        int who = -1;
        /* a tag after it: "...," she says / "...!" he shouts / "..." Dorran says */
        if (next && next->actor >= 0 && !apart(text, qe, next->start)) {
            bool comma = (qe > qs && text[qe - 1] == ',');
            for (int i = qe; i < next->start; i++) comma |= text[i] == ',';
            bool lower = islower((unsigned char)text[next->start]);
            if (next->status == ECS_SPEECH || comma || lower) who = next->actor;
        }
        /* a tag before it: Mira says, "..." */
        if (who < 0 && prev && prev->actor >= 0 && prev->status == ECS_SPEECH && !apart(text, prev->start + prev->len, qs))
            who = prev->actor;
        /* the beat before it in the paragraph, then the one after */
        for (int j = k - 1; j >= 0 && who < 0; j--) {
            const EmoteClause *c = &out->clauses[ord[j]];
            if (new_line_between(text, c->start + c->len, qs)) break;
            if (!c->said && c->actor >= 0 && !cast->actors[c->actor].player) who = c->actor;
        }
        for (int j = k + 1; j < n && who < 0; j++) {
            const EmoteClause *c = &out->clauses[ord[j]];
            if (new_line_between(text, qe, c->start)) break;
            if (!c->said && c->actor >= 0 && !cast->actors[c->actor].player) who = c->actor;
        }
        /* anyone before, then after */
        for (int j = k - 1; j >= 0 && who < 0; j--) {
            const EmoteClause *c = &out->clauses[ord[j]];
            if (!c->said && c->actor >= 0 && !cast->actors[c->actor].player) who = c->actor;
        }
        for (int j = k + 1; j < n && who < 0; j++) {
            const EmoteClause *c = &out->clauses[ord[j]];
            if (!c->said && c->actor >= 0 && !cast->actors[c->actor].player) who = c->actor;
        }
        q->actor = who;
    }
}

/* ------------------------------------------------------------------ entry point */


/* Does the clause say a word from the list (as a word of its own)? */
static bool clause_has(const char *text, const EmoteClause *cl, const char *const *words)
{
    for (int i = cl->start; i < cl->start + cl->len;) {
        while (i < cl->start + cl->len && !isalpha((unsigned char)text[i])) i++;
        int w0 = i;
        while (i < cl->start + cl->len && isalpha((unsigned char)text[i])) i++;
        char w[WLEN];
        lower_copy(w, WLEN, text + w0, i - w0);
        if (i > w0 && in_list(w, words)) return true;
    }
    return false;
}

static bool clause_says(const Ctx *x, const EmoteClause *cl, const char *const *words)
{
    return clause_has(x->text, cl, words);
}

/* "steps in closer": closer to someone. Whoever they lay hands on next ("steps closer and cups
 * your cheek"); not when what's next, or what they were turned to, is a thing ("strides over and
 * lifts the lid", "head cocked toward the door ... a step closer"); else, when it says closer,
 * whoever they're talking to. (Done at the end: a bare step is dropped when the next command says
 * where it goes, "walks over and kneels beside the chest".) */
/* "lets her gaze drift past you toward Wren ... before returning to you": what returns is the
 * gaze, not her. A clause with no subject of its own, opening on "returning", "drifting" or
 * "sliding" to someone, right after that one looked (in the same sentence), is a look. */
static void gaze_returns(Ctx *x)
{
    static const char *const GOES[] = { "returning", "drifting", "sliding", "flicking", "travelling", "traveling",
                                        "wandering", "settling", "darting", NULL };
    EmoteScript *o = x->out;
    for (int i = 1; i < o->count; i++) {
        EmoteCmd *c = &o->cmds[i];
        if ((c->action != EA_MOVE && c->action != EA_APPROACH) || c->target.kind != ER_ACTOR || c->target.part ||
            c->actor < 0 || c->clause < 0 || c->clause >= o->clauseCount)
            continue;
        const EmoteClause *cl = &o->clauses[c->clause];
        char w[WLEN];
        int n = 0;
        while (n < cl->len && isalpha((unsigned char)x->text[cl->start + n])) n++;
        lower_copy(w, WLEN, x->text + cl->start, n);
        if (!in_list(w, GOES)) continue;
        const EmoteCmd *p = NULL;
        for (int j = i - 1; j >= 0 && !p; j--)
            if (o->cmds[j].actor == c->actor && o->cmds[j].clause != c->clause) p = &o->cmds[j];
        if (!p || (p->action != EA_LOOK && p->action != EA_GLANCE) || p->clause < 0 || p->clause >= o->clauseCount) continue;
        const EmoteClause *pc = &o->clauses[p->clause];
        bool sentence = false;
        for (int k = pc->start + pc->len; k < cl->start; k++) sentence |= x->text[k] == '.' || x->text[k] == '\n';
        if (sentence) continue;
        c->action = EA_LOOK;
        c->rel = EREL_NONE;
        c->mode = EM_HOLD;
    }
}

/* "crosses to the bookshelf and kneels on the rug there": the rug where she's gone, not the
 * room's rug across the floor, so she kneels where she is */
static void there_postures(Ctx *x)
{
    EmoteScript *o = x->out;
    for (int i = 1; i < o->count; i++) {
        EmoteCmd *c = &o->cmds[i];
        if ((c->action != EA_SIT && c->action != EA_KNEEL && c->action != EA_LIE && c->action != EA_CROUCH) ||
            c->target.kind != ER_PROP || c->clause < 0 || c->clause >= o->clauseCount)
            continue;
        const EmoteClause *cl = &o->clauses[c->clause];
        bool there = false;
        for (int k = cl->start; k + 5 <= cl->start + cl->len && !there; k++)
            there = !strncmp(x->text + k, "there", 5) && (k == cl->start || !isalpha((unsigned char)x->text[k - 1])) &&
                    (k + 5 == cl->start + cl->len || !isalpha((unsigned char)x->text[k + 5]));
        if (!there) continue;
        const EmoteCmd *p = NULL;
        for (int j = i - 1; j >= 0 && !p; j--)
            if (o->cmds[j].actor == c->actor && !o->cmds[j].implied) p = &o->cmds[j];
        if (!p || p->group != c->group || (p->action != EA_MOVE && p->action != EA_APPROACH) ||
            p->target.kind != ER_PROP || p->target.id == c->target.id)
            continue;
        c->target.kind = ER_NONE;
        c->target.id = -1;
        c->rel = EREL_NONE;
        /* (and the look that went with it) */
        for (int j = i + 1; j < o->count; j++)
            if (o->cmds[j].implied && o->cmds[j].actor == c->actor && o->cmds[j].clause == c->clause &&
                o->cmds[j].action == EA_LOOK) {
                memmove(&o->cmds[j], &o->cmds[j + 1], sizeof o->cmds[0] * (size_t)(o->count - j - 1));
                o->count--;
                break;
            }
    }
}

/* "he holds out his arms, and she steps into them", "falls into his arms": that's a hug, and it's
 * her the arms were held out to */
static void into_arms(Ctx *x)
{
    static const char *const INTO[] = { "into", NULL };
    EmoteScript *o = x->out;
    for (int i = 0; i < o->count; i++) {
        EmoteCmd *c = &o->cmds[i];
        if ((c->action != EA_MOVE && c->action != EA_LEAN && c->action != EA_APPROACH) || c->target.kind != ER_ACTOR ||
            c->target.id == c->actor || c->target.part != EP_ARM || c->clause < 0 || c->clause >= o->clauseCount ||
            !clause_says(x, &o->clauses[c->clause], INTO))
            continue;
        int who = c->target.id;
        c->action = EA_HUG;
        c->mode = EM_ONCE;
        c->rel = EREL_NONE;
        c->near = 0;
        c->target.part = EP_NONE;
        c->target.side = ES_ANY;
        for (int j = i - 1; j >= 0 && o->cmds[j].group + 1 >= c->group; j--) {
            EmoteCmd *p = &o->cmds[j];
            if (p->actor != who || p->action != EA_OFFER_HAND || p->eff != EP_ARM) continue;
            for (int k = j; k < i; k++)
                if (o->cmds[k].actor == who && o->cmds[k].clause == p->clause && o->cmds[k].target.kind == ER_ACTOR)
                    o->cmds[k].target.id = c->actor;
            break;
        }
    }
}

/* "shuts one eye": the other one stays open */
static void one_eye(Ctx *x)
{
    static const char *const EYE[] = { "eye", NULL };
    EmoteScript *o = x->out;
    for (int i = 0; i < o->count; i++) {
        EmoteCmd *c = &o->cmds[i];
        if (c->action == EA_EXPRESS && c->expr == EE_CLOSED && c->clause >= 0 && c->clause < o->clauseCount &&
            clause_says(x, &o->clauses[c->clause], EYE))
            c->expr = EE_WINK;
    }
}

/* "took one step nearer", "takes a cautious step toward you": one step, not the whole way (n=1) */
static void single_steps(Ctx *x)
{
    static const char *const ONE[] = { "a", "one", "another", "single", NULL };
    static const char *const STEP[] = { "step", "stride", "pace", NULL };
    EmoteScript *o = x->out;
    for (int i = 0; i < o->count; i++) {
        EmoteCmd *c = &o->cmds[i];
        if (c->count || c->clause < 0 || c->clause >= o->clauseCount) continue;
        if (c->action != EA_APPROACH && !(c->action == EA_MOVE && c->rel == EREL_TO && c->target.kind == ER_ACTOR)) continue;
        const EmoteClause *cl = &o->clauses[c->clause];
        char w[4][WLEN] = { "", "", "", "" };   /* the last few words */
        bool one = false;
        for (int k = cl->start; k <= cl->start + cl->len && !one;) {
            while (k < cl->start + cl->len && !isalpha((unsigned char)x->text[k])) k++;
            int n = 0;
            while (k + n < cl->start + cl->len && isalpha((unsigned char)x->text[k + n])) n++;
            if (!n) break;
            memmove(w[0], w[1], sizeof w[0] * 3);
            lower_copy(w[3], WLEN, x->text + k, n);
            k += n;
            if (in_list(w[3], STEP))
                for (int j = 0; j < 3 && !one; j++) one = in_list(w[j], ONE);
        }
        if (one) c->count = 1;
    }
}

static void approach_targets(Ctx *x)
{
    static const char *const CLOSER[] = { "closer", "nearer", "close", "closes", "closing", "closed", "in", "over", NULL };
    EmoteScript *o = x->out;
    for (int i = 0; i < o->count; i++) {
        EmoteCmd *c = &o->cmds[i];
        /* "steps back around to the front": of whoever they were dealing with last (the one they
         * stepped behind), else whoever they're talking to */
        if (c->action == EA_MOVE && c->target.kind == ER_NONE && c->actor >= 0 &&
            (c->rel == EREL_FRONT || c->rel == EREL_BEHIND || c->rel == EREL_NEXT_TO)) {
            int who = -1;
            for (int j = i - 1; j >= 0 && who < 0; j--) {
                const EmoteCmd *d = &o->cmds[j];
                if (d->actor == c->actor && d->target.kind == ER_ACTOR && d->target.id != c->actor) who = d->target.id;
            }
            if (who < 0) who = addressee_for(x, c->actor);
            if (who >= 0) {
                c->target.kind = ER_ACTOR;
                c->target.id = who;
            }
            continue;
        }
        if (c->action != EA_APPROACH || c->target.kind != ER_NONE || c->actor < 0) continue;
        int who = -1;
        bool thing = false;
        for (int j = i + 1; j < o->count && who < 0 && !thing; j++) {
            const EmoteCmd *d = &o->cmds[j];
            if (d->group > c->group + 1) break;
            if (d->actor != c->actor || d->target.kind == ER_NONE || d->target.kind == ER_DIR) continue;
            if (d->target.kind == ER_ACTOR && d->target.id != c->actor) who = d->target.id;
            else if (d->target.kind != ER_ACTOR) thing = true;
        }
        for (int j = i - 1; j >= 0 && who < 0 && !thing; j--) {
            const EmoteCmd *d = &o->cmds[j];
            if (d->actor != c->actor || d->target.kind == ER_NONE || d->target.kind == ER_DIR) continue;
            /* (a thing in their hand, turned between the fingers and looked at, isn't where
             * they're going: "turns the mug in his fingers ... rises and steps too close") */
            bool inHand = false;
            for (int k = 0; k <= j && !inHand; k++)
                inHand = o->cmds[k].actor == c->actor && o->cmds[k].action == EA_HOLD && o->cmds[k].target.kind == ER_PROP &&
                         d->target.kind == ER_PROP && o->cmds[k].target.id == d->target.id;
            if (inHand) continue;
            /* ("slides off the table and takes a step nearer": the table is where they come from) */
            if (d->action == EA_STAND && d->target.kind != ER_ACTOR) continue;
            if (d->target.kind != ER_ACTOR) thing = true;
            /* ("waves at William and comes over": to him, not the one it's told to) */
            else if (d->target.id != c->actor && c->clause >= 0 && d->clause >= 0 && c->clause < o->clauseCount && d->clause < o->clauseCount) {
                const EmoteClause *from = &o->clauses[d->clause], *to = &o->clauses[c->clause];
                bool one = from->start <= to->start;
                for (int k = from->start; k < to->start && one; k++) one = !strchr(".!?;\"", x->text[k]);
                if (one) who = d->target.id;
            }
            break;
        }
        if (thing) continue;
        if (who < 0 && c->clause >= 0 && clause_says(x, &o->clauses[c->clause], CLOSER)) who = addressee_for(x, c->actor);
        /* "Mira doesn't look away from you as you approach": in her own message, you come to her */
        if (who < 0 && x->me >= 0 && c->actor == x->you && c->actor != x->me) who = x->me;
        if (who < 0) continue;
        c->target.kind = ER_ACTOR;
        c->target.id = who;
    }
}

/* Text between from and to: quoted parts are speech, the rest is actions. */
static void split_quotes(Ctx *x, int from, int to)
{
    const char *text = x->text;
    int i = from, segStart = from;
    while (i <= to) {
        int ql = 0;
        char m = 0;
        if (i < to) {
            if (text[i] == '"') { m = '"'; ql = 1; }
            else if ((unsigned char)text[i] >= 0x80 && utf8_mark(text + i, to - i, &ql) == '"') m = '"';
        }
        if (m || i == to) {
            if (i > segStart) process_action(x, segStart, i);
            if (i == to) break;
            int q0 = i + ql, q1 = q0, cl = 1;
            while (q1 < to) {
                int l;
                if (text[q1] == '"') { cl = 1; break; }
                if ((unsigned char)text[q1] >= 0x80 && utf8_mark(text + q1, to - q1, &l) == '"') { cl = 3; break; }
                q1++;
            }
            speech(x, q0, q1, true);
            i = q1 < to ? q1 + cl : to;
            segStart = i;
            continue;
        }
        i++;
    }
}

/* ------------------------------------------------------------------ the conversation */

void emote_context_init(EmoteContext *c)
{
    memset(c, 0, sizeof *c);
    for (int a = 0; a < EMOTE_MAX_ACTORS; a++) c->partner[a] = c->poseOn[a] = c->handOn[a] = c->handOn2[a] = c->propOn[a] = c->fiddle[a] = -1;
    c->lastSubj = -1;
}

static bool body_cmd(EmoteAction a)
{
    switch (a) {
    case EA_STAND: case EA_SIT: case EA_KNEEL: case EA_CROUCH: case EA_LIE: case EA_CRAWL: case EA_LEAN: case EA_SLUMP:
    case EA_COWER: case EA_MOVE: case EA_APPROACH: case EA_RETREAT: case EA_PACE: case EA_CIRCLE:
        return true;
    default:
        return false;
    }
}

/* "his shoulders hit the floorboards" from someone lying on it (or pushed down onto it just now): the
 * floor, where she is, not a wall to get up and lean on */
static void still_lying(EmoteScript *out, const EmoteContext *cx)
{
    for (int i = 0; i < out->count; i++) {
        const EmoteCmd *c = &out->cmds[i];
        int a = c->actor;
        if (c->action != EA_LIE || c->mode == EM_STOP || c->target.kind != ER_SURFACE || c->target.id == EMS_FLOOR || a < 0 ||
            a >= EMOTE_MAX_ACTORS)
            continue;
        bool lying = cx->pose[a] == EPOSE_LIE;
        for (int j = 0; j < i; j++) {
            const EmoteCmd *m = &out->cmds[j];
            if (m->mode == EM_STOP) continue;
            if (m->action == EA_PUSH && m->rel == EREL_DOWN && m->target.kind == ER_ACTOR && m->target.id == a) lying = true;
            else if (m->actor == a && m->action == EA_LIE) lying = true;
            else if (m->actor == a && body_cmd(m->action)) lying = false;
        }
        if (!lying) continue;
        memmove(&out->cmds[i], &out->cmds[i + 1], sizeof out->cmds[0] * (size_t)(out->count - i - 1));
        out->count--;
        i--;
    }
}

/* how a command leaves someone's body */
static void note_pose(EmoteContext *cx, const EmoteCmd *c)
{
    if (c->actor < 0 || c->actor >= EMOTE_MAX_ACTORS || c->mode == EM_STOP) return;
    int a = c->actor;
    bool person = c->target.kind == ER_ACTOR && c->target.id != a;
    /* "pushes her to the floor": she's lying there now (whoever does the pushing) */
    if (c->action == EA_PUSH && c->rel == EREL_DOWN && person && c->target.id < EMOTE_MAX_ACTORS &&
        (c->target.part == EP_NONE || c->target.part == EP_BODY || c->target.part == EP_CHEST || c->target.part == EP_SHOULDER)) {
        cx->pose[c->target.id] = EPOSE_LIE;
        cx->poseOn[c->target.id] = -1;
        cx->upOn[c->target.id] = false;
        return;
    }
    /* "straightening", "eases back", "reaches his ear" from a seat, on the knees, astride: they stay */
    if (c->weak && cx->pose[a] != EPOSE_STAND && cx->pose[a] != EPOSE_BENT &&
        (c->action == EA_STAND || c->action == EA_MOVE || c->action == EA_APPROACH || c->action == EA_RETREAT))
        return;
    if (c->action != EA_STAND || c->rel != EREL_NONE || cx->pose[a] != EPOSE_STAND) cx->upOn[a] = c->action == EA_STAND && c->rel == EREL_ON;
    switch (c->action) {
    case EA_STAND: case EA_MOVE: case EA_APPROACH: case EA_RETREAT: case EA_PACE: case EA_CIRCLE:
        cx->pose[a] = EPOSE_STAND;
        break;
    case EA_KNEEL: case EA_CROUCH: case EA_COWER: cx->pose[a] = EPOSE_KNEEL; break;
    case EA_CRAWL: cx->pose[a] = EPOSE_FOURS; break;
    case EA_LIE: cx->pose[a] = EPOSE_LIE; break;
    case EA_SIT:
        cx->pose[a] = person && c->rel == EREL_ON ? EPOSE_ASTRIDE : EPOSE_SIT;
        cx->poseOn[a] = cx->pose[a] == EPOSE_ASTRIDE ? c->target.id : -1;
        return;
    case EA_LEAN:
        /* bent over a table or a crate (not leaning back on it, or against a wall) */
        if (c->target.kind == ER_PROP && (c->rel == EREL_FRONT || c->intensity >= 1.3f)) cx->pose[a] = EPOSE_BENT;
        break;
    default:
        return;
    }
    cx->poseOn[a] = -1;
}

static int position_with(const EmoteContext *cx, int a)
{
    for (int k = 0; k < cx->npos; k++)
        if (cx->pos[k].actor == a || cx->pos[k].partner == a) return k;
    return -1;
}

static EmoteCmd position_cmd(const EmotePosition *p, EmoteMode mode)
{
    EmoteCmd c;
    memset(&c, 0, sizeof c);
    c.action = EA_BEHAVIOUR;
    c.ext = p->beh;
    c.actor = p->actor;
    c.target.kind = ER_ACTOR;
    c.target.id = p->partner;
    c.mode = mode;
    c.intensity = c.speed = 1.0f;
    c.clause = -1;
    return c;
}

typedef struct CmdOut { EmoteCmd *v; int n; } CmdOut;

static void put_cmd(CmdOut *o, const EmoteCmd *c)
{
    if (o->n < EMOTE_MAX_CMDS) o->v[o->n++] = *c;
}

/* someone got up or went elsewhere: what the position held them in (the head where it was, the
 * hands on the other, the rhythm) lets go; their own posture is what the text says next */
static void end_position(EmoteContext *cx, int k, const EmoteCmd *at, const EmoteCast *cast, CmdOut *o)
{
    EmoteCmd inv = position_cmd(&cx->pos[k], EM_STOP), lines[32];
    int n = emote_behaviour_lines(&inv, cast, false, lines, 32, NULL);
    for (int i = 0; i < n; i++) {
        /* kneeling in close for it ("near"), and it's over without their going anywhere: back to
         * kneeling an ordinary way off, out from between the other's knees */
        if (lines[i].action == EA_KNEEL && lines[i].near > 0.0f && !(body_cmd(at->action) && at->actor == lines[i].actor) &&
            cx->pose[lines[i].actor] == EPOSE_KNEEL) {
            lines[i].near = 0.0f;
            lines[i].group = at->group;
            lines[i].clause = at->clause;
            lines[i].implied = true;
            lines[i].mode = EM_HOLD;
            put_cmd(o, &lines[i]);
            continue;
        }
        if (body_cmd(lines[i].action) || lines[i].action == EA_LOOK) continue;
        lines[i].group = at->group;
        lines[i].clause = at->clause;
        lines[i].implied = true;
        lines[i].mode = EM_STOP;
        put_cmd(o, &lines[i]);
    }
    cx->pos[k] = cx->pos[--cx->npos];
}

/* the position "sex" means here, from how the two of them are: who does it (*actor) to whom */
static int pick_position(const EmoteContext *cx, int *actor, int *partner, bool *told)
{
    int a = *actor, t = *partner;
    *told = true;
    int riding = emote_behaviour_find("riding"), behind = emote_behaviour_find("from_behind");
    if (cx->pose[t] == EPOSE_ASTRIDE && cx->poseOn[t] == a) { *actor = t; *partner = a; return riding; }
    if (cx->pose[a] == EPOSE_ASTRIDE && cx->poseOn[a] == t) return riding;
    if (cx->pose[t] == EPOSE_BENT || cx->pose[t] == EPOSE_FOURS) return behind;
    if (cx->pose[a] == EPOSE_BENT || cx->pose[a] == EPOSE_FOURS) { *actor = t; *partner = a; return behind; }
    if (cx->pose[t] == EPOSE_LIE) return riding;
    if (cx->pose[a] == EPOSE_LIE) { *actor = t; *partner = a; return riding; }
    *told = false;   /* nothing says how: from behind, the likeliest */
    return behind;
}

/* the position these two are in together, -1 */
static int pair_position(const EmoteContext *cx, int a, int b)
{
    for (int k = 0; k < cx->npos; k++)
        if ((cx->pos[k].actor == a && cx->pos[k].partner == b) || (cx->pos[k].actor == b && cx->pos[k].partner == a)) return k;
    return -1;
}

/* is either of them in a position with someone other than the other one? */
static bool other_position(const EmoteContext *cx, int a, int b)
{
    for (int k = 0; k < cx->npos; k++) {
        const EmotePosition *p = &cx->pos[k];
        bool hasA = p->actor == a || p->partner == a, hasB = p->actor == b || p->partner == b;
        if (hasA != hasB) return true;
    }
    return false;
}

/* a position's rhythm again (its loop lines), as strong and quick as `c` says; one loop per line
 * however many times a message says it */
static void tempo(EmoteContext *cx, int k, const EmoteCmd *c, const EmoteCast *cast, CmdOut *o)
{
    EmoteCmd inv = position_cmd(&cx->pos[k], EM_ONCE);
    EmoteCmd lines[32];
    inv.intensity = c->intensity;
    inv.speed = c->speed;
    /* ("keeps stroking her with his left hand": that hand) */
    if (c->actor == inv.actor && (c->effSide == ES_LEFT || c->effSide == ES_RIGHT)) inv.effSide = c->effSide;
    int n = emote_behaviour_lines(&inv, cast, true, lines, 32, NULL);
    for (int l = 0; l < n && l < 32; l++) {
        lines[l].group = c->group;
        lines[l].clause = c->clause;
        lines[l].implied = c->implied;
        bool merged = false;
        for (int j = 0; j < o->n && !merged; j++) {
            EmoteCmd *p = &o->v[j];
            if (p->group != c->group || p->actor != lines[l].actor || p->action != lines[l].action ||
                p->ext != lines[l].ext || p->mode != lines[l].mode)
                continue;
            if (lines[l].intensity > p->intensity) p->intensity = lines[l].intensity;
            if (lines[l].speed > p->speed) p->speed = lines[l].speed;
            merged = true;
        }
        if (!merged) put_cmd(o, &lines[l]);
    }
}

/* Positions with the conversation so far: starting one (and ending what either of them was in),
 * "keeps going" / "faster" (tempo) playing its rhythm again, "sex" picked from how they are, and
 * someone getting up or walking off ending theirs. Runs before the behaviours are expanded. */
/* "goes round to the far side of the bed, sitting on its edge", "pulls the stool nearer,
 * sitting with his elbows on his knees": a posture with nothing to be on, just after going to (or pulling
 * over) something it fits, is on that. */
/* the lying down at i is sitting on its seat, leaning back ("sprawls on the chair") */
static void sit_back(EmoteScript *out, int i)
{
    EmoteCmd *c = &out->cmds[i];
    c->action = EA_SIT;
    c->rel = EREL_NONE;
    if (out->count >= EMOTE_MAX_CMDS) return;
    memmove(&out->cmds[i + 2], &out->cmds[i + 1], sizeof out->cmds[0] * (size_t)(out->count - i - 1));
    out->count++;
    EmoteCmd *l = &out->cmds[i + 1];
    *l = *c;
    l->action = EA_LEAN;
    l->target.kind = ER_DIR;
    l->target.id = ED_BACK;
    l->target.part = EP_NONE;
    l->target.side = ES_ANY;
    l->implied = true;
}

static void posture_props(EmoteScript *out, const EmoteCast *cast, const char *text)
{
    for (int i = 0; i < out->count; i++) {
        EmoteCmd *c = &out->cmds[i];
        /* "tugs her down onto the stool next to him", "shoves him onto the chest", "pushes her down
         * onto the bed": the one moved ends up on it: sitting (pulled down), lying on something to
         * lie on (pushed), or else sitting on it, leaning back */
        /* "pushes her down onto the floor": down is the floor already */
        if (c->action == EA_PUSH && c->rel == EREL_DOWN && c->obj.kind == ER_SURFACE && c->obj.id == EMS_FLOOR) {
            c->obj.kind = ER_NONE;
            c->obj.id = -1;
        }
        /* "pulls her down to her knees (in front of you)": kneeling is where it puts them */
        if ((c->action == EA_PUSH || c->action == EA_PULL) && c->rel == EREL_DOWN && c->mode != EM_STOP &&
            c->target.kind == ER_ACTOR && c->target.id != c->actor && c->obj.kind != ER_PROP && c->clause >= 0 &&
            c->clause < out->clauseCount && clause_has(text, &out->clauses[c->clause], (const char *const[]){ "knees", "knee", NULL }) &&
            out->count < EMOTE_MAX_CMDS) {
            int who = c->target.id;
            EmoteRef by = c->obj;
            memset(&c->obj, 0, sizeof c->obj);
            c->obj.id = -1;
            memmove(&out->cmds[i + 1], &out->cmds[i], sizeof out->cmds[0] * (size_t)(out->count - i));
            out->count++;
            c = &out->cmds[++i];
            *c = (EmoteCmd){ .actor = who, .action = EA_KNEEL, .mode = EM_HOLD, .group = c->group, .clause = c->clause,
                             .intensity = 1.0f, .speed = 1.0f };
            c->obj.id = -1;
            c->target.id = -1;
            if (by.kind == ER_ACTOR && by.id != who) {
                c->target = by;
                c->target.part = EP_NONE;
                c->target.side = ES_ANY;
                c->rel = EREL_FRONT;
            }
            continue;
        }
        /* "climbs onto the table", "stands on the crate": up on it, on their feet. Climbing (weak)
         * onto a bed or a stool is getting on it, not standing on it. Nobody stands on a shelf. */
        if (c->action == EA_STAND && c->mode != EM_STOP && c->rel == EREL_ON) {
            const EmotePropDef *p = c->target.kind == ER_PROP && c->target.id >= 0 && c->target.id < cast->propCount ? &cast->props[c->target.id] : NULL;
            bool soft = p && (strstr(p->name, "bed") || strstr(p->name, "couch") || strstr(p->name, "sofa") || strstr(p->name, "mattress"));
            bool stool = p && (p->flags & (EMOTE_PROP_SEAT | EMOTE_PROP_SURFACE)) == EMOTE_PROP_SEAT;
            if (p && c->weak && (soft || stool)) {
                c->action = EA_SIT;
                c->rel = EREL_NONE;
            } else if (!p || !(p->flags & (EMOTE_PROP_SEAT | EMOTE_PROP_SURFACE))) {
                c->rel = EREL_NONE;
                c->target = (EmoteRef){ .kind = ER_NONE, .id = -1 };
            }
            c->weak = false;
        }
        /* "pulls herself onto the crate": up onto it, sitting */
        if ((c->action == EA_PUSH || c->action == EA_PULL) && c->mode != EM_STOP && c->target.kind == ER_PROP &&
            c->target.id >= 0 && c->target.id < cast->propCount && (cast->props[c->target.id].flags & EMOTE_PROP_SEAT) &&
            c->clause >= 0 && c->clause < out->clauseCount &&
            clause_has(text, &out->clauses[c->clause], (const char *const[]){ "herself", "himself", "themselves", "themself",
                                                                               "myself", "yourself", NULL })) {
            c->action = EA_SIT;
            c->mode = EM_HOLD;
            c->rel = EREL_NONE;
            c->count = 0;
            c->target.part = EP_NONE;
            c->target.side = ES_ANY;
            continue;
        }
        if ((c->action == EA_PUSH || c->action == EA_PULL) && c->mode != EM_STOP && c->target.kind == ER_ACTOR &&
            c->target.id != c->actor && c->obj.kind == ER_PROP && c->obj.id >= 0 && c->obj.id < cast->propCount &&
            c->mode != EM_HOLD && (cast->props[c->obj.id].flags & EMOTE_PROP_SEAT) &&
            (c->rel == EREL_DOWN || (c->rel == EREL_AGAINST && c->clause >= 0 && c->clause < out->clauseCount &&
                                     clause_has(text, &out->clauses[c->clause], (const char *const[]){ "onto", "upon", NULL })))) {
            static const char *const PULLW[] = { "pull", "pulls", "pulled", "pulling", "draw", "draws", "drew", "drawing", "tug",
                                                 "tugs", "tugged", "tugging", "ease", "eases", "eased", "easing", "guide", "guides",
                                                 "guided", "guiding", "lower", "lowers", "lowered", "lowering", "set", "sets", "setting",
                                                 "sit", "sits", "sat", "sitting", "seat", "seats", "seated", "seating", "perch", "perches",
                                                 "perched", "perching", "plop", "plops", "plopped", "settle", "settles", "settled", NULL };
            bool pulled = c->clause >= 0 && c->clause < out->clauseCount && clause_has(text, &out->clauses[c->clause], PULLW);
            bool lie = !pulled && (cast->props[c->obj.id].flags & EMOTE_PROP_LIE);
            int who = c->target.id;
            EmoteRef on = c->obj;
            /* the push itself, and then where it puts them */
            c->rel = EREL_DOWN;
            if (c->clause >= 0 && c->clause < out->clauseCount &&
                clause_has(text, &out->clauses[c->clause], (const char *const[]){ "pull", "pulls", "pulled", "pulling", "drag", "drags", "dragged", "dragging", "draw",
                                                                                   "draws", "drew", "drawing", "tug", "tugs", "tugged", "tugging", NULL }))
                c->action = EA_PULL;
            if (out->count < EMOTE_MAX_CMDS) {
                memmove(&out->cmds[i + 1], &out->cmds[i], sizeof out->cmds[0] * (size_t)(out->count - i));
                out->count++;
                c = &out->cmds[++i];
            }
            *c = (EmoteCmd){ .actor = who, .action = lie ? EA_LIE : EA_SIT, .mode = EM_HOLD, .group = c->group, .clause = c->clause,
                             .intensity = 1.0f, .speed = 1.0f };
            c->target = on;
            c->target.part = EP_NONE;
            c->target.side = ES_ANY;
            c->obj.kind = ER_NONE;
            c->obj.id = -1;
            c->implied = false;
            if (!pulled && !lie) sit_back(out, i);
            continue;
        }
        /* "rolls onto her side", "lies on her back": their own way of lying, not someone to lie
         * on (whoever "her" was read as) */
        if (c->action == EA_LIE && c->target.kind == ER_ACTOR && c->rel == EREL_NONE) {
            c->target.kind = ER_NONE;
            c->target.id = -1;
            c->target.part = EP_NONE;
            c->target.side = ES_ANY;
        }
        /* "his back slams against the wall": no one lies on a wall; leaning back on it */
        if (c->action == EA_LIE && c->mode != EM_STOP && c->target.kind == ER_SURFACE && c->target.id != EMS_FLOOR) {
            c->action = EA_LEAN;
            c->rel = EREL_AGAINST;
            continue;
        }
        /* "sprawls on the chair": no one lies on a chair or a stool; they sit, leaning back */
        if (c->action == EA_LIE && c->mode != EM_STOP && c->target.kind == ER_PROP && c->target.id >= 0 &&
            c->target.id < cast->propCount && !(cast->props[c->target.id].flags & EMOTE_PROP_LIE) &&
            (cast->props[c->target.id].flags & EMOTE_PROP_SEAT)) {
            sit_back(out, i);
            continue;
        }
        /* (nor "drops onto the stool, sprawling": the sprawl is how they sit on it) */
        if (c->action == EA_LIE && c->mode != EM_STOP && c->target.kind == ER_NONE && i > 0) {
            int j = i - 1;
            while (j >= 0 && out->cmds[j].group == c->group && out->cmds[j].actor == c->actor &&
                   (out->cmds[j].action == EA_LOOK || out->cmds[j].action == EA_EXPRESS))
                j--;
            const EmoteCmd *m = j >= 0 ? &out->cmds[j] : NULL;
            if (m && m->group == c->group && m->actor == c->actor && m->action == EA_SIT && m->mode != EM_STOP &&
                m->target.kind == ER_PROP && m->target.id >= 0 && m->target.id < cast->propCount &&
                !(cast->props[m->target.id].flags & EMOTE_PROP_LIE)) {
                memmove(&out->cmds[i], &out->cmds[i + 1], sizeof out->cmds[0] * (size_t)(out->count - i - 1));
                out->count--;
                if (out->count < EMOTE_MAX_CMDS) {
                    memmove(&out->cmds[j + 2], &out->cmds[j + 1], sizeof out->cmds[0] * (size_t)(out->count - j - 1));
                    out->count++;
                    EmoteCmd *l = &out->cmds[j + 1];
                    *l = *m;
                    l->action = EA_LEAN;
                    l->rel = EREL_NONE;
                    l->target = (EmoteRef){ .kind = ER_DIR, .id = ED_BACK, .part = EP_NONE, .side = ES_ANY };
                    l->implied = true;
                }
                i--;
                continue;
            }
        }
        if ((c->action != EA_SIT && c->action != EA_LIE && c->action != EA_KNEEL) || c->mode == EM_STOP || c->target.kind != ER_NONE)
            continue;
        unsigned need = c->action == EA_SIT ? EMOTE_PROP_SEAT : EMOTE_PROP_LIE;
        for (int j = i - 1; j >= 0; j--) {
            const EmoteCmd *m = &out->cmds[j];
            if (m->group < c->group - 1) break;
            if (m->actor != c->actor) continue;
            bool goes = ((m->action == EA_MOVE || m->action == EA_APPROACH) && (m->rel == EREL_NONE || m->rel == EREL_TO)) ||
                        m->action == EA_PULL;
            if (!goes) {
                if (m->action == EA_LOOK || m->action == EA_GLANCE || m->action == EA_EXPRESS) continue;
                break;
            }
            if (m->target.kind == ER_PROP && m->target.id >= 0 && m->target.id < cast->propCount &&
                (cast->props[m->target.id].flags & need)) {
                c->target = m->target;
                c->target.part = EP_NONE;
                c->target.side = ES_ANY;
            } else if (c->action == EA_LIE && m->target.kind == ER_PROP && m->target.id >= 0 && m->target.id < cast->propCount &&
                       (cast->props[m->target.id].flags & EMOTE_PROP_SEAT)) {
                /* "heads back to her chair and sprawls": on the chair, leaning back */
                c->target = m->target;
                c->target.part = EP_NONE;
                c->target.side = ES_ANY;
                sit_back(out, i);
            }
            break;
        }
    }
}

/* "oral" from someone bent over a table: they stay so, and the other comes to
 * their head (oral_bent) */
static int oral_as(const EmoteContext *cx, int actor, int beh)
{
    static int oral = -2, bent = -2, lying = -2;
    if (oral == -2 || bent == -2 || lying == -2 || beh < 0) {
        oral = emote_behaviour_find("oral");
        bent = emote_behaviour_find("oral_bent");
        lying = emote_behaviour_find("oral_lying");
    }
    if (beh != oral || actor < 0 || actor >= EMOTE_MAX_ACTORS) return beh;
    /* (and from someone lying down: the other comes astride their face) */
    if (cx->pose[actor] == EPOSE_LIE && lying >= 0) return lying;
    return cx->pose[actor] == EPOSE_BENT && bent >= 0 ? bent : beh;
}

/* between someone's breasts: astride their chest when they lie down */
static int breasts_as(const EmoteContext *cx, int target, int beh)
{
    static int up = -2, lying = -2;
    if (up == -2 || lying == -2 || beh < 0) { up = emote_behaviour_find("breasts"); lying = emote_behaviour_find("breasts_lying"); }
    if (beh != up || lying < 0 || target < 0 || target >= EMOTE_MAX_ACTORS) return beh;
    return cx->pose[target] == EPOSE_LIE ? lying : beh;
}

static bool oral_beh(int beh)
{
    return beh >= 0 && (beh == emote_behaviour_find("oral") || beh == emote_behaviour_find("oral_bent") ||
                        beh == emote_behaviour_find("oral_lying"));
}

/* Everything from group g on, a group later: room for something done before it. */
static void group_later(EmoteScript *s, int g)
{
    if (s->groups >= EMOTE_MAX_CLAUSES) return;
    for (int k = 0; k < s->count; k++)
        if (s->cmds[k].group >= g) s->cmds[k].group++;
    for (int k = 0; k < s->clauseCount; k++)
        if (s->clauses[k].group > g) s->clauses[k].group++;   /* (said before group g: still before all of it) */
    for (int k = 0; k < s->narrCount; k++) {
        EmoteNarration *n = &s->narr[k];
        if (n->group > g) n->group++;                         /* (and what's told with it starts with it) */
        if (n->lastGroup >= g) n->lastGroup++;
    }
    for (int k = s->groups; k > g + 1; k--) s->delay[k] = s->delay[k - 1];
    s->delay[g + 1] = 0.0f;
    s->groups++;
}

/* "He turns the mug slowly between his fingers ... then he rises and steps closer": it stays on the
 * table, someone else's to pick up, unless he's drunk from it or taken it up since. */
static void leave_behind(EmoteScript *out, EmoteContext *cx)
{
    bool sat[EMOTE_MAX_ACTORS];
    for (int a = 0; a < EMOTE_MAX_ACTORS; a++) sat[a] = cx->pose[a] == EPOSE_SIT;
    for (int i = 0; i < out->count; i++) {
        EmoteCmd *c = &out->cmds[i];
        int a = c->actor;
        if (a < 0 || a >= EMOTE_MAX_ACTORS || c->mode == EM_STOP) continue;
        bool up = c->action == EA_STAND || (sat[a] && !c->weak && (c->action == EA_MOVE || c->action == EA_APPROACH || c->action == EA_CIRCLE));
        int thing = cx->fiddle[a];
        if (thing >= 0) {
            bool named = (c->target.kind == ER_PROP && c->target.id == thing) || (c->obj.kind == ER_PROP && c->obj.id == thing);
            if (named || c->action == EA_DRINK) {
                if (c->action != EA_LOOK && c->action != EA_GLANCE) cx->fiddle[a] = -1;
            } else if (up && !c->implied && out->count < EMOTE_MAX_CMDS) {
                EmoteCmd k = { .actor = a, .action = EA_RELEASE, .mode = EM_ONCE, .intensity = 1.0f, .speed = 1.0f, .group = c->group, .clause = c->clause };
                k.target.id = -1;
                k.obj.kind = ER_PROP;
                k.obj.id = thing;
                int g = c->group;
                group_later(out, g);
                memmove(&out->cmds[i + 1], &out->cmds[i], sizeof out->cmds[0] * (size_t)(out->count - i));
                out->cmds[i++] = k;
                out->count++;
                cx->fiddle[a] = -1;
                c = &out->cmds[i];
            }
        }
        if (up) sat[a] = false;
        if (c->action == EA_SIT) sat[a] = true;
        if (c->action == EA_HOLD && c->mode == EM_HOLD && c->eff == EP_FINGER && c->target.kind == ER_PROP) cx->fiddle[a] = c->target.id;
    }
}

static void positions(EmoteScript *out, const EmoteCast *cast, EmoteContext *cx)
{
    static EmoteCmd buf[EMOTE_MAX_CMDS];
    CmdOut o = { buf, 0 };
    for (int i = 0; i < out->count; i++) {
        EmoteCmd c = out->cmds[i];
        bool person = c.target.kind == ER_ACTOR && c.target.id >= 0 && c.target.id < EMOTE_MAX_ACTORS && c.target.id != c.actor;
        if (c.actor < 0 || c.actor >= EMOTE_MAX_ACTORS) { put_cmd(&o, &c); continue; }
        if (c.action == EA_SEX) {
            if (c.mode == EM_STOP) continue;
            /* the two of them in one already: its rhythm again; and one that only says so by
             * itself (n=1) from someone in a position goes on with that one, whoever the part
             * named was read as */
            int k = person ? pair_position(cx, c.actor, c.target.id) : -1;
            if (k < 0 && c.count == 1) k = position_with(cx, c.actor);
            if (k >= 0) { tempo(cx, k, &c, cast, &o); continue; }
            if (!person) continue;
            int a = c.actor, t = c.target.id;
            bool told;
            int beh = pick_position(cx, &a, &t, &told);
            if (beh < 0) continue;
            /* n=1: only when how they are says which (not "pushes in closer") */
            if (c.count == 1 && !told) continue;
            c.count = 0;
            c.action = EA_BEHAVIOUR;
            c.ext = beh;
            c.actor = a;
            c.target.id = t;
            c.mode = EM_ONCE;
        }
        /* What the bodies do starts one too: a mouth on someone's groin is oral, a hand working it
         * stroking, when neither of them is in a position yet (the two of them in that one
         * already: its rhythm again; in another: it's only what it is). One stroke (n=1, a hand
         * at their laces) isn't working it. */
        /* "I go down on him too, her mouth still on me": not the one whose mouth is on me, but the
         * one my hand's on */
        if (person && c.mode != EM_STOP && !c.implied && c.target.part == EP_GROIN && c.action == EA_KISS) {
            int k = pair_position(cx, c.actor, c.target.id);
            EmoteRef on = cx->touchOn[c.actor];
            if (k >= 0 && oral_beh(cx->pos[k].beh) && cx->pos[k].actor == c.target.id && cx->pos[k].partner == c.actor &&
                on.kind == ER_ACTOR && on.id >= 0 && on.id < EMOTE_MAX_ACTORS && on.id != c.actor && on.id != c.target.id &&
                (on.part == EP_GROIN || on.part == EP_HIP))
                c.target.id = on.id;
        }
        if (person && c.mode != EM_STOP && !c.implied && c.target.part == EP_GROIN &&
            (c.action == EA_KISS || (c.action == EA_STROKE && c.eff != EP_FOOT && c.count != 1))) {
            int want = emote_behaviour_find(c.action == EA_KISS ? "oral" : "stroking");
            want = oral_as(cx, c.actor, want);
            int k = pair_position(cx, c.actor, c.target.id);
            if (want >= 0 && k >= 0 && cx->pos[k].beh == want) {
                c.action = EA_TEMPO;
            } else if (want >= 0 && k >= 0 && c.action == EA_KISS && !oral_beh(cx->pos[k].beh)) {
                /* in something else together, and now the mouth goes on them ("the chest was a
                 * start; now lower"): that's what they're doing now */
                c.action = EA_BEHAVIOUR;
                c.ext = want;
                c.mode = EM_ONCE;
                c.eff = EP_NONE;
                c.effSide = ES_ANY;
            } else if (want >= 0 && k < 0 && position_with(cx, c.target.id) < 0 &&
                       (position_with(cx, c.actor) < 0 || c.action == EA_KISS)) {
                /* (a mouth on someone while in something with someone else: "I go down on him
                 * too, her mouth still on me", the other one comes to it) */
                /* (the hand it says: "with my left hand", for the stroke in it) */
                EmoteSide hand = c.action == EA_STROKE && (c.effSide == ES_LEFT || c.effSide == ES_RIGHT) ? c.effSide : ES_ANY;
                c.action = EA_BEHAVIOUR;
                c.ext = want;
                c.mode = EM_ONCE;
                c.eff = EP_NONE;
                c.effSide = hand;
            }
        }
        /* "steps between your knees", and you're sitting: they part to make room */
        if (c.action == EA_MOVE && c.rel == EREL_BETWEEN && person && c.mode != EM_STOP && !c.implied &&
            (c.target.part == EP_LEG || c.target.part == EP_KNEE) && cx->pose[c.target.id] == EPOSE_SIT) {
            EmoteCmd k = { 0 };
            k.action = EA_PIECE;
            k.ext = emote_piece_find("knees_apart");
            k.actor = c.target.id;
            k.target.id = k.obj.id = -1;
            k.mode = EM_HOLD;
            k.intensity = k.speed = 1.0f;
            k.group = c.group;
            k.clause = c.clause;
            k.implied = true;
            put_cmd(&o, &c);
            if (k.ext >= 0) put_cmd(&o, &k);
            k.action = EA_LOOK;   /* (and it's them they've come to) */
            k.ext = 0;
            k.actor = c.actor;
            k.target.kind = ER_ACTOR;
            k.target.id = c.target.id;
            put_cmd(&o, &k);
            note_pose(cx, &c);
            continue;
        }
        /* the hips of someone in a position ("her hips sway against his", "rolls his hips
         * forward"): its rhythm, as well as the move itself */
        if (c.action == EA_PIECE && !c.implied && c.mode != EM_STOP &&
            (c.ext == emote_piece_find("hip_roll") || c.ext == emote_piece_find("hip_thrust"))) {
            int k = person ? pair_position(cx, c.actor, c.target.id) : -1;
            if (k < 0) k = position_with(cx, c.actor);
            if (k >= 0) {
                put_cmd(&o, &c);
                tempo(cx, k, &c, cast, &o);
                continue;
            }
        }
        /* sitting on someone's face, mouth or head while in a position with them: not a seat */
        if (c.action == EA_SIT && person && c.mode != EM_STOP &&
            (c.target.part == EP_FACE || c.target.part == EP_MOUTH || c.target.part == EP_HEAD)) {
            int k = pair_position(cx, c.actor, c.target.id);
            if (k >= 0) tempo(cx, k, &c, cast, &o);
            continue;
        }
        if (c.action == EA_BEHAVIOUR) c.ext = oral_as(cx, c.actor, c.ext);
        if (c.action == EA_BEHAVIOUR && person) c.ext = breasts_as(cx, c.target.id, c.ext);
        const EmoteBehaviour *b = c.action == EA_BEHAVIOUR ? emote_behaviour_get(c.ext) : NULL;
        if (b && b->position && c.mode != EM_STOP) {
            if (!person) continue;   /* a position needs two */
            /* aimed at the face, mouth or head: not astride them; their rhythm if they're in something */
            if (c.target.part == EP_FACE || c.target.part == EP_MOUTH || c.target.part == EP_HEAD) {
                if (pair_position(cx, c.actor, c.target.id) < 0) continue;
                c.action = EA_TEMPO;
                b = NULL;
            }
        }
        if (b && b->position && c.mode != EM_STOP) {
            c.target.part = EP_NONE;
            c.target.side = ES_ANY;
            int k = position_with(cx, c.actor);
            if (k >= 0 && cx->pos[k].beh == c.ext &&
                ((cx->pos[k].actor == c.actor && cx->pos[k].partner == c.target.id) ||
                 (cx->pos[k].actor == c.target.id && cx->pos[k].partner == c.actor))) {
                c.action = EA_TEMPO;   /* already in it: its rhythm again */
            } else if (other_position(cx, c.actor, c.target.id) ||
                       (pair_position(cx, c.actor, c.target.id) >= 0 && c.ext == emote_behaviour_find("stroking"))) {
                /* (a hand on them as well, while in something else together: "using my hands as
                 * well" doesn't take a mouth off them) */
                /* one of them is in a position with someone else: this one's touches, and nobody
                 * moves out of the other one */
                EmoteCmd lines[32];
                int n = emote_behaviour_lines(&c, cast, false, lines, 32, NULL);
                for (int l = 0; l < n && l < 32; l++) {
                    /* (whoever of the two isn't in anything else comes over for it: to the head
                     * of someone bent over the table, with someone else behind them) */
                    if (body_cmd(lines[l].action) && (lines[l].actor < 0 || lines[l].actor >= EMOTE_MAX_ACTORS ||
                                                      position_with(cx, lines[l].actor) >= 0 || !oral_beh(c.ext)))
                        continue;
                    lines[l].group = c.group;
                    lines[l].clause = c.clause;
                    put_cmd(&o, &lines[l]);
                }
                continue;
            } else {
                for (int k2; (k2 = position_with(cx, c.actor)) >= 0;) end_position(cx, k2, &c, cast, &o);
                for (int k2; (k2 = position_with(cx, c.target.id)) >= 0;) end_position(cx, k2, &c, cast, &o);
                if (cx->npos < EMOTE_MAX_POSITIONS) cx->pos[cx->npos++] = (EmotePosition){ c.ext, c.actor, c.target.id };
                /* kneeling in front of him in the same breath as the position: the position kneels her (when
                 * it puts her somewhere itself: a hand on him leaves "steps close" as it was) */
                EmoteCmd own[32];
                int nown = emote_behaviour_lines(&c, cast, false, own, 32, NULL);
                bool places = false;
                for (int l = 0; l < nown && l < 32; l++) places |= own[l].actor == c.actor && body_cmd(own[l].action);
                EmoteAction ownBody = EA_NONE;
                for (int l = 0; l < nown && l < 32; l++)
                    if (own[l].actor == c.actor && body_cmd(own[l].action) && ownBody == EA_NONE) ownBody = own[l].action;
                for (int j = o.n - 1; j >= 0 && places; j--) {
                    const EmoteCmd *p = &o.v[j];
                    /* (or just "gets on my knees", the position kneeling her there itself) */
                    if (p->actor == c.actor && body_cmd(p->action) && p->mode != EM_STOP &&
                        ((p->target.kind == ER_ACTOR && p->target.id == c.target.id) ||
                         (p->target.kind == ER_NONE && p->action == ownBody && !p->implied))) {
                        memmove(&o.v[j], &o.v[j + 1], sizeof o.v[0] * (size_t)(o.n - j - 1));
                        o.n--;
                    }
                }
                EmoteCmd lines[32];
                int n = emote_behaviour_lines(&c, cast, false, lines, 32, NULL);
                /* astride someone who's standing: they sit down first ("climbs into his lap") */
                for (int l = 0; l < n && l < 32; l++) {
                    const EmoteCmd *ln = &lines[l];
                    if (ln->action != EA_SIT || ln->rel != EREL_ON || ln->target.kind != ER_ACTOR) continue;
                    int under = ln->target.id;
                    if (under < 0 || under >= EMOTE_MAX_ACTORS || cx->pose[under] != EPOSE_STAND) continue;
                    EmoteCmd sit;
                    memset(&sit, 0, sizeof sit);
                    sit.action = EA_SIT;
                    sit.actor = under;
                    sit.target.kind = ER_NONE;
                    sit.mode = EM_HOLD;
                    sit.intensity = sit.speed = 1.0f;
                    sit.group = c.group;
                    sit.clause = c.clause;
                    sit.implied = true;
                    put_cmd(&o, &sit);
                    note_pose(cx, &sit);
                }
                put_cmd(&o, &c);
                for (int l = 0; l < n && l < 32; l++) note_pose(cx, &lines[l]);
                continue;
            }
        }
        if (c.action == EA_TEMPO) {
            int k = person ? pair_position(cx, c.actor, c.target.id) : -1;
            if (k < 0) k = position_with(cx, c.actor);
            if (k < 0 && person) k = position_with(cx, c.target.id);
            if (k < 0) continue;   /* nothing to go on with */
            tempo(cx, k, &c, cast, &o);
            continue;
        }
        /* the one whose mouth is on someone: the head is the rhythm's, so a head thrown back or a
         * tilt mid-way would pull it off ("she lets her head fall back" is the other one's); and
         * no one in a position turns around */
        if (!c.implied && c.mode != EM_STOP &&
            (c.action == EA_RAISE_HEAD || c.action == EA_TILT_HEAD || c.action == EA_LOWER_HEAD ||
             c.action == EA_SHAKE_HEAD || c.action == EA_TURN || c.action == EA_THINK || c.action == EA_SCRATCH_HEAD)) {
            bool busy = c.action == EA_TURN && position_with(cx, c.actor) >= 0;
            for (int k = 0; k < cx->npos && !busy; k++) busy = cx->pos[k].actor == c.actor && oral_beh(cx->pos[k].beh);
            if (busy) continue;
        }
        /* "his chest rests against her knee" while her mouth's on him: the bodies are where the
         * position has them; and the one who set it up going to the other ("draws him back
         * against her", "comes in tighter", from close up behind already) is there already ("drapes herself
         * over his back" is a lean of its own) */
        if (!c.implied && c.mode != EM_STOP && person &&
            (c.action == EA_LEAN || (c.action == EA_MOVE && (c.rel == EREL_TO || c.rel == EREL_NONE)) || c.action == EA_PULL)) {
            int k = pair_position(cx, c.actor, c.target.id);
            bool bare = c.action == EA_MOVE || c.target.part == EP_NONE || c.target.part == EP_BODY ||
                        (c.action == EA_PULL && (c.target.part == EP_HIP || c.target.part == EP_WAIST));
            if (k >= 0 && cx->pos[k].actor == c.actor && (bare || (c.action == EA_LEAN && oral_beh(cx->pos[k].beh)))) continue;
        }
        /* "hops down": off the table they're stood on, or just up from where they sit */
        if (c.action == EA_STAND && c.rel == EREL_DOWN && !cx->upOn[c.actor]) c.rel = EREL_NONE;
        if (body_cmd(c.action) && !c.implied && c.mode != EM_STOP && c.target.kind == ER_NONE) {
            int k = position_with(cx, c.actor);
            /* "pulling back just enough to speak", "eases back, letting him breathe" (or from
             * where they sit): not off them */
            if (k >= 0 && (c.action == EA_RETREAT || c.action == EA_MOVE) &&
                (c.intensity < 0.9f || cx->pose[c.actor] == EPOSE_SIT))
                continue;
            /* "then sinks down again": onto them, not onto the nearest seat */
            if (k >= 0 && (c.action == EA_SIT || c.action == EA_SLUMP || c.action == EA_LIE)) {
                tempo(cx, k, &c, cast, &o);
                continue;
            }
            /* "he sways, then steadies himself on his feet", standing over her: he's still
             * standing, still in it */
            if (k >= 0 && ((c.action == EA_STAND && cx->pose[c.actor] == EPOSE_STAND) ||
                           (c.action == EA_KNEEL && cx->pose[c.actor] == EPOSE_KNEEL)))
                continue;
            /* "gets on his knees to get a better angle", a hand working someone: down where he
             * is, the hand still at it */
            if (k >= 0 && (c.action == EA_KNEEL || c.action == EA_CROUCH) && cx->pos[k].actor == c.actor &&
                cx->pos[k].beh == emote_behaviour_find("stroking")) {
                note_pose(cx, &c);
                put_cmd(&o, &c);
                continue;
            }
        }
        if (body_cmd(c.action) && !c.implied) {
            /* getting up or going somewhere else ends a position; moving in on the other one
             * ("kneels in front of her", "steps closer to him") doesn't */
            for (int k = cx->npos - 1; k >= 0 && c.mode != EM_STOP; k--) {
                if (cx->pos[k].actor != c.actor && cx->pos[k].partner != c.actor) continue;
                int other = cx->pos[k].actor == c.actor ? cx->pos[k].partner : cx->pos[k].actor;
                bool toThem = c.target.kind == ER_ACTOR && c.target.id == other;
                /* ("leaning closer", "leans back": still in it, bent a little) */
                bool lean = c.action == EA_LEAN && (c.target.kind == ER_NONE || c.target.kind == ER_DIR);
                if (!toThem && !lean) end_position(cx, k, &c, cast, &o);
            }
            note_pose(cx, &c);
        }
        if (c.action == EA_PUSH && c.rel == EREL_DOWN && !c.implied) note_pose(cx, &c);   /* (the one pushed down) */
        put_cmd(&o, &c);
    }
    memcpy(out->cmds, buf, sizeof buf[0] * (size_t)o.n);
    out->count = o.n;
}

/* "turns to leave", "gets up to go": as far as the door, and whoever wants to stop them can */
static void meant_to_leave(EmoteScript *out, const char *text)
{
    static const char *const MEANT[] = { "to leave", "to go", "to exit", "to depart", "to walk out", "to head out" };
    for (int i = 0; i < out->count; i++) {
        EmoteCmd *c = &out->cmds[i];
        if (c->action != EA_MOVE || c->rel != EREL_PAST || c->target.kind != ER_SURFACE || c->target.id != EMS_DOOR || c->clause < 0 ||
            c->clause >= out->clauseCount)
            continue;
        const EmoteClause *cl = &out->clauses[c->clause];
        const char *from = text + (cl->start >= 3 ? cl->start - 3 : 0), *end = text + cl->start + cl->len;
        for (int k = 0; k < 6; k++) {
            const char *at = strstr(from, MEANT[k]);
            if (at && at < end) c->rel = EREL_TO;
        }
        /* ("walks to the door to leave": there already) */
        if (c->rel == EREL_TO && i > 0 && out->cmds[i - 1].action == EA_MOVE && out->cmds[i - 1].actor == c->actor && out->cmds[i - 1].rel == EREL_TO &&
            out->cmds[i - 1].target.kind == ER_SURFACE && out->cmds[i - 1].target.id == EMS_DOOR) {
            memmove(c, c + 1, sizeof *c * (size_t)(out->count - i - 1));
            out->count--;
            i--;
        }
    }
}

/* ---- *emphasis*
 *
 * Asterisks are for actions ("*She waves.* Hello") and for stress ("That was *very* good"), and a
 * reply written as prose, with what's said in quotes, has only the second kind: one stressed word in
 * a line of speech must not turn the prose into speech and the speech into actions. */

/* the last byte before i (going back over blanks), or 0 at the start of the text */
static unsigned char solid_before(const char *t, int i)
{
    while (i > 0 && (t[i - 1] == ' ' || t[i - 1] == '\t')) i--;
    return i > 0 ? (unsigned char)t[i - 1] : 0;
}

/* Is what's at i a new start (the first thing said, or after a full stop, a line's end, a dash)? */
static bool fresh_start(const char *t, int i)
{
    unsigned char c = solid_before(t, i);
    if (!c || strchr(".!?\"\n\r", c)) return true;
    while (i > 0 && (t[i - 1] == ' ' || t[i - 1] == '\t')) i--;
    const unsigned char *u = (const unsigned char *)t;
    return i >= 3 && u[i - 3] == 0xE2 && u[i - 2] == 0x80 &&
           (u[i - 1] == 0x9C || u[i - 1] == 0x9D || u[i - 1] == 0xA6 || u[i - 1] == 0x93 || u[i - 1] == 0x94);   /* quotes, ellipsis, dashes */
}

/* one word that's a sound or a gesture made in the middle of talking: "*Cough*-that's water", "*sighs* Fine" */
static bool noise_word(const char *t, int from, int to)
{
    static const char *const NOISE[] = { "cough", "sigh", "gasp", "gulp", "laugh", "chuckle", "giggle", "sniff", "sniffle", "sob", "yawn", "groan",
                                         "hiccup", "burp", "snort", "sneeze", "smile", "grin", "smirk", "wink", "nod", "shrug", "wave", "blush",
                                         "shudder", "shiver", NULL };
    char w[16];
    int n = to - from;
    if (n < 3 || n >= (int)sizeof w) return false;
    for (int i = 0; i < n; i++) {
        if (!isalpha((unsigned char)t[from + i])) return false;
        w[i] = (char)tolower((unsigned char)t[from + i]);
    }
    w[n] = 0;
    if (w[n - 1] == 's') w[n - 1] = 0;
    return in_list(w, NOISE);
}

typedef struct { int a, b, c, d; bool said, stress; } StarPair;   /* t[a, b) and t[c, d): its asterisks */

/* The text with the asterisks that only stress a word blanked out (the same length, so every place
 * in it stays put), or NULL if there are none. prose: what's outside asterisks and quotes is told
 * (a narrator, or anyone who quotes what they say), not said. */
static char *without_stress(const char *t, bool prose)
{
    enum { MAX_PAIRS = 128 };
    int len = (int)strlen(t), n = 0, open = -1, openEnd = 0;
    if (!strchr(t, '*')) return NULL;
    StarPair *sp = calloc(MAX_PAIRS, sizeof *sp);
    if (!sp) return NULL;
    /* the pairs: those within one line of speech, then those outside speech (an action's own
     * asterisks can have speech between them) */
    int q0 = -1;
    bool toldPlain = false;   /* words outside both quotes and asterisks */
    for (int i = 0; i <= len && n < MAX_PAIRS;) {
        if (i == len) break;
        if (open < 0 && quote_mark(t, i, len)) {
            int ql = t[i] == '"' ? 1 : 3, q1 = i + ql, runs = 0;
            q0 = q1;
            while (q1 < len && !quote_mark(t, q1, len)) {
                if (t[q1] == '*' && t[q1 - 1] != '*') runs++;
                q1++;
            }
            if (q1 < len && runs % 2 == 0) {
                for (int k = q0; k < q1 && runs > 0 && n < MAX_PAIRS;) {
                    if (t[k] != '*') { k++; continue; }
                    StarPair p = { .a = k, .said = true };
                    while (t[k] == '*') k++;
                    p.b = k;
                    while (t[k] != '*') k++;
                    p.c = k;
                    while (k < q1 && t[k] == '*') k++;
                    p.d = k;
                    sp[n++] = p;
                }
                i = q1 + (t[q1] == '"' ? 1 : 3);
                continue;
            }
            i = q0;
            continue;
        }
        if (t[i] == '*') {
            int e = i;
            while (e < len && t[e] == '*') e++;
            if (open < 0) {
                open = i;
                openEnd = e;
            } else {
                sp[n++] = (StarPair){ .a = open, .b = openEnd, .c = i, .d = e };
                open = -1;
            }
            i = e;
            continue;
        }
        if (open < 0 && isalpha((unsigned char)t[i])) toldPlain = true;
        i++;
    }
    bool acts = false, any = false;   /* acts: actions between asterisks, outside speech */
    for (int k = 0; k < n; k++) {
        StarPair *p = &sp[k];
        if (p->said || !prose) {
            acts |= !p->said;
            continue;
        }
        /* told: "She was *so* tired", a word or three in the middle of a sentence */
        int words = 0;
        for (int i = p->b; i < p->c; i++) words += !isspace((unsigned char)t[i]) && (i == p->b || isspace((unsigned char)t[i - 1]));
        unsigned char was = solid_before(t, p->a), next = (unsigned char)t[p->d];
        int f = p->d;
        while (t[f] == ' ') f++;
        p->stress = words <= 3 && (isalpha(was) || was == ',') && ((next && strchr(".,;:!?'-", next)) || islower((unsigned char)t[f]));
        for (int i = p->b; i < p->c && p->stress; i++) p->stress = !quote_mark(t, i, p->c) && t[i] != '\n';
        acts |= !p->stress;
        toldPlain |= p->stress;
    }
    for (int k = 0; k < n; k++) {
        StarPair *p = &sp[k];
        bool noise = p->said && noise_word(t, p->b, p->c) && fresh_start(t, p->a) && !(t[p->d] && strchr(".,;:!?", t[p->d]));
        if (noise) p->stress = false;
        else if (p->said && toldPlain && !acts && prose) p->stress = true;   /* prose: nothing's done between asterisks */
        else if (p->said) {
            /* "Hi! *waves* Come in.": an action put in between what's said stands by itself;
             * "That's *my* bench", "*Never* do that", "Stop. *Now*." are said */
            int i = p->d, words = 0;
            for (int j = p->b; j < p->c; j++) words += !isspace((unsigned char)t[j]) && (j == p->b || isspace((unsigned char)t[j - 1]));
            bool glued = t[i] && (strchr(".,;:!?'-", t[i]) || isalpha((unsigned char)t[i]));
            while (t[i] == ' ') i++;
            bool fresh = fresh_start(t, p->a), low = islower((unsigned char)t[p->b]);
            bool nextFresh = !t[i] || quote_mark(t, i, len + 3) || isupper((unsigned char)t[i]);
            bool sentence = !low && words >= 2 && p->c > p->b && strchr(".!?", t[p->c - 1]) != NULL;   /* "Hi *She waves.* there" */
            p->stress = !(fresh && !glued && (low || (nextFresh && words >= 2))) && !sentence;
        }
        any |= p->stress;
    }
    char *out = NULL;
    if (any && (out = malloc((size_t)len + 1)) != NULL) {
        memcpy(out, t, (size_t)len + 1);
        for (int k = 0; k < n; k++)
            if (sp[k].stress) {
                memset(out + sp[k].a, ' ', (size_t)(sp[k].b - sp[k].a));
                memset(out + sp[k].c, ' ', (size_t)(sp[k].d - sp[k].c));
            }
    }
    free(sp);
    return out;
}

static void parse_text(const char *text, const EmoteCast *cast, EmoteContext *cx, EmoteScript *out);

void emote_parse(const char *text, const EmoteCast *cast, EmoteScript *out)
{
    emote_parse_in(text, cast, NULL, out);
}

void emote_parse_in(const char *text, const EmoteCast *cast, EmoteContext *cx, EmoteScript *out)
{
    memset(out, 0, sizeof *out);
    if (!text || !cast) return;
    bool quotes = false;
    int len = (int)strlen(text);
    for (int i = 0; i < len && !quotes; i++) quotes = quote_mark(text, i, len);
    char *plain = without_stress(text, cast->speaker < 0 || quotes);
    parse_text(plain ? plain : text, cast, cx, out);
    free(plain);
}

static void parse_text(const char *text, const EmoteCast *cast, EmoteContext *cx, EmoteScript *out)
{
    lex_init();
    Ctx *x = calloc(1, sizeof *x);
    if (!x) return;
    x->text = text;
    x->cast = cast;
    x->out = out;
    x->addressee = -1;
    x->lastProp = -1;
    for (int a = 0; a < EMOTE_MAX_ACTORS; a++) x->propOn[a] = -1;
    x->lastSurface = EMS_NONE;
    x->lastPropBy = -1;
    x->lastPropSaid = 0;
    x->nsaid = 0;
    x->lastPartActor = -1;
    x->handOwner = -1;
    x->clauseIdx = -1;
    for (int i = 0; i < EMOTE_MAX_ACTORS; i++) x->held[i] = x->partner[i] = x->handOn[i] = -1;
    x->ownPartActor = -1;
    x->didBy = -1;
    x->lastSubj = -1;
    x->youNamedClause = -9;
    x->thingsClause = -9;
    x->lastGroin = -1;
    if (cx) {
        memcpy(x->partner, cx->partner, sizeof x->partner);
        memcpy(x->handOn, cx->handOn, sizeof x->handOn);
        memcpy(x->propOn, cx->propOn, sizeof x->propOn);
        memcpy(x->touchOn, cx->touchOn, sizeof x->touchOn);
        memcpy(x->carried, cx->recent, sizeof x->carried);
        x->ncarried = cx->nrecent;
        x->youNamed = cast->speaker < 0 && cx->youNamed;
        x->lastSubj = cast->speaker < 0 ? cx->lastSubj : -1;
        for (int a = 0; a < EMOTE_MAX_ACTORS; a++) x->alsoPg[a] = cx->alsoCalled[a];
        for (int k = 0; k < cx->npos; k++) {
            int a = cx->pos[k].actor, b = cx->pos[k].partner;
            if (a < 0 || b < 0 || a >= EMOTE_MAX_ACTORS || b >= EMOTE_MAX_ACTORS) continue;
            x->partner[a] = b;
            x->partner[b] = a;
            x->inPos[a] = x->inPos[b] = true;
        }
    }
    if (cast->speaker >= 0) {
        /* "I", "my", "me", "myself", "I'm" in what they do (not what they say: "*He winces*
         * "I need a minute""): written in the first person */
        bool anyStar = strchr(text, '*') != NULL, inStar = false, inQuote = false;
        for (const char *q = text; *q && !x->firstPerson;) {
            if (*q == '*') { inStar = !inStar; q++; continue; }
            if (*q == '"') { inQuote = !inQuote; q++; continue; }
            if (quote_mark(q, 0, 3)) { inQuote = (unsigned char)q[2] == 0x9C; q += 3; continue; }   /* (curly ones say which way) */
            if (!isalpha((unsigned char)*q)) { q++; continue; }
            const char *w = q;
            while (isalpha((unsigned char)*q)) q++;
            if (inQuote || (anyStar && !inStar)) continue;
            char lw[8] = { 0 };
            size_t n = (size_t)(q - w);
            for (size_t k = 0; k < n && k < 7; k++) lw[k] = (char)tolower((unsigned char)w[k]);
            x->firstPerson = (n == 1 && *w == 'I') || (n < 7 && (!strcmp(lw, "my") || !strcmp(lw, "me") || !strcmp(lw, "myself")));
        }
    }

    int players = -1, firstNpc = -1;
    for (int a = 0; a < cast->actorCount; a++) {
        if (cast->actors[a].player && players < 0) players = a;
        if (!cast->actors[a].player && firstNpc < 0) firstNpc = a;
    }
    x->me = cast->speaker;
    if (cast->speaker < 0) x->you = players;
    else if (cast->listener >= 0) x->you = cast->listener;
    /* a character's own message in a chat with a player: "you" is the player, even when the
     * character last touched someone else (in a group, Mira's hand on Wren's arm doesn't make
     * Wren the "you" of Mira's next message) */
    else if (players >= 0 && players != x->me) x->you = players;
    else if (x->me >= 0 && x->partner[x->me] >= 0 && x->partner[x->me] != x->me && x->partner[x->me] < cast->actorCount)
        x->you = x->partner[x->me];   /* whoever they were just with */
    else {
        x->you = -1;
        for (int a = 0; a < cast->actorCount && x->you < 0; a++)
            if (a != cast->speaker && cast->actors[a].player) x->you = a;
        for (int a = 0; a < cast->actorCount && x->you < 0; a++)
            if (a != cast->speaker) x->you = a;
    }
    x->deflt = cast->speaker >= 0 ? cast->speaker : firstNpc >= 0 ? firstNpc : (cast->actorCount ? 0 : -1);
    if (x->you >= 0) push_recent(x, x->you);

    /* names before aliases, so the box's own name beats "box" as another word for a crate */
    for (int a = 0; a < cast->actorCount; a++) add_ent(x, 'a', a, cast->actors[a].name);
    for (int p = 0; p < cast->propCount; p++) add_ent(x, 'p', p, cast->props[p].name);
    for (int a = 0; a < cast->actorCount; a++) add_ent_list(x, 'a', a, cast->actors[a].aliases);
    for (int p = 0; p < cast->propCount; p++) add_ent_list(x, 'p', p, cast->props[p].aliases);
    /* and what they are, said shorter: "the swordmaster" for a "wandering swordmaster" */
    for (int a = 0; a < cast->actorCount; a++) {
        char what[WLEN], other[WLEN];
        if (cast->actors[a].player || !role_noun(cast->actors[a].aliases, what)) continue;
        bool only = true;
        for (int b = 0; b < cast->actorCount && only; b++)
            only = b == a || !role_noun(cast->actors[b].aliases, other) || strcmp(what, other);
        if (only) add_ent(x, 'a', a, what);
    }

    /* the actions: between asterisks, or if there are none, everything outside quotes. A
     * narrator's prose outside the asterisks counts too ("Mira rolls her eyes."): it speaks only
     * in quotes. So does a character's who puts what they say in quotes ("She sits down."
     * between "*she says*" and "Come here."): only one who quotes nothing speaks outside the
     * asterisks ("*waves* Hello there"). */
    int len = (int)strlen(text);
    bool stars = false, quotes = false;
    for (int i = 0; i < len; i++) {
        stars |= text[i] == '*';
        quotes |= quote_mark(text, i, len);
    }
    int i = 0;
    if (stars) {
        bool inside = false;
        int segStart = 0;
        while (i <= len) {
            bool atStar = i < len && text[i] == '*';
            if (atStar || i == len) {
                if (inside) process_action(x, segStart, i);
                else if (i > segStart) {
                    /* outside the asterisks: speech, quoted or not (narrators, and anyone who
                     * quotes: only quoted) */
                    if (cast->speaker < 0 || quotes) split_quotes(x, segStart, i);
                    else speech(x, segStart, i, true);
                }
                if (i == len) break;
                while (i < len && text[i] == '*') i++;   /* ** counts as one */
                inside = !inside;
                segStart = i;
                continue;
            }
            i++;
        }
    } else {
        split_quotes(x, 0, len);
    }
    gaze_returns(x);
    approach_targets(x);
    single_steps(x);
    into_arms(x);
    one_eye(x);
    there_postures(x);
    if (cx) {
        /* who this message was about, then who the ones before were */
        int r[8], n = 0;
        for (int k = 0; k < x->nrecent && n < 8; k++) r[n++] = x->recent[k];
        for (int k = 0; k < x->ncarried && n < 8; k++) {
            bool dup = false;
            for (int j = 0; j < n; j++) dup |= r[j] == x->carried[k];
            if (!dup) r[n++] = x->carried[k];
        }
        memcpy(cx->recent, r, sizeof r);
        cx->nrecent = n;
        memcpy(cx->partner, x->partner, sizeof cx->partner);
        for (int a = 0; a < EMOTE_MAX_ACTORS; a++) cx->alsoCalled[a] = (unsigned char)x->alsoPg[a];
        if (cast->speaker < 0) {
            cx->youNamed = x->youNamed;
            if (x->nsubj > 0) cx->lastSubj = x->subj[0];
        }
    }
    free(x);
    if (cast->speaker < 0) attribute_quotes(text, cast, out);
    EmoteContext alone;
    if (!cx) {
        emote_context_init(&alone);
        cx = &alone;
    }
    still_lying(out, cx);
    posture_props(out, cast, text);
    /* a hand that's on someone's groin, on them again with no part named ("palm pressing just
     * enough", "her fingers trace him"): still there */
    {
        int on[EMOTE_MAX_ACTORS], on2[EMOTE_MAX_ACTORS], stroking = emote_behaviour_find("stroking");
        memcpy(on, cx->handOn, sizeof on);
        memcpy(on2, cx->handOn2, sizeof on2);
        for (int i = 0; i < out->count; i++) {
            EmoteCmd *c = &out->cmds[i];
            if (c->actor < 0 || c->actor >= EMOTE_MAX_ACTORS) continue;
            /* "moving both of my hands up and down", hands on two people: stroking them, each */
            if ((c->action == EA_SHAKE || c->action == EA_MOVE) && c->mode != EM_STOP && c->target.kind == ER_ACTOR &&
                c->target.id == c->actor && on[c->actor] >= 0 && on[c->actor] != c->actor &&
                (c->target.part == EP_HAND || c->target.part == EP_FINGER || c->target.part == EP_FIST)) {
                bool both = c->target.side == ES_BOTH;
                c->action = EA_STROKE;
                c->eff = EP_HAND;
                c->effSide = ES_ANY;
                c->target.id = on[c->actor];
                c->target.part = EP_GROIN;
                c->target.side = ES_ANY;
                c->axis = 0;
                c->mode = EM_LOOP;
                if (both && on2[c->actor] >= 0 && on2[c->actor] != on[c->actor] && out->count < EMOTE_MAX_CMDS) {
                    memmove(&out->cmds[i + 2], &out->cmds[i + 1], sizeof out->cmds[0] * (size_t)(out->count - i - 1));
                    out->count++;
                    out->cmds[i + 1] = *c;
                    out->cmds[i + 1].target.id = on2[c->actor];
                    i++;
                }
                continue;
            }
            /* "moving my hands faster", "I stroke them both": the other hand, on someone else, too */
            int other = c->target.kind != ER_ACTOR || on2[c->actor] < 0 || on[c->actor] == on2[c->actor] ? -1
                        : c->target.id == on[c->actor] ? on2[c->actor] : c->target.id == on2[c->actor] ? on[c->actor] : -1;
            if (c->target.id != c->actor && c->mode != EM_STOP && !c->implied && other >= 0 &&
                ((c->action == EA_BEHAVIOUR && c->ext == stroking) || (c->action == EA_STROKE && c->target.part == EP_GROIN)) &&
                c->clause >= 0 && c->clause < out->clauseCount && out->count < EMOTE_MAX_CMDS &&
                clause_has(text, &out->clauses[c->clause], (const char *const[]){ "hands", "both", "fingers", NULL })) {
                bool another = false;
                for (int j = 0; j < out->count && !another; j++)
                    another = out->cmds[j].actor == c->actor && out->cmds[j].target.kind == ER_ACTOR &&
                              out->cmds[j].target.id == other && out->cmds[j].mode != EM_STOP &&
                              (out->cmds[j].action == EA_STROKE || out->cmds[j].action == EA_HOLD);
                if (!another) {
                    memmove(&out->cmds[i + 2], &out->cmds[i + 1], sizeof out->cmds[0] * (size_t)(out->count - i - 1));
                    out->count++;
                    EmoteCmd *d = &out->cmds[i + 1];
                    *d = *c;
                    d->action = EA_STROKE;
                    d->ext = 0;
                    d->eff = EP_HAND;
                    d->effSide = ES_ANY;
                    d->target.id = other;
                    d->target.part = EP_GROIN;
                    d->target.side = ES_ANY;
                    d->mode = EM_LOOP;
                    d->count = 0;
                    d->implied = true;
                }
            }
            /* "eases her hands under their clothes and grips them", hands on two people: a hold of one's own
             * hands, fingers or hips that the text calls "them" or "their" is of those two */
            if ((c->action == EA_HOLD || c->action == EA_PLACE || c->action == EA_STROKE || c->action == EA_TOUCH) &&
                c->mode != EM_STOP && c->target.kind == ER_ACTOR && c->target.id == c->actor && on[c->actor] >= 0 &&
                on2[c->actor] >= 0 && on[c->actor] != on2[c->actor] &&
                (c->target.part == EP_HAND || c->target.part == EP_FINGER || c->target.part == EP_FIST ||
                 c->target.part == EP_HIP || c->target.part == EP_GROIN || c->target.part == EP_BODY) &&
                c->clause >= 0 && c->clause < out->clauseCount &&
                clause_has(text, &out->clauses[c->clause], (const char *const[]){ "them", "their", "theirs", NULL })) {
                int two[2] = { on[c->actor], on2[c->actor] };
                EmoteCmd base = *c;
                base.eff = EP_HAND;
                base.effSide = ES_ANY;
                base.target.part = EP_GROIN;
                base.target.side = ES_ANY;
                /* (each of the two once: "eases them under" and "grips them" are one hold each) */
                int put = 0;
                for (int h = 0; h < 2; h++) {
                    bool dup = false;
                    for (int j = 0; j < out->count && !dup; j++)
                        dup = j != i && out->cmds[j].actor == c->actor && out->cmds[j].target.kind == ER_ACTOR &&
                              out->cmds[j].target.id == two[h] && out->cmds[j].target.part == EP_GROIN &&
                              out->cmds[j].action == base.action && out->cmds[j].mode != EM_STOP;
                    if (dup) continue;
                    EmoteCmd d = base;
                    d.target.id = two[h];
                    if (put == 0) {
                        *c = d;
                    } else if (out->count < EMOTE_MAX_CMDS) {
                        memmove(&out->cmds[i + 2], &out->cmds[i + 1], sizeof out->cmds[0] * (size_t)(out->count - i - 1));
                        out->count++;
                        out->cmds[i + 1] = d;
                        out->cmds[i + 1].implied = true;
                    }
                    put++;
                }
                if (put == 0) {
                    memmove(&out->cmds[i], &out->cmds[i + 1], sizeof out->cmds[0] * (size_t)(out->count - i - 1));
                    out->count--;
                    i--;
                } else i += put - 1;
                continue;
            }
            if (c->target.kind != ER_ACTOR || c->target.id == c->actor) continue;
            /* ("I stroke her harder": the hand that's on her; not "smooths his hair back", the
             * part it names lost on the way) */
            static const char *const PARTW[] = { "hair", "face", "cheek", "cheeks", "jaw", "neck", "head", "back", "arm", "arms",
                                                 "shoulder", "shoulders", "chest", "thigh", "thighs", "leg", "legs", "hand", "hands",
                                                 "wrist", "lips", "chin", "ear", "ears", "side", "hip", "hips", "tail", "wing", "wings", NULL };
            /* (and "grips him": a hand's grip, not a hold of all of him) */
            static const char *const GRIPW[] = { "grip", "grips", "gripping", "grasp", "grasps", "grasping", "squeeze", "squeezes", "squeezing", NULL };
            bool loose = c->eff == EP_NONE && c->target.part == EP_NONE && c->clause >= 0 && c->clause < out->clauseCount &&
                         !clause_has(text, &out->clauses[c->clause], PARTW);
            bool hand = c->eff == EP_HAND || c->eff == EP_FINGER || c->eff == EP_FIST ||
                        (loose && c->action == EA_STROKE) ||
                        (loose && c->action == EA_HOLD && clause_has(text, &out->clauses[c->clause], GRIPW));
            bool touch = c->action == EA_STROKE || c->action == EA_PLACE || c->action == EA_HOLD || c->action == EA_TOUCH;
            if (c->mode == EM_STOP) continue;
            /* (a hand on each of two, already working there, goes on: "I stroke her harder, and him") */
            if ((hand || c->eff == EP_NONE) && c->action == EA_STROKE && c->mode == EM_ONCE && c->count != 1 &&
                (c->target.part == EP_GROIN || ((c->target.part == EP_NONE || c->target.part == EP_BODY) && hand)) &&
                cx->handOn[c->actor] >= 0 && cx->handOn2[c->actor] >= 0 &&
                (cx->handOn[c->actor] == c->target.id || cx->handOn2[c->actor] == c->target.id))
                c->mode = EM_LOOP;
            /* "pushing up into my palm", the hand on his groin: his hips press up into it,
             * and the hand is there (not his whole body leaning over onto a hand) */
            if (c->action == EA_LEAN && c->target.part == EP_HAND && c->target.id < EMOTE_MAX_ACTORS && on[c->target.id] == c->actor &&
                c->mode != EM_STOP && out->count < EMOTE_MAX_CMDS && emote_piece_find("hip_roll") >= 0) {
                EmoteCmd hand = *c;
                hand.actor = c->target.id;
                hand.action = EA_PLACE;
                hand.eff = EP_HAND;
                hand.effSide = ES_ANY;
                hand.target = (EmoteRef){ .kind = ER_ACTOR, .id = c->actor, .part = EP_GROIN, .side = ES_ANY };
                hand.mode = EM_HOLD;
                hand.intensity = hand.speed = 1.0f;
                hand.implied = true;
                c->action = EA_PIECE;
                c->ext = emote_piece_find("hip_roll");
                c->target = (EmoteRef){ .id = -1 };
                if (c->intensity > 0.5f) c->intensity = 0.5f;
                c->mode = EM_ONCE;
                memmove(&out->cmds[i + 1], &out->cmds[i], sizeof out->cmds[0] * (size_t)(out->count - i));
                out->count++;
                out->cmds[i] = hand;
                i++;
                continue;
            }
            /* "trailing down to rest over his cock": a hand that rests there, not a body leaning
             * on it */
            if (c->action == EA_LEAN && c->target.part == EP_GROIN && c->eff == EP_NONE) {
                c->action = EA_PLACE;
                c->eff = EP_HAND;
                on[c->actor] = c->target.id;
                continue;
            }
            /* (whatever puts a hand there: a stroke, or "stroking" itself) */
            if ((c->target.part == EP_GROIN && (hand || c->eff == EP_NONE) && c->action != EA_KISS) ||
                (c->action == EA_BEHAVIOUR && stroking >= 0 && c->ext == stroking)) {
                on[c->actor] = c->target.id;
                continue;
            }
            if (!touch) continue;
            if (hand && (c->target.part == EP_NONE || c->target.part == EP_BODY) &&
                (on[c->actor] == c->target.id || on2[c->actor] == c->target.id))
                c->target.part = EP_GROIN;
            else if (hand) on[c->actor] = -1;
        }
    }
    leave_behind(out, cx);
    positions(out, cast, cx);
    emote_expand_behaviours(out, cast);
    meant_to_leave(out, text);
    /* whose groin a hand's on now, for the next message's "him" */
    for (int i = 0; i < out->count; i++) {
        const EmoteCmd *c = &out->cmds[i];
        if (c->actor < 0 || c->actor >= EMOTE_MAX_ACTORS) continue;
        /* (getting down on one's knees where one is keeps the hands where they are) */
        bool inPlace = (c->action == EA_KNEEL || c->action == EA_CROUCH) && c->target.kind == ER_NONE;
        if (body_cmd(c->action) && c->action != EA_LEAN && !c->implied && c->mode != EM_STOP && !inPlace &&
            !(c->target.kind == ER_ACTOR && c->target.id == cx->handOn[c->actor]))
            cx->handOn[c->actor] = cx->handOn2[c->actor] = -1;
        bool hand = c->eff == EP_HAND || c->eff == EP_FINGER || c->eff == EP_FIST || c->eff == EP_NONE;
        if (c->target.kind == ER_ACTOR && c->target.part == EP_GROIN && c->target.id != c->actor && hand &&
            (c->action == EA_STROKE || c->action == EA_PLACE || c->action == EA_HOLD || c->action == EA_TOUCH)) {
            int a = c->actor, t = c->target.id;
            if (c->mode == EM_STOP) {
                if (cx->handOn2[a] == t) cx->handOn2[a] = -1;
                if (cx->handOn[a] == t) cx->handOn[a] = cx->handOn2[a], cx->handOn2[a] = -1;
            } else if (cx->handOn[a] != t) {
                /* "...and my right hand on hers", one hand on him already: the other one's still
                 * there (a hand that doesn't say which may be the same one, moved) */
                bool other = cx->handOn[a] >= 0 && ((c->effSide == ES_LEFT || c->effSide == ES_RIGHT) || cx->handOn2[a] == t);
                cx->handOn2[a] = other ? cx->handOn[a] : -1;
                cx->handOn[a] = t;
            }
        }
        /* the part of someone else the hand's left on, till they move off, let go or touch elsewhere */
        {
            EmoteRef *on = &cx->touchOn[c->actor];
            bool sameOne = on->kind == ER_ACTOR && c->target.kind == ER_ACTOR && c->target.id == on->id;
            if (body_cmd(c->action) && c->action != EA_LEAN && !c->implied && c->mode != EM_STOP && !inPlace && !sameOne)
                on->kind = ER_NONE;
            else if (c->action == EA_RELEASE)
                on->kind = ER_NONE;
            else if (touch_like(c->action) && hand && c->target.kind == ER_PROP)
                on->kind = ER_NONE;
            else if (touch_like(c->action) && hand && c->target.kind == ER_ACTOR && c->target.id != c->actor) {
                if (c->mode == EM_STOP) {
                    if (sameOne) on->kind = ER_NONE;
                } else if (!(sameOne && c->target.part == EP_NONE))
                    *on = c->target;
            }
        }
        /* the table their hands are on, till they get up or go */
        for (int i = 0; i < out->count; i++) {
            const EmoteCmd *c = &out->cmds[i];
            if (c->actor < 0 || c->actor >= EMOTE_MAX_ACTORS || c->mode == EM_STOP) continue;
            if (c->action == EA_MOVE || c->action == EA_APPROACH || c->action == EA_RETREAT || c->action == EA_STAND || c->action == EA_SIT)
                cx->propOn[c->actor] = -1;
            if ((c->action == EA_PLACE || c->action == EA_HOLD || c->action == EA_STROKE || c->action == EA_LEAN) && c->eff != EP_FOOT &&
                c->target.kind == ER_PROP && c->target.id >= 0 && c->target.id < cast->propCount &&
                !(cast->props[c->target.id].flags & EMOTE_PROP_HOLD))
                cx->propOn[c->actor] = c->target.id;
        }
    }
}
