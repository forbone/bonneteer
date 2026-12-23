/* emote_tree.c - a sentence as a tree of clauses.
 *
 * Any clause can hold another, and that one another again:
 *
 *   Before leaving, the woman who had hugged William tells Brann that she will wait.
 *
 *   the woman ... tells Brann            main
 *     leaving                            before it
 *     who had hugged William             about the woman
 *     that she will wait                 what's told
 *
 * The grammar, over the pieces the parser cuts:
 *
 *   sentence   := clause { (and | or | but | then | ,) clause }
 *   clause     := { adjunct , } [subject [relative]] verb-phrase [complement] { adjunct }
 *   adjunct    := (before | after | while | as | when | until | if | because | without | as if ...) clause
 *               | -ing clause
 *   relative   := (who | whom | which | that) clause, with the one it's about left out of it
 *   complement := to clause | -ing clause | that clause     the verb over it says what becomes of it
 *
 * Reading goes left to right, keeping the way down from the main clause to the piece just read.
 * A new piece hangs from the lowest clause on that way that can take it: "and" wants a verb of its
 * own form ("wants to hug him and kiss him": hug, not wants), a comma closes what was opened inside
 * the main clause ("the man who kneels by the chest, and smiles": she smiles, not he).
 *
 * Then three questions, each answered by one rule that asks the clause above first:
 *   fate   whether it happens. Under "if", "says that" or "refuses to" nothing further down does
 *   from   who does it, when it doesn't say: who does the clause above, or beside it
 *   step   when: "before leaving, she waves" is written the other way round from how it's done
 */
#include "emote/emote_tree.h"

/* inside the clause it hangs from, rather than beside it */
static bool inside(EmoteLink l) { return l != EL_MAIN && l != EL_AND && l != EL_ON && l != EL_BIT; }

/* goes with its clause as when, how or why, and not in it as a part of what's said */
static bool adjunct(EmoteLink l)
{
    return l == EL_WHILE || l == EL_BEFORE || l == EL_AFTER || l == EL_UNTIL || l == EL_IF || l == EL_WHY ||
           l == EL_WITHOUT || l == EL_AS_IF;
}

/* from k up to the clause of the sentence itself that k is in or part of */
static int outermost(const SynSeg *s, int k)
{
    while (k >= 0 && (inside(s[k].link) || s[k].link == EL_BIT) && s[k].parent >= 0) k = s[k].parent;
    return k;
}

/* the lowest clause, from k up, with a verb of that form (-1: none) */
static int same_form(const SynSeg *s, int k, SynForm form)
{
    while (k >= 0 && (s[k].form != form || s[k].link == EL_BIT)) k = s[k].parent;
    return k;
}

/* the clause a piece that carries another on belongs to: "the woman | who hugged him | sits" */
static int whole(const SynSeg *s, int k)
{
    while (k >= 0 && s[k].link == EL_ON) k = s[k].parent;
    return k;
}

/* is k waiting for its verb? ("The woman | who hugged him |") */
static bool open_subject(const SynSeg *s, int n, int k)
{
    if (k < 0 || s[k].form != SV_NONE || !s[k].subject) return false;
    for (int i = k + 1; i < n; i++)
        if (s[i].link == EL_ON && s[i].parent == k) return false;
    return true;
}

/* he, she or they: whoever does piece k, as far as the words say (0: they don't) */
static int doer(const SynSeg *s, int n, int k)
{
    for (int hops = 0; k >= 0 && hops <= n; hops++) {
        if (s[k].doer || s[k].subject) return s[k].doer;
        k = s[k].from;
    }
    return 0;
}

static void hang(SynSeg *s, int i, int parent, EmoteLink link, int from)
{
    s[i].parent = parent;
    s[i].link = parent < 0 ? EL_MAIN : link;
    s[i].from = s[i].subject ? -1 : from;
}

/* where a clause's verb is: in it, or in the half that goes on after one inside it */
static int verb_of(const SynSeg *s, int n, int k)
{
    if (k < 0 || s[k].form != SV_NONE) return k;
    for (int i = k + 1; i < n; i++)
        if (s[i].link == EL_ON && s[i].parent == k) return i;
    return k;
}

/* What piece i goes on with, when it could be the clause at or one further up: at, unless the words say
 * otherwise. "waits until he sits and kisses him": he'd be kissing himself, so it's the one waiting.
 * "claps when he bows and laughs when he falls": two of a kind, each with its own when. "kneels by the
 * man who is lying there and takes his hand": he's lying there all the while; what's done next goes with
 * the kneeling. */
