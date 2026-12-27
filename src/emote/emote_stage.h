/* emote_stage.h - plays EmoteScripts on characters.
 *
 * The stage owns a handful of actors (Characters from character/) and props (crates, mugs...)
 * and turns each EmoteCmd into motion:
 *
 *   - locomotion: walking to a spot next to / behind / in front of someone or something, with
 *     the walk clip, turning, pacing, circling, backing away;
 *   - postures: sitting on a seat or the floor, kneeling, crouching, lying down (on the floor or
 *     a bench), crawling, leaning back against a wall or forward on a table, slumping, cowering;
 *   - gaze: chest, neck and head share the turn and the eyes lead, so a look at someone behind
 *     you turns your feet too;
 *   - the face: twenty expressions with ramps, holds and decays, winks, eye rolls, talking;
 *   - arms and legs: two-bone IK to points on other actors (a hand on William's left shoulder),
 *     props and walls, self-relative arm poses (arms crossed, hands on hips...), and gestures
 *     (wave, point, shrug, bow, clap...) built from small procedural curves and clips;
 *   - props: picked up, held, shaken, drunk from, handed over, put down.
 *
 * Every actor has channels (locomotion, posture, gaze, head, face, each arm, torso, legs); a
 * new command takes the channels it needs and fades out whatever had them. Commands play once,
 * hold until something replaces them, or loop (capped, so nothing fidgets forever). Groups in
 * the script play one after another: a group starts when the one before has got far enough
 * (arrived, sat down, finished the wave) and the words before it have been said. Words are said
 * one line after another, each through the voice callback (emote_stage_set_voice), which plays
 * them and says how long they take; the next line, or group, waits for them. So
 * `*stands up* "I'm done here." *walks away*` stands up, then says it, then walks away.
 * With emote_stage_play_told the descriptions are told too, through the narrator callback
 * (emote_stage_set_narrator): a sentence that has people doing things is told while they do them
 * (and what comes after waits for both), one that doesn't ("Torchlight flickers.") is told on
 * its own, like words.
 *
 * Nothing here knows about the level: walls come from an optional callback, props are boxes
 * with flags, and you draw everything yourself (props at EmoteStageProp.xf).
 *
 *     EmoteStage *st = malloc(sizeof *st);
 *     emote_stage_init(st, &cast);
 *     emote_stage_add_actor(st, castIndexOfMira, &miraCharacter);
 *     emote_stage_add_prop(st, &(EmoteStageProp){ .castProp = crate, .pos = {1, 0, 2}, ... });
 *     emote_parse(text, &cast, &script);
 *     emote_stage_play(st, &script);
 *     ... every frame: emote_stage_update(st, dt); draw characters and props
 */
#ifndef EMOTE_EMOTE_STAGE_H
#define EMOTE_EMOTE_STAGE_H

#include <stdbool.h>
#include "raylib.h"
#include "emote/emote.h"
#include "character/character.h"

#define EMOTE_STAGE_MAX_PROPS 64
#define EMOTE_STAGE_MAX_ACTS  64
#define EMOTE_STAGE_MAX_WAY   12
#define EMOTE_PROP_SOLID      (1u << 6)   /* blocks walking (crates, tables...) */
#define EMOTE_PROP_ROUND      (1u << 7)   /* a round footprint, half.x across (barrels, stools) */
#define EMOTE_PROP_LID        (1u << 8)   /* a lid that opens (chests): see `lid` */

