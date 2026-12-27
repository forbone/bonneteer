/* emote.h - turns roleplay text into body language commands.
 *
 * LLMs that voice characters write actions between asterisks:
 *
 *     "Hello William!" *waves at William*
 *     *She narrows her eyes, then places a hand on his shoulder.*
 *
 * emote_parse() reads those actions with a rule-based grammar and turns each clause it
 * understands into EmoteCmds from a closed vocabulary (wave, look, place a hand on, sit on, lean
 * against...), with who does it, what it's aimed at, which hand, and whether it plays once, holds
 * or loops. The vocabulary lives in data/emote/base.emote as readable patterns
 * ("place|put|rest|lay @E on|upon|onto @T"), and mods add more (emote_vocab.h), including new
 * animations (pieces) and combinations of actions (behaviours). Word lists for body parts,
 * props, people, directions and adverbs are in emote_lexicon.c.
 *
 * A realizer (your engine's code: docs/INTEGRATING.md) plays the commands on characters with IK,
 * procedural poses and clips. The model never touches coordinates, so it can't make anyone clip
 * through anything.
 *
 * The commands also have a plain text form (emote_format / emote_parse_commands):
 *
 *     [1] Mira wave t=William once
 *     [1] Mira look t=William hold +
 *     [2] Mira place eff=hand.r t=William.shoulder hold
 *
 * one per line: [group] actor action key=value... mode, where a trailing "+" marks a command the
 * parser implied (the look that goes with a wave). Groups play in order; commands in one group
 * start together. The same form is what the regression tests compare, what the LLM translation
 * fallback asks a model to write, and what emote_parse_commands() reads back.
 *
 * This file and emote_lexicon.c / emote_parse.c / emote_format.c / emote_vocab.c are plain C11
 * with no other dependencies.
 */
#ifndef EMOTE_EMOTE_H
#define EMOTE_EMOTE_H

#include <stdbool.h>

#define EMOTE_MAX_ACTORS  12
#define EMOTE_MAX_PROPS   32
#define EMOTE_MAX_CMDS    96
#define EMOTE_MAX_CLAUSES 64
#define EMOTE_MAX_NARR    32
#define EMOTE_NAME_LEN    32
#define EMOTE_ALIAS_LEN   160

/* ------------------------------------------------------------------ the cast */

typedef enum EmoteGender { EMOTE_THEY, EMOTE_HE, EMOTE_SHE } EmoteGender;

typedef struct EmoteActorDef {
    char name[EMOTE_NAME_LEN];       /* "Mira" */
    char aliases[EMOTE_ALIAS_LEN];   /* other ways the text may refer to them, comma separated:
                                      * "warden,gate warden,the elf" (lower case is fine) */
    EmoteGender gender;
    bool player;                     /* the adventurer: "you" in narration */
} EmoteActorDef;

/* One entry per kind of thing in the scene the text might mention ("crate", "mug"...). The
 * realizer picks which crate (the nearest). */
typedef struct EmotePropDef {
    char name[EMOTE_NAME_LEN];       /* canonical name: "crate" */
    char aliases[EMOTE_ALIAS_LEN];   /* "box,wooden crate" */
    unsigned flags;                  /* EMOTE_PROP_* */
} EmotePropDef;

enum {
    EMOTE_PROP_SEAT    = 1 << 0,
    EMOTE_PROP_SURFACE = 1 << 1,
    EMOTE_PROP_LEAN    = 1 << 2,
    EMOTE_PROP_HOLD    = 1 << 3,
    EMOTE_PROP_CARRY   = 1 << 4,
    EMOTE_PROP_LIE     = 1 << 5,
};

typedef struct EmoteCast {
    int actorCount;
    EmoteActorDef actors[EMOTE_MAX_ACTORS];
    int propCount;
    EmotePropDef props[EMOTE_MAX_PROPS];
    int speaker;    /* who wrote the text (their "I" and their unlabelled actions), or -1: a narrator
                     * voicing everyone who isn't the player */
    int listener;   /* who "you" is: the player when a narrator talks, else whoever is addressed
                     * (-1 = the first actor that isn't the speaker) */
} EmoteCast;

void emote_cast_init(EmoteCast *c);
int emote_cast_add_actor(EmoteCast *c, const char *name, const char *aliases, EmoteGender g, bool player);
int emote_cast_add_prop(EmoteCast *c, const char *name, const char *aliases, unsigned flags);
int emote_cast_find_actor(const EmoteCast *c, const char *name);
int emote_cast_find_prop(const EmoteCast *c, const char *name);