static int fitting(const SynSeg *s, int n, int i, int at)
{
    const SynSeg *c = &s[i];
    while (at >= 0) {
        int h = at;
        while (s[h].link == EL_AND && s[h].parent >= 0) h = s[h].parent;
        if (!inside(s[h].link) || s[h].parent < 0) break;
        int up = same_form(s, verb_of(s, i, s[h].parent), c->form);
        if (up < 0) break;
        bool here = c->other && !c->subject && c->other == doer(s, n, at), there = c->other && !c->subject && c->other == doer(s, n, up);
        if (there && !here) break;
        bool pair = adjunct(s[h].link) && i + 1 < n && s[i + 1].lead == s[h].link && !s[i + 1].comma;
        bool around = s[h].going && !c->going && !s[up].going && s[up].past == c->past;
        if (!(here && !there) && !pair && !around) break;
        at = up;
    }
    return at;
}

/* a name with its verb still to come, past what's said of it: "William, | who had been kneeling, |" */
static bool named_first(const SynSeg *s, int n, int i)
{
    return s[i].form == SV_NONE && s[i].subject && i + 1 < n && s[i + 1].lead == EL_WHO;
}

/* piece i, after the pieces before it; k is the one just before (-1: none) */
static void attach(SynSeg *s, int n, int i, int k)
{
    SynSeg *c = &s[i];
    int top = outermost(s, k), at;
    if (inside(c->lead)) {
        /* what it's in: after a comma the sentence's own clause, else the nearest with a verb. (What's
         * said, wanted or about someone always goes with what it follows.) */
        at = k;
        while (at >= 0 && s[at].link == EL_BIT && s[at].parent >= 0) at = s[at].parent;
        /* ("tells William, | who had fallen, | to stand": told, not fallen) */
        if (c->lead == EL_TO && c->comma && at >= 0 && s[at].link == EL_WHO) at = s[at].parent;
        if (adjunct(c->lead)) {
            if (c->comma) at = top;
            /* ("waits for William to sit before sitting down herself": no one new, so not him) */
            else if (!c->subject && at >= 0 && s[at].link == EL_TO && s[at].ofObject) at = s[at].parent;
            else while (at >= 0 && s[at].form == SV_NONE && s[at].parent >= 0) at = s[at].parent;
        }
        hang(s, i, whole(s, at), c->lead, whole(s, at));
        return;
    }
    if (k < 0) {
        hang(s, i, -1, EL_MAIN, -1);
        return;
    }
    /* "watches him go with a smile": the one watching smiles */
    if (c->with && s[k].link == EL_TO && s[k].ofObject && s[k].parent >= 0) {
        hang(s, i, s[k].parent, EL_BIT, s[k].parent);
        return;
    }
    if (c->form == SV_NONE) {
        bool own = named_first(s, n, i);
        hang(s, i, own ? top : k, own ? EL_AND : EL_BIT, k);
        return;
    }
    /* "William, whom she had slapped, | rubs his cheek": the verb he was waiting for */
    if (!c->subject && c->form != SV_ING && !c->conj)
        for (int a = k; a >= 0; a = s[a].parent)
            if (open_subject(s, i, a)) {
                hang(s, i, a, EL_ON, a);
                return;
            }
    if (c->subject) {
        /* someone else's clause: beside the main one, unless it goes on inside an adjunct or what's
         * said ("if he sits and she stands"). A name with an -ing goes with it ("Mira smiling"). */
        if (c->form == SV_ING) {
            hang(s, i, top, EL_WHILE, -1);
            return;
        }
        at = c->comma ? top : same_form(s, k, SV_FINITE);
        while (at >= 0 && (s[at].link == EL_WHO || s[at].link == EL_WHERE)) at = s[at].parent;
        if (!c->comma) at = fitting(s, n, i, at);
        hang(s, i, at < 0 ? top : at, EL_AND, -1);
        return;
    }
    if (c->form == SV_ING) {
        /* "..., smiling and waving": with the -ing before it, else with what's going on */
        at = k;
        while (at >= 0 && s[at].link == EL_BIT) at = s[at].parent;
        bool beside = at >= 0 && s[at].form == SV_ING && (c->conj || s[at].link == EL_WHILE);
        if (beside) hang(s, i, at, EL_AND, at);
        else hang(s, i, c->comma || at < 0 ? top : at, c->conj ? EL_AND : EL_WHILE, c->comma || at < 0 ? top : at);
        return;
    }
    at = same_form(s, k, c->form);
    if (c->form == SV_FINITE && c->comma) {
        int t = same_form(s, verb_of(s, i, top), SV_FINITE);
        if (t >= 0) at = t;
    }
    /* "stays where he had sat and reaches for her": where's done, so the reaching is the staying one's */
    while (at >= 0 && s[at].link == EL_WHERE) at = same_form(s, s[at].parent, c->form);
    /* "says she's tired and sits down", "sees that he's kneeling and kneels": in the tense it's told in,
     * what's done next is the teller's, not a part of what's said */
    if (c->form == SV_FINITE)
        for (int a = at; a >= 0; a = s[a].parent) {
            if (s[a].link == EL_THAT && s[a].parent >= 0 && s[s[a].parent].past == c->past) at = verb_of(s, i, s[a].parent);
            /* ("tucks away the book that he gave her and bows": he only gave it) */
            if (s[a].link == EL_WHO && s[a].parent >= 0 && (s[a].gap || (s[a].past != c->past && s[verb_of(s, i, s[a].parent)].past == c->past)))
                at = verb_of(s, i, s[a].parent);
            if (s[a].link != EL_AND && s[a].link != EL_THAT) break;
        }
    if (c->form == SV_FINITE && !c->comma) at = fitting(s, n, i, at);
    if (at < 0) at = top;
    hang(s, i, at, EL_AND, at);
}