/* A prop instance. Fill the first block; the stage keeps the rest. */
typedef struct EmoteStageProp {
    int castProp;        /* which EmoteCast prop this is (what the text calls it) */
    int user;            /* yours (e.g. which mesh to draw) */
    Vector3 pos;         /* middle of its base */
    float yaw;
    Vector3 half;        /* half extents: x across, y half height, z front to back */
    float top, seat;     /* top surface height; seat height (0 = not a seat) */
    unsigned flags;      /* EMOTE_PROP_* | EMOTE_PROP_SOLID */

    /* kept by the stage */
    Vector3 homePos;
    float homeYaw;
    int holder, hand;    /* actor holding it (-1) and which hand (0 left, 1 right, 2 both) */
    Matrix xf;           /* where to draw it this frame */
    float tilt;          /* radians it's tipped while held (drinking) */
    float heldYaw;       /* turn relative to the holder while held */
    float fallV;         /* dropped: falling speed */
    float lid;           /* EMOTE_PROP_LID: 0 shut .. 1 open (set before adding; kept by the stage) */
    float homeLid;
    bool flying;         /* thrown: on its way from flyFrom to flyHit, then down to flyRest */
    Vector3 flyFrom, flyHit, flyRest;
    float flyT, flyDur, flySpin;
    int flyAt, flyBy;    /* the stage actor it was thrown at (-1), and by */
    bool sliding;        /* nudged out of someone's way: slides to slideTo as they come up to it */
    Vector3 slideFrom, slideTo;
    float slideT;
    int slideBy;         /* the stage actor making way */
} EmoteStageProp;

/* The level, for walls and walking. All of these callbacks are optional. */
typedef struct EmoteStageWorld {
    void *user;
    /* The wall face nearest to p within maxDist: a point on it at p's height and its normal
     * (pointing out of the wall, into the room). door: it's a door. */
    bool (*wall)(void *user, Vector3 p, float maxDist, Vector3 *point, Vector3 *normal, bool *door);
    /* Can a body of this radius stand at p? (walls, the level's own furniture) */
    bool (*blocked)(void *user, Vector3 p, float radius);
    /* The door nearest to `from`: a point on it and its normal (into the room). */
    bool (*door)(void *user, Vector3 from, Vector3 *point, Vector3 *normal);
    /* The window nearest to `from`, the same way (without it: the nearest wall). */
    bool (*window)(void *user, Vector3 from, Vector3 *point, Vector3 *normal);
} EmoteStageWorld;

/* Someone starts saying words (an EmoteCast actor; the text isn't 0-terminated). Play them,
 * show them, and return how many seconds they take. */
typedef float (*EmoteSayFn)(void *user, int castActor, const char *text, int len);
/* A description starts being told: about castActor, who's acting it out right now, or -1 for the
 * scene. Returns how many seconds it takes. */
typedef float (*EmoteTellFn)(void *user, int castActor, const char *text, int len);

/* ---------------------------------------------------------------- internal state (read only) */

#define EMOTE_STAGE_LINE_TEXT  8192
#define EMOTE_STAGE_MAX_LINES  (EMOTE_MAX_CLAUSES + EMOTE_MAX_NARR)

/* Words to say before a group (a said clause of the script), or a description to tell. */
typedef struct StageLine {
    int slot;            /* said / told before this group (== groups: after the last), or, `with`,
                          * told as it starts */
    int actor;           /* cast actor, -1 = whoever the group after is about (told: the scene) */
    int off, len;        /* in EmoteStage.lineText (off < 0: no text, len is a byte count) */
    bool told;           /* a description, not words */
    bool with;           /* told alongside groups slot..lastGroup */
    int lastGroup;
    int at;              /* where it was in the text (for the order) */
} StageLine;

typedef enum StagePosture {
    SP_STAND, SP_SIT, SP_SIT_FLOOR, SP_KNEEL, SP_KNEEL2, SP_CROUCH, SP_LIE, SP_CRAWL,
    SP_LEAN_BACK, SP_LEAN_HANDS, SP_LEAN_EDGE, SP_SLUMP_WALL, SP_COWER, SP_STRADDLE, SP_COUNT
} StagePosture;

