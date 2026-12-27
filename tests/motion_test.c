/* motion_test.c - how people move, frame by frame, headless.
 *
 *   motion_test [--verbose] [--only WORD] [--part K/N] [--trace]
 *
 * stage_test looks at where everyone ends up; this looks at the way there. Each case plays one
 * line on a bare stage at 60 frames a second and measures:
 *
 *   skate   how far the foot that bears the weight slides over the floor, as a share of the way
 *           walked (or in metres, turning on the spot). A real foot stays where it's put.
 *   float   the most both feet are off the floor at once while walking
 *   sunk    how far a sole or a knee goes through the floor, whatever they're doing
 *   snap    the most any joint turns between two frames (a pose that jumps)
 *   moved   how far they got, along the way they were meant to go
 *   inside  how deep the middle of the body goes into the furniture in the way
 *   short   how far a hand, a mouth or a foot stays from what it goes to, at its nearest
 *
 * (Some cases start from another line, played and settled first: on her knees, down on the floor.)
 *
 * and, without a stage, the clips and the pieces (data/emote): how far a joint drifts between
 * two keys that are the same, and whether a loop's end runs on into its start.
 *
 * Every measurement has a limit; it exits with 1 if any is over. --part 2/4 does the second
 * quarter of the cases, to run the four side by side. Opens a hidden window
 * (characters build their meshes).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"
#include "raymath.h"
#include "character/animation.h"
#include "character/character.h"
#include "emote/emote.h"
#include "emote/emote_corpus.h"
#include "emote/emote_mods.h"
#include "emote/emote_stage.h"
#include "emote/emote_stage_rig.h"
#include "emote/emote_vocab.h"
#include "world/props.h"

#define DT (1.0f / 60.0f)
#define NONE 1e9f

static int g_checks, g_failed;
static bool g_verbose, g_trace;
static const char *g_only;
static int g_part = 1, g_partCount = 1;

static void check(const char *what, const char *measure, float got, float limit, bool atLeast)
{
    bool ok = atLeast ? got >= limit : got <= limit;
    g_checks++;
    if (!ok) g_failed++;
    if (!ok || g_verbose)
        printf("%s  %-34s %-7s %7.3f  (%s %.3f)\n", ok ? "ok  " : "FAIL", what, measure, got, atLeast ? "at least" : "at most", limit);
}

static float turn_deg(Quaternion a, Quaternion b)
{
    Quaternion d = QuaternionMultiply(QuaternionInvert(a), b);
    return 2.0f * atan2f(sqrtf(d.x * d.x + d.y * d.y + d.z * d.z), fabsf(d.w)) * RAD2DEG;
}

/* ------------------------------------------------------------------ on the stage */

static EmoteCast g_cast;
static CharacterParts g_parts[2];

typedef struct Case {
    const char *name, *text;
    float apart;          /* how far in front of Mira William stands */
    int prop;             /* a PropKind in the way, or -1 */
    float propX, propZ;
    int way;              /* which way she should go: 'f' forward, 'b' back, 'l' / 'r' her left / right, 's' either side, 0 */
    float moved;          /* at least this far that way */
    float skate;          /* at most: a share of the way walked, or metres if she only turns */
    float snap;           /* degrees in one frame */
    const char *from;     /* played first, and settled: what she starts from (NULL: standing) */
    EmotePart part, onto; /* this part of hers gets to that part of... (EP_NONE: not measured) */
    bool own;             /* ...herself, not William */
    float reach;          /* ...within this far (m), at its nearest */
} Case;