/* ------------------------------------------------------------------ the vocabulary */

typedef enum EmoteAction {
    EA_NONE,
    /* gaze and head */
    EA_LOOK, EA_GLANCE, EA_LOOK_AWAY, EA_TURN, EA_TURN_AWAY,
    EA_NOD, EA_SHAKE_HEAD, EA_TILT_HEAD, EA_LOWER_HEAD, EA_RAISE_HEAD,
    /* the face */
    EA_EXPRESS,
    /* gestures */
    EA_WAVE, EA_POINT, EA_BECKON, EA_SHRUG, EA_BOW, EA_CURTSY, EA_SALUTE, EA_CLAP, EA_FACEPALM,
    EA_CHEER, EA_RAISE_HAND, EA_SIGH, EA_LAUGH, EA_FLINCH, EA_TREMBLE, EA_STRETCH, EA_STOMP,
    EA_TAP_FOOT, EA_THINK, EA_SCRATCH_HEAD, EA_ARMS, EA_OFFER_HAND, EA_FIST, EA_JUMP, EA_SWAY,
    EA_DRINK,
    /* touching things and people */
    EA_PLACE, EA_TOUCH, EA_PAT, EA_STROKE, EA_HOLD, EA_SHAKE, EA_PUSH, EA_PULL, EA_HUG, EA_POKE,
    EA_STRIKE, EA_KICK, EA_HANDSHAKE, EA_GIVE, EA_RELEASE, EA_KNOCK, EA_KISS,
    EA_OPEN, EA_CLOSE, EA_THROW, EA_POUR,      /* a lid, a throw (obj = what), pouring (obj = from what) */
    /* postures */
    EA_STAND, EA_SIT, EA_KNEEL, EA_CROUCH, EA_LIE, EA_CRAWL, EA_LEAN, EA_SLUMP, EA_COWER,
    /* moving around */
    EA_MOVE, EA_APPROACH, EA_RETREAT, EA_PACE, EA_CIRCLE,
    /* read with the conversation so far (EmoteContext), and replaced before anything plays them:
     * tempo (the rhythm of the position they're in, again: faster, deeper, slower; nothing when
     * they're in none) and sex (a position picked from how the two of them are: from behind when
     * the other is bent over, riding when one is astride the other) */
    EA_TEMPO, EA_SEX,
    /* from data files (emote_vocab.h): a keyframed piece, or a behaviour (several commands;
     * expanded before anything plays it). EmoteCmd.ext says which. */
    EA_PIECE, EA_BEHAVIOUR,
    EA_COUNT
} EmoteAction;

typedef enum EmoteMode { EM_ONCE, EM_HOLD, EM_LOOP, EM_STOP } EmoteMode;   /* STOP: end it ("stops pacing") */

/* Faces (EA_EXPRESS). */
typedef enum EmoteExpr {
    EE_NEUTRAL, EE_SMILE, EE_GRIN, EE_LAUGH, EE_SMIRK, EE_FROWN, EE_ANGRY, EE_SAD, EE_SURPRISED,
    EE_SCARED, EE_DISGUST, EE_BLUSH, EE_NARROW, EE_WIDE, EE_BROW, EE_CLOSED, EE_WINK, EE_EYEROLL,
    EE_POUT, EE_PAIN, EE_BITE_LIP, EE_TONGUE, EE_LICK_LIPS, EE_COUNT
} EmoteExpr;

/* Arm poses (EA_ARMS). */
typedef enum EmoteArms {
    EAR_CROSSED, EAR_HIPS, EAR_BEHIND, EAR_CLASPED, EAR_HEART, EAR_HILT, EAR_RAISED, EAR_SPREAD,
    EAR_FISTS, EAR_HUG_SELF, EAR_COVER_FACE, EAR_COUNT
} EmoteArms;

typedef enum EmotePart {
    EP_NONE, EP_BODY, EP_HEAD, EP_FACE, EP_HAIR, EP_FOREHEAD, EP_CHEEK, EP_CHIN, EP_EAR, EP_MOUTH,
    EP_EYES, EP_NECK, EP_SHOULDER, EP_ARM, EP_ELBOW, EP_FOREARM, EP_HAND, EP_FIST, EP_FINGER,
    EP_CHEST, EP_BACK, EP_STOMACH, EP_WAIST, EP_HIP, EP_LEG, EP_KNEE, EP_FOOT, EP_LAP,
    EP_GROIN, EP_REAR,   /* the front of the pelvis and the back of it */
    EP_COUNT
} EmotePart;