typedef struct StagePostureState {
    StagePosture kind;
    int prop;            /* the seat / bench / table, or -1 */
    Vector3 anchor;      /* world: seat point, wall point, ... */
    Vector3 normal;      /* world: the wall's normal for leans */
    float height;        /* seat or surface height above the floor */
    float slouch;        /* 0..1 extra slump */
    float lean;          /* sitting: tipped at the hips, forward (to 1.3) or back (to -1) */
    float lieYaw;        /* lying on a bench: the body's turn relative to the stand spot */
    Vector3 lieShift;    /* ... and where the pelvis goes, in the actor's model space */
    int onActor;         /* SP_STRADDLE: the stage actor they're on */
    int onPart, onSide;  /* ... the part the text named (EmotePart, EmoteSide), if any */
    int perch;           /* ... 0 astride (lap, hips, chest), 1 on a knee or a thigh, 2 on the shoulders,
                          * 3 up in their arms */
    float under;         /* SP_STRADDLE: what the knees rest on (a bench's top, or the floor: 0) */
    bool hands;          /* SP_LEAN_HANDS, sitting on a top: where the hands go (world), on the surface */
    Vector3 handAt[2];
} StagePostureState;

typedef struct StageLimbGoal {
    bool on;
    Vector3 p;           /* model space: wrist (hands) or ankle (feet) target */
    Vector3 palm;        /* model space: which way the palm / sole faces (0 = leave it) */
    Vector3 fwd;         /* model space: which way the fingers / toes point (0 = leave it) */
    Vector3 pole;        /* model space: which way the elbow / knee points */
    float w;
    bool fist;
    bool ownHead;        /* a hand on one's own head: the forearm may lie against it */
} StageLimbGoal;

/* a foot on the floor, or stepping (emote_stage_feet.c) */
typedef struct StageFoot {
    Vector3 at;          /* world, on the floor: under the ankle, the foot flat */
    float yaw;
    bool up;             /* swinging from `from`, t 0..1 of a step dur seconds long */
    float t, dur;
    Vector3 from;
    float fromYaw;
    float roll;          /* degrees: up over the ball (+) or back on the heel (-) */
} StageFoot;

/* a limb eased over a jump: each bone's rotation as asked for in the last frame, as shown in it,
 * and what's left between the two (an arm from the shoulder blade down, a leg from the thigh) */
typedef struct StageCalm {
    Quaternion raw[4], shown[4], off[4];
    float turned[4];             /* how far each was asked to turn in the last frame (radians) */
    float t, dur;
} StageCalm;

