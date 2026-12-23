/* emote_tree.h - a sentence as a tree of clauses (inside the parser; emote_tree.c says how).
 *
 * The parser cuts a sentence into pieces with at most one verb each and says how every piece
 * starts; syn_tree() hangs each on the clause it belongs to, and answers from the tree what no
 * piece can say on its own: whether it happens, whose doing it is, and when. */
#ifndef EMOTE_TREE_H
#define EMOTE_TREE_H

#include "emote/emote.h"

/* what becomes of a clause */
typedef enum SynFate {
    SF_HAPPENS,
    SF_NOT,        /* isn't done: "without looking", "refuses to kneel" */
    SF_TOLD,       /* wanted, said, possible: "if he moves", "says that he sat" */
    SF_PAST,       /* done before this: "who had hugged him", "remembers hugging him" */
} SynFate;

/* its verb */
typedef enum SynForm {
    SV_NONE,       /* no verb: "arms crossed", "warm and genuine" */
    SV_FINITE,     /* sits, sat, is sitting, could sit */
    SV_BASE,       /* (to) sit */
    SV_ING,        /* sitting */
} SynForm;

typedef struct SynSeg {
    /* what the parser sees */
    EmoteLink lead;     /* how it starts, by the word or the verb in front of it; EL_MAIN: nothing says */
    bool comma;         /* a comma, dash or bracket before it */
    bool conj;          /* and, or, but, then in front */
    bool then;          /* "then": what comes next */
    bool subject;       /* says who does it */
    SynForm form;
    bool gap;            /* someone else does it, to the one it's about ("the woman | he hugged") */
    bool with;           /* it's a "with a smile" */
    bool neg;            /* it says not, itself: "doesn't see | him kneel" */
    bool past;           /* the verb's in the past tense */
    bool modal;         /* could, will, might; wants to */
    bool had;           /* had hugged, having hugged */
    bool lasting;       /* ... and for how long: "having waited for hours" was over before this */
    bool going;         /* going on: "is lying there" */
    int doer, other;    /* he, she or they (the parser's numbers, 0: it doesn't say): who does it, and a "him"
                         * or "her" it's done to */
    bool really;        /* "doesn't sit until he does": then it sits. (The tree says so, for the parser) */
    bool nots;          /* the whole of it denied: "Not once does she look" */
    SynFate frame;      /* EL_THAT, EL_TO: what the verb over it says becomes of it */
    bool ofObject;      /* EL_TO: the doer is the one named just before it ("tells William to sit") */
    bool whether;       /* EL_IF: "checks if it's locked", not a condition */
    /* what the tree makes of it */
    int parent;         /* the piece it hangs from, -1 for the main clause */
    EmoteLink link;     /* how */
    int from;           /* no subject of its own: the piece whose subject does it (-1: not known here) */
    SynFate fate;
    int step;           /* when: pieces with the same step go together, in the order of the steps */
} SynSeg;

void syn_tree(SynSeg *s, int n);

#endif