typedef enum EmoteSide { ES_ANY, ES_LEFT, ES_RIGHT, ES_BOTH } EmoteSide;

typedef enum EmoteDir {
    ED_NONE, ED_UP, ED_DOWN, ED_AWAY, ED_FORWARD, ED_BACK, ED_LEFT, ED_RIGHT, ED_AROUND, ED_CLOSER,
    ED_ASIDE, ED_MIDDLE /* of the room */, ED_COUNT
} EmoteDir;

typedef enum EmoteSurface { EMS_NONE, EMS_WALL, EMS_FLOOR, EMS_DOOR, EMS_CEILING, EMS_WINDOW, EMS_COUNT } EmoteSurface;

/* Where something goes, relative to its target (EA_MOVE). */
typedef enum EmoteRel {
    EREL_NONE, EREL_TO, EREL_NEXT_TO, EREL_BEHIND, EREL_FRONT, EREL_AWAY, EREL_AROUND, EREL_BETWEEN,
    EREL_PAST, EREL_ON, EREL_AGAINST, EREL_DOWN, EREL_UP, EREL_COUNT
} EmoteRel;

/* Which way something shakes or moves (EA_SHAKE and friends). */
typedef enum EmoteAxis { EX_NONE, EX_FWD_BACK, EX_SIDE, EX_UP_DOWN, EX_COUNT } EmoteAxis;

typedef enum EmoteRefKind { ER_NONE, ER_ACTOR, ER_PROP, ER_SURFACE, ER_DIR } EmoteRefKind;

/* What an action is aimed at: someone (optionally a part of them), a prop, a wall / the floor,
 * or a direction. */
typedef struct EmoteRef {
    EmoteRefKind kind;
    int id;              /* actor index, prop index, EmoteSurface or EmoteDir */
    EmotePart part;      /* actors: which part (EP_NONE = the whole person) */
    EmoteSide side;
    bool other;          /* props: "the other bench", not the one someone's at */
} EmoteRef;

typedef struct EmoteCmd {
    int actor;
    EmoteAction action;
    EmoteMode mode;
    EmoteRef target;
    EmoteRef obj;        /* the thing being handed over or put down (GIVE, RELEASE), when that isn't the target */
    EmotePart eff;       /* what does it (EP_HAND, EP_FOOT...; EP_NONE = the realizer picks) */
    EmoteSide effSide;
    int expr, arms;      /* EmoteExpr / EmoteArms, for EA_EXPRESS / EA_ARMS */
    EmoteRel rel;
    EmoteAxis axis;
    float intensity;     /* 1 = normal, 0.5 = slight, 1.5 = vigorous */
    float speed;         /* 1 = normal, 0.6 = slow, 1.5 = quick */
    float near;          /* approach, move: how far from the person it stops, in m for a 1.7 m body
                          * (0 = the action's own: a conversation's distance; 0.35 = chest to chest) */
    int count;           /* repetitions (0 = the action's own default) */
    int group;           /* play order: groups start one after another */
    bool implied;        /* added by the parser (e.g. the look that goes with a wave) */
    bool weak;           /* a step that can be taken without getting up ("shifts closer", "giving
                          * him room"): someone sitting leans that way instead of standing */
    int clause;          /* the EmoteClause it came from, -1 if none */
    int ext;             /* EA_PIECE / EA_BEHAVIOUR: which one (emote_piece_get / emote_behaviour_get) */
} EmoteCmd;

typedef enum EmoteClauseStatus {
    ECS_SPEECH,        /* outside the asterisks: what's said */
    ECS_MATCHED,       /* understood: produced commands */
    ECS_NO_ACTOR,      /* about something else ("torchlight flickers") */
    ECS_NEGATED,       /* "doesn't smile", "without looking" */
    ECS_UNKNOWN,       /* about someone, but nothing in the vocabulary matched */
    ECS_UNREAL,        /* not happening now: "if he moves", "she could hug him", "wants to", a question */
} EmoteClauseStatus;

/* How a clause hangs from another: a sentence is a tree of them ("The woman who had hugged William
 * tells him that she will wait": what's told, and who she is, are clauses inside the main one). */