typedef struct StageActor {
    Character *ch;
    int cast;                    /* EmoteCast actor index */
    Vector3 homePos;
    float homeYaw;

    /* locomotion */
    bool hasGoal;
    Vector3 goal;
    float goalYaw;               /* face this way on arrival (if goalFace) */
    bool goalFace, goalKeepFacing;   /* keepFacing: back away without turning round */
    int goalAct;                 /* the act that asked for it (-1) */
    Vector3 way[EMOTE_STAGE_MAX_WAY];   /* corners on the way there, round the furniture */
    int wayCount, wayNext;
    Vector3 wayGoal;             /* the goal they were worked out for */
    bool waySet;
    float wayT;                  /* seconds since */
    float speed;                 /* current ground speed */
    Vector3 vel;               /* the way they're moving, in m/s (a walker slows before going the other way) */
    float turnTo;                /* in-place turn target (radians), when turning */
    int behind;                  /* gone to stand behind someone, on purpose (their index + 1; 0: no one) */
    bool turning;
    float stuckT;
    float bestDist;              /* the nearest they've come to the goal since it was set (0: not yet)  */
    int arrived;                 /* the act whose goal was just reached (-1) */
    float speedMul;              /* "slowly", "quickly" */
    float crawlPhase;
    StageFoot feet[2];           /* left, right */
    float gait;                  /* 0..1 through a stride (0: the right foot comes down) */
    float gaitW;                 /* how much of a full walk it is, 0 standing .. 1 */
    bool gaitOn, feetSet;
    int lastFoot;                /* the last to step */
    Vector3 feetPos;             /* where the body was when they last looked */
    float feetYaw, feetTurn;     /* ... which way it faced, and how fast it's turning */

    /* posture */
    StagePostureState post, prevPost;
    float postT, postDur;        /* transition progress (s) and length */

    /* gaze (world points) */
    Vector3 gazePt;              /* where the head is aimed now (smoothed) */
    float gazeW;
    bool gazeInit;
    Vector3 eyeTarget;           /* where the eyes go (they lead the head) */
    float idleT;                 /* idle glance timer */
    Vector3 idleOff;
    int reactActor;              /* someone just did something to us: look at them */
    float reactT;
    int addressee;               /* who this actor last did something to (-1) */

    /* the face */
    float talkT, talkPhase;
    float flinchT;               /* a hit or a shove: a short recoil */
    int flinchFrom;
    float spin;                  /* still to turn, spinning on the spot (radians) */
    int putCmd[4], putN;             /* pushed onto something: their sitting (lying) down waits for the push */
    int putAct, putSerial;
    Vector3 shove;               /* world velocity from a push */

    /* up on something, and out of the room */
    int top;                     /* 1 + the prop they're standing on (0: the floor) */
    struct { bool on, jump; float t, dur; Vector3 from, to; float yaw; int top; Vector3 foot[2]; float footYaw[2]; } hop;   /* on the way up onto it, or down */
    int gone;                    /* 0 here, 1 going out through the door, 2 outside, 3 coming back in */
    Vector3 doorPt, doorN;       /* ... the door it was */

    /* hands */
    int held[2];                 /* stage prop in each hand (-1) */

    /* this frame */
    StageLimbGoal hand[2], foot[2];
    bool swings[4];              /* a hand (left, right) or a foot hitting, kicking or stamping: as fast as it goes */
    float bend;                  /* forward bend for reaching low (radians) */
    float reachLean;
    /* a hand on someone's hand that is itself on this body ("her palms on his, on her chest"):
     * bending after it only chases it down, as it moves with the bend */
    bool chaseHand[2];
    float clearLean;           /* straightened up out of someone else's body (degrees, eased) */
    float reachVel, clearVel;  /* how fast those two are changing (degrees a second) */
    float reachCut;            /* how much of 90 degrees reach_fix may not bend, to keep off others (eased) */
    float armSwivel[2];        /* each elbow swung round the shoulder-hand line, out of a body (radians, eased) */             /* reach_fix's bend forward to a hand out of reach (degrees), eased */
    float crouchW;               /* extra knee bend for reaching the floor */
    float bendWas, crouchWas;    /* both as they were in the last frame (they come up again at a body's pace) */
    /* the hips, spine, chest, neck and head: as posed in the last frame, as shown in it, and what's
     * still left of a jump between the two (smooth_body) */
    struct { Quaternion raw, shown, off; float t, dur; } calm[5];
    struct { Vector3 raw, shown, off; float t, dur; } calmHips;
    StageCalm calmArm[2], calmLeg[2];   /* the same for each arm and leg (smooth_limbs) */
    Vector3 wristWas[2];       /* where each wrist was asked to be in the last frame, from the chest */
    float wristWent[2];        /* ... and how far that was from the frame before */
    float offFloor[2];         /* which way each elbow went to stay off the floor */
    float kneeLift;            /* how much higher the body's carried while its knees would be in it */
    float seatTurn, seatOff, seatVel;   /* turning on the seat they're on: what's left to turn, how far round they are, how fast (radians) */
    bool calmOn, limbsOn;
    Matrix world[MAX_BONES], skin[MAX_BONES];
} StageActor;