static SynFate fate(const SynSeg *s, int n, int i);

/* what a clause's place says becomes of it, whatever its own words are */
static SynFate placed(const SynSeg *s, int n, int i)
{
    const SynSeg *c = &s[i];
    if (c->parent < 0) return SF_HAPPENS;
    SynFate up = fate(s, n, c->parent);
    switch (c->link) {
    case EL_AND: {
        /* "could hug him and kiss him" shares the could; "could hug him, but sits" doesn't. An "if"
         * in front is for all of it. */
        if (c->form != SV_FINITE && !c->subject) return up;
        for (int j = 0; j < c->parent; j++)
            if (s[j].link == EL_IF && s[j].parent == c->parent && !s[j].whether) return SF_TOLD;
        return placed(s, n, c->parent);
    }
    case EL_ON: case EL_BIT: return up;
    case EL_IF: return c->whether ? (up == SF_HAPPENS ? SF_TOLD : up) : SF_TOLD;
    case EL_AS_IF: case EL_WHERE: return SF_TOLD;
    case EL_WITHOUT: return up == SF_HAPPENS ? SF_NOT : up;
    case EL_THAT: case EL_TO:
        if (up == SF_HAPPENS && c->frame == SF_HAPPENS && c->link == EL_TO && s[c->parent].neg) return SF_TOLD;
        if (up == SF_HAPPENS) return c->frame;
        return c->frame == SF_NOT || up != SF_NOT ? SF_TOLD : SF_NOT;
    default:
        /* (what goes on around something that isn't done still goes on: "sits without a word, smiling") */
        return up == SF_NOT ? SF_HAPPENS : up;
    }
}

static SynFate fate(const SynSeg *s, int n, int i)
{
    const SynSeg *c = &s[i];
    SynFate f = placed(s, n, i);
    if (f != SF_HAPPENS) return f;
    if (c->modal) return SF_TOLD;
    if (c->nots) return SF_NOT;
    /* ("after he had sat down" is still the sitting down, and then something else) */
    if (c->had && inside(c->link) && (c->link != EL_AFTER || c->lasting)) return SF_PAST;
    /* "she slaps him if he moves": the slap waits on it */
    for (int j = 0; j < n; j++)
        if (s[j].parent == i && s[j].link == EL_IF && !s[j].whether) return SF_TOLD;
    return SF_HAPPENS;
}

/* The steps, in the order things are done. That's how they're written, but for two: what's after
 * something else is done first wherever it's put ("sits down after closing the door"), and what's
 * before it, put in front, is done last ("Before leaving, she waves"). */