typedef enum EmoteLink {
    EL_MAIN,           /* it doesn't: the sentence's own */
    EL_AND,            /* beside it: and, or, but, then, a comma */
    EL_ON,             /* the rest of the same clause, after one inside it ("The woman who ... | sits down") */
    EL_BIT,            /* a few words without a verb, set off by commas ("arms crossed") */
    EL_WHILE,          /* at the same time: as, while, when, an -ing clause */
    EL_BEFORE, EL_AFTER, EL_UNTIL,
    EL_IF,             /* if, unless */
    EL_WHY,            /* because, though, "for forgetting" */
    EL_WITHOUT,        /* without, instead of, rather than: isn't done */
    EL_AS_IF,          /* as if, like: how, not what */
    EL_WHO,            /* about someone or something in it: who, whom, which, that */
    EL_WHERE,          /* where, how, what: a place, a way or a thing told by what goes on there */
    EL_THAT,           /* what's said, seen, thought ("says that he sat") */
    EL_TO,             /* what's wanted, tried, avoided ("refuses to kneel", "avoids touching him") */
} EmoteLink;
const char *emote_link_name(EmoteLink l);   /* "main", "and", "before", ... */

typedef struct EmoteClause {
    int start, len;            /* bytes in the parsed text */
    EmoteClauseStatus status;
    int actor;                 /* who it's about (-1 = nobody) */
    int pattern;               /* which lexicon pattern matched (-1 = a built-in rule or none) */
    int group;                 /* said words: the group they come before (== groups: after the last) */
    bool said;                 /* ECS_SPEECH: the words themselves (a quote), not a clause about
                                * speaking ("she says") */
    int parent;                /* the clause it hangs from, -1: none (EL_MAIN) */
    EmoteLink link;
} EmoteClause;

/* A sentence of description: the prose around the words, for telling it (a narrator's voice).
 * It goes with the groups it made, or, when it made none ("Torchlight flickers."), it's told on
 * its own before the next group. */
typedef struct EmoteNarration {
    int start, len;      /* bytes in the parsed text (quotes inside it are said clauses: leave them out) */
    bool with;           /* told alongside groups group..lastGroup (they start with it) */
    int group, lastGroup;/* !with: told before `group` (== groups: after the last) */
    int actor;           /* the one person it shows acting, or -1 (the scene, or several of them) */
} EmoteNarration;

typedef struct EmoteScript {
    int count;
    EmoteCmd cmds[EMOTE_MAX_CMDS];
    int clauseCount;
    EmoteClause clauses[EMOTE_MAX_CLAUSES];
    int groups;
    float delay[EMOTE_MAX_CLAUSES];   /* per group: a pause before it starts ("a beat", "for a
                                       * moment"), not counting the words said before it: those are
                                       * the clauses with `said` (the stage says them, then pauses) */
    int narrCount;
    EmoteNarration narr[EMOTE_MAX_NARR];   /* in the order they're written */
} EmoteScript;

/* Roughly how long words take to say, when nothing better (a voice) times them. */
float emote_speech_estimate(const char *text, int len);

/* Parses everything between *asterisks* in text (or, if there are none, everything outside
 * "quotes"). */
void emote_parse(const char *text, const EmoteCast *cast, EmoteScript *out);

/* ------------------------------------------------------------------ a conversation */

/* What one message leaves for the next. A player's short reply leans on the narrator's message
 * before it: "I stroke her hair" is about whoever was just with them, "I keep going" goes on with
 * what they were doing. Pass the same context to every message of a conversation, in order. */

/* How someone's body is, as far as the text has said (for picking a position). */
typedef enum EmotePose { EPOSE_STAND, EPOSE_KNEEL, EPOSE_SIT, EPOSE_LIE, EPOSE_BENT, EPOSE_ASTRIDE, EPOSE_FOURS } EmotePose;

/* Two people in a position: a behaviour marked `position` (data/emote/base.emote), done by
 * `actor` with `partner`. */
typedef struct EmotePosition { int beh, actor, partner; } EmotePosition;

#define EMOTE_MAX_POSITIONS 4