typedef struct StageAct {
    bool live;
    EmoteCmd cmd;
    int actor;                   /* stage actor */
    int serial;                  /* start order */
    int play;                    /* which emote_stage_play it came from (-1: a reaction) */
    unsigned chans;
    int side;                    /* 0 left, 1 right, 2 both (arms / legs) */
    int phase;                   /* 0 waiting (to arrive / stand up / pick up), 1 running */
    int wait;                    /* what phase 0 waits for (WAIT_* bits) */
    int dep;                     /* the act it waits on (a pick-up), -1 */
    float t;                     /* seconds into the running phase */
    float w;                     /* fade weight */
    float dur;                   /* running length for once-acts (<= 0: until replaced) */
    float fadeIn, fadeOut;
    float block;                 /* the next group waits until t >= block */
    bool ending;
    float age;                   /* seconds since it started (any phase) */
    float hcPitch, hcYaw, hcRoll; /* a head contact's bend, eased toward what it aims at (radians) */
    float hcUp;                  /* and its chin up to something above (degrees) */
    bool hcSet;
    int prop;                    /* stage prop it's about (-1) */
    int tactor;                  /* stage actor it's about (-1) */
    int tpart, tside[2];         /* contacts: the part of them, and its side for each of our hands */
    int eff;                     /* EP_HAND or EP_FOOT */
    int obj;                     /* the prop being put down (RELEASE) */
    StagePostureState post;      /* postures: where to */
    Vector3 center;              /* pace / circle */
    float radius, ang;
    int sub;                     /* action-specific step */
    int refit;                   /* floor postures: times it moved to find room for the body */
    float subT;
    Vector3 point, normal;       /* world: a fixed target (wall spot, floor spot, direction) */
    bool hasPoint;
    int stays;                   /* a stroke or a squeeze by a hand already resting there: what it goes back to (EA_*, 0: lets go) */
    bool reacted;
    bool reaction;               /* made by react(): someone else's act happening to this actor */
    bool unlean;                 /* a lean in a seat for a moment: back to lean0 when it ends */
    float lean0;
    float seed;
} StageAct;

typedef struct EmoteStage {
    EmoteCast cast;
    EmoteStageWorld world;
    int actorCount;
    StageActor actors[EMOTE_MAX_ACTORS];
    int castToStage[EMOTE_MAX_ACTORS];
    int propCount;
    EmoteStageProp props[EMOTE_STAGE_MAX_PROPS];
    StageAct acts[EMOTE_STAGE_MAX_ACTS];

    /* the script being played */
    EmoteScript script;
    bool playing;
    int nextGroup;               /* the group that starts next */
    float groupClock;            /* seconds since the last group started */
    bool waiting;                /* the group before is done: saying the words, then the pause */
    float pauseLeft;             /* the script's pause before the next group */

    /* the words in the script */
    EmoteSayFn say;
    void *sayUser;
    EmoteTellFn tell;
    void *tellUser;
    int lineCount, lineNext;
    StageLine lines[EMOTE_STAGE_MAX_LINES];
    char lineText[EMOTE_STAGE_LINE_TEXT];
    float lineLeft;              /* seconds until the line being said is over (it carries on into a
                                  * new script, which waits for it) */
    int lineActor;               /* stage actor saying it (-1) */
    int lineCovers;              /* what's being told goes with the groups up to this one (-1) */

    int focus;                   /* stage actor everyone's attention is on (-1) */
    float time;
    float loopCap;               /* seconds a looping action runs before it settles (20) */
    bool bindPose;
    unsigned rng;        /* idle fidgets: how far it's got depends on time */
    unsigned actRng;     /* each command's own choices (which side, which way): only starting one
                          * moves it on, so the same messages make the same choices however long
                          * they took, and emote_stage_reset starts it again */
    int playId, serial;
    bool wallHint;               /* the next lean against a wall uses this wall point (pushed against it) */
    Vector3 wallHintPt, wallHintN;
} EmoteStage;

/* ---------------------------------------------------------------- API */

void emote_stage_init(EmoteStage *s, const EmoteCast *cast);
/* The cast may change (names, props) as long as indices stay the same. */
void emote_stage_set_cast(EmoteStage *s, const EmoteCast *cast);
void emote_stage_set_world(EmoteStage *s, EmoteStageWorld world);
/* An actor on stage; its current position and yaw become its home. Returns the stage index. */
int emote_stage_add_actor(EmoteStage *s, int castActor, Character *c);
int emote_stage_add_prop(EmoteStage *s, const EmoteStageProp *p);
void emote_stage_clear_props(EmoteStage *s);