static int steps(SynSeg *s, int n, int i, int at)
{
    for (int j = 0; j < n; j++)
        if (s[j].parent == i && s[j].link == EL_AFTER) at = steps(s, n, j, at) + 1;
    s[i].step = at;
    int last = at;
    bool waited = false;   /* ("waits until he sits | and kisses him": when he has) */
    for (int pass = 0; pass < 2; pass++)
        for (int j = 0; j < n; j++) {
            bool until = s[j].link == EL_BEFORE || s[j].link == EL_UNTIL;
            if (s[j].parent != i || s[j].link == EL_AFTER || (until && j < i) != (pass == 1)) continue;
            last = steps(s, n, j, s[j].then || until || (waited && s[j].link == EL_AND && !s[j].comma) ? last + 1 : last);
            waited = s[j].link == EL_UNTIL && pass == 0;
        }
    return last;
}

void syn_tree(SynSeg *s, int n)
{
    /* What's put in front ("Before leaving, she waves") waits for the clause it belongs to. */
    int front[16], nf = 0, k = -1;
    /* ("With a wave, she leaves": hers) */
    bool bit = n > 1 && s[0].form == SV_NONE && !s[0].subject && s[0].lead == EL_MAIN && s[1].comma && s[1].subject &&
               s[1].lead == EL_MAIN;
    for (int i = 0; i < n; i++) {
        s[i].parent = -1;
        s[i].link = EL_MAIN;
        s[i].from = -1;
        s[i].step = 0;
        bool lead = adjunct(s[i].lead) || (bit && i == 0) || (s[i].lead == EL_MAIN && s[i].form == SV_ING && !s[i].subject);
        int first = nf ? front[0] : i;
        /* (in front of the sentence, or of the next part of it: "she smiles, and as he sits, she ...") */
        if (nf < 16 && lead && (k < 0 || (s[i].conj && adjunct(s[i].lead)))) {
            bool main = false;
            for (int j = i + 1; j < n && !main; j++)
                main = s[j].lead == EL_MAIN && ((s[j].form == SV_FINITE && (s[j].comma || s[j].subject)) || named_first(s, n, j));
            if (main) {
                front[nf++] = i;
                /* ("Having bowed, she turns": first the one, then the other) */
                s[i].link = bit && i == 0 ? EL_BIT : s[i].lead != EL_MAIN ? s[i].lead : s[i].had ? EL_AFTER : EL_WHILE;
                continue;
            }
        }
        if (nf && (inside(s[i].lead) || (s[i].form != SV_FINITE && s[i].lead == EL_MAIN && i > first && !named_first(s, n, i)))) {
            /* more of what's in front: "As he sits and she stands, ..." */
            attach(s, n, i, i - 1);
            if (s[i].parent < 0) s[i].parent = front[nf - 1], s[i].link = EL_BIT;
            continue;
        }
        /* "Before William, who is sitting, | stands, ...": the verb what's in front was waiting for */
        if (nf && s[i].lead == EL_MAIN && s[i].form == SV_FINITE && !s[i].subject && open_subject(s, i, front[nf - 1])) {
            hang(s, i, front[nf - 1], EL_ON, front[nf - 1]);
            continue;
        }
        if (nf && s[i].lead == EL_MAIN && !s[i].comma && s[i].conj) {
            attach(s, n, i, i - 1);
            continue;
        }
        attach(s, n, i, k);
        for (int j = 0; j < nf; j++) {
            s[front[j]].parent = i;
            if (s[front[j]].link == EL_BIT) {   /* ("Then, slowly, he stands": then he stands) */
                s[i].then |= s[front[j]].then;
                s[front[j]].then = false;
            }
            if (!s[front[j]].subject) s[front[j]].from = i;
        }
        nf = 0;
        k = i;
    }
    /* "doesn't smile until he bows": he bows, and then she does */
    for (int i = 0; i < n; i++) {
        int p = s[i].parent;
        if (s[i].link != EL_UNTIL || p < 0 || !s[p].neg || s[p].modal || s[p].nots) continue;
        s[i].link = EL_AFTER;
        s[p].neg = false;
        s[p].really = true;
    }
    for (int i = 0; i < n; i++) s[i].fate = fate(s, n, i);
    int at = 0;
    for (int i = 0; i < n; i++)
        if (s[i].parent < 0) at = steps(s, n, i, at) + 1;
}

const char *emote_link_name(EmoteLink l)
{
    static const char *const N[] = { "main", "and", "on", "bit", "while", "before", "after", "until", "if", "why",
                                     "without", "as if", "who", "where", "that", "to" };
    return (unsigned)l < sizeof N / sizeof N[0] ? N[l] : "?";
}