static const Case CASES[] = {
    { "walk over",            "*walks over to William*",                     4.0f, -1, 0, 0, 'f', 2.5f, 0.06f, 14.0f },
    { "walk slowly",          "*slowly walks over to William*",              4.0f, -1, 0, 0, 'f', 2.5f, 0.06f, 14.0f },
    { "hurry over",           "*rushes over to William*",                    4.0f, -1, 0, 0, 'f', 2.5f, 0.08f, 14.0f },
    { "a step closer",        "*takes a step closer to William*",            2.0f, -1, 0, 0, 'f', 0.4f, 0.10f, 14.0f },
    { "back away",            "*backs away from William*",                   1.2f, -1, 0, 0, 'b', 0.8f, 0.08f, 14.0f },
    { "a step back",          "*takes a step back*",                         1.2f, -1, 0, 0, 'b', 0.4f, 0.10f, 14.0f },
    { "walk away",            "*turns and walks away from William*",         1.2f, -1, 0, 0, 0,   NONE, 0.08f, 14.0f },
    { "step left",            "*steps to the left*",                         3.0f, -1, 0, 0, 'l', 0.4f, 0.10f, 14.0f },
    { "step right",           "*moves right*",                               3.0f, -1, 0, 0, 'r', 0.4f, 0.10f, 14.0f },
    { "step aside",           "*steps aside*",                               3.0f, -1, 0, 0, 's', 0.4f, 0.10f, 14.0f },
    { "a step to the side",   "*takes a step to the side*",                  3.0f, -1, 0, 0, 's', 0.4f, 0.10f, 14.0f },
    { "turn round",           "*turns around*",                              3.0f, -1, 0, 0, 0,   NONE, 0.05f, 14.0f },
    { "past a table",         "*walks over to William*",                     4.0f, PROP_TABLE, 0.0f, 2.0f, 'f', 2.5f, 0.08f, 14.0f },
    { "past a table, off line", "*walks over to William*",                   4.0f, PROP_TABLE, 0.3f, 2.0f, 'f', 2.5f, 0.08f, 14.0f },
    { "past a crate",         "*walks over to William*",                     4.0f, PROP_CRATE, 0.0f, 2.0f, 'f', 2.5f, 0.08f, 14.0f },
    { "backing into a table", "*backs away from William*",                   1.2f, PROP_TABLE, 0.0f, -0.9f, 0, NONE, 0.12f, 14.0f },
    { "sit on the floor",     "*sits down on the floor*",                    3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "kneel",                "*kneels*",                                    3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "kneel on both knees",  "*drops to both knees*",                       3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "kneel, then stand",    "*kneels, then stands up*",                    3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "crouch, then stand",   "*crouches, then stands up*",                  3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "lie down",             "*lies down on the floor*",                    3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "crawl",                "*gets down on all fours*",                    3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "bow",                  "*bows*",                                      3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "jump",                 "*jumps*",                                     3.0f, -1, 0, 0, 0, NONE, NONE, 16.0f },
    { "stop and sit",         "*walks over to William and sits down on the floor*", 4.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    /* arms and legs that take the long way round, from one pose to a quite different one */
    { "stretch",              "*stretches*",                                 3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "hug herself",          "*hugs herself*",                              3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f },
    { "arms wide, from fours", "*spreads her arms wide*",                    3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*gets down on all fours*" },
    { "a hand out, from fours", "*holds out a hand to William*",             1.5f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*gets down on all fours*" },
    { "beckon, from the floor", "*beckons to William*",                      3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*sits down on the floor*" },
    { "stretch, lying",       "*stretches*",                                 3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*lies down on the floor*" },
    /* what takes both feet, from her knees: up first */
    { "curtsy, from her knees", "*curtsies*",                                3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*drops to both knees*" },
    { "jump, from her knees", "*jumps*",                                     3.0f, -1, 0, 0, 0, NONE, NONE, 16.0f, "*drops to both knees*" },
    { "pace, from her knees", "*paces back and forth*",                      3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*drops to both knees*" },
    /* what's to be reached is reached: over to him, or up from where she is */
    { "kiss",                 "*kisses William on the lips*",                1.2f, -1, 0, 0, 0, NONE, NONE, 14.0f, NULL, EP_MOUTH, EP_MOUTH, false, 0.08f },
    { "kiss, from the floor", "*kisses William on the lips*",                1.5f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*sits down on the floor*", EP_MOUTH, EP_MOUTH, false, 0.10f },
    { "kiss, from her knees", "*kisses William on the cheek*",               1.5f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*drops to both knees*", EP_MOUTH, EP_CHEEK, false, 0.12f },
    { "his hand kissed",      "*kisses William's hand*",                     1.0f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*drops to both knees*", EP_MOUTH, EP_HAND, false, 0.10f },
    { "kick",                 "*kicks William in the shin*",                 1.5f, -1, 0, 0, 0, NONE, NONE, NONE, NULL, EP_FOOT, EP_LEG, false, 0.15f },
    { "slap",                 "*slaps William across the face*",             1.2f, -1, 0, 0, 0, NONE, NONE, NONE, NULL, EP_HAND, EP_CHEEK, false, 0.12f },
    { "hands on her knees",   "*puts her hands on her knees*",               3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f, NULL, EP_HAND, EP_KNEE, true, 0.10f },
    { "knees, on the floor",  "*puts a hand on her knee*",                   3.0f, -1, 0, 0, 0, NONE, NONE, 14.0f, "*sits down on the floor*", EP_HAND, EP_KNEE, true, 0.12f },
};

/* the sole of a foot, in the world: under the heel (0) and under the ball (1) */
static Vector3 sole(const Character *c, int side, int which)
{
    int b = RIG_FOOT[side];
    float s = c->measure.s;
    Vector3 a = c->skel.bones[b].bindPos, p = { a.x, 0.0f, a.z + (which ? 0.105f : -0.04f) * s };
    return Vector3Transform(Vector3Transform(p, c->skinMat[b]), character_transform(c));
}

static void add_prop(EmoteStage *st, PropKind kind, float x, float z)
{
    const PropInfo *in = prop_info(kind);
    EmoteStageProp p;
    memset(&p, 0, sizeof p);
    p.castProp = (int)kind;
    p.pos = (Vector3){ x, 0, z };
    p.half = in->half;
    p.top = in->top;
    p.seat = in->seat;
    p.flags = in->flags;
    emote_stage_add_prop(st, &p);
}

/* how far inside the prop's footprint p is (negative: that far outside) */
static float depth_in(const EmoteStageProp *q, Vector3 p)
{
    float dx = q->half.x - fabsf(p.x - q->pos.x), dz = q->half.z - fabsf(p.z - q->pos.z);
    return fminf(dx, dz);
}

/* how far her part is from the one it goes to (the nearer of two hands, knees...) */
static float reach_now(const EmoteStage *st, const Case *k)
{
    float d = NONE;
    for (int i = 0; i < 4; i++)
        d = fminf(d, Vector3Distance(emote_stage_part_point(st, 0, k->part, i & 1), emote_stage_part_point(st, k->own ? 0 : 1, k->onto, i >> 1)));
    return d;
}

static void run(const Case *k)
{
    static EmoteStage st;
    static EmoteScript sc;
    static EmoteContext cx;
    Character ch[2];
    emote_stage_init(&st, &g_cast);
    character_init_parts(&ch[0], &g_parts[0], (Vector3){ 0, 0, 0 }, 0.0f);
    character_init_parts(&ch[1], &g_parts[1], (Vector3){ 0, 0, k->apart }, PI);
    for (int i = 0; i < 2; i++) {
        ch[i].noSkin = true;
        emote_stage_add_actor(&st, i, &ch[i]);
    }
    if (k->prop >= 0) add_prop(&st, (PropKind)k->prop, k->propX, k->propZ);
    for (int f = 0; f < 60; f++) emote_stage_update(&st, DT);

    emote_context_init(&cx);
    emote_cast_set_speaker(&g_cast, "Mira");
    emote_stage_set_cast(&st, &g_cast);
    if (k->from) {
        emote_parse_in(k->from, &g_cast, &cx, &sc);
        emote_stage_play(&st, &sc);
        for (int f = 0, still = 0; f < 60 * 10 && still < 60; f++) {
            emote_stage_update(&st, DT);
            still = emote_stage_busy(&st) ? 0 : still + 1;
        }
    }
    emote_parse_in(k->text, &g_cast, &cx, &sc);
    if (g_verbose || g_trace) {
        printf("-- %s: %s\n", k->name, k->text);
        for (int i = 0; i < sc.count; i++) {
            char line[256];
            emote_format_cmd(&sc.cmds[i], &g_cast, line, sizeof line);
            printf("     %s\n", line);
        }
    }
    emote_stage_play(&st, &sc);

    const Character *c = &ch[0];
    Vector3 start = c->position, was = c->position;
    float yaw0 = c->yaw, wasYaw = c->yaw;
    Vector3 prev[2][2];
    for (int s = 0; s < 2; s++)
        for (int w = 0; w < 2; w++) prev[s][w] = sole(c, s, w);
    Pose pose = c->pose;
    float path = 0, slid = 0, high = 0, low = 0, snap = 0, snapT = 0, inside = -NONE, near = NONE;
    int snapBone = 0, after = 0;
    for (int f = 0; f < 60 * 20; f++) {
        emote_stage_update(&st, DT);
        float step = Vector3Distance(c->position, was), turn = fabsf(remainderf(c->yaw - wasYaw, 2.0f * PI));
        Vector3 now[2][2];
        int fs = 0, fw = 0;   /* the lowest point of either sole: what they're standing on */
        for (int s = 0; s < 2; s++)
            for (int w = 0; w < 2; w++) {
                now[s][w] = sole(c, s, w);
                if (now[s][w].y < now[fs][fw].y) { fs = s; fw = w; }
            }
        bool onFeet = st.actors[0].post.kind == SP_STAND && st.actors[0].postT >= st.actors[0].postDur;
        if (onFeet) {
            Vector3 d = Vector3Subtract(now[fs][fw], prev[fs][fw]);
            d.y = 0;
            if (step > 1e-4f || turn > 1e-4f || Vector3Length(d) > 5e-4f) slid += Vector3Length(d);
            if (step > 1e-4f) high = fmaxf(high, now[fs][fw].y);
        }
        low = fminf(low, now[fs][fw].y);
        for (int s = 0; s < 2; s++) low = fminf(low, rig_jpos(c->world, RIG_SHIN[s]).y);
        path += step;
        for (int b = 0; b < BONE_COUNT; b++) {
            float a = turn_deg(pose.local[b].r, c->pose.local[b].r);
            if (a > snap) { snap = a; snapBone = b; snapT = (float)f * DT; }
        }
        if (k->prop >= 0) inside = fmaxf(inside, depth_in(&st.props[0], c->position));
        if (k->part != EP_NONE) near = fminf(near, reach_now(&st, k));
        if (g_trace)
            printf("     t=%5.2f at (%5.2f %5.2f) yaw %6.1f speed %.2f  L heel %5.2f %5.2f %6.3f ball %6.3f  R heel %5.2f %5.2f %6.3f ball %6.3f  %s slid %.4f\n",
                   (float)f * DT, c->position.x, c->position.z, c->yaw * RAD2DEG, st.actors[0].speed, now[0][0].x, now[0][0].z, now[0][0].y,
                   now[0][1].y, now[1][0].x, now[1][0].z, now[1][0].y, now[1][1].y, fs ? "R" : "L", slid);
        memcpy(prev, now, sizeof prev);
        pose = c->pose;
        was = c->position;
        wasYaw = c->yaw;
        after = emote_stage_busy(&st) ? 0 : after + 1;
        if (f > 90 && after > 60) break;   /* and a second more, for the feet to come together */
    }
    float gx = c->position.x - start.x, gz = c->position.z - start.z;
    float ahead = gx * sinf(yaw0) + gz * cosf(yaw0), left = gx * cosf(yaw0) - gz * sinf(yaw0);
    if (g_verbose) printf("     walked %.2f m, slid %.3f m; the biggest snap is the %s's at %.2f s\n", path, slid, c->skel.bones[snapBone].name, snapT);
    if (k->moved < NONE) {
        float got = k->way == 'f' ? ahead : k->way == 'b' ? -ahead : k->way == 'l' ? left : k->way == 'r' ? -left : fabsf(left);
        check(k->name, "moved", got, k->moved, true);
    }
    if (k->skate < NONE) {
        check(k->name, "skate", path > 0.05f ? slid / path : slid, k->skate, false);
        if (path > 0.05f) check(k->name, "float", high, 0.02f, false);
    }
    check(k->name, "sunk", -low, 0.025f, false);
    if (k->snap < NONE) check(k->name, "snap", snap, k->snap, false);
    if (k->part != EP_NONE) check(k->name, "short", near, k->reach, false);
    if (k->prop >= 0) check(k->name, "inside", inside, -0.12f, false);
    for (int i = 0; i < 2; i++) character_free(&ch[i]);
}

/* ------------------------------------------------------------------ clips and pieces */

/* the furthest a joint gets from a key that the next key repeats */
static float hold_drift(const AnimClip *c)
{
    float worst = 0;
    Pose p;
    for (int t = 0; t < c->trackCount; t++) {
        const BoneTrack *tr = &c->tracks[t];
        for (int k = 0; k + 1 < tr->rotCount; k++) {
            if (turn_deg(tr->rot[k].q, tr->rot[k + 1].q) > 0.05f) continue;
            for (int u = 0; u <= 20; u++) {
                float at = tr->rot[k].time + (tr->rot[k + 1].time - tr->rot[k].time) * (float)u / 20.0f;
                clip_sample(c, at, &p, NULL);
                worst = fmaxf(worst, turn_deg(tr->rot[k].q, p.local[tr->bone].r));
            }
        }
    }
    return worst;
}

/* how much the joints' speed changes across a loop's seam, degrees a second */
static float seam_kick(const AnimClip *c)
{
    const float e = 0.001f;
    Pose a, b, d;
    float worst = 0;
    clip_sample(c, c->duration - e, &a, NULL);
    clip_sample(c, 0.0f, &b, NULL);
    clip_sample(c, e, &d, NULL);
    for (int t = 0; t < c->trackCount; t++) {
        int bn = c->tracks[t].bone;
        Quaternion in = QuaternionMultiply(QuaternionInvert(a.local[bn].r), b.local[bn].r);
        Quaternion out = QuaternionMultiply(QuaternionInvert(b.local[bn].r), d.local[bn].r);
        worst = fmaxf(worst, turn_deg(in, out) / e);
    }
    return worst;
}

static void clips(void)
{
    static const struct { const char *name; const AnimClip *(*get)(void); } LIB[] = {
        { "clip wave", anim_wave }, { "clip drink", anim_drink }, { "clip toast", anim_toast }, { "clip laugh", anim_laugh },
        { "clip chat", anim_chat }, { "clip nod", anim_nod }, { "clip strum", anim_strum },
    };
    for (int i = 0; i < (int)(sizeof LIB / sizeof LIB[0]); i++) {
        if (g_only && !strstr(LIB[i].name, g_only)) continue;
        check(LIB[i].name, "drift", hold_drift(LIB[i].get()), 1.0f, false);
        if (LIB[i].get()->loop) check(LIB[i].name, "seam", seam_kick(LIB[i].get()), 6.0f, false);
    }
    for (int i = 0; i < emote_piece_count(); i++) {
        const EmotePiece *pc = emote_piece_get(i);
        char name[96];
        snprintf(name, sizeof name, "piece %s", pc->name);
        if (g_only && !strstr(name, g_only)) continue;
        const AnimClip *c = emote_stage_piece_clip(i, false), *round = emote_stage_piece_clip(i, true);
        if (!c || !round) continue;
        check(name, "drift", hold_drift(c), 1.0f, false);
        if (pc->mode == EM_LOOP) check(name, "seam", seam_kick(round), 6.0f, false);
    }
}

/* The shipped character files read as people: a field added to a struct they're read into would
 * shift everything after it, and all that's sized by the body (how near to stand, where a hand
 * goes) would quietly go wrong. */
static void files(void)
{
    static const char *const NAME[] = { "mira", "william", "you" };
    for (int i = 0; i < 3; i++) {
        CharacterParts p;
        bool ok = character_parts_load_named(&p, NAME[i]);
        const BodyMeasure *m = &p.measure;
        ok = ok && m->s > 0.5f && m->s < 1.5f && m->ankleY > 0.0f && m->ankleY < m->hipY && m->hipY < m->waistY &&
             m->waistY < m->chestY && m->chestY < m->shoulderY && m->shoulderY < m->headCenter.y &&
             p.amp[0] >= 0.0f && p.amp[0] < 4.0f && p.amp[1] >= 0.0f && p.amp[1] < 4.0f;
        g_checks++;
        if (!ok) {
            g_failed++;
            printf("FAIL data/characters/%s.chr: the body it reads isn't one (scale %.3f)\n", NAME[i], m->s);
        }
        character_parts_free(&p);
    }
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--verbose")) g_verbose = true;
        else if (!strcmp(argv[i], "--trace")) g_trace = true;
        else if (!strcmp(argv[i], "--only") && i + 1 < argc) g_only = argv[++i];
        else if (!strcmp(argv[i], "--part") && i + 1 < argc && sscanf(argv[i + 1], "%d/%d", &g_part, &g_partCount) == 2 && g_partCount > 0) i++;
        else {
            fprintf(stderr, "usage: motion_test [--verbose] [--only WORD] [--part K/N] [--trace]\n");
            return 2;
        }
    }
    SetTraceLogLevel(LOG_WARNING);
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(64, 64, "motion_test");
    if (!character_parts_load_named(&g_parts[0], "mira") || !character_parts_load_named(&g_parts[1], "william")) {
        fprintf(stderr, "motion_test: can't load data/characters\n");
        return 2;
    }
    emote_cast_init(&g_cast);
    emote_cast_from_spec(&g_cast, "Mira she; William he");
    for (int k = 0; k < PROP_KIND_COUNT; k++) {
        const PropInfo *in = prop_info((PropKind)k);
        emote_cast_add_prop(&g_cast, in->name, in->aliases, in->flags & 63u);
    }
    emote_mods_reload(NULL, false, NULL);   /* the pieces */
    if (g_part == 1) files();
    if (g_part == 1) clips();
    for (int i = 0; i < (int)(sizeof CASES / sizeof CASES[0]); i++)
        if (i % g_partCount == g_part - 1 && (!g_only || strstr(CASES[i].name, g_only))) run(&CASES[i]);
    for (int i = 0; i < 2; i++) character_parts_free(&g_parts[i]);
    CloseWindow();
    printf("%d of %d motion checks hold\n", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
