/* emote_lexicon.h - the parser's vocabulary (internal to the emote module).
 *
 * The patterns come from data/emote/base.emote and mods (emote_vocab.c); the word lists are here.
 * Patterns are written in a tiny language, matched against a clause after it has been cut into
 * words and noun phrases:
 *
 *     word|word     one of these words; verbs match any form ("sit" matches sits, sat, sitting)
 *     #noun|noun    a noun phrase whose head is one of these nouns ("#arm" matches "her arms"),
 *                   or the bare word
 *     @T            a target: someone, a part of someone, a prop, a wall or the floor
 *     @A            a person          @P  a part of someone        @O  a prop, wall or floor
 *     @E            a body part doing the action (hand, palm, fist, foot...)
 *     @D            a direction (up, away, the ceiling...)
 *     @X            an axis phrase (up and down, back and forth, side to side)
 *     ?element      optional
 *
 * A few filler words (adverbs, adjectives the parser doesn't know) may sit between elements.
 * Multi-word phrases the tokenizer joins ("in front of" -> in_front_of) are written joined.
 */
#ifndef EMOTE_LEXICON_H
#define EMOTE_LEXICON_H

#include "emote/emote.h"

enum {
    LX_GAZE  = 1 << 0,   /* also look at the target */
    LX_NEEDT = 1 << 1,   /* only counts if a target was found */
    LX_SELF  = 1 << 2,   /* without a target, it's aimed at the actor's own body (part = .part) */
    LX_BOTH  = 1 << 3,   /* with both hands */
    LX_FOOT  = 1 << 4,   /* with a foot */
    LX_RECIP = 1 << 5,   /* "each other": aimed at the other actor(s) of a plural subject */
    LX_STOP  = 1 << 6,   /* "stops ...ing": ends what the action names instead of starting it */
    LX_OWN   = 1 << 7,   /* only about their own body: "hands on her hips" isn't, when it's someone else's */
    LX_NOTHING = 1 << 8, /* understood, and there's nothing to act out ("her coat sways") */
    LX_ONE   = 1 << 9,   /* one of a pair: "takes a knee", "genuflects" (one knee, not both) */
    LX_MANNER = 1 << 11, /* a "manner" line: how something is done ("happily"), not a match of its own */
    LX_CARRY = 1 << 12,  /* carrying @H to @T: pick it up, take it there, put it down on it (or hand it over) */
    LX_OTHER = 1 << 10,  /* only about someone else's body: "lifts your arm" moves it, "lifts her arm" (her own) doesn't */
    LX_WEAK  = 1 << 14,  /* a move someone sitting makes by leaning ("shifts closer", "gives him room") */
    LX_CONTEXT = 1 << 13,/* with nothing named, wherever the hand already is, else whoever they're with: "my hand slides lower" */
};

typedef struct LexPattern {
    const char *spec;
    EmoteAction action;
    EmoteMode mode;
    int expr, arms;
    EmoteRel rel;
    EmoteAxis axis;
    EmoteDir dir;          /* default direction target */
    EmotePart part;        /* LX_SELF: which part; otherwise the default effector */
    EmotePart tpart;       /* the part of a person target it lands on, when the text doesn't say */
    unsigned flags;
    float intensity;       /* 0 = 1 */
    float speed;           /* 0 = 1 */
    int count;             /* n=: 0 = the action's own */
    float near;            /* EmoteCmd.near (0 = the action's own) */
    EmoteAction also;      /* a second command from the same words (e.g. glare = look + angry) */
    int alsoExpr;
    int ext, alsoExt;      /* EA_PIECE / EA_BEHAVIOUR: which one */
    const char *source;    /* "base" or the mod it came from */
    int line;              /* where in its file */
} LexPattern;

/* The patterns, read from data files by emote_vocab.c (EA_NONE: one that didn't resolve). */
extern const LexPattern *LEX_PATTERNS;
extern int LEX_PATTERN_COUNT;

typedef struct LexWord { const char *w; int a, b; } LexWord;

/* noun -> EmotePart (b: 1 = can do things (effector), 2 = usually your own (hair, chin...)) */
extern const LexWord LEX_PARTS[];
/* noun -> EmoteSurface */
extern const LexWord LEX_SURFACES[];
/* person nouns: a = gender (-1 any, EMOTE_HE, EMOTE_SHE), b = PERSON_* */
enum { PERSON_ANY, PERSON_PLAYER, PERSON_GROUP, PERSON_OTHER };
extern const LexWord LEX_PERSONS[];
/* action nouns ("a nod", "a smile"): a = action, b = expr (for EA_EXPRESS) */
extern const LexWord LEX_ACTNOUNS[];
/* verbs that take an action noun: "gives a nod", "flashes a grin" */
extern const char *const LEX_LIGHT_VERBS[];
/* direction words -> EmoteDir */
extern const LexWord LEX_DIRS[];
/* adverbs and cues: a = CUE_*, b = value x100 */
enum { CUE_INT, CUE_SPEED, CUE_LOOP, CUE_ONCE, CUE_HOLD, CUE_COUNT, CUE_PAUSE, CUE_NEG, CUE_SEQ, CUE_STOP, CUE_NEAR };
extern const LexWord LEX_CUES[];
/* nouns for a place on something: "the edge of the table" means the table */
extern const char *const LEX_LOCATION_NOUNS[];
/* everyday words for props, when the scene has no such name: word, prop */
extern const char *const LEX_ALIKE[][2];
/* multi-word phrases the tokenizer joins into one token */
extern const char *const LEX_JOINS[][2];
/* irregular forms -> base */
extern const char *const LEX_IRREGULAR[][2];
/* Verbs with a clause under them ("refuses to kneel", "remembers hugging him", "says that she sat"),
 * and what becomes of that clause. A verb that isn't here says nothing against it: "manages to
 * stand" is standing. */
enum { VT_TO = 1, VT_ING = 2, VT_FROM = 4, VT_THAT = 8 };   /* to kneel; kneeling; from kneeling; (that) he kneels */
typedef struct LexFrame { const char *verb; int takes; int fate; } LexFrame;   /* fate: SynFate */
extern const LexFrame LEX_FRAMES[];
/* verbs of speech: a clause boundary, never an action */
extern const char *const LEX_SPEECH_VERBS[];
/* what a voice does ("her voice drops", "his tone is dry"): about the speech, not the body */
extern const char *const LEX_VOICE_WORDS[];
/* staying put ("she stays on the bench", "he holds there"): a beat, nothing new to do */
extern const char *const LEX_STAY_VERBS[];
/* ... and "doesn't move" */
extern const char *const LEX_STILL_NEG[];

#endif