typedef struct EmoteContext {
    int recent[8], nrecent;            /* who was mentioned, most recently first */
    int partner[EMOTE_MAX_ACTORS];     /* whom each one last touched, or was touched by (-1 none) */
    EmotePose pose[EMOTE_MAX_ACTORS];
    int poseOn[EMOTE_MAX_ACTORS];      /* EPOSE_ASTRIDE: on whom */
    bool upOn[EMOTE_MAX_ACTORS];       /* EPOSE_STAND: up on a table or a crate */
    int npos;
    EmotePosition pos[EMOTE_MAX_POSITIONS];
    bool youNamed;                     /* the narrator has called the player "the adventurer" */
    int lastSubj;                      /* who the narrator's last sentence was about, -1 */
    /* a pronoun the text calls someone by besides their own (the model's slip: "her" for a man,
     * "holding her there" with only one woman in the room), until it calls them by theirs again;
     * 0 none (the parser's own pronoun numbers) */
    unsigned char alsoCalled[EMOTE_MAX_ACTORS];
    /* whose groin each one's hand was last on (-1 none), till they get up or go: "stroking him",
     * "her fingers tighten around him" go on being there */
    int handOn[EMOTE_MAX_ACTORS];
    /* ... and the other hand's, when each hand is on someone ("a hand in his lap, the other in
     * hers"): "moving both hands" works both */
    int handOn2[EMOTE_MAX_ACTORS];
    int propOn[EMOTE_MAX_ACTORS];      /* the table (or chest...) each one's hands were last put on, -1 none */
    int fiddle[EMOTE_MAX_ACTORS];      /* what each one is turning over in their fingers where they sit, -1 none */
    /* the part of someone else each one's hand was left on (ER_NONE none), till they move off,
     * let go or touch something else: "I grip tighter" goes on there */
    EmoteRef touchOn[EMOTE_MAX_ACTORS];
} EmoteContext;

void emote_context_init(EmoteContext *c);
/* emote_parse with the conversation so far: reads ctx and leaves this message in it (ctx may be
 * NULL: the message on its own). */
void emote_parse_in(const char *text, const EmoteCast *cast, EmoteContext *ctx, EmoteScript *out);

/* ------------------------------------------------------------------ the text form */

/* One command as "Mira place eff=hand.r t=William.shoulder hold". Returns the length. */
int emote_format_cmd(const EmoteCmd *c, const EmoteCast *cast, char *buf, int size);
/* The whole script, one "[group] command" per line. Returns the length. */
int emote_format(const EmoteScript *s, const EmoteCast *cast, char *buf, int size);
/* Reads commands in that form (the group prefix is optional: lines without one each start a
 * new group, unless they begin with "&", which joins the previous group). Lines it can't read
 * are skipped; returns how many it read. */
int emote_parse_commands(const char *text, const EmoteCast *cast, EmoteScript *out);
/* Replaces every behaviour in the script with the commands it's made of (later groups move back
 * to make room for the steps). emote_parse and emote_parse_commands call it themselves. */
void emote_expand_behaviours(EmoteScript *s, const EmoteCast *cast);
/* One level of a behaviour invocation (inv: EA_BEHAVIOUR) as commands, without groups: all its
 * lines, or (loops) only the ones that loop (a position's rhythm). step[k] (may be NULL) is the
 * step each one is in. Returns how many. */
int emote_behaviour_lines(const EmoteCmd *inv, const EmoteCast *cast, bool loops, EmoteCmd *out, int max, int *step);
/* The name an EmoteCmd's action goes by: a built-in action, a piece or a behaviour. */
const char *emote_cmd_action_name(const EmoteCmd *c);

/* The vocabulary, for prompts and tools. Each returns NULL past the end. */
const char *emote_action_name(int a);
const char *emote_expr_name(int e);
const char *emote_arms_name(int a);
const char *emote_part_name(int p);
const char *emote_dir_name(int d);
const char *emote_surface_name(int s);
const char *emote_rel_name(int r);
const char *emote_axis_name(int x);
const char *emote_mode_name(int m);
/* The default mode of an action (what "once"/"hold"/"loop" it gets when the text doesn't say). */
EmoteMode emote_action_default_mode(EmoteAction a);

/* How many lexicon patterns there are, and one as written (for coverage reports). */
int emote_pattern_count(void);
const char *emote_pattern_spec(int i);
const char *emote_pattern_source(int i, int *line);   /* "base" or a mod's name, and the line */

/* Called for every phrase the parser acts on, with the word it matched for each choice in it:
 * "run" and "along" for "lick|trace|drag|run ?#{SELFW} along @P" (a noun's with a #: "#thumb"),
 * "-" for an optional choice the text left out. `text` is the clause's words. For tools that
 * check which combinations of a phrase's words the tests reach (tools/lint_pairs.py, through
 * emote_test --trace-matches); NULL turns it off. */
typedef void (*EmoteMatchHook)(int pattern, int n, const char *const *words, const char *text, int textLen, void *user);
void emote_set_match_hook(EmoteMatchHook fn, void *user);

#endif