/* Plays a script: commands already running keep going until the new ones take their
 * channels; groups still waiting from an earlier script are dropped (a line being said is
 * finished first). The words in it only move mouths, for as long as they'd take to say. */
void emote_stage_play(EmoteStage *s, const EmoteScript *script);
/* The same for a script parsed from text: its words are said through the voice callback. */
void emote_stage_play_text(EmoteStage *s, const EmoteScript *script, const char *text);
/* ... and its descriptions told through the narrator callback, in turn with the rest. */
void emote_stage_play_told(EmoteStage *s, const EmoteScript *script, const char *text);
/* Who tells the descriptions (optional; without it, they're timed by emote_speech_estimate). */
void emote_stage_set_narrator(EmoteStage *s, EmoteTellFn tell, void *user);
/* Who says the words (optional; without it, they're timed by emote_speech_estimate). */
void emote_stage_set_voice(EmoteStage *s, EmoteSayFn say, void *user);
/* The stage actor saying a line right now, or -1. */
int emote_stage_speaker(const EmoteStage *s);
/* Cuts the words short: the line being said ends now and the script's other lines are dropped
 * (stop the voice yourself). The script's actions carry on. */
void emote_stage_hush(EmoteStage *s);
/* Ends everything: actors snap back home and stand, props go back where they were. */
void emote_stage_reset(EmoteStage *s);
/* Ends everything but leaves people where they are: they stand up on the spot, and only what
 * was in their hands goes back where it was. */
void emote_stage_reset_poses(EmoteStage *s);
/* Animates every actor (calls character_animate / character_finish itself). */
void emote_stage_update(EmoteStage *s, float dt);
/* Still working through groups (or someone is still walking). */
bool emote_stage_busy(const EmoteStage *s);
/* Winds everything down without snapping: the script stops, whatever is going on fades out,
 * held things are put down and everyone stands up. Keep updating until emote_stage_settled(),
 * e.g. before handing the characters back to the rest of a game. */
void emote_stage_settle(EmoteStage *s);
/* Nothing playing, nobody walking or holding anything, everyone standing. */
bool emote_stage_settled(const EmoteStage *s);
/* Who's looking at whom by default: the actor the scene is about (the speaker). */
void emote_stage_set_focus(EmoteStage *s, int castActor);

/* Someone who has left the room ("walks out", "slips through the door"): don't draw them, or what
 * they hold. They come back in by the same door for the next thing they do. */
bool emote_stage_gone(const EmoteStage *s, int stageActor);

/* For a HUD: what an actor is doing, e.g. "sit crate, look William, arms crossed". Ends with
 * "THROUGH THE WALL (head, 0.21 m)" when the body pokes through one. */
int emote_stage_describe(const EmoteStage *s, int stageActor, char *buf, int size);
/* How far an actor's body pokes through the nearest wall (the deepest joint, allowing for the
 * flesh around it), 0 = clear. *bone (optional) gets the joint. */
float emote_stage_wall_clip(const EmoteStage *s, int stageActor, int *bone);
/* How far two actors' bodies have gone into each other (or, with a == b, an arm into its own
 * body): each body as a few capsules (head, torso, thighs, shins, upper arms, forearms with the
 * hand), the deepest overlap in metres (a forearm's counts a little less: it rests on people), 0 =
 * clear. *partA / *partB (optional) get the two parts' names. */
float emote_stage_body_overlap(const EmoteStage *s, int a, int b, const char **partA, const char **partB);
/* Where on an actor a part is, in the world: the surface point the stage aims contacts at
 * (EP_MOUTH the lips, EP_GROIN the front of the hips...; side 0 left, 1 right). */
Vector3 emote_stage_part_point(const EmoteStage *s, int stageActor, EmotePart part, int side);

#endif
