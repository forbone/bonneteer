/* emote_stage.c - plays EmoteScripts on characters (see emote_stage.h).
 *
 * Each frame, per actor:
 *   1. the animator's base clip (idle or walk) gives the starting pose;
 *   2. the posture (sitting, kneeling, lying...) bends it and plants the feet;
 *   3. torso and leg gestures (bow, shrug, laugh, stomp) add on top;
 *   4. the gaze turns chest, neck and head, then head gestures (nod, shake) add on top;
 *   5. arm gestures write the arms directly (the wave clip) or set IK goals: contacts on people
 *      and props, self-relative poses (arms crossed), held props;
 *   6. two-bone IK solves the arms and legs;
 *   7. the face: resting face, expressions, gesture overlays, talking, the eyes on the target.
 * Acts (one per command) own channels and fade in and out, so a new command crossfades from
 * whatever it replaces.
 */
#include "emote/emote_stage.h"
#include "emote/emote_stage_rig.h"
#include "emote/emote_vocab.h"
#include "emote/emote_lexicon.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "raymath.h"

enum {
    CH_LOCO = 1 << 0, CH_POSTURE = 1 << 1, CH_GAZE = 1 << 2, CH_HEAD = 1 << 3, CH_FACE = 1 << 4,
    CH_ARM_L = 1 << 5, CH_ARM_R = 1 << 6, CH_TORSO = 1 << 7, CH_LEGS = 1 << 8,
};
#define CH_ARMS (CH_ARM_L | CH_ARM_R)

/* what an act waits for before it starts: its own walk, another act to end, another act's walk to
 * get there, the person it's aimed at to have stopped moving */
enum { WAIT_ARRIVE = 1, WAIT_DEP = 2, WAIT_WALK = 4, WAIT_SETTLE = 8, WAIT_UP = 16 };

#define WALK_SPEED  1.15f
#define CRAWL_SPEED 0.42f
#define SHUFFLE_MAX 0.7f   /* how far someone goes on their knees, rather than getting up to walk */
#define TURN_RATE   4.0f

/* ------------------------------------------------------------------ small things */

static Vector3 v3(float x, float y, float z) { return (Vector3){ x, y, z }; }
static Vector3 vadd(Vector3 a, Vector3 b) { return Vector3Add(a, b); }
static Vector3 vsub(Vector3 a, Vector3 b) { return Vector3Subtract(a, b); }
static Vector3 vmul(Vector3 a, float s) { return Vector3Scale(a, s); }
static float vlen(Vector3 a) { return Vector3Length(a); }
static Vector3 vnorm(Vector3 a)
{
    float l = vlen(a);
    return l > 1e-6f ? vmul(a, 1.0f / l) : v3(0, 0, 1);
}
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float wrapf(float a)
{
    while (a > PI) a -= 2.0f * PI;
    while (a < -PI) a += 2.0f * PI;
    return a;
}
static float yaw_to(Vector3 from, Vector3 to) { return atan2f(to.x - from.x, to.z - from.z); }
static float flat_dist(Vector3 a, Vector3 b) { return sqrtf((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z)); }
static Vector3 flatv(Vector3 v) { v.y = 0.0f; return v; }
static Vector3 rot_y(Vector3 v, float a)
{
    float c = cosf(a), s = sinf(a);
    return v3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}
static Vector3 fwd_of(float yaw) { return v3(sinf(yaw), 0, cosf(yaw)); }
static Vector3 left_of(float yaw) { return v3(cosf(yaw), 0, -sinf(yaw)); }
static float frand(EmoteStage *s)
{
    s->rng = s->rng * 1664525u + 1013904223u;
    return (float)(s->rng >> 8) / 16777216.0f;
}
#define ACT_RNG_START 0x2545f491u
static float act_rand(EmoteStage *s)
{
    s->actRng = s->actRng * 1664525u + 1013904223u;
    return (float)(s->actRng >> 8) / 16777216.0f;
}
static float act_I(const StageAct *x) { return x->cmd.intensity > 0.0f ? clampf(x->cmd.intensity, 0.3f, 2.0f) : 1.0f; }
static float act_sp(const StageAct *x) { return x->cmd.speed > 0.0f ? clampf(x->cmd.speed, 0.3f, 2.5f) : 1.0f; }
static int act_count(const StageAct *x, int def) { return x->cmd.count > 0 ? (x->cmd.count > 12 ? 12 : x->cmd.count) : def; }

/* ------------------------------------------------------------------ actors */

static Matrix axf(const StageActor *a) { return character_transform(a->ch); }
static Vector3 to_world(const StageActor *a, Vector3 m) { return Vector3Transform(m, axf(a)); }
static Vector3 to_model(const StageActor *a, Vector3 w) { return rot_y(vsub(w, a->ch->position), -a->ch->yaw); }
static Vector3 dir_to_world(const StageActor *a, Vector3 d) { return rot_y(d, a->ch->yaw); }
static Vector3 dir_to_model(const StageActor *a, Vector3 d) { return rot_y(d, -a->ch->yaw); }

static Vector3 actor_eye(const StageActor *a) { return to_world(a, rig_eye_point(a->ch, a->world)); }
static Vector3 actor_part(const StageActor *a, EmotePart part, int side, Vector3 *n)
{
    Vector3 p, nn;
    rig_part(a->ch, a->skin, part, side, &p, &nn);
    if (n) *n = dir_to_world(a, nn);
    return to_world(a, p);
}
static Vector3 actor_joint(const StageActor *a, int bone) { return to_world(a, rig_jpos(a->world, bone)); }
static bool upright(const StageActor *a) { return a->post.kind == SP_STAND && a->postT >= a->postDur; }
/* in the posture they're in, done getting there (a lean or slump in the seat changes only the
 * slouch: they're still sat) */
static bool posed(const StageActor *a) {
    return a->postT >= a->postDur || (a->prevPost.kind == a->post.kind && a->prevPost.prop == a->post.prop);
}

static int stage_of(const EmoteStage *s, int castActor)
{
    return castActor >= 0 && castActor < EMOTE_MAX_ACTORS ? s->castToStage[castActor] : -1;
}

/* ------------------------------------------------------------------ props */

static Vector3 prop_to_local(const EmoteStageProp *p, Vector3 w) { return rot_y(vsub(w, p->pos), -p->yaw); }
static Vector3 prop_to_world(const EmoteStageProp *p, Vector3 l) { return vadd(rot_y(l, p->yaw), p->pos); }
static float prop_dist(const EmoteStageProp *p, Vector3 w) { return stage_prop_dist(p, w); }
static Vector3 prop_center(const EmoteStageProp *p) { return Vector3Transform(v3(0, p->half.y, 0), p->xf); }
/* the point on its top nearest to `from` (inset from the edges) */
static Vector3 prop_top(const EmoteStageProp *p, Vector3 from, float inset)
{
    Vector3 l = prop_to_local(p, from);
    float ix = fmaxf(p->half.x - inset, 0.0f), iz = fmaxf(p->half.z - inset, 0.0f);
    if (p->flags & EMOTE_PROP_ROUND) {
        float r = sqrtf(l.x * l.x + l.z * l.z);
        if (r > ix) { l.x *= ix / r; l.z *= ix / r; }
    } else {
        l.x = clampf(l.x, -ix, ix);
        l.z = clampf(l.z, -iz, iz);
    }
    l.y = p->top;
    return prop_to_world(p, l);
}
/* the point on its sides nearest to `from`, at height h, and the outward normal */
static Vector3 prop_side(const EmoteStageProp *p, Vector3 from, float h, Vector3 *n)
{
    Vector3 l = prop_to_local(p, from), nl;
    float hx = p->half.x, hz = p->half.z;
    if (p->flags & EMOTE_PROP_ROUND) {
        float r = sqrtf(l.x * l.x + l.z * l.z);
        nl = r > 1e-4f ? v3(l.x / r, 0, l.z / r) : v3(0, 0, 1);
        l.x = nl.x * hx;
        l.z = nl.z * hx;
    } else if (fabsf(l.x) - hx > fabsf(l.z) - hz) {
        nl = v3(l.x >= 0 ? 1.0f : -1.0f, 0, 0);
        l.x = nl.x * hx;
        l.z = clampf(l.z, -hz * 0.8f, hz * 0.8f);
    } else {
        nl = v3(0, 0, l.z >= 0 ? 1.0f : -1.0f);
        l.z = nl.z * hz;
        l.x = clampf(l.x, -hx * 0.8f, hx * 0.8f);
    }
    l.y = clampf(h - p->pos.y, 0.05f, fmaxf(0.06f, p->top - 0.03f));
    if (n) *n = rot_y(nl, p->yaw);
    return prop_to_world(p, l);
}
static void prop_rest_xf(EmoteStageProp *p) { p->xf = MatrixMultiply(MatrixRotateY(p->yaw), MatrixTranslate(p->pos.x, p->pos.y, p->pos.z)); }

/* A chest's lid swings up about a hinge along the back of the top (props.h). The front edge of
 * it, `lat` across from the middle, with the lid open by `open` (0..1), and which way it faces. */
#define LID_HINGE_Y 0.38f
#define LID_HINGE_Z (-0.25f)
#define LID_SWING   1.9f
static Vector3 lid_edge(const EmoteStageProp *p, float open, float lat, Vector3 *n)
{
    float k = clampf(open, 0.0f, 1.0f);
    float a = k * k * (3.0f - 2.0f * k) * LID_SWING, c = cosf(a), s = sinf(a);
    float y = 0.06f, z = 2.0f * p->half.z;
    Vector3 l = v3(lat, LID_HINGE_Y + y * c + z * s, LID_HINGE_Z - y * s + z * c);
    if (n) *n = rot_y(v3(0, s, c), p->yaw);
    return prop_to_world(p, l);
}

static int find_prop(const EmoteStage *s, int kind, int ai, bool preferHeld);
/* "the other bench": the nearest one of them that no one's sitting at (nor standing by, for the one
 * who goes to it), or the nearest but one */
static int other_prop(const EmoteStage *s, int kind, int ai)
{
    const StageActor *a = &s->actors[ai];
    int first = find_prop(s, kind, ai, false), best = -1;
    float bd = 1e9f;
    for (int i = 0; i < s->propCount; i++) {
        const EmoteStageProp *p = &s->props[i];
        if (p->castProp != kind) continue;
        float d = flat_dist(p->pos, a->ch->position);
        bool taken = false;
        for (int k = 0; k < s->actorCount; k++) taken |= s->actors[k].post.prop == i;
        if (taken) d += 100.0f;
        else if (i == first) d += 50.0f;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
static int find_prop(const EmoteStage *s, int kind, int ai, bool preferHeld)
{
    const StageActor *a = &s->actors[ai];
    if (preferHeld)
        for (int h = 0; h < 2; h++)
            if (a->held[h] >= 0 && (kind < 0 || s->props[a->held[h]].castProp == kind)) return a->held[h];
    int best = -1;
    float bd = 1e9f;
    for (int i = 0; i < s->propCount; i++) {
        const EmoteStageProp *p = &s->props[i];
        if (kind >= 0 && p->castProp != kind) continue;
        float d = flat_dist(p->pos, a->ch->position);
        if (p->holder >= 0 && p->holder != ai) d += 50.0f;
        /* a stool with others right at it, busy with each other ("sits back down on the stool",
         * the nearest one where the two of them are): the other one */
        if ((p->flags & EMOTE_PROP_SEAT) && p->half.x < 0.3f && p->half.z < 0.3f && a->post.prop != i)
            for (int k = 0; k < s->actorCount; k++) {
                const StageActor *o = &s->actors[k];
                if (k == ai || o->gone || o->post.prop == i) continue;
                if (flat_dist(actor_joint(o, BONE_PELVIS), p->pos) < 0.45f || flat_dist(actor_joint(o, BONE_HEAD), p->pos) < 0.3f) {
                    d += 3.0f;
                    break;
                }
            }
        if (d < bd) { bd = d; best = i; }
    }
    /* none in the room: something like it ("the box" where there are only crates) */
    if (best < 0 && kind >= 0 && kind < s->cast.propCount)
        for (int i = 0; LEX_ALIKE[i][0] && best < 0; i++) {
            if (strcmp(LEX_ALIKE[i][0], s->cast.props[kind].name)) continue;
            for (int p = 0; p < s->propCount; p++) {
                const EmoteStageProp *q = &s->props[p];
                if (q->castProp < 0 || q->castProp >= s->cast.propCount || strcmp(s->cast.props[q->castProp].name, LEX_ALIKE[i][1])) continue;
                float d = flat_dist(q->pos, a->ch->position) + (q->holder >= 0 && q->holder != ai ? 50.0f : 0.0f);
                if (d < bd) { bd = d; best = p; }
            }
        }
    return best;
}

static float prop_dist(const EmoteStageProp *p, Vector3 at);
static int prop_under(const EmoteStage *s, int pi);
static bool prop_named(const EmoteStage *s, const EmoteStageProp *p, const char *name)
{
    return p->castProp >= 0 && p->castProp < s->cast.propCount && !strcmp(s->cast.props[p->castProp].name, name);
}

/* "her hand stills on the book she'd been pretending to read", "she closes the book": said by
 * someone standing at the bookshelf, it's one of the books there, not the one on a table across the
 * room (what can be done to a book where it stands: touching it, looking, opening, closing) */
static bool act_on_shelf_book(EmoteAction act)
{
    return act == EA_PLACE || act == EA_STROKE || act == EA_TOUCH || act == EA_POINT || act == EA_LOOK ||
           act == EA_GLANCE || act == EA_OPEN || act == EA_CLOSE;
}

static int shelf_book(const EmoteStage *s, int pi, int ai, bool ok)
{
    if (!ok || pi < 0 || !prop_named(s, &s->props[pi], "book") || s->props[pi].holder >= 0) return pi;
    Vector3 at = s->actors[ai].ch->position;
    float bd = prop_dist(&s->props[pi], at);
    for (int i = 0; i < s->propCount; i++) {
        float d = prop_dist(&s->props[i], at);
        if (prop_named(s, &s->props[i], "shelf") && d < 2.0f && bd > 2.0f * d + 1.0f) return i;
    }
    return pi;
}

static int nearest_prop_with(const EmoteStage *s, int ai, unsigned flags, float maxDist, bool freeOnly)
{
    const StageActor *a = &s->actors[ai];
    int best = -1;
    float bd = maxDist;
    for (int i = 0; i < s->propCount; i++) {
        const EmoteStageProp *p = &s->props[i];
        if (!(p->flags & flags)) continue;
        if (freeOnly && p->holder >= 0) continue;
        float d = prop_dist(p, a->ch->position);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

static bool prop_taken(const EmoteStage *s, int pi, int except)
{
    for (int i = 0; i < s->actorCount; i++)
        if (i != except && (s->actors[i].post.prop == pi) && s->actors[i].post.kind != SP_STAND) return true;
    return false;
}

static bool wall_near(const EmoteStage *s, Vector3 from, float maxDist, Vector3 *pt, Vector3 *n, bool *door);
/* a wall, or a door or a window when the text says so (and the world knows where one is) */
static bool surface_near(const EmoteStage *s, int surf, Vector3 from, float maxDist, Vector3 *pt, Vector3 *n)
{
    bool door = false;
    bool (*at)(void *, Vector3, Vector3 *, Vector3 *) = surf == EMS_DOOR ? s->world.door : surf == EMS_WINDOW ? s->world.window : NULL;
    if (at && at(s->world.user, from, pt, n)) {
        if (flat_dist(*pt, from) <= maxDist + 4.0f) {
            pt->y = from.y;
            *n = vnorm(flatv(*n));
            return true;
        }
    }
    return wall_near(s, from, maxDist, pt, n, &door);
}

static bool wall_near(const EmoteStage *s, Vector3 from, float maxDist, Vector3 *pt, Vector3 *n, bool *door)
{
    bool d = false;
    if (!s->world.wall || !s->world.wall(s->world.user, from, maxDist, pt, n, &d)) return false;
    if (door) *door = d;
    *n = vnorm(flatv(*n));
    return true;
}

/* "leans on the wall by the chest": the wall there */
static bool wall_by(const EmoteStage *s, const StageAct *x, Vector3 from, Vector3 *pt, Vector3 *n)
{
    const EmoteRef *o = &x->cmd.obj;
    if (o->kind == ER_PROP)
        for (int i = 0; i < s->propCount; i++) {
            const EmoteStageProp *p = &s->props[i];
            if (p->castProp == o->id && p->holder < 0) return wall_near(s, v3(p->pos.x, from.y, p->pos.z), 1.6f, pt, n, NULL);
        }
    return o->kind == ER_SURFACE && o->id == EMS_DOOR && surface_near(s, EMS_DOOR, from, 9.0f, pt, n);
}

static int act_idx(const EmoteStage *s, const StageAct *x);

/* room to stand at p (right beside `by`, if that's anyone: an arm round them) */
static bool spot_beside_ok(const EmoteStage *s, int ai, int by, Vector3 p, int ignoreProp)
{
    if (s->world.blocked && s->world.blocked(s->world.user, p, 0.22f)) return false;
    for (int i = 0; i < s->propCount; i++) {
        const EmoteStageProp *q = &s->props[i];
        if (i == ignoreProp || !(q->flags & EMOTE_PROP_SOLID) || q->holder >= 0) continue;
        if (prop_dist(q, p) < 0.17f) return false;
    }
    for (int i = 0; i < s->actorCount; i++) {
        if (i == ai || s->actors[i].gone) continue;
        const StageActor *b = &s->actors[i];
        Vector3 bp = b->hasGoal ? b->goal : b->ch->position;
        if (flat_dist(bp, p) < 0.42f && i != by) return false;
    }
    return true;
}

static bool spot_ok(const EmoteStage *s, int ai, Vector3 p, int ignoreProp) { return spot_beside_ok(s, ai, -1, p, ignoreProp); }

/* ------------------------------------------------------------------ making way */

static void start_cmd(EmoteStage *s, const EmoteCmd *cmd);
static bool stands_on(const EmoteStageProp *p);
static void hop_to(StageActor *a, Vector3 to, float yaw, int top, bool jump);
static void hop_down(EmoteStage *s, int ai, Vector3 want, bool jump);
static bool door_at(const EmoteStage *s, Vector3 from, Vector3 *pt, Vector3 *n);
static bool leaving(const EmoteStage *s, int ai);
static void come_back(StageActor *a);
static bool carries(const StageAct *x);
static bool carried_by(const StageActor *b, int ai) { return b->post.kind == SP_STRADDLE && b->post.perch == 3 && b->post.onActor == ai; }
static void lift_up(EmoteStage *s, StageAct *x);
static bool arm_part(int p);
static EmoteCmd plain_cmd(int castActor, EmoteAction action, EmoteMode mode);
static Vector3 find_spot(const EmoteStage *s, int ai, Vector3 center, Vector3 dir, float radius, int ignoreProp);

/* Furniture someone can shove aside: solid, on the floor, not tall (pillars), nobody on it. */
static bool prop_movable(const EmoteStage *s, int qi)
{
    const EmoteStageProp *q = &s->props[qi];
    if (!(q->flags & EMOTE_PROP_SOLID) || q->holder >= 0 || q->pos.y > 0.05f || q->half.y > 0.6f || q->sliding) return false;
    for (int i = 0; i < s->actorCount; i++)
        if ((s->actors[i].post.prop == qi && s->actors[i].post.kind != SP_STAND) || s->actors[i].top == qi + 1) return false;
    /* a table set with a mug and a bottle isn't shoved aside for someone to walk past */
    for (int i = 0; i < s->propCount; i++) {
        const EmoteStageProp *o = &s->props[i];
        if (i == qi || o->holder >= 0 || o->pos.y < 0.05f) continue;
        Vector3 l = prop_to_local(q, o->pos);
        if (fabsf(l.x) <= q->half.x && fabsf(l.z) <= q->half.z && fabsf(o->pos.y - (q->pos.y + q->top)) < 0.08f) return false;
    }
    return true;
}

/* Is there room for prop qi at np? Walls and the level's furniture (only where it would newly
 * be: the level counts the prop where it stands now), the door, other props and people. */
static bool prop_fits_at(const EmoteStage *s, int qi, Vector3 np)
{
    const EmoteStageProp *q = &s->props[qi];
    EmoteStageProp m = *q;
    m.pos = np;
    float hx = q->half.x + 0.06f, hz = (q->flags & EMOTE_PROP_ROUND) ? q->half.x + 0.06f : q->half.z + 0.06f;
    for (int i = 0; i <= 4; i++)
        for (int j = 0; j <= 4; j++) {
            Vector3 w = prop_to_world(&m, v3(-hx + hx * 0.5f * (float)i, 0, -hz + hz * 0.5f * (float)j));
            if (prop_dist(q, w) < 0.03f) continue;
            if (s->world.blocked && s->world.blocked(s->world.user, w, 0.03f)) return false;
        }
    if (s->world.door) {
        Vector3 dp, dn;
        if (s->world.door(s->world.user, np, &dp, &dn) && prop_dist(&m, dp) < 1.0f) return false;
    }
    for (int i = 0; i < s->propCount; i++) {
        const EmoteStageProp *o = &s->props[i];
        if (i == qi || !(o->flags & EMOTE_PROP_SOLID) || o->holder >= 0 || o->pos.y > 0.05f) continue;
        float r = (o->flags & EMOTE_PROP_ROUND) ? o->half.x : fmaxf(o->half.x, o->half.z);
        if (prop_dist(&m, o->sliding ? o->slideTo : o->pos) < r + 0.05f) return false;
    }
    for (int i = 0; i < s->actorCount; i++) {
        const StageActor *b = &s->actors[i];
        if (prop_dist(&m, b->ch->position) < 0.32f || (b->hasGoal && prop_dist(&m, b->goal) < 0.32f)) return false;
    }
    return true;
}

/* Clear the spot p (where actor ai is going, along dir from what they're going to): furniture
 * in the way is nudged aside (it slides as they get there), people standing there step aside.
 * With `apply` false it only says whether it can. Walls and what can't move: false. */
static bool make_way(EmoteStage *s, int ai, int tactor, Vector3 p, Vector3 dir, int ignoreProp, bool apply)
{
    Vector3 side = v3(-dir.z, 0, dir.x);
    for (int i = 0; i < s->propCount; i++) {
        EmoteStageProp *q = &s->props[i];
        if (i == ignoreProp || !(q->flags & EMOTE_PROP_SOLID) || q->holder >= 0 || q->pos.y > 0.05f) continue;
        if (prop_dist(q, p) >= 0.17f) continue;
        if (!prop_movable(s, i)) return false;
        /* sideways, the way it already sits off the line, and only as far as it takes */
        float sg = Vector3DotProduct(vsub(q->pos, p), side) >= 0.0f ? 1.0f : -1.0f;
        bool found = false;
        Vector3 to = q->pos;
        for (int k = 1; k <= 12 && !found; k++)
            for (int t = 0; t < 2 && !found; t++) {
                Vector3 np = vadd(q->pos, vmul(side, sg * (t ? -1.0f : 1.0f) * 0.1f * (float)k));
                EmoteStageProp m = *q;
                m.pos = np;
                if (prop_dist(&m, p) < 0.3f || !prop_fits_at(s, i, np)) continue;
                to = np;
                found = true;
            }
        if (!found) return false;
        if (apply) {
            q->sliding = true;
            q->slideFrom = q->pos;
            q->slideTo = to;
            q->slideT = 0.0f;
            q->slideBy = ai;
        }
    }
    for (int i = 0; i < s->actorCount; i++) {
        if (i == ai || i == tactor || s->actors[i].gone) continue;
        StageActor *b = &s->actors[i];
        Vector3 bp = b->hasGoal ? b->goal : b->ch->position;
        if (flat_dist(bp, p) >= 0.42f) continue;
        if (!upright(b) || b->hasGoal) return false;
        float sg = Vector3DotProduct(vsub(bp, p), side) >= 0.0f ? 1.0f : -1.0f;
        Vector3 step = vadd(flatv(b->ch->position), vmul(side, sg * 0.65f));
        if (s->world.blocked && s->world.blocked(s->world.user, step, 0.22f)) {
            sg = -sg;
            step = vadd(flatv(b->ch->position), vmul(side, sg * 0.65f));
            if (s->world.blocked && s->world.blocked(s->world.user, step, 0.22f)) return false;
        }
        if (apply) {
            EmoteCmd c = plain_cmd(b->cast, EA_MOVE, EM_ONCE);
            c.implied = true;
            c.target.kind = ER_DIR;
            c.target.id = Vector3DotProduct(vmul(side, sg), left_of(b->ch->yaw)) > 0.0f ? ED_LEFT : ED_RIGHT;
            start_cmd(s, &c);
        }
    }
    return true;
}

/* "stands right behind him", "steps in front of the crate": that spot, on that line, making way
 * if something's there; closer in if a wall is; only then the nearest free spot round about. */
static Vector3 direct_spot(EmoteStage *s, int ai, int tactor, Vector3 center, Vector3 dir, float radius, int ignoreProp)
{
    dir = vnorm(flatv(dir));
    for (float r = radius; r >= radius * 0.6f - 0.01f; r -= 0.08f) {
        Vector3 p = vadd(flatv(center), vmul(dir, r));
        if (s->world.blocked && s->world.blocked(s->world.user, p, 0.22f)) continue;
        if (!make_way(s, ai, tactor, p, dir, ignoreProp, false)) continue;
        make_way(s, ai, tactor, p, dir, ignoreProp, true);
        return p;
    }
    /* someone else right by that line: a little to one side of it, rather than further off */
    for (int i = 1; i <= 4; i++) {
        float ang = (float)((i + 1) / 2) * 0.3f * (i & 1 ? 1.0f : -1.0f);
        Vector3 d = Vector3RotateByAxisAngle(dir, v3(0, 1, 0), ang), p = vadd(flatv(center), vmul(d, radius));
        if (s->world.blocked && s->world.blocked(s->world.user, p, 0.22f)) continue;
        if (!make_way(s, ai, tactor, p, d, ignoreProp, false)) continue;
        make_way(s, ai, tactor, p, d, ignoreProp, true);
        return p;
    }
    return find_spot(s, ai, center, dir, radius, ignoreProp);
}

/* nudged props slide aside as whoever is making way comes up to them (things on top go too) */
static void slide_props(EmoteStage *s, float dt)
{
    for (int i = 0; i < s->propCount; i++) {
        EmoteStageProp *q = &s->props[i];
        if (!q->sliding) continue;
        const StageActor *a = q->slideBy >= 0 && q->slideBy < s->actorCount ? &s->actors[q->slideBy] : NULL;
        if (q->slideT <= 0.0f && a && a->hasGoal && prop_dist(q, a->ch->position) > 0.55f) continue;
        q->slideT = fminf(1.0f, q->slideT + dt / 0.5f);
        float k = q->slideT * q->slideT * (3.0f - 2.0f * q->slideT);
        Vector3 np = Vector3Lerp(q->slideFrom, q->slideTo, k), d = vsub(np, q->pos);
        for (int j = 0; j < s->propCount; j++) {
            EmoteStageProp *o = &s->props[j];
            if (j == i || o->holder >= 0 || o->pos.y < 0.05f || fabsf(o->pos.y - (q->pos.y + q->top)) > 0.06f) continue;
            if (prop_dist(q, o->pos) > 0.0f) continue;
            o->pos = vadd(o->pos, d);
        }
        q->pos = np;
        if (q->slideT >= 1.0f) q->sliding = false;
    }
}

static void react(EmoteStage *s, int who, int by, EmoteAction act, float dur, int side);

/* thrown things: an arc to what they hit, a drop to where they end up (a tumble on the way) */
static void fly_props(EmoteStage *s, float dt)
{
    for (int i = 0; i < s->propCount; i++) {
        EmoteStageProp *q = &s->props[i];
        if (!q->flying) continue;
        if (q->holder >= 0) { q->flying = false; continue; }
        float drop = Vector3Distance(q->flyHit, q->flyRest) > 0.05f ? 0.35f : 0.0f;
        float T = q->flyDur + drop;
        bool hitNow = q->flyT < q->flyDur && q->flyT + dt >= q->flyDur;
        q->flyT += dt;
        Vector3 p;
        float spin = q->flySpin * fminf(q->flyT, q->flyDur);
        if (q->flyT < q->flyDur) {
            float k = q->flyT / q->flyDur;
            p = Vector3Lerp(q->flyFrom, q->flyHit, k);
            p.y += 4.0f * k * (1.0f - k) * fminf(0.6f, 0.18f * Vector3Distance(q->flyFrom, q->flyHit));
        } else {
            float k = drop > 0.0f ? fminf(1.0f, (q->flyT - q->flyDur) / drop) : 1.0f;
            p = Vector3Lerp(q->flyHit, q->flyRest, k);
            p.y = q->flyHit.y + (q->flyRest.y - q->flyHit.y) * k * k;
        }
        if (hitNow && q->flyAt >= 0 && q->flyAt < s->actorCount) {
            StageActor *b = &s->actors[q->flyAt];
            b->flinchT = 0.8f;
            b->flinchFrom = q->flyBy;
            react(s, q->flyAt, q->flyBy, EA_FLINCH, 1.0f, 2);
        }
        q->pos = p;
        if (q->flyT >= T) {
            q->flying = false;
            q->pos = q->flyRest;
            q->yaw += spin;
            prop_rest_xf(q);
            continue;
        }
        Matrix m = MatrixMultiply(MatrixTranslate(0, -q->half.y, 0), MatrixRotateX(spin));
        m = MatrixMultiply(m, MatrixTranslate(0, q->half.y, 0));
        m = MatrixMultiply(m, MatrixRotateY(q->yaw));
        q->xf = MatrixMultiply(m, MatrixTranslate(p.x, p.y, p.z));
    }
}

/* the spot at `radius` from center, as near as possible to the direction `dir`, that's free */
/* standing at p would be pressed up behind someone else who's right at the point (reaching
 * past her for his jaw, she at his mouth) */
static bool crowds(const EmoteStage *s, int ai, int tactor, Vector3 p, Vector3 at)
{
    for (int i = 0; i < s->actorCount; i++) {
        if (i == ai || i == tactor || s->actors[i].gone) continue;
        const StageActor *b = &s->actors[i];
        /* (where they are, and where they're going) */
        for (int g = 0; g < (b->hasGoal ? 2 : 1); g++) {
            Vector3 bp = g ? b->goal : b->ch->position;
            if (flat_dist(bp, at) < 0.5f * b->ch->measure.s && flat_dist(bp, p) < 0.62f * b->ch->measure.s) return true;
        }
    }
    return false;
}

static Vector3 find_spot(const EmoteStage *s, int ai, Vector3 center, Vector3 dir, float radius, int ignoreProp)
{
    dir = vnorm(flatv(dir));
    static const float tries[] = { 0, 25, -25, 50, -50, 80, -80, 115, -115, 150, -150, 180 };
    Vector3 fallback = vadd(flatv(center), vmul(dir, radius));
    bool haveFallback = false;
    for (int k = 0; k < (int)(sizeof tries / sizeof tries[0]); k++) {
        Vector3 d = rot_y(dir, tries[k] * DEG2RAD);
        Vector3 p = vadd(flatv(center), vmul(d, radius));
        if (spot_ok(s, ai, p, ignoreProp)) return p;
        /* nowhere free: crowded is better than in the wall */
        if (!haveFallback && !(s->world.blocked && s->world.blocked(s->world.user, p, 0.22f))) {
            fallback = p;
            haveFallback = true;
        }
    }
    /* nowhere at that distance (it's all bed, or all people): a little further out */
    for (float more = 0.2f; more <= 0.81f; more += 0.2f)
        for (int k = 0; k < (int)(sizeof tries / sizeof tries[0]); k++) {
            Vector3 p = vadd(flatv(center), vmul(rot_y(dir, tries[k] * DEG2RAD), radius + more));
            if (spot_ok(s, ai, p, ignoreProp)) return p;
        }
    return fallback;
}

/* ------------------------------------------------------------------ room for the body */

/* The floor postures: how far the body reaches in front of and behind where they stand, and to
 * each side (for a 1.7 m body; scaled by size). Others (seats, leans) are placed by what they're on. */
static bool floor_extent(StagePosture k, float *front, float *back, float *side)
{
    switch (k) {
    case SP_LIE:       *front = 0.95f; *back = 0.85f; *side = 0.26f; return true;
    case SP_SIT_FLOOR: *front = 0.85f; *back = 0.25f; *side = 0.24f; return true;
    case SP_CRAWL:     *front = 0.7f;  *back = 0.55f; *side = 0.22f; return true;
    case SP_KNEEL:     *front = 0.5f;  *back = 0.5f;  *side = 0.22f; return true;
    case SP_KNEEL2:    *front = 0.3f;  *back = 0.5f;  *side = 0.22f; return true;
    case SP_CROUCH: case SP_COWER: *front = 0.35f; *back = 0.35f; *side = 0.22f; return true;
    default: return false;
    }
}

/* Does the body fit on the floor here, facing yaw: clear of the walls (and whatever else the world
 * blocks) and of solid furniture? */
static bool floor_fits(const EmoteStage *s, int ai, Vector3 pos, float yaw, StagePosture kind)
{
    float front, back, side;
    if (!floor_extent(kind, &front, &back, &side)) return true;
    float sc = s->actors[ai].ch->measure.s;
    front *= sc; back *= sc; side *= sc;
    Vector3 f = fwd_of(yaw), l = left_of(yaw);
    for (float u = -back; u <= front + 0.01f; u += 0.15f) {
        float uu = fminf(u, front);
        for (int k = -1; k <= 1; k++) {
            Vector3 p = vadd(flatv(pos), vadd(vmul(f, uu), vmul(l, side * (float)k)));
            if (s->world.blocked && s->world.blocked(s->world.user, p, 0.05f)) return false;
            for (int i = 0; i < s->propCount; i++) {
                const EmoteStageProp *q = &s->props[i];
                if (!(q->flags & EMOTE_PROP_SOLID) || q->holder >= 0 || q->pos.y > 0.05f) continue;
                if (prop_dist(q, p) < 0.04f) return false;
            }
        }
    }
    return true;
}

static float seg_dist(Vector3 p1, Vector3 q1, Vector3 p2, Vector3 q2);

/* Sitting down on the floor with nobody in mind: not with the legs over someone else's (a sitter's
 * shins, their hips) */
static bool legs_clear(const EmoteStage *s, int ai, Vector3 pos, float yaw, StagePosture kind)
{
    float front, back, side;
    if (!floor_extent(kind, &front, &back, &side)) return true;
    float sc = s->actors[ai].ch->measure.s;
    front *= sc; back *= sc; side *= sc;
    Vector3 f = fwd_of(yaw), l = left_of(yaw);
    for (int i = 0; i < s->actorCount; i++) {
        const StageActor *b = &s->actors[i];
        if (i == ai || b->gone) continue;
        Vector3 hip = flatv(actor_joint(b, BONE_PELVIS));
        for (int k = 0; k < 2; k++) {
            Vector3 th = flatv(actor_joint(b, k ? BONE_THIGH_R : BONE_THIGH_L)), kn = flatv(actor_joint(b, k ? BONE_SHIN_R : BONE_SHIN_L)),
                    ft = flatv(actor_joint(b, k ? BONE_FOOT_R : BONE_FOOT_L));
            for (float u = 0.0f; u <= front + 0.01f; u += 0.15f) {
                float uu = fminf(u, front);
                Vector3 p0 = vadd(flatv(pos), vadd(vmul(f, uu), vmul(l, -side))), p1 = vadd(flatv(pos), vadd(vmul(f, uu), vmul(l, side)));
                if (seg_dist(p0, p1, th, kn) < 0.1f || seg_dist(p0, p1, kn, ft) < 0.1f || seg_dist(p0, p1, hip, hip) < 0.22f) return false;
            }
        }
    }
    (void)back;
    return true;
}

/* The nearest place (and way to face) where it fits: a small step and a small turn first. Facing
 * someone or something (kneeling before them) keeps facing them. */
static bool floor_spot(const EmoteStage *s, const StageAct *x, StagePosture kind, Vector3 *spot, float *yaw)
{
    const StageActor *a = &s->actors[x->actor];
    Vector3 pos = flatv(a->ch->position);
    bool facing = x->tactor >= 0 || x->prop >= 0;
    Vector3 look = x->tactor >= 0 ? s->actors[x->tactor].ch->position : x->prop >= 0 ? s->props[x->prop].pos : pos;
    static const float radii[] = { 0.0f, 0.15f, 0.3f, 0.45f, 0.6f, 0.8f, 1.0f, 1.25f, 1.5f, 1.8f };
    static const float turns[] = { 0, 30, -30, 60, -60, 90, -90, 120, -120, 150, -150, 180 };
    int nturns = facing ? 1 : (int)(sizeof turns / sizeof turns[0]);
    float best = 1e9f;
    /* kneeling before someone, close (the mouth on them): round them a little, as close as that,
     * rather than further off on the same side */
    if (x->tactor >= 0 && x->cmd.near > 0.0f && (kind == SP_KNEEL || kind == SP_KNEEL2 || kind == SP_CROUCH)) {
        Vector3 c = flatv(look), off = vsub(pos, c);
        float d = vlen(off);
        for (int i = 1; i <= 12 && d > 0.05f; i++) {
            float ang = (float)((i + 1) / 2) * 15.0f * DEG2RAD * (i & 1 ? 1.0f : -1.0f);
            Vector3 p = vadd(c, Vector3RotateByAxisAngle(off, v3(0, 1, 0), ang));
            float y = yaw_to(p, look);
            if (!spot_beside_ok(s, x->actor, x->tactor, p, -1) || !floor_fits(s, x->actor, p, y, kind)) continue;
            *spot = p;
            *yaw = y;
            return true;
        }
    }
    for (int ri = 0; ri < (int)(sizeof radii / sizeof radii[0]); ri++) {
        float r = radii[ri];
        if (r >= best) break;
        int dirs = r == 0.0f ? 1 : 16;
        for (int di = 0; di < dirs; di++) {
            Vector3 p = vadd(pos, vmul(fwd_of((float)di * 2.0f * PI / (float)dirs), r));
            if (r > 0.0f && !spot_ok(s, x->actor, p, -1)) continue;
            for (int ti = 0; ti < nturns; ti++) {
                float y = facing ? yaw_to(p, look) : a->ch->yaw + turns[ti] * DEG2RAD;
                float score = r + fabsf(turns[facing ? 0 : ti]) / 90.0f * 0.25f;
                if (score >= best || !floor_fits(s, x->actor, p, y, kind)) continue;
                if (x->tactor < 0 && kind == SP_SIT_FLOOR && !legs_clear(s, x->actor, p, y, kind)) continue;
                best = score;
                *spot = p;
                *yaw = y;
            }
        }
    }
    return best < 1e8f;
}

/* A posture with nowhere of its own to go, in the same breath as a walk ("walks to the wall and
 * lies down"): it waits until they get there, rather than lying down and being stood up again. */
static void after_walk(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    if ((x->wait & WAIT_ARRIVE) || !a->hasGoal || a->goalAct < 0 || a->goalAct == act_idx(s, x)) return;
    const StageAct *w = &s->acts[a->goalAct];
    if (!w->live || w->ending || w->play != x->play) return;
    x->dep = a->goalAct;
    x->wait |= WAIT_WALK;
}

/* where the others are: what someone sitting down faces */
static Vector3 audience(const EmoteStage *s, int ai)
{
    const StageActor *a = &s->actors[ai];
    Vector3 sum = v3(0, 0, 0);
    int n = 0;
    if (s->focus >= 0 && s->focus != ai) return s->actors[s->focus].ch->position;
    for (int i = 0; i < s->actorCount; i++) {
        if (i == ai || s->actors[i].gone == 2) continue;
        sum = vadd(sum, s->actors[i].ch->position);
        n++;
    }
    if (!n) return vadd(a->ch->position, vmul(fwd_of(a->ch->yaw), 2.0f));
    return vmul(sum, 1.0f / (float)n);
}

/* ------------------------------------------------------------------ acts */

static int act_idx(const EmoteStage *s, const StageAct *x) { return (int)(x - s->acts); }

static StageAct *act_new(EmoteStage *s)
{
    int slot = -1;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && slot < 0; i++)
        if (!s->acts[i].live) slot = i;
    if (slot < 0) {
        float age = -1.0f;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++)
            if (s->acts[i].age > age && (s->acts[i].ending || slot < 0)) { age = s->acts[i].age; slot = i; }
    }
    StageAct *x = &s->acts[slot];
    memset(x, 0, sizeof *x);
    x->live = true;
    x->prop = x->tactor = x->dep = -1;
    x->side = 1;
    x->phase = 0;   /* the first tick starts it (on_run), or it waits for what it needs */
    x->fadeIn = 0.3f;
    x->fadeOut = 0.4f;
    x->serial = ++s->serial;
    x->play = s->playId;
    x->seed = act_rand(s);
    return x;
}

static void act_kill(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    if (a->goalAct == act_idx(s, x)) {
        a->hasGoal = false;
        a->goalAct = -1;
    }
    x->live = false;
}

static void set_posture(StageActor *a, StagePostureState ps, float dur);

static void act_end(EmoteStage *s, StageAct *x, float fade)
{
    if (!x->live || x->ending) return;
    if (x->phase == 0) { act_kill(s, x); return; }
    x->ending = true;
    x->fadeOut = fade > 0.0f ? fade : 0.3f;
    StageActor *a = &s->actors[x->actor];
    if (x->unlean && (a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR) && a->post.lean != x->lean0) {
        /* a lean in the seat for a moment: back as they sat */
        StagePostureState ps = a->post;
        float was = ps.lean;
        ps.lean = x->lean0;
        set_posture(a, ps, 0.9f);
        a->prevPost = a->post;
        a->prevPost.lean = was;
    }
    if (a->goalAct == act_idx(s, x) && (x->cmd.action == EA_PACE || x->cmd.action == EA_CIRCLE)) {
        a->hasGoal = false;
        a->goalAct = -1;
    }
}

static bool holds_on(const StageAct *x)
{
    EmoteAction k = x->cmd.action;
    return x->tactor >= 0 && x->tactor != x->actor &&
           (k == EA_PLACE || k == EA_HOLD || k == EA_STROKE || k == EA_TOUCH || k == EA_PAT || k == EA_HUG ||
            k == EA_KISS || k == EA_PULL);
}

static void end_overlapping(EmoteStage *s, int ai, unsigned chans, StageAct *except)
{
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        StageAct *x = &s->acts[i];
        if (!x->live || x == except || x->actor != ai || x->ending || !(x->chans & chans)) continue;
        if (except && except->dep == i) continue;
        /* a step or two to touch the same one ("she holds your hand, and rests her head on your
         * shoulder"): the hand that's there already, whose own walk is done, stays */
        if (except && !(x->chans & chans & ~CH_LOCO) && x->phase == 1 && x->tactor == except->tactor &&
            x->dur <= 0.0f && holds_on(x) && holds_on(except))
            continue;
        /* a squeeze or a pat with the hand that's resting there: it goes on resting there after */
        if (except && except->cmd.mode == EM_ONCE && x->cmd.mode == EM_HOLD && x->dur <= 0.0f && holds_on(x) && holds_on(except) &&
            !(x->chans & ~(CH_ARMS | CH_LOCO)) && x->tactor == except->tactor && except->cmd.action != EA_KISS &&
            (x->cmd.target.part == except->cmd.target.part ||
             ((x->cmd.target.part == EP_HAIR || x->cmd.target.part == EP_HEAD) &&
              (except->cmd.target.part == EP_HAIR || except->cmd.target.part == EP_HEAD))))   /* (fingers in his hair, a stroke of his head) */
            continue;
        act_end(s, x, 0.4f);
    }
}

static bool chan_busy(const EmoteStage *s, int ai, unsigned chans)
{
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *x = &s->acts[i];
        if (x->live && !x->ending && x->actor == ai && (x->chans & chans)) return true;
    }
    return false;
}

/* acts of one actor in the order they started */
static int acts_of(const EmoteStage *s, int ai, StageAct **out)
{
    int n = 0;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++)
        if (s->acts[i].live && s->acts[i].actor == ai) out[n++] = (StageAct *)&s->acts[i];
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && out[j]->serial < out[j - 1]->serial; j--) {
            StageAct *t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

static void go_to(EmoteStage *s, StageAct *x, Vector3 spot, float yaw, bool face)
{
    StageActor *a = &s->actors[x->actor];
    a->behind = 0;
    a->turning = false;   /* (a turn left unfinished isn't taken up again when they get there) */
    /* (the same spot asked for again, frame after frame, is still the one they couldn't reach) */
    bool again = a->hasGoal && a->goalAct == act_idx(s, x) && flat_dist(a->goal, spot) < 0.05f;
    a->hasGoal = true;
    a->goal = flatv(spot);
    a->goalYaw = yaw;
    a->goalFace = face;
    a->goalKeepFacing = false;
    a->goalAct = act_idx(s, x);
    a->arrived = -1;
    if (!again) {
        a->stuckT = a->bestDist = 0.0f;
        a->waySet = false;
    }
    x->wait |= WAIT_ARRIVE;
    x->phase = 0;
    x->chans |= CH_LOCO;
    /* a boot propped on the table (or the crate) comes down for the walk: "props one boot on the
     * table ... then saunters over to you" doesn't drag the table's edge along */
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        StageAct *o = &s->acts[i];
        if (o != x && o->live && !o->ending && o->actor == x->actor && o->cmd.eff == EP_FOOT && o->prop >= 0 &&
            (o->chans & CH_LEGS) && !(o->chans & CH_POSTURE))
            act_end(s, o, 0.3f);
    }
}

static void set_posture(StageActor *a, StagePostureState ps, float dur)
{
    if (a->postT < a->postDur && a->postT < a->postDur * 0.5f) {
        /* still near the old one: transition from it */
    } else {
        a->prevPost = a->post;
    }
    a->post = ps;
    a->postT = 0.0f;
    a->postDur = dur;
}

/* How long they take to stand up from the way they are: up off a chair in a second, up off the back
 * in more than two (sat up first, then on their feet). */
static float rise_time(const StageActor *a)
{
    switch (a->post.kind) {
    case SP_LIE: return 2.3f;
    case SP_SIT_FLOOR: return 1.4f;
    case SP_CRAWL: return 1.2f;
    case SP_CROUCH: return 0.7f;
    default: return 0.95f;
    }
}

static StagePostureState standing(void)
{
    StagePostureState ps;
    memset(&ps, 0, sizeof ps);
    ps.kind = SP_STAND;
    ps.prop = -1;
    return ps;
}

/* A curtsy, a jump, a kick at someone: done on one's feet. Whoever's on their knees, on the floor or
 * on a seat gets up for it first, and it starts once they stand (their legs are folded under them
 * till then, and the act would put them through the floor). */
static void feet_first(StageActor *a, StageAct *x)
{
    if (upright(a)) return;
    if (a->post.kind != SP_STAND) set_posture(a, standing(), 0.9f * rise_time(a));
    x->wait |= WAIT_UP;
    x->phase = 0;
}

/* ------------------------------------------------------------------ targets */

/* where a gaze goes (world) */
static bool look_point(EmoteStage *s, const StageAct *x, Vector3 *out)
{
    const StageActor *a = &s->actors[x->actor];
    Vector3 eye = actor_eye(a), f = fwd_of(a->ch->yaw), l = left_of(a->ch->yaw);
    const EmoteRef *r = &x->cmd.target;
    if (x->cmd.action == EA_LOOK_AWAY) {
        /* away from whoever it was (or the default), a little down */
        Vector3 from = eye;
        int who = x->tactor >= 0 ? x->tactor : s->focus != x->actor ? s->focus : -1;
        if (who >= 0) from = actor_eye(&s->actors[who]);
        else from = vadd(eye, vmul(f, 2.0f));
        Vector3 d = vnorm(flatv(vsub(from, eye)));
        float side = (x->seed < 0.5f) ? 1.0f : -1.0f;
        Vector3 away = rot_y(d, side * 75.0f * DEG2RAD);
        *out = vadd(eye, vadd(vmul(away, 2.5f), v3(0, -0.6f, 0)));
        return true;
    }
    if (x->tactor >= 0) {
        const StageActor *b = &s->actors[x->tactor];
        if (r->part != EP_NONE && r->part != EP_BODY) {
            int side = r->side == ES_LEFT ? 0 : r->side == ES_RIGHT ? 1 : 1;
            *out = actor_part(b, r->part, side, NULL);
        } else {
            *out = actor_eye(b);
        }
        return true;
    }
    if (x->prop >= 0) {
        const EmoteStageProp *p = &s->props[x->prop];
        *out = p->half.y > 0.5f ? vadd(p->pos, v3(0, fminf(p->top, eye.y), 0)) : prop_center(p);
        return true;
    }
    if (r->kind == ER_SURFACE) {
        switch ((EmoteSurface)r->id) {
        case EMS_FLOOR: *out = vadd(flatv(a->ch->position), vmul(f, 1.3f)); return true;
        case EMS_CEILING: *out = vadd(eye, vadd(vmul(f, 1.2f), v3(0, 2.5f, 0))); return true;
        default:
            if (x->hasPoint) { *out = vadd(x->point, v3(0, eye.y - x->point.y, 0)); return true; }
            *out = vadd(eye, vmul(f, 3.0f));
            return true;
        }
    }
    if (r->kind == ER_DIR) {
        switch ((EmoteDir)r->id) {
        case ED_UP: *out = vadd(eye, vadd(vmul(f, 1.5f), v3(0, 2.4f, 0))); return true;
        case ED_DOWN: *out = vadd(flatv(eye), vmul(f, 0.9f)); return true;
        case ED_LEFT: *out = vadd(eye, vadd(vmul(l, 3.0f), vmul(f, 0.6f))); return true;
        case ED_RIGHT: *out = vadd(eye, vadd(vmul(l, -3.0f), vmul(f, 0.6f))); return true;
        case ED_BACK: *out = vadd(eye, vmul(f, -3.0f)); return true;
        case ED_AROUND: {
            float ang = sinf(x->t * 1.4f) * 75.0f * DEG2RAD;
            *out = vadd(eye, vadd(vmul(rot_y(f, ang), 3.0f), v3(0, 0.1f * sinf(x->t * 2.3f), 0)));
            return true;
        }
        case ED_AWAY: {
            *out = vadd(eye, vadd(vmul(rot_y(f, (x->seed < 0.5f ? 1 : -1) * 80.0f * DEG2RAD), 3.0f), v3(0, -0.5f, 0)));
            return true;
        }
        default: *out = vadd(eye, vmul(f, 3.0f)); return true;
        }
    }
    /* no target: whoever the scene is about, else ahead */
    if (s->focus >= 0 && s->focus != x->actor) { *out = actor_eye(&s->actors[s->focus]); return true; }
    *out = vadd(eye, vmul(f, 3.0f));
    return true;
}

/* the contact point (world) and the surface normal there, for hand h (0 left, 1 right) */
static bool contact_point(EmoteStage *s, const StageAct *x, int h, Vector3 *pt, Vector3 *n)
{
    const StageActor *a = &s->actors[x->actor];
    Vector3 l = left_of(a->ch->yaw);
    bool both = x->side == 2;
    float lat = both ? (h == 0 ? 1.0f : -1.0f) : 0.0f;
    if (x->tactor >= 0) {
        const StageActor *b = &s->actors[x->tactor];
        *pt = actor_part(b, (EmotePart)x->tpart, x->tside[h], n);
        if (x->tactor == x->actor && (x->tpart == EP_KNEE || x->tpart == EP_LEG || x->tpart == EP_FOOT || x->tpart == EP_LAP)) {
            /* their own leg: where it was in the last frame. The feet are put on the floor after the
             * hands, so till then the knees are still where the legs would have them hanging */
            Vector3 p, pn;
            rig_part(a->ch, a->ch->skinMat, (EmotePart)x->tpart, x->tside[h], &p, &pn);
            *pt = to_world(a, p);
            if (n) *n = dir_to_world(a, pn);
        }
        /* a hand in the hair of someone whose face is in their lap, the crown tipped toward them:
         * the back of the head, on the far side from them, not into their own belly */
        if ((x->tpart == EP_HAIR || x->tpart == EP_HEAD) && x->tactor != x->actor && posed(a)) {
            Vector3 hd = actor_joint(b, BONE_HEAD), me = actor_joint(a, BONE_PELVIS);
            Vector3 away = flatv(vsub(hd, me));
            float sc = b->ch->measure.s;
            if (vlen(away) > 1e-3f && flat_dist(*pt, me) < 0.18f * a->ch->measure.s && vlen(away) > flat_dist(*pt, me)) {
                away = vnorm(away);
                *pt = vadd(hd, vadd(vmul(away, 0.08f * sc), v3(0, 0.07f * sc, 0)));
                if (n) *n = vnorm(vadd(away, v3(0, 0.8f, 0)));
            }
        }
        return true;
    }
    if (x->prop >= 0) {
        const EmoteStageProp *p = &s->props[x->prop];
        Vector3 from = vadd(a->ch->position, vmul(l, lat * 0.16f));
        bool lidAct = x->cmd.action == EA_OPEN || x->cmd.action == EA_CLOSE;
        if (lidAct && (p->flags & EMOTE_PROP_LID)) {
            /* the hands on the lid's front edge, going with it as far as they reach */
            float side = 0.0f;
            if (both) {
                /* the left hand to whichever end is on their left */
                Vector3 lft = left_of(a->ch->yaw);
                float dl = Vector3DotProduct(vsub(lid_edge(p, 0, 0.22f, NULL), a->ch->position), lft);
                float dr = Vector3DotProduct(vsub(lid_edge(p, 0, -0.22f, NULL), a->ch->position), lft);
                side = (dl > dr) == (h == 0) ? 0.22f : -0.22f;
            }
            *pt = lid_edge(p, fminf(p->lid, 0.55f), side, n);
            *pt = vadd(*pt, vmul(*n, 0.02f));
            return true;
        }
        bool onTop = (x->cmd.action == EA_PLACE || x->cmd.action == EA_TOUCH || x->cmd.action == EA_PAT ||
                      x->cmd.action == EA_STROKE || x->cmd.action == EA_HOLD || x->cmd.action == EA_RELEASE ||
                      x->cmd.action == EA_SHAKE || x->cmd.action == EA_LEAN || lidAct) && p->top < 1.3f;
        /* "grips the bench's end near his shoulder": on it beside him, on the side they're
         * reaching with */
        int by = onTop && x->cmd.obj.kind == ER_ACTOR ? stage_of(s, x->cmd.obj.id) : -1;
        EmotePart byPart = x->cmd.obj.part;
        if (by >= 0 && by != x->actor && x->cmd.obj.side == ES_BOTH && (byPart == EP_LEG || byPart == EP_KNEE)) {
            /* (between their legs: between the thighs, a little short of the knees) */
            const StageActor *b = &s->actors[by];
            Vector3 knees = vmul(vadd(actor_joint(b, BONE_SHIN_L), actor_joint(b, BONE_SHIN_R)), 0.5f);
            from = flatv(Vector3Lerp(actor_joint(b, BONE_PELVIS), knees, 0.55f));
        } else if (by >= 0 && by != x->actor) {
            const StageActor *b = &s->actors[by];
            Vector3 bn, bp = actor_part(b, byPart == EP_NONE ? EP_CHEST : byPart, 0, &bn);
            Vector3 bl = left_of(b->ch->yaw), hs = actor_joint(a, h ? BONE_SHOULDER_R : BONE_SHOULDER_L);
            float sg = Vector3DotProduct(vsub(hs, bp), bl) < 0.0f ? -1.0f : 1.0f;
            from = vadd(flatv(bp), vmul(bl, sg * 0.24f * b->ch->measure.s));
        }
        if (onTop) {
            *pt = prop_top(p, from, 0.07f);
            if (both) *pt = vadd(*pt, vmul(l, lat * 0.0f));
            *n = v3(0, 1, 0);
        } else {
            float h0 = clampf(actor_joint(a, BONE_CHEST).y - 0.15f, 0.2f, 1.4f);
            *pt = prop_side(p, from, h0, n);
        }
        return true;
    }
    if (x->hasPoint) {
        *pt = vadd(x->point, vmul(l, lat * 0.17f));
        *n = x->normal;
        return true;
    }
    return false;
}

/* ------------------------------------------------------------------ setting acts up */

static int pick_hand(const EmoteStage *s, int ai, const EmoteCmd *c, Vector3 target, bool hasTarget, int def)
{
    const StageActor *a = &s->actors[ai];
    if (c->effSide == ES_LEFT) return 0;
    if (c->effSide == ES_RIGHT) return 1;
    int side = def;
    if (hasTarget) {
        Vector3 m = to_model(a, target);
        if (m.x > 0.12f) side = 0;
        else if (m.x < -0.12f) side = 1;
    }
    if (a->held[side] >= 0 && a->held[1 - side] < 0) side = 1 - side;
    /* (nor the hand that's holding on to someone else, when the other's free: "one hand wound
     * in his hair, the other gripping the table") */
    bool busy[2] = { false, false };
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (!o->live || o->ending || o->actor != ai || o->cmd.mode != EM_HOLD || o->tactor < 0 || o->tactor == ai || o->eff == EP_FOOT) continue;
        if (c->target.kind == ER_ACTOR && stage_of(s, c->target.id) == o->tactor) continue;
        for (int h = 0; h < 2; h++) busy[h] |= (o->chans & (h ? CH_ARM_R : CH_ARM_L)) != 0;
    }
    if (busy[side] && !busy[1 - side] && a->held[1 - side] < 0) side = 1 - side;
    return side;
}

static unsigned arm_chan(int side) { return side == 0 ? CH_ARM_L : side == 1 ? CH_ARM_R : CH_ARMS; }

/* the default body part a contact goes to */
static EmotePart default_part(EmoteAction act)
{
    switch (act) {
    case EA_POKE: case EA_PUSH: case EA_KNOCK: return EP_CHEST;
    case EA_STRIKE: return EP_CHEEK;
    case EA_PULL: return EP_FOREARM;
    case EA_STROKE: return EP_ARM;
    case EA_HOLD: return EP_HAND;
    default: return EP_SHOULDER;
    }
}

static void start_cmd(EmoteStage *s, const EmoteCmd *cmd);
static EmoteCmd plain_cmd(int castActor, EmoteAction action, EmoteMode mode);

/* how much lower the shoulders are in a posture on the floor (x body size), 0 for the others */
static int on_prop(const EmoteStage *s, int bi);
static float floor_low(StagePosture k)
{
    switch (k) {
    case SP_KNEEL: case SP_KNEEL2: return 0.45f;
    case SP_CROUCH: case SP_COWER: return 0.5f;
    case SP_SIT_FLOOR: return 0.75f;
    default: return 0.0f;
    }
}

/* a live hand of x's actor on `who`, on that side (0/1): a hold, a hand resting there or stroking
 * that goes on */
static const StageAct *hand_on(const EmoteStage *s, const StageAct *x, int who, int side)
{
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (o != x && o->live && !o->ending && o->actor == x->actor && o->tactor == who && o->eff == EP_HAND && o->side == side &&
            (o->cmd.action == EA_PLACE || o->cmd.action == EA_HOLD || o->cmd.action == EA_STROKE || o->cmd.action == EA_TOUCH) &&
            (o->cmd.mode == EM_HOLD || o->cmd.mode == EM_LOOP))
            return o;
    }
    return NULL;
}

/* ...or on anyone but x's target */
static StageAct *other_hand_on(EmoteStage *s, const StageAct *x, int side)
{
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        StageAct *o = &s->acts[i];
        if (o == x || !o->live || o->ending || o->actor != x->actor || o->tactor < 0 || o->tactor == x->tactor ||
            o->tactor == x->actor || o->eff != EP_HAND || o->side != side)
            continue;
        if ((o->cmd.action == EA_PLACE || o->cmd.action == EA_HOLD || o->cmd.action == EA_STROKE || o->cmd.action == EA_TOUCH) &&
            (o->cmd.mode == EM_HOLD || o->cmd.mode == EM_LOOP))
            return o;
    }
    return NULL;
}

/* someone else's hand on ai that stays there (a hold, a hand resting there, stroking that goes on) */
static bool held_by_other(const EmoteStage *s, int ai)
{
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (!o->live || o->ending || o->tactor != ai || o->actor == ai || o->eff != EP_HAND) continue;
        if ((o->cmd.action == EA_PLACE || o->cmd.action == EA_HOLD || o->cmd.action == EA_STROKE || o->cmd.action == EA_TOUCH) &&
            (o->cmd.mode == EM_HOLD || o->cmd.mode == EM_LOOP))
            return true;
    }
    return false;
}

static bool chan_busy_but(const EmoteStage *s, int ai, unsigned chans, const StageAct *but)
{
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *x = &s->acts[i];
        if (x != but && x->live && !x->ending && x->actor == ai && (x->chans & chans)) return true;
    }
    return false;
}

/* A hand on each of two people (tp, where x's goes; op, where the other one stays): somewhere free
 * with both an easy reach away, in front of both rather than behind them (tn and on: which way each
 * place faces), the arms not crossed. False when there's nowhere. */
static bool spot_for_two(EmoteStage *s, const StageAct *x, Vector3 tp, Vector3 tn, Vector3 op, Vector3 on, Vector3 *spot)
{
    const StageActor *a = &s->actors[x->actor];
    float sc = a->ch->measure.s, best = 1e9f;
    Vector3 mid = vmul(vadd(flatv(op), flatv(tp)), 0.5f), was = flatv(a->ch->position);
    const Vector3 at[2] = { flatv(tp), flatv(op) }, out[2] = { flatv(tn), flatv(on) };
    for (int r = 0; r < 7; r++)
        for (int i = 0; i < 24; i++) {
            float ang = (float)i * PI / 12.0f, rad = (0.24f + 0.07f * (float)r) * sc;
            Vector3 p = vadd(mid, v3(sinf(ang) * rad, 0, cosf(ang) * rad));
            float cost = 0.12f * vlen(vsub(p, was));
            for (int k = 0; k < 2; k++) {
                Vector3 to = vsub(p, at[k]);
                float d = vlen(to) / sc;
                cost += 4.0f * fmaxf(0.0f, d - 0.42f) + 3.0f * fmaxf(0.0f, 0.3f - d);
                if (vlen(out[k]) > 0.3f && d > 0.01f) cost += 0.4f * (1.0f - Vector3DotProduct(vnorm(out[k]), vnorm(to)));
            }
            if (x->side != 2 && Vector3DotProduct(left_of(yaw_to(p, mid)), vsub(at[0], at[1])) * rig_sg(x->side) < 0) cost += 0.6f;
            if (cost >= best || !spot_ok(s, x->actor, p, x->prop)) continue;
            best = cost;
            *spot = p;
        }
    return best < 1e8f;
}

static bool on_wall(const StageActor *a) { return a->post.kind == SP_LEAN_BACK || a->post.kind == SP_SLUMP_WALL; }
/* is anyone within that far of them? */
static bool close_to(const EmoteStage *s, int ai, float d)
{
    const StageActor *a = &s->actors[ai];
    for (int i = 0; i < s->actorCount; i++)
        if (i != ai && flat_dist(a->ch->position, s->actors[i].ch->position) < d * a->ch->measure.s) return true;
    return false;
}

/* "takes his hand": a hand that's hanging free comes up to meet theirs (EA_OFFER_HAND, sub MEET), so
 * nobody has to bend down to it. Is this such a hold, of that hand of theirs? */
#define MEET 2
static bool on_a_hand(const StageAct *x)
{
    EmoteAction act = x->cmd.action;
    return (act == EA_HOLD || act == EA_PLACE || act == EA_STROKE || act == EA_TOUCH) && !x->reaction && x->eff == EP_HAND &&
           (x->tpart == EP_HAND || x->tpart == EP_FINGER);
}
static bool hand_comes(const EmoteStage *s, const StageAct *x, int side)
{
    if (!on_a_hand(x) || x->tactor < 0 || x->tactor == x->actor || x->cmd.rel != EREL_NONE) return false;
    const StageActor *a = &s->actors[x->actor], *b = &s->actors[x->tactor];
    if (!upright(a) || !upright(b) || b->hasGoal || b->held[side] >= 0) return false;
    Vector3 to = flatv(vsub(a->ch->position, b->ch->position));
    if (vlen(to) < 0.25f || Vector3DotProduct(vnorm(to), fwd_of(b->ch->yaw)) < -0.1f) return false;   /* (from behind) */
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (o->live && !o->ending && o->actor == x->tactor && (o->chans & arm_chan(side)) && !(o->reaction && o->cmd.action == EA_OFFER_HAND))
            return false;
    }
    return true;
}

/* a hand on someone's hand that is on the one doing it ("her palms come to rest on top of his", his on her
 * chest): wherever it is, it's on her own body, and moves as she does */
static bool on_hand_on_me(const EmoteStage *s, const StageAct *x, int ai)
{
    if (!on_a_hand(x) || x->tactor < 0 || x->tactor == ai) return false;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (!o->live || o->ending || o->actor != x->tactor || o->tactor != ai || o->reaction) continue;
        EmoteAction act = o->cmd.action;
        if (act == EA_PLACE || act == EA_STROKE || act == EA_HOLD || act == EA_TOUCH || act == EA_PAT) return true;
    }
    return false;
}

/* ... where the two hands meet: halfway between them, at the waist, as far out as bi's arm goes easily */
static Vector3 meet_point(const EmoteStage *s, int ai, int bi, int side)
{
    const StageActor *a = &s->actors[ai], *b = &s->actors[bi];
    float sc = b->ch->measure.s;
    Vector3 sh = actor_joint(b, RIG_UPPER[side]), to = flatv(vsub(a->ch->position, b->ch->position));
    Vector3 p = vadd(vadd(flatv(b->ch->position), vmul(to, 0.5f)), vmul(left_of(yaw_to(v3(0, 0, 0), to)), rig_sg(side) * 0.11f * sc));
    p.y = sh.y - 0.34f * sc;
    Vector3 arm = vsub(p, sh);
    float most = rig_arm_reach(b->ch) * 0.85f;
    if (vlen(arm) > most) p = vadd(sh, vmul(vnorm(arm), most));
    return p;
}

/* contacts: the hand (or foot) goes to a point on someone, a prop, a wall or the floor */
static bool head_part(int p);
/* "Puts an arm around her shoulders": beside them, facing the way they do, the near arm behind
 * their back and the hand on the far side. Someone right in front of them already (an arm round the
 * waist, chest to chest) stays there. False if it isn't that. */
static bool arm_round(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor], *b = &s->actors[x->tactor];
    const float sc = a->ch->measure.s;
    if (a->hasGoal || b->hasGoal) return false;
    Vector3 out = left_of(b->ch->yaw), off = flatv(vsub(actor_joint(a, BONE_PELVIS), actor_joint(b, BONE_PELVIS)));
    float lat = Vector3DotProduct(off, out), ahead = Vector3DotProduct(off, fwd_of(b->ch->yaw));
    bool alike = Vector3DotProduct(fwd_of(a->ch->yaw), fwd_of(b->ch->yaw)) > 0.6f;
    bool beside = alike && fabsf(lat) > fabsf(ahead) && vlen(off) < 0.75f * sc;
    bool standing = upright(a) && upright(b);
    if (!beside && (!standing || (ahead > 0.3f * sc && vlen(off) < 0.75f * sc))) return false;
    /* on their left, it's the right arm, and their right shoulder it comes round to */
    int h = lat >= 0.0f ? 1 : 0;
    if (!beside) {
        if (x->cmd.effSide == ES_LEFT) h = 0;
        else if (x->cmd.effSide == ES_RIGHT) h = 1;
        else if (a->held[h] >= 0 && a->held[1 - h] < 0) h = 1 - h;
    }
    Vector3 spot = vadd(flatv(b->ch->position), vadd(vmul(out, (h == 1 ? 0.36f : -0.36f) * sc), vmul(fwd_of(b->ch->yaw), -0.05f * sc)));
    if (!beside && !spot_beside_ok(s, x->actor, x->tactor, spot, -1)) return false;
    x->side = h;
    x->chans = (x->chans & ~CH_ARMS) | arm_chan(h);
    x->tside[0] = x->tside[1] = h;
    if (!beside || (standing && vlen(off) > 0.45f * sc)) go_to(s, x, spot, b->ch->yaw, true);
    return true;
}

/* down on the floor, the way they are now, again: for the end of a walk that gets them up off it.
 * The act that does it (NULL if there's no room for one), which is to wait for the walk. */
static StageAct *down_again(EmoteStage *s, const StageActor *a, int now)
{
    EmoteAction re = now == SP_CROUCH ? EA_CROUCH : now == SP_SIT_FLOOR ? EA_SIT : now == SP_COWER ? EA_COWER : EA_KNEEL;
    EmoteCmd c = plain_cmd(a->cast, re, EM_HOLD);
    c.implied = true;
    if (now == SP_KNEEL) { c.eff = EP_KNEE; c.effSide = ES_RIGHT; }
    if (re == EA_SIT) { c.target.kind = ER_SURFACE; c.target.id = EMS_FLOOR; }
    int serial = s->serial;
    start_cmd(s, &c);
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && s->serial != serial; i++)
        if (s->acts[i].live && s->acts[i].serial == s->serial) return &s->acts[i];
    return NULL;
}

static void setup_contact(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    const EmoteCmd *c = &x->cmd;

    /* "slings her arm over his shoulders and holds her up": one arm round her waist, not two */
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && c->eff == EP_ARM && c->action == EA_PLACE && x->tactor >= 0; i++) {
        const StageAct *o = &s->acts[i];
        if (o != x && o->live && !o->ending && o->play == x->play && o->actor == x->actor && o->tactor == x->tactor &&
            o->cmd.eff == EP_ARM && o->cmd.action == EA_PLACE && o->cmd.target.part == c->target.part) {
            x->live = false;
            return;
        }
    }
    bool foot = c->eff == EP_FOOT || c->action == EA_KICK;
    x->eff = foot ? EP_FOOT : EP_HAND;
    /* "sits at the end of the crate, boots planted on the floor": how they sit, where the feet
     * are anyway, not a step to take */
    if (foot && c->action == EA_PLACE && c->target.kind == ER_SURFACE && c->target.id == EMS_FLOOR) {
        bool sits = false;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !sits; i++) {
            const StageAct *o = &s->acts[i];
            sits = o != x && o->live && !o->ending && o->actor == x->actor && o->play == x->play && o->cmd.action == EA_SIT;
        }
        if (sits) {
            x->live = false;
            return;
        }
    }
    /* the target */
    int byWho = c->target.kind == ER_SURFACE && c->obj.kind == ER_ACTOR && !foot ? stage_of(s, c->obj.id) : -1;
    Vector3 bySpot = v3(0, 0, 0), byFace = bySpot;
    if (c->target.kind == ER_SURFACE) {
        Vector3 pt, n;
        Vector3 chest = actor_joint(a, BONE_CHEST);
        if (byWho == x->actor || (byWho >= 0 && !wall_near(s, actor_joint(&s->actors[byWho], BONE_CHEST), 2.6f, &pt, &n, NULL))) byWho = -1;
        if (byWho >= 0) {
            /* "plants a hand on the wall beside her head": in front of her, her back to it, the hand
             * past her on the side they're on (or the side of the hand that's named) */
            StageActor *b = &s->actors[byWho];
            n = vnorm(flatv(n));
            Vector3 her = flatv(b->hasGoal ? b->goal : b->ch->position), lat = v3(n.z, 0, -n.x);
            if (upright(b) && !b->hasGoal && b->post.kind == SP_STAND && flat_dist(her, pt) > 0.5f) {
                /* (away from it: she backs up to it) */
                EmoteCmd back = plain_cmd(b->cast, EA_LEAN, EM_HOLD);
                back.implied = true;
                back.target = (EmoteRef){ ER_SURFACE, EMS_WALL, EP_NONE, ES_ANY, false };
                back.rel = EREL_AGAINST;
                int serial = s->serial;
                start_cmd(s, &back);
                for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && s->serial != serial; i++)
                    if (s->acts[i].live && s->acts[i].serial == s->serial && s->acts[i].actor == byWho) x->dep = i, x->wait |= WAIT_DEP;
                her = vadd(flatv(pt), vmul(n, 0.2f));
            }
            float sg = Vector3DotProduct(vsub(a->ch->position, her), lat) < 0.0f ? -1.0f : 1.0f;
            Vector3 mine = left_of(atan2f(-n.x, -n.z));
            float toLeft = Vector3DotProduct(lat, mine) > 0.0f ? 1.0f : -1.0f;
            if (c->effSide == ES_LEFT) sg = toLeft;
            if (c->effSide == ES_RIGHT) sg = -toLeft;
            x->point = vadd(vsub(her, vmul(n, Vector3DotProduct(vsub(her, flatv(pt)), n))), vmul(lat, sg * 0.25f * b->ch->measure.s));
            x->point.y = clampf(c->obj.part == EP_NONE ? chest.y : actor_joint(b, BONE_HEAD).y, 0.8f, 1.12f * chest.y);
            x->normal = n;
            x->hasPoint = true;
            bySpot = vadd(vadd(her, vmul(n, 0.42f * a->ch->measure.s)), vmul(lat, sg * 0.08f));
            byFace = her;
            x->cmd.effSide = sg == toLeft ? ES_LEFT : ES_RIGHT;
        } else if (c->target.id == EMS_FLOOR) {
            x->point = vadd(flatv(a->ch->position), vmul(fwd_of(a->ch->yaw), 0.42f));
            x->normal = v3(0, 1, 0);
            x->hasPoint = true;
        } else if (surface_near(s, c->target.id, chest, 4.0f, &pt, &n)) {
            pt.y = foot ? 0.35f : clampf(chest.y + (c->action == EA_KNOCK ? 0.1f : 0.0f), 0.8f, 1.6f);
            x->point = pt;
            x->normal = n;
            x->hasPoint = true;
        }
    }
    if (x->tactor < 0 && x->prop < 0 && !x->hasPoint) { x->live = false; return; }
    if (x->tactor >= 0) {
        x->tpart = (c->target.part == EP_NONE || c->target.part == EP_BODY) ? default_part(c->action) : c->target.part;
        if (foot) x->tpart = c->target.part == EP_NONE ? EP_LEG : c->target.part;
    }
    /* which hand(s) */
    Vector3 tp, tn;
    x->tside[0] = 0;
    x->tside[1] = 1;
    const StageAct *onIt = NULL;   /* the hand a pull is with */
    if (c->action == EA_PULL && x->tactor >= 0 && x->tactor != x->actor && !foot &&
        (c->target.part == EP_NONE || c->target.part == EP_BODY) && c->effSide != ES_LEFT && c->effSide != ES_RIGHT)
        for (int side = 0; side < 2; side++) {
            const StageAct *o = hand_on(s, x, x->tactor, side);
            if (o && o->side == side && o->tpart != EP_GROIN && (!onIt || o->serial > onIt->serial)) onIt = o;
        }
    if (onIt) {
        x->tpart = onIt->tpart;
        x->tside[0] = onIt->tside[0];
        x->tside[1] = onIt->tside[1];
    }
    if (x->tactor >= 0) {
        const StageActor *b = &s->actors[x->tactor];
        tp = actor_part(b, (EmotePart)x->tpart, 1, &tn);
    } else {
        contact_point(s, x, 1, &tp, &tn);
    }
    bool both = c->effSide == ES_BOTH || (c->action == EA_SHAKE && x->tactor >= 0) ||
                (c->action == EA_HOLD && x->prop >= 0 && !(s->props[x->prop].flags & (EMOTE_PROP_HOLD))) ||
                (c->action == EA_PUSH && x->prop >= 0) ||
                ((c->action == EA_OPEN || c->action == EA_CLOSE) && x->prop >= 0 && (s->props[x->prop].flags & EMOTE_PROP_LID));
    x->side = both && !foot ? 2 : pick_hand(s, x->actor, c, tp, true, 1);
    bool there = false;
    /* "her hand slides to the back of your neck, pulling you closer": by that, and it stays */
    if (onIt) x->side = onIt->side;
    /* a hand already there is the one ("one hand on his knee", then "strokes his knee") */
    bool named = c->effSide == ES_LEFT || c->effSide == ES_RIGHT;
    if (x->side != 2 && !foot && x->tactor >= 0 && x->tactor != x->actor)
        for (int side = 0; side < 2; side++) {
            const StageAct *o = hand_on(s, x, x->tactor, side);
            if (o && o->tpart == x->tpart && (!named || side == x->side)) {
                x->side = side;
                there = o->phase == 1 && o->w > 0.5f;
                if (c->mode == EM_ONCE && (c->action == EA_STROKE || c->action == EA_HOLD || c->action == EA_PAT || c->action == EA_TOUCH || o == onIt))
                    x->stays = o->cmd.action == EA_HOLD ? EA_HOLD : EA_PLACE;
            }
        }
    /* ("my left hand on his knee, my right on hers", and they were the other way round: they change
     * places, and stay as they were) */
    if (named && !there && x->side != 2 && !foot && x->tactor >= 0 && x->tactor != x->actor && c->mode == EM_ONCE &&
             (c->action == EA_STROKE || c->action == EA_PAT || c->action == EA_TOUCH)) {
        const StageAct *o = hand_on(s, x, x->tactor, 1 - x->side);
        if (o && o->tpart == x->tpart && chan_busy_but(s, x->actor, arm_chan(x->side), x)) x->stays = o->cmd.action == EA_HOLD ? EA_HOLD : EA_PLACE;
    }
    /* one hand still on someone else (resting there, holding, stroking), the other free: this is
     * the other one ("my left hand on his knee, my right on her shoulder"); if this one is the hand
     * the text names, the one already there moves over to the other side */
    StageAct *keep = NULL;
    bool onWay = false;   /* (both said in the same breath: one walk, to where both are in reach) */
    if (x->side != 2 && !foot && x->tactor >= 0 && x->tactor != x->actor) {
        StageAct *o = other_hand_on(s, x, x->side);
        if (o && !other_hand_on(s, x, 1 - x->side) && !chan_busy_but(s, x->actor, arm_chan(1 - x->side), o)) {
            if (c->effSide != ES_LEFT && c->effSide != ES_RIGHT) x->side = 1 - x->side;
            else if (o->cmd.effSide != ES_LEFT && o->cmd.effSide != ES_RIGHT) {
                o->side = 1 - x->side;
                o->chans = (o->chans & ~CH_ARMS) | arm_chan(o->side);
            } else o = NULL;
            keep = o;
        } else if (!o) keep = other_hand_on(s, x, 1 - x->side);
        /* (it stays on them through the step over: the walk that got it there is over) */
        if (keep && (keep->phase == 1 || !(keep->wait & WAIT_ARRIVE))) keep->chans &= ~CH_LOCO;
        else if (keep && keep->play == x->play && keep->phase == 0 && a->hasGoal && a->goalAct == act_idx(s, keep)) onWay = true;
        else keep = NULL;
        /* both hands said in one breath, and not which is which: each to the one on its own side */
        if (keep && keep->play == x->play && keep->phase == 0 && c->effSide != ES_LEFT && c->effSide != ES_RIGHT &&
            keep->cmd.effSide != ES_LEFT && keep->cmd.effSide != ES_RIGHT && keep->side == 1 - x->side && !there) {
            Vector3 at = flatv(a->hasGoal ? a->goal : a->ch->position);
            Vector3 op = flatv(actor_part(&s->actors[keep->tactor], (EmotePart)keep->tpart, keep->tside[keep->side], NULL)), to = flatv(tp);
            Vector3 left = left_of(yaw_to(at, vmul(vadd(op, to), 0.5f)));
            if (Vector3DotProduct(left, vsub(to, op)) * rig_sg(x->side) < -0.1f && a->held[0] < 0 && a->held[1] < 0) {
                x->side = 1 - x->side;
                keep->side = 1 - keep->side;
                keep->chans = (keep->chans & ~CH_ARMS) | arm_chan(keep->side);
            }
        }
    }
    if (x->tactor >= 0) {
        const StageActor *b = &s->actors[x->tactor];
        if (c->target.side == ES_LEFT || c->target.side == ES_RIGHT) {
            x->tside[0] = x->tside[1] = c->target.side == ES_LEFT ? 0 : 1;
        } else {
            /* each of our hands to the matching part on their side nearest it */
            for (int h = 0; h < 2; h++) {
                Vector3 sh = actor_joint(a, RIG_UPPER[h]);
                Vector3 p0 = actor_part(b, (EmotePart)x->tpart, 0, NULL), p1 = actor_part(b, (EmotePart)x->tpart, 1, NULL);
                x->tside[h] = Vector3Distance(sh, p0) <= Vector3Distance(sh, p1) ? 0 : 1;
                /* (their own arm: the other one, no hand gets to the arm it's on) */
                if (x->tactor == x->actor && (x->tpart == EP_ARM || x->tpart == EP_ELBOW || x->tpart == EP_FOREARM ||
                                              x->tpart == EP_HAND || x->tpart == EP_FIST || x->tpart == EP_FINGER)) x->tside[h] = 1 - h;
            }
            if (x->side == 2 && x->tside[0] == x->tside[1]) x->tside[1] = 1 - x->tside[0];
        }
        contact_point(s, x, x->side == 2 ? 1 : x->side, &tp, &tn);
        int th = x->tside[x->side == 2 ? 1 : x->side];
        if (hand_comes(s, x, th)) {
            /* (as near as people stand who hold hands) */
            const float sc = b->ch->measure.s;
            tp = vadd(flatv(b->ch->position), vmul(vnorm(flatv(vsub(a->ch->position, b->ch->position))), 0.36f * sc));
            tp.y = actor_joint(b, RIG_UPPER[th]).y - 0.34f * sc;
        }
    }
    x->chans = foot ? CH_LEGS : arm_chan(x->side);
    x->fadeIn = 0.45f / act_sp(x);
    x->fadeOut = 0.45f;
    /* close enough? (from as low as they're getting: "kneels beside her and rests a hand on her head") */
    float reach = foot ? rig_leg_len(a->ch) * 0.95f : rig_arm_reach(a->ch) * 0.95f;
    int h = x->side == 2 ? 1 : x->side;
    Vector3 from = foot ? actor_joint(a, RIG_THIGH[h]) : actor_joint(a, RIG_UPPER[h]);
    StageAct *down = NULL;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !down; i++) {
        StageAct *o = &s->acts[i];
        if (o != x && o->live && !o->ending && o->actor == x->actor && o->play == x->play && o->phase == 0 &&
            (o->chans & CH_POSTURE) && floor_low(o->post.kind) > 0.0f && o->post.prop < 0)
            down = o;
    }
    if (down && !foot) from.y -= floor_low(down->post.kind) * a->ch->measure.s;
    StagePosture now = posed(a) ? a->post.kind : SP_STAND;
    float d = Vector3Distance(from, tp);
    bool low = tp.y < 0.5f;
    /* sitting or kneeling on something, and so is what they reach for (the bed they're on, someone
     * lying on it with them): they stay put and reach */
    int mine = (a->post.kind != SP_STAND && !a->hasGoal && !foot) ? a->post.prop : -1;
    StageAct *upOn = NULL;   /* getting onto it in the same breath: "kneels beside him and strokes his hair" */
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !upOn && !foot; i++) {
        StageAct *o = &s->acts[i];
        if (o != x && o->live && !o->ending && o->actor == x->actor && o->play == x->play && o->phase == 0 &&
            (o->chans & CH_POSTURE) && o->post.prop >= 0 && o->post.kind != SP_STAND)
            upOn = o;
    }
    if (upOn) mine = upOn->post.prop;
    bool samePlace = mine >= 0 && (x->prop == mine || (x->tactor >= 0 && on_prop(s, x->tactor) == mine));
    if (samePlace && upOn) {
        x->dep = act_idx(s, upOn);
        x->wait |= WAIT_WALK;
    }
    /* (it's there: no walking round to put it there) */
    if (there && !a->hasGoal && d < reach + 0.3f * a->ch->measure.s) samePlace = true;
    /* standing right at the bench, or on the way to a place right at it, one boot goes up on it from there */
    if (foot && x->prop >= 0 && c->action != EA_KICK && (a->hasGoal ? a->goalAct >= 0 : upright(a)) &&
        prop_dist(&s->props[x->prop], a->hasGoal ? a->goal : a->ch->position) < 0.78f * a->ch->measure.s) {
        samePlace = true;
        if (a->hasGoal) {
            x->dep = a->goalAct;
            x->wait |= WAIT_WALK;
        }
    }
    /* "leans a hip against the table, picking up the bottle": the bottle on it, picked up from
     * where she leans (no walk of its own, nor an end to the leaning) */
    if (!foot && x->prop >= 0 && !samePlace) {
        int under = prop_under(s, x->prop);
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            const StageAct *o = &s->acts[i];
            if (o == x || !o->live || o->ending || o->actor != x->actor || o->play != x->play || o->cmd.action != EA_LEAN || o->prop < 0 ||
                (o->prop != under && o->prop != x->prop))
                continue;
            samePlace = true;
            x->dep = i;
            x->wait |= WAIT_WALK;
            break;
        }
    }
    /* "slides onto the table's corner, one boot braced on the bench": sitting down on one thing,
     * a boot up on another from the seat, if it's in reach of where they'll sit; no walk of its
     * own away from the seat */
    if (foot && x->prop >= 0 && c->action != EA_KICK && !samePlace) {
        const StageAct *seat = NULL;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !seat; i++) {
            const StageAct *o = &s->acts[i];
            if (o != x && o->live && !o->ending && o->actor == x->actor && o->play == x->play && (o->chans & CH_POSTURE) &&
                o->post.kind == SP_SIT && o->post.prop >= 0 && o->post.prop != x->prop)
                seat = o;
        }
        if (seat) {
            Vector3 at = a->hasGoal && a->goalAct == act_idx(s, seat) ? a->goal : a->ch->position;
            if (prop_dist(&s->props[x->prop], at) > rig_leg_len(a->ch) * 1.05f) {
                x->live = false;
                return;
            }
            samePlace = true;
            x->dep = act_idx(s, seat);
            x->wait |= WAIT_WALK;
        }
    }
    /* "steps back and touches his cheek", "eases back just enough to trace his lips": back as far
     * as an arm reaches, not off across the room with nothing under the hand */
    if (!samePlace && !foot && x->tactor >= 0 && x->tactor != x->actor && a->hasGoal && a->goalAct >= 0) {
        StageAct *w = &s->acts[a->goalAct];
        if (w != x && w->live && !w->ending && w->play == x->play && w->cmd.action == EA_RETREAT && w->cmd.target.kind != ER_PROP &&
            d < reach + 0.35f * a->ch->measure.s) {
            Vector3 at = a->ch->position, off = vsub(a->goal, at);
            float t = 1.0f;
            while (t > 0.0f && Vector3Distance(vadd(v3(at.x, from.y, at.z), vmul(flatv(off), t)), tp) > reach * 0.85f) t -= 0.05f;
            a->goal = vadd(at, vmul(off, fmaxf(t, 0.0f)));
            samePlace = true;
            x->dep = a->goalAct;
            x->wait |= WAIT_WALK;
        }
    }
    /* already on the way there ("moves round behind him, one hand on his shoulder"): the hand
     * goes out once they arrive, rather than a walk of its own from where they stood */
    if (!samePlace && a->hasGoal && a->goalAct >= 0 && c->action != EA_HUG) {
        StageAct *w = &s->acts[a->goalAct];
        if (w != x && w->live && !w->ending && w->play == x->play &&
            (((w->cmd.action == EA_MOVE || w->cmd.action == EA_APPROACH) &&
              Vector3Distance(v3(a->goal.x, from.y, a->goal.z), tp) < reach * 0.9f) ||
             /* (going down on their knees in front of them, or crawling there: from the knees
              * anywhere on someone right there is in reach, as once they've got there) */
             ((w->cmd.action == EA_KNEEL || w->cmd.action == EA_CRAWL) && x->tactor >= 0 && w->tactor == x->tactor &&
              flat_dist(a->goal, actor_joint(&s->actors[x->tactor], BONE_PELVIS)) < 1.0f * a->ch->measure.s))) {
            /* (a walk that stops at talking distance isn't close enough for a hand on a shoulder:
             * the touch walks them the rest of the way, as its own walk) */
            samePlace = true;
            x->dep = a->goalAct;
            x->wait |= WAIT_WALK;
        }
    }
    /* sitting, a foot out to something out of reach ("props one boot on the crate"): it isn't
     * worth getting up for, and the text didn't say they did */
    if (foot && d > reach && !samePlace && (a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR) && c->action != EA_KICK && !a->hasGoal) {
        x->live = false;
        return;
    }
    /* sitting on something, or sitting down on it in the same breath, a hand on a thing out of
     * reach of the seat ("heads back to her chair and lounges, an elbow on the table", the table
     * across the room; "sits on the bench and taps the barrel"): the seat is what the
     * text is about, the hand isn't worth getting up for. (Taking something is: "picks up the mug".) */
    if (!foot && x->tactor < 0 && x->prop >= 0 && !samePlace && c->action != EA_HOLD && c->action != EA_STRIKE &&
        c->action != EA_PUSH && c->action != EA_PULL && c->action != EA_OPEN && c->action != EA_CLOSE) {
        int seat = upOn && (upOn->post.kind == SP_SIT) ? upOn->post.prop
                   : (!a->hasGoal && posed(a) && a->post.kind == SP_SIT) ? a->post.prop : -1;
        if (seat >= 0 && seat != x->prop) {
            float far = flat_dist(prop_center(&s->props[seat]), tp) - 0.35f * a->ch->measure.s;
            if (far > reach + 0.2f * a->ch->measure.s) {
                x->live = false;
                return;
            }
            /* (in reach of the seat they're sitting down on, a stool at the table: the hand goes
             * out once they're sat, not on a walk of its own) */
            if (upOn && upOn->post.prop == seat) {
                samePlace = true;
                x->dep = act_idx(s, upOn);
                x->wait |= WAIT_WALK;
            }
        }
    }
    /* someone's hand on them, staying there, and a hand out to a thing a step or more off
     * ("catches herself with a hand on the crate" while he holds her): the hand isn't worth
     * walking out of his for; the text didn't say she moved */
    if (!foot && x->tactor < 0 && x->prop >= 0 && !samePlace && c->action != EA_STRIKE && c->action != EA_KICK &&
        !a->hasGoal && d > reach + 0.15f * a->ch->measure.s && held_by_other(s, x->actor)) {
        x->live = false;
        return;
    }
    /* sitting, a hand out to someone in front ("strokes her" from the bench, she standing at his
     * knees): they lean forward to it (reach_fix) rather than getting up for a few inches */
    if (!foot && (a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR) && !a->hasGoal && posed(a))
        reach += 0.2f * a->ch->measure.s;
    /* ...and someone kneeling or standing right at their knees is in reach, whatever part it is:
     * they lean to it (and a hand someone takes comes to them); so is someone sitting right in
     * front of someone kneeling, from the knees */
    if (!foot && x->tactor >= 0 && c->action != EA_HUG && !a->hasGoal && posed(a) &&
        (a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR || a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2 || a->post.kind == SP_CROUCH)) {
        const StageActor *b = &s->actors[x->tactor];
        /* (where they're going, if they're on their way: kneeling up in front of them) */
        Vector3 bp = b->hasGoal ? b->goal : actor_joint(b, BONE_PELVIS);
        /* (but kneeling a long step off, a hand on his crotch is more than a lean away: they
         * shuffle up on their knees) */
        bool kneel = a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2 || a->post.kind == SP_CROUCH;
        /* (a hand taken by someone down on the floor with them, face to face across a line: it comes
         * halfway to meet them, so two arms' length, not one) */
        bool meets = (x->tpart == EP_HAND || x->tpart == EP_FINGER || x->tpart == EP_FIST) && posed(b) && !b->hasGoal &&
                     (b->post.kind == SP_KNEEL || b->post.kind == SP_KNEEL2 || b->post.kind == SP_SIT_FLOOR || b->post.kind == SP_CROUCH);
        /* (not with a hand on someone else, there or on its way: "grip them both") */
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && kneel; i++) {
            const StageAct *o = &s->acts[i];
            if (o != x && o->live && !o->ending && o->actor == x->actor && o->tactor >= 0 && o->tactor != x->actor &&
                o->tactor != x->tactor && (o->chans & CH_ARMS))
                kneel = false;
        }
        if (flat_dist(actor_joint(a, BONE_PELVIS), bp) < 1.0f * a->ch->measure.s &&
            (!kneel || b->hasGoal || d < reach + (tp.y > from.y ? 0.02f : 0.12f) * a->ch->measure.s || (meets && d < 1.8f * reach))) {
            samePlace = true;
            /* (turned to them, the two of them face to face: "a mirrored crouch") */
            float ya = yaw_to(a->ch->position, b->ch->position);
            if (meets && kneel && !a->turning && fabsf(wrapf(ya - a->ch->yaw)) > 0.6f) a->turnTo = ya, a->turning = true;
        }
    }
    /* ...and standing right at the knees of someone who's sitting (leaning back, say): bending to
     * them, not a walk round to their other side. The same with someone kneeling right in front of
     * them ("his hand settles on the top of your head"), whichever side of them it is */
    if (!foot && !samePlace && x->tactor >= 0 && x->tactor != x->actor && c->action != EA_HUG && upright(a)) {
        const StageActor *b = &s->actors[x->tactor];
        const StageAct *w = a->hasGoal && a->goalAct >= 0 ? &s->acts[a->goalAct] : NULL;
        bool coming = w && w != x && w->live && !w->ending && w->play == x->play && (w->cmd.action == EA_MOVE || w->cmd.action == EA_APPROACH);
        Vector3 at = flatv(a->hasGoal ? a->goal : a->ch->position);
        float far = Vector3Distance(vadd(at, v3(0, from.y, 0)), tp);
        bool down2 = b->post.kind == SP_KNEEL || b->post.kind == SP_KNEEL2 || b->post.kind == SP_SIT_FLOOR || b->post.kind == SP_CROUCH;
        float ahead = Vector3DotProduct(vnorm(flatv(vsub(at, actor_joint(b, BONE_PELVIS)))), fwd_of(b->ch->yaw));
        if (posed(b) && (b->post.kind == SP_SIT || down2) && !b->hasGoal && (!a->hasGoal || coming) && fminf(d, far) < reach + 0.35f * a->ch->measure.s &&
            flat_dist(at, actor_joint(b, BONE_PELVIS)) < (down2 ? 0.72f : 0.85f) * a->ch->measure.s &&
            (ahead > 0.6f || (down2 && head_part(x->tpart)))) {
            samePlace = true;
            if (coming) {
                x->dep = a->goalAct;
                x->wait |= WAIT_WALK;
            }
        }
    }
    /* sitting on something, a hand out to someone standing a step or two off ("reaches for your
     * wrist, drawing you those last inches"): they come the rest of the way, and the one sitting
     * stays sat (the text didn't say they got up) */
    if (!foot && d > reach && !samePlace && x->tactor >= 0 && x->tactor != x->actor && c->action != EA_HUG &&
        c->action != EA_STRIKE && c->action != EA_KICK && !a->hasGoal && posed(a) && a->post.kind == SP_SIT &&
        a->post.prop >= 0) {
        StageActor *b = &s->actors[x->tactor];
        bool drawn = c->action == EA_PULL || (c->action == EA_HOLD && arm_part(x->tpart));
        /* (taken by the wrist and drawn in from a seat of their own: they get up and come too) */
        bool standing = !posed(b) || b->post.kind == SP_STAND ||
                        (drawn && (b->post.kind == SP_SIT || b->post.kind == SP_SIT_FLOOR));
        Vector3 ap = actor_joint(a, BONE_PELVIS);
        if (standing && b->hasGoal && b->goalAct >= 0 && flat_dist(ap, b->goal) < 1.0f * a->ch->measure.s) {
            /* (already coming: "reaches for your wrist, drawing you back to her") */
            x->dep = b->goalAct;
            x->wait |= WAIT_WALK;
            samePlace = true;
        } else if (standing && !b->hasGoal &&
                   flat_dist(ap, b->ch->position) < (drawn ? 3.4f : 2.4f)) {
            /* (taking them by the wrist to draw them in: from further off) */
            EmoteCmd come = plain_cmd(b->cast, EA_APPROACH, EM_ONCE);
            come.implied = true;
            come.target.kind = ER_ACTOR;
            come.target.id = a->cast;
            come.near = 0.4f;
            int serial = s->serial;
            start_cmd(s, &come);
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && s->serial != serial; i++)
                if (s->acts[i].live && s->acts[i].serial == s->serial && s->acts[i].actor == x->tactor) {
                    x->dep = i;
                    x->wait |= WAIT_WALK;
                    samePlace = true;
                    break;
                }
        }
    }
    /* astride someone, a hand on them ("tugs at the laces of his shirt"): from where they are,
     * not getting up off them to walk round */
    if (!foot && !samePlace && x->tactor >= 0 && x->tactor != x->actor && !a->hasGoal && posed(a) && a->post.kind == SP_STRADDLE &&
        a->post.onActor == x->tactor)
        samePlace = true;
    /* close up behind them, holding them (both hands on their hips), and now another hand on
     * them ("a hand settles on his neck", "draws him back against her"): from there, not
     * walking round */
    bool mouthy = c->eff == EP_MOUTH || c->action == EA_KISS;
    if (!foot && !mouthy && !samePlace && x->tactor >= 0 && x->tactor != x->actor && !a->hasGoal) {
        const StageActor *b = &s->actors[x->tactor];
        Vector3 off = flatv(vsub(a->ch->position, b->ch->position));
        bool behind = vlen(off) < 0.9f && Vector3DotProduct(off, fwd_of(b->ch->yaw)) < -0.6f * fmaxf(vlen(off), 1e-3f);
        /* (right up behind them, both on their feet, held or not: anywhere but the face is in
         * reach from there) */
        if (behind && upright(a) && (upright(b) || (b->post.kind == SP_LEAN_HANDS && posed(b))) && vlen(off) < 0.6f * a->ch->measure.s && x->tpart != EP_FACE && x->tpart != EP_MOUTH && x->tpart != EP_EYES)
            samePlace = true;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && behind && !samePlace; i++) {
            const StageAct *o = &s->acts[i];
            if (o != x && o->live && !o->ending && o->actor == x->actor && o->tactor == x->tactor && o->cmd.mode == EM_HOLD &&
                (o->cmd.action == EA_PLACE || o->cmd.action == EA_HOLD) && (o->cmd.eff == EP_HAND || o->cmd.eff == EP_NONE))
                samePlace = true;
        }
    }
    /* and lying under them ("reaches up to brush his cheek"), or lying with them
     * right there (kneeling between her legs): from down there, not getting up to do it */
    if (!foot && !samePlace && x->tactor >= 0 && x->tactor != x->actor && !a->hasGoal && posed(a) && a->post.kind == SP_LIE &&
        ((s->actors[x->tactor].post.kind == SP_STRADDLE && s->actors[x->tactor].post.onActor == x->actor) ||
         (!s->actors[x->tactor].hasGoal && flat_dist(actor_joint(a, BONE_PELVIS), s->actors[x->tactor].ch->position) < 1.1f * a->ch->measure.s)))
        samePlace = true;
    /* an arm held behind someone's back is held from behind them */
    bool round = false;
    if (c->action == EA_HOLD && c->rel == EREL_BEHIND && x->tactor >= 0 && x->tactor != x->actor && arm_part(x->tpart)) {
        const StageActor *b = &s->actors[x->tactor];
        if (c->target.side == ES_BOTH) x->side = 2;
        x->tpart = EP_HAND;
        Vector3 to = flatv(vsub(a->ch->position, b->ch->position)), bf = fwd_of(b->ch->yaw);
        if (upright(b) && upright(a) && (Vector3DotProduct(to, bf) > -0.25f || vlen(to) > 0.6f)) {
            round = true;
            samePlace = false;
            tp = vadd(actor_joint(b, BONE_SPINE), vmul(bf, -0.1f));
        }
    }
    if (x->tactor == x->actor && x->tactor >= 0) samePlace = true;   /* (one's own body is always there) */
    if (c->eff == EP_ARM && c->action == EA_PLACE && x->tactor >= 0 && x->tactor != x->actor && x->side != 2 && !keep && !there &&
        (x->tpart == EP_SHOULDER || x->tpart == EP_WAIST || x->tpart == EP_BACK) && arm_round(s, x))
        return;
    if (byWho >= 0) {
        go_to(s, x, bySpot, yaw_to(bySpot, byFace), true);
        return;
    }
    if ((d > reach && !samePlace) || round || (x->tactor >= 0 && c->action == EA_HUG)) {
        float standoff = foot ? 0.42f : x->tactor >= 0 ? 0.40f : x->hasPoint ? 0.42f : 0.36f;
        if (low) standoff = 0.34f;
        if (c->action == EA_STRIKE || c->action == EA_KICK) standoff = foot ? 0.62f : 0.45f;
        standoff *= a->ch->measure.s;
        Vector3 dir = flatv(vsub(a->ch->position, tp));
        if (x->hasPoint && c->target.kind == ER_SURFACE && c->target.id != EMS_FLOOR) dir = x->normal;
        if (round) dir = vmul(fwd_of(s->actors[x->tactor].ch->yaw), -1.0f);
        if (vlen(dir) < 1e-3f) dir = vmul(fwd_of(a->ch->yaw), -1.0f);
        dir = vnorm(dir);
        Vector3 spot = vadd(flatv(tp), vmul(dir, standoff));
        /* line the reaching shoulder up with the point */
        if (x->side != 2) spot = vadd(spot, vmul(left_of(yaw_to(spot, tp)), -rig_sg(x->side) * 0.12f * a->ch->measure.s));
        /* the other hand staying on someone else: somewhere both are in reach, facing between them */
        Vector3 face = tp, fc = flatv(tp), fdir = dir;
        float frad = standoff;
        if (keep && keep->tactor >= 0) {
            Vector3 on, tn = v3(0, 0, 0);
            Vector3 op = actor_part(&s->actors[keep->tactor], (EmotePart)keep->tpart, keep->tside[keep->side], &on);
            if (x->tactor >= 0) actor_part(&s->actors[x->tactor], (EmotePart)x->tpart, x->tside[x->side == 2 ? 0 : x->side], &tn);
            float apart = flat_dist(op, tp);
            Vector3 two = tp;
            if (apart < 1.6f * reach && spot_for_two(s, x, tp, tn, op, on, &two)) {
                spot = two;
                face = fc = vmul(vadd(flatv(op), flatv(tp)), 0.5f);
                fdir = vnorm(vsub(flatv(spot), fc));
                frad = flat_dist(spot, fc);
            } else if (apart < 1.6f * reach) {
                Vector3 mid = vmul(vadd(flatv(op), flatv(tp)), 0.5f);
                Vector3 across = vnorm(flatv(vsub(tp, op)));
                Vector3 out = v3(-across.z, 0, across.x);   /* square to the line between them, on our side */
                if (Vector3DotProduct(out, flatv(vsub(a->ch->position, mid))) < 0) out = vmul(out, -1.0f);
                float back = sqrtf(fmaxf(0.0f, standoff * standoff + 0.04f - 0.25f * apart * apart));
                spot = vadd(mid, vmul(out, fmaxf(back, 0.3f * a->ch->measure.s)));
                face = fc = mid;
                fdir = out;
                frad = fmaxf(back, 0.3f * a->ch->measure.s);
            }
        }
        /* (a foot goes on it from beside it, not from on top of it) */
        int under = foot && x->prop >= 0 && prop_dist(&s->props[x->prop], spot) > 0.17f ? -1 : x->prop;
        if (!spot_ok(s, x->actor, spot, under)) spot = find_spot(s, x->actor, fc, fdir, frad, under);
        if (x->tactor >= 0 && x->tactor != x->actor && !keep && crowds(s, x->actor, x->tactor, spot, tp)) {
            static const float tries[] = { 25, -25, 50, -50, 80, -80, 115, -115, 150, -150, 180 };
            bool found = false;
            for (int r = 0; r < 4 && !found; r++)
                for (int k = 0; k < (int)(sizeof tries / sizeof tries[0]) && !found; k++) {
                    Vector3 q = vadd(fc, vmul(rot_y(fdir, tries[k] * DEG2RAD), frad + 0.08f * (float)r * a->ch->measure.s));
                    if (spot_ok(s, x->actor, q, under) && !crowds(s, x->actor, x->tactor, q, tp)) {
                        spot = q;
                        found = true;
                    }
                }
            /* (no room by them but behind someone else, reaching through them: near enough already,
             * they stretch for it from where they are) */
            if (!found && !foot && !round && !a->hasGoal && c->action != EA_HUG && d < reach + 0.35f * a->ch->measure.s) return;
        }
        /* someone right there already, a hand's breadth short: they lean in, rather than walk round to
         * the far side of them because that's where there's room */
        if (x->tactor >= 0 && x->tactor != x->actor && !round && !keep && !foot && c->action != EA_HUG && upright(a) && upright(&s->actors[x->tactor]) &&
            !a->hasGoal && !s->actors[x->tactor].hasGoal && d < reach + 0.2f * a->ch->measure.s) {
            Vector3 bp = s->actors[x->tactor].ch->position, was = flatv(vsub(a->ch->position, bp)), now2 = flatv(vsub(spot, bp));
            if (vlen(was) < 0.75f * a->ch->measure.s && Vector3DotProduct(vnorm(was), vnorm(now2)) < 0.2f) return;
        }
        /* a hand already on someone, and the other wants a step of a few inches ("one hand in his
         * hair, the other gripping the table"): it stretches for it; a walk would end the hold */
        bool otherOn = keep && keep->tactor >= 0;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !otherOn && x->side != 2; i++) {
            const StageAct *o = &s->acts[i];
            otherOn = o != x && o->live && !o->ending && o->actor == x->actor && o->tactor >= 0 && o->tactor != x->actor &&
                      (o->chans & arm_chan(1 - x->side)) && !(o->chans & arm_chan(x->side));
        }
        if (otherOn && !round && !foot && upright(a) && flat_dist(spot, a->hasGoal ? a->goal : a->ch->position) < 0.15f * a->ch->measure.s)
            return;
        /* (on the way to someone with the other hand, a hand to the table or the wall goes out
         * where they get to: no walk of its own) */
        if (otherOn && !foot && x->tactor < 0 && a->hasGoal && a->goalAct >= 0 && s->acts[a->goalAct].live && s->acts[a->goalAct].tactor >= 0) {
            x->dep = a->goalAct;
            x->wait |= WAIT_WALK;
            return;
        }
        /* already down on the floor: get up, go over, and get down again there, if it can be reached
         * from down there (a standing man's shoulder can't, from the floor: they stay on their feet) */
        StageAct *again = NULL;
        float rise = tp.y - (a->ch->position.y + rig_bind(a->ch, RIG_UPPER[h]).y - floor_low(now) * a->ch->measure.s);
        float across = standoff + (now == SP_SIT_FLOOR ? 0.12f : 0.04f) * a->ch->measure.s;   /* (sat there, their legs are in the way) */
        /* (lower than their shoulders, they lean to it) */
        bool floor = !down && !foot && floor_low(now) > 0.0f && a->post.prop < 0 && !a->hasGoal;
        if (floor && rise > 0.0f && hypotf(across, rise) > rig_arm_reach(a->ch) + 0.02f * a->ch->measure.s) set_posture(a, standing(), 0.9f * rise_time(a));
        else if (floor && (again = down_again(s, a, now))) down = again;
        go_to(s, x, spot, yaw_to(spot, face), true);
        if (onWay) {
            keep->wait = (keep->wait & ~WAIT_ARRIVE) | WAIT_WALK;
            keep->dep = act_idx(s, x);
            keep->chans &= ~CH_LOCO;
        }
        if (down) {
            /* the walk is this act's now: the kneel waits for it, then happens where it ends */
            down->wait = (down->wait & ~WAIT_ARRIVE) | WAIT_WALK;
            down->dep = act_idx(s, x);
            down->chans &= ~CH_LOCO;
        }
    }
}

/* ------------------------------------------------------------------ the head touching things */

/* lips, a forehead or the side of the head to something: "kisses his cheek", "rests her head on
 * his shoulder", "presses her forehead to his". They walk up close and the back and neck bend
 * to put it there (apply_head_contact). */
static bool kind_kiss(const EmoteCmd *c) { return c->action == EA_KISS; }
static bool head_eff(int e) { return e == EP_HEAD || e == EP_FOREHEAD || e == EP_CHEEK || e == EP_MOUTH || e == EP_FACE; }
static bool head_contact(const StageAct *x)
{
    return x->eff == EP_HEAD && (x->cmd.action == EA_KISS || x->cmd.action == EA_PLACE || x->cmd.action == EA_TOUCH);
}
static bool face_part(int p)
{
    return p == EP_MOUTH || p == EP_CHEEK || p == EP_FOREHEAD || p == EP_FACE || p == EP_CHIN || p == EP_EYES;
}

/* where it touches (world) and the surface's normal there */
static bool head_target(EmoteStage *s, const StageAct *x, Vector3 *tp, Vector3 *tn)
{
    if (x->tactor >= 0) {
        *tp = actor_part(&s->actors[x->tactor], (EmotePart)x->tpart, x->tside[0], tn);
        return true;
    }
    if (x->prop >= 0) {
        const EmoteStageProp *q = &s->props[x->prop];
        if (q->holder >= 0) { *tp = prop_center(q); *tn = vnorm(vsub(actor_eye(&s->actors[x->actor]), *tp)); return true; }
        *tp = prop_top(q, s->actors[x->actor].ch->position, 0.1f);
        *tn = v3(0, 1, 0);
        return true;
    }
    if (x->hasPoint) {
        *tp = x->point;
        *tn = x->normal;
        return true;
    }
    return false;
}

/* the other one's kiss back at this one ("they kiss": both), or NULL */
static const StageAct *kiss_partner(const EmoteStage *s, const StageAct *x)
{
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (o->live && !o->ending && o != x && o->actor == x->tactor && o->tactor == x->actor && o->cmd.action == EA_KISS)
            return o;
    }
    return NULL;
}

/* where `from` holds a hand out for `to` to kiss: before their chest, or down at the mouth of
 * someone on their knees or sitting (gone by their hips, which stay put as they bend to it) */
static Vector3 hand_to_kiss(const EmoteStage *s, int from, int to, int side)
{
    const StageActor *b = &s->actors[from], *a = &s->actors[to];
    float sc = b->ch->measure.s, reach = rig_arm_reach(b->ch);
    Vector3 sh = actor_joint(b, RIG_UPPER[side]), d = flatv(vsub(a->ch->position, sh));
    d = vlen(d) > 1e-3f ? vnorm(d) : fwd_of(b->ch->yaw);
    float drop = 0.1f * sc;
    if (!upright(a) && a->post.kind != SP_STAND)
        drop = Clamp(sh.y - (actor_joint(a, BONE_PELVIS).y + 0.45f * a->ch->measure.s), drop, reach * 0.62f);
    float out = fmaxf(sqrtf(fmaxf(0.0f, reach * reach * 0.62f * 0.62f - drop * drop)), reach * 0.4f);
    return vadd(vadd(sh, vmul(d, out)), v3(0, -drop, 0));
}

static void setup_head_contact(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    const EmoteCmd *c = &x->cmd;
    const float sc = a->ch->measure.s;
    bool kiss = c->action == EA_KISS;
    x->eff = EP_HEAD;
    /* ours: the lips for a kiss, the side of the head for "her head", else what the text said */
    x->sub = kiss ? EP_MOUTH : c->eff == EP_HEAD ? EP_EAR : c->eff == EP_FACE ? EP_FOREHEAD : c->eff;
    if (c->target.kind == ER_SURFACE && c->target.id != EMS_FLOOR) {
        Vector3 pt, n;
        Vector3 eye = actor_eye(a);
        if (surface_near(s, c->target.id, eye, 4.0f, &pt, &n)) {
            pt.y = eye.y - 0.05f * sc;
            x->point = pt;
            x->normal = n;
            x->hasPoint = true;
        }
    }
    if (x->tactor < 0 && x->prop < 0 && !x->hasPoint) { x->live = false; return; }
    if (x->tactor >= 0) {
        const StageActor *b = &s->actors[x->tactor];
        EmotePart def = kiss ? EP_MOUTH : x->sub == EP_FOREHEAD ? EP_FOREHEAD : x->sub == EP_CHEEK ? EP_NECK : EP_SHOULDER;
        x->tpart = (c->target.part == EP_NONE || c->target.part == EP_BODY) ? def : c->target.part;
        int side = c->target.side == ES_LEFT ? 0 : c->target.side == ES_RIGHT ? 1 : -1;
        if (side < 0) {   /* the one nearer */
            Vector3 p0 = actor_part(b, (EmotePart)x->tpart, 0, NULL), p1 = actor_part(b, (EmotePart)x->tpart, 1, NULL);
            side = flat_dist(a->ch->position, p0) <= flat_dist(a->ch->position, p1) ? 0 : 1;
        }
        x->tside[0] = x->tside[1] = side;
    }
    x->chans = CH_HEAD | CH_TORSO;
    x->fadeIn = 0.6f / act_sp(x);
    x->fadeOut = 0.6f;
    Vector3 tp, tn;
    if (!head_target(s, x, &tp, &tn)) { x->live = false; return; }
    if (x->tactor >= 0 && s->actors[x->tactor].post.kind == SP_STAND && !posed(&s->actors[x->tactor]) && !s->actors[x->tactor].hasGoal) {
        /* (someone still getting up: where it'll be once they stand, not where it is halfway) */
        const Character *b = s->actors[x->tactor].ch;
        Matrix still[MAX_BONES], m = character_transform(b);
        for (int i = 0; i < MAX_BONES; i++) still[i] = MatrixIdentity();
        Vector3 bp, bn;
        rig_part(b, still, (EmotePart)x->tpart, x->tside[0], &bp, &bn);
        tp = Vector3Transform(bp, m);
        tn = vnorm(vsub(Vector3Transform(vadd(bp, bn), m), tp));
    }
    if (kiss && x->tactor >= 0 && (x->tpart == EP_HAND || x->tpart == EP_FINGER) && upright(&s->actors[x->tactor])) {
        /* the hand will be held out to them (on_run): plan for where it'll be */
        tp = hand_to_kiss(s, x->tactor, x->actor, x->tside[0]);
        tn = v3(0, 1, 0);
    }

    /* sitting or kneeling down in the same breath ("sits beside you and rests her head on your
     * shoulder"): that first, and the head goes over from there, no walk of its own. Where the
     * kneeling has no walk (they were near enough for that), it waits for this one. */
    StageAct *down = NULL;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        StageAct *o = &s->acts[i];
        if (o == x || !o->live || o->ending || o->actor != x->actor || o->play != x->play || o->phase != 0 ||
            !(o->chans & CH_POSTURE) || o->post.kind == SP_STAND) continue;
        if (o->wait & WAIT_ARRIVE || a->hasGoal) {
            x->dep = act_idx(s, o);
            x->wait |= WAIT_WALK;
            return;
        }
        if (upright(a) && o->post.prop < 0 && (o->post.kind == SP_KNEEL || o->post.kind == SP_KNEEL2)) down = o;
    }

    /* where to stand: far enough that a lean from the waist puts it there (lower targets need
     * more room), facing it; in front of a face for a face, and never inside the other body */
    Vector3 hm, hn;
    rig_part(a->ch, a->skin, (EmotePart)x->sub, 1, &hm, &hn);
    Vector3 piv = rig_jpos(a->world, BONE_SPINE);
    float R = vlen(vsub(hm, piv));
    if (down) piv.y -= floor_low(down->post.kind) * sc;   /* (from down there) */
    float dy = (tp.y - a->ch->position.y) - piv.y;
    /* sitting, on their knees or lying, and it's further off than the body bends ("kisses his cheek",
     * him a step away): closer on their knees if it's to be reached from there, or up and over to
     * them, standing there or higher than it's any use leaning to. Not from a seat they share, on
     * top of someone, with them on the way here, or with both of them down; nor with their head
     * resting on them already ("kisses his cheek", hers on his chest), which going over would end */
    bool up = false, knees = false;
    if (!upright(a) && a->post.kind != SP_STAND && a->post.kind != SP_STRADDLE && !c->implied && posed(a) && !a->hasGoal && x->tactor >= 0) {
        const StageActor *b = &s->actors[x->tactor];
        int seat = on_prop(s, x->actor);
        bool kneel = a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2;
        float shy = vlen(vsub(to_model(a, tp), piv)) - R;   /* how far short a bend from here comes */
        bool here = b->hasGoal || (seat >= 0 && seat == on_prop(s, x->tactor)) ||
                    (b->post.kind == SP_STRADDLE && b->post.onActor == x->actor) ||
                    (a->post.kind == SP_LIE && flat_dist(actor_joint(a, BONE_PELVIS), b->ch->position) < 1.1f * sc);
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !here; i++) {
            const StageAct *o = &s->acts[i];
            here = o != x && o->live && !o->ending && !o->reaction && o->actor == x->actor && o->tactor == x->tactor &&
                   o->cmd.mode == EM_HOLD && o->phase == 1 && head_contact(o);
        }
        bool hand = kiss && (x->tpart == EP_HAND || x->tpart == EP_FINGER);   /* (already held out as far as it goes) */
        if (!here && shy > (kneel || hand ? 0.12f : 0.3f) * sc) {
            knees = kneel && a->post.prop < 0 && fabsf(dy) < R * 0.9f;
            /* (someone kneeling right in front of their seat is leant down to, not stood up for) */
            bool below = a->post.kind == SP_SIT && (b->post.kind == SP_KNEEL || b->post.kind == SP_KNEEL2 || b->post.kind == SP_SIT_FLOOR || b->post.kind == SP_CROUCH) &&
                         flat_dist(actor_joint(a, BONE_PELVIS), actor_joint(b, BONE_PELVIS)) < 1.2f * sc;
            up = !knees && !below && (upright(b) || dy > R);
        }
        if (up) {   /* (a lean from where they'll be standing, not from how they sit now) */
            Matrix still[MAX_BONES];
            for (int i = 0; i < MAX_BONES; i++) still[i] = MatrixIdentity();
            rig_part(a->ch, still, (EmotePart)x->sub, 1, &hm, &hn);
            piv = rig_bind(a->ch, BONE_SPINE);
            R = vlen(vsub(hm, piv));
            dy = tp.y - piv.y;
        }
    }
    float hz = fmaxf(fabsf(hm.z) + 0.02f * sc, sqrtf(fmaxf(0.0f, R * R - dy * dy)) * 0.92f);
    Vector3 dir = flatv(vsub(a->ch->position, tp));
    if (x->tactor >= 0 && face_part(x->tpart) && vlen(flatv(tn)) > 0.3f) dir = flatv(tn);
    if (vlen(dir) < 1e-3f) dir = vmul(fwd_of(a->ch->yaw), -1.0f);
    dir = vnorm(dir);
    Vector3 spot = vadd(flatv(tp), vmul(dir, hz));
    if (x->sub == EP_EAR || x->sub == EP_CHEEK)   /* the side of the head goes to it: stand a little off to that side */
        spot = vadd(spot, vmul(left_of(yaw_to(spot, tp)), 0.08f * sc * (x->seed < 0.5f ? 1.0f : -1.0f)));
    float faceYaw = NAN;
    if (x->sub == EP_EAR && x->tactor >= 0 && (x->tpart == EP_SHOULDER || x->tpart == EP_ARM)) {
        /* a head on a shoulder: side by side, facing the way they do, the head tipped over onto it */
        const StageActor *b = &s->actors[x->tactor];
        Vector3 out = left_of(b->ch->yaw);
        if (x->tside[0] == 1) out = vmul(out, -1.0f);
        spot = vadd(vadd(flatv(tp), vmul(out, fabsf(hm.x) + 0.07f * sc)), vmul(fwd_of(b->ch->yaw), -0.04f * sc));
        faceYaw = b->ch->yaw;
    }
    if (x->tactor >= 0) {
        const StageActor *b = &s->actors[x->tactor];
        float minSep = 0.30f * sc;
        Vector3 off = flatv(vsub(spot, b->ch->position));
        if (vlen(off) < minSep) spot = vadd(flatv(b->ch->position), vmul(vlen(off) > 1e-3f ? vnorm(off) : dir, minSep));
    }
    float yaw = isnan(faceYaw) ? yaw_to(spot, tp) : faceYaw;
    const StageAct *partner = kind_kiss(c) && x->tactor >= 0 ? kiss_partner(s, x) : NULL;
    if (partner && partner->cmd.action == EA_KISS && (partner->wait & WAIT_ARRIVE)) {
        /* they're coming over for it: wait here, turned to them, and meet them halfway */
        a->turnTo = yaw_to(a->ch->position, s->actors[x->tactor].hasGoal ? s->actors[x->tactor].goal : s->actors[x->tactor].ch->position);
        a->turning = true;
        x->wait |= WAIT_DEP;
        x->dep = act_idx(s, partner);
        return;
    }
    if (flat_dist(spot, a->ch->position) > 0.07f * sc || fabsf(wrapf(yaw - a->ch->yaw)) > 0.45f || !upright(a)) {
        if (!upright(a) && a->post.kind != SP_STAND && !up && !knees) {
            /* sitting or lying: no walking over, just as far as the body bends */
            return;
        }
        if (up) set_posture(a, standing(), 0.9f * rise_time(a));
        /* (too far to go on their knees: up, over, and down on them again there) */
        if (knees && flat_dist(spot, a->ch->position) > SHUFFLE_MAX * sc) down = down_again(s, a, a->post.kind);
        go_to(s, x, spot, yaw, true);
        if (down) {
            down->wait = (down->wait & ~WAIT_ARRIVE) | WAIT_WALK;
            down->dep = act_idx(s, x);
            down->chans &= ~CH_LOCO;
        }
    }
}

/* picking a prop up (HOLD on something small): also the first step of DRINK / GIVE / SHAKE */
/* The seat this act's actor is on, or sitting down on in the same breath (and not getting up from
 * in it): -1 for none. */
static int seat_now_act(const EmoteStage *s, const StageAct *x, int *sitAct)
{
    const StageActor *a = &s->actors[x->actor];
    int seat = (!a->hasGoal && posed(a) && a->post.kind == SP_SIT) ? a->post.prop : -1;
    if (sitAct) *sitAct = -1;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (o == x || !o->live || o->ending || o->actor != x->actor || o->play != x->play || o->phase != 0 || !(o->chans & CH_POSTURE))
            continue;
        if (o->cmd.action == EA_STAND || o->cmd.action == EA_MOVE || o->cmd.action == EA_APPROACH) return -1;
        if (o->post.kind == SP_SIT && o->post.prop >= 0) {
            seat = o->post.prop;
            if (sitAct) *sitAct = i;
        }
    }
    return seat;
}

static int seat_now(const EmoteStage *s, const StageAct *x) { return seat_now_act(s, x, NULL); }

/* ...and what they'd reach for is beyond the reach of that seat (leaning out from it, across a
 * table) */
static bool seated_far(const EmoteStage *s, const StageAct *x, Vector3 at)
{
    int seat = seat_now(s, x);
    if (seat < 0) return false;
    const StageActor *a = &s->actors[x->actor];
    float far = flat_dist(prop_center(&s->props[seat]), at) - 0.35f * a->ch->measure.s;
    return far > rig_arm_reach(a->ch) * 0.95f + 0.3f * a->ch->measure.s;
}

static StageAct *start_pickup(EmoteStage *s, int ai, int pi, const EmoteCmd *like)
{
    StageAct *x = act_new(s);
    x->cmd = *like;
    x->cmd.action = EA_HOLD;
    x->cmd.mode = EM_HOLD;
    x->cmd.target.kind = ER_PROP;
    x->cmd.target.id = s->props[pi].castProp;
    x->cmd.implied = true;
    x->actor = ai;
    x->prop = pi;
    StageActor *a = &s->actors[ai];
    const EmoteStageProp *p = &s->props[pi];
    bool carry = (p->flags & EMOTE_PROP_CARRY) && !(p->flags & EMOTE_PROP_HOLD);
    Vector3 c = prop_center(p);
    x->side = carry ? 2 : pick_hand(s, ai, like, c, true, 1);
    x->chans = arm_chan(x->side);
    x->dur = 1.1f / act_sp(x);
    x->fadeIn = 0.4f / act_sp(x);
    x->fadeOut = 0.35f;
    x->block = x->dur;
    float reach = rig_arm_reach(a->ch) * 0.9f;
    Vector3 sh = actor_joint(a, RIG_UPPER[x->side == 2 ? 1 : x->side]);
    /* (what someone else has stays in their hand until this one's closes on it: attach.)
     * Sitting (or sitting down) with it in reach of the seat, the mug on the table they sit at:
     * they lean out for it rather than getting up */
    int sitAct = -1;
    bool fromSeat = !carry && p->holder != ai && seat_now_act(s, x, &sitAct) >= 0 && !seated_far(s, x, c);
    if (fromSeat && sitAct >= 0) {
        /* (sitting down in the same breath: the hand goes out once they're sat) */
        x->dep = sitAct;
        x->wait |= WAIT_WALK;
    }
    /* "leans a hip against the table, picking up the bottle": off the table she leans on, from
     * there, once she's there */
    if (!carry && !fromSeat && p->holder != ai) {
        int under = prop_under(s, pi);
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && under >= 0; i++) {
            const StageAct *o = &s->acts[i];
            if (o == x || !o->live || o->ending || o->actor != ai || o->cmd.action != EA_LEAN || o->prop != under) continue;
            fromSeat = true;
            x->dep = i;
            x->wait |= WAIT_WALK;
            break;
        }
    }
    if (Vector3Distance(sh, c) > reach && !fromSeat) {
        float standoff = (c.y < 0.5f ? 0.36f : 0.40f) * a->ch->measure.s + (carry ? p->half.z : 0.0f);
        Vector3 dir = vnorm(flatv(vsub(a->ch->position, c)));
        float dd = prop_dist(p, a->ch->position) + 0.0f;
        (void)dd;
        Vector3 edge = prop_side(p, a->ch->position, c.y, NULL);
        Vector3 spot = vadd(flatv(edge), vmul(dir, standoff));
        if (!spot_ok(s, ai, spot, pi)) spot = find_spot(s, ai, flatv(c), dir, standoff + fmaxf(p->half.x, p->half.z), pi);
        go_to(s, x, spot, yaw_to(spot, c), true);
    }
    end_overlapping(s, ai, x->chans, x);
    return x;
}

static bool drinkable(const EmoteStageProp *p) { return (p->flags & EMOTE_PROP_HOLD) && p->half.y < 0.2f; }

/* a pick-up this actor has started and not finished (of a prop of this kind, -1 = any; drink:
 * only something to drink from). Returns the act index or -1. */
static int pending_pickup(const EmoteStage *s, int ai, int kind, bool drink)
{
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *x = &s->acts[i];
        if (!x->live || x->ending || x->actor != ai || x->cmd.action != EA_HOLD || x->prop < 0 || x->sub != 0) continue;
        const EmoteStageProp *p = &s->props[x->prop];
        if (!(p->flags & (EMOTE_PROP_HOLD | EMOTE_PROP_CARRY))) continue;
        if (kind >= 0 && p->castProp != kind) continue;
        if (drink && !drinkable(p)) continue;
        return i;
    }
    return -1;
}

/* the surface a small thing stands on (a mug on the table), or -1: the floor */
static int prop_under(const EmoteStage *s, int pi)
{
    const EmoteStageProp *p = &s->props[pi];
    for (int q = 0; q < s->propCount; q++) {
        const EmoteStageProp *b = &s->props[q];
        if (q == pi || !(b->flags & (EMOTE_PROP_SURFACE | EMOTE_PROP_SEAT)) || b->holder >= 0) continue;
        float c = cosf(b->yaw), sn = sinf(b->yaw);
        float dx = p->pos.x - b->pos.x, dz = p->pos.z - b->pos.z;
        float lx = dx * c - dz * sn, lz = dx * sn + dz * c;
        if (fabsf(lx) <= b->half.x && fabsf(lz) <= b->half.z && fabsf(p->pos.y - (b->pos.y + b->top)) < 0.08f) return q;
    }
    return -1;
}

/* the act waits for that pick-up, and uses the same hand */
static void wait_for_pickup(EmoteStage *s, StageAct *x, int pick)
{
    x->dep = pick;
    x->wait |= WAIT_DEP;
    x->prop = s->acts[pick].prop;
    x->side = s->acts[pick].side;
}

/* posture targets */
/* Where someone sits astride another (on their lap, or over them lying down): the point their
 * pelvis goes to (y = the top of the body there), which way they face, and where they stand for
 * it. False if the other one isn't sitting, kneeling or lying. */
static bool straddle_geom(const EmoteStage *s, int ai, int bi, StagePostureState *ps, Vector3 *spot, float *yaw)
{
    const StageActor *a = &s->actors[ai], *b = &s->actors[bi];
    if (b->hasGoal) return false;
    float sc = a->ch->measure.s, bs = b->ch->measure.s;
    Vector3 pel = actor_joint(b, BONE_PELVIS), head = actor_joint(b, BONE_HEAD), chest = actor_joint(b, BONE_CHEST);
    Vector3 knees = vmul(vadd(actor_joint(b, BONE_SHIN_L), actor_joint(b, BONE_SHIN_R)), 0.5f);
    Vector3 at, face;
    float top;
    int part = ps->onPart, side = ps->onSide, perch = 0;
    bool lying = b->post.kind == SP_LIE || b->post.kind == SP_CRAWL;
    bool shoulders = (part == EP_SHOULDER || part == EP_NECK || part == EP_HEAD) && !lying;
    bool knee = (part == EP_KNEE || part == EP_LEG || part == EP_FOOT) &&
                (b->post.kind == SP_SIT || b->post.kind == SP_SIT_FLOOR || b->post.kind == SP_KNEEL || b->post.kind == SP_CROUCH ||
                 b->post.kind == SP_SLUMP_WALL);
    if (shoulders) {
        /* up on their shoulders, legs either side of the neck, facing the way they do */
        Vector3 neck = actor_joint(b, BONE_NECK);
        face = fwd_of(b->ch->yaw);
        at = vsub(neck, vmul(face, 0.05f * bs));
        top = neck.y + 0.05f * bs;
        perch = 2;
    } else if (knee) {
        /* on one knee (a thigh, really) like on a seat, sideways across it facing out: the one the text
         * says, the raised one of someone down on one knee, or the one nearer */
        int k = side == ES_LEFT ? 0 : side == ES_RIGHT ? 1 : -1;
        Vector3 kl = actor_joint(b, BONE_SHIN_L), kr = actor_joint(b, BONE_SHIN_R);
        if (k < 0 && b->post.kind == SP_KNEEL) k = kl.y > kr.y ? 0 : 1;
        if (k < 0) k = flat_dist(kl, a->ch->position) < flat_dist(kr, a->ch->position) ? 0 : 1;
        Vector3 hip = actor_joint(b, k == 0 ? BONE_THIGH_L : BONE_THIGH_R), kn = k == 0 ? kl : kr;
        at = Vector3Lerp(hip, kn, 0.65f);
        top = at.y + b->ch->measure.thighR * 0.9f;
        face = rot_y(fwd_of(b->ch->yaw), (k == 0 ? 1.0f : -1.0f) * 65.0f * DEG2RAD);
        perch = 1;
    } else {
        switch (b->post.kind) {
        case SP_LIE: case SP_CRAWL: {
            /* over the hips (or further up: "sits on his chest"), facing up the body */
            float up = part == EP_CHEST || part == EP_BACK || part == EP_SHOULDER || part == EP_NECK ? 0.75f
                     : part == EP_STOMACH || part == EP_WAIST ? 0.4f : 0.0f;
            at = Vector3Lerp(pel, chest, up);
            face = flatv(vsub(head, pel));
            top = at.y + 0.1f * bs;
            /* "sits on his face": knees either side of the head, the hips over the mouth, facing
             * down the body (the legs go back past the head, not over the chest) */
            if (part == EP_FACE || part == EP_MOUTH || part == EP_HEAD) {
                Vector3 f = vlen(face) > 1e-3f ? vnorm(face) : fwd_of(b->ch->yaw);
                at = vadd(head, vmul(f, 0.08f * bs));
                top = head.y + 0.12f * bs;
                face = vmul(f, -1.0f);
                /* (the head of the bed against a wall: facing up the body, then) */
                if (s->world.blocked && s->world.blocked(s->world.user, flatv(vadd(at, vmul(f, 0.42f * sc))), 0.08f)) {
                    at = vsub(head, vmul(f, 0.08f * bs));
                    face = f;
                }
            }
            break;
        }
        case SP_SIT: case SP_SIT_FLOOR: case SP_KNEEL: case SP_KNEEL2: case SP_SLUMP_WALL: case SP_CROUCH: case SP_COWER:
            /* on the lap, facing them: out on the thighs, room between them for hands */
            at = Vector3Lerp(pel, knees, 0.6f);
            face = flatv(vsub(pel, knees));
            top = at.y + b->ch->measure.thighR;
            break;
        default:
            return false;
        }
    }
    if (vlen(face) < 1e-3f) face = fwd_of(b->ch->yaw + PI);
    face = vnorm(face);
    memset(ps, 0, sizeof *ps);
    ps->onPart = part;
    ps->onSide = side;
    ps->perch = perch;
    ps->kind = SP_STRADDLE;
    ps->prop = -1;
    ps->anchor = v3(at.x, top, at.z);
    ps->height = top;
    ps->onActor = bi;
    ps->under = (b->post.prop >= 0 && (b->post.kind == SP_SIT || b->post.kind == SP_LIE || b->post.kind == SP_KNEEL || b->post.kind == SP_KNEEL2))
              ? b->post.height : 0.0f;
    *spot = vsub(flatv(at), vmul(face, (perch == 0 ? 0.28f : perch == 1 ? 0.12f : 0.05f) * sc));
    *yaw = atan2f(face.x, face.z);
    return true;
}

/* Big enough to sit on the edge of (a bed, a bench, a coffin, a fountain's rim, a table) rather
 * than in the middle: the legs go over the side. */
static bool edge_prop(const EmoteStageProp *p) { return fmaxf(p->half.x, p->half.z) > 0.34f; }

/* is someone else on that seat, or on their way to sit on it? */
static bool seat_claimed(const EmoteStage *s, int pi, const StageAct *x)
{
    if (prop_taken(s, pi, x->actor)) return true;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (o != x && o->live && !o->ending && o->actor != x->actor && (o->chans & CH_POSTURE) && o->post.prop == pi &&
            o->post.kind != SP_STAND)
            return true;
    }
    return false;
}

/* The prop someone is sitting, lying or kneeling on, or on their way to (-1). */
static int on_prop(const EmoteStage *s, int bi)
{
    const StageActor *b = &s->actors[bi];
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (o->live && !o->ending && o->actor == bi && (o->chans & CH_POSTURE) && o->post.prop >= 0 && o->post.kind != SP_STAND)
            return o->post.prop;
    }
    if (b->hasGoal) return -1;
    return b->post.kind != SP_STAND ? b->post.prop : -1;
}

/* Is the spot on prop pi clear of the others on it? Someone sitting or kneeling there keeps a
 * shoulder's width; someone lying there only their body (sitting beside their hips is fine). */
static bool on_prop_clear_but(const EmoteStage *s, int ai, int pi, Vector3 at, float sc, int legsOf);
static bool on_prop_clear(const EmoteStage *s, int ai, int pi, Vector3 at, float sc) { return on_prop_clear_but(s, ai, pi, at, sc, -1); }
/* (legsOf: someone whose legs it can be between) */
static bool on_prop_clear_but(const EmoteStage *s, int ai, int pi, Vector3 at, float sc, int legsOf)
{
    static const int body[] = { BONE_PELVIS, BONE_CHEST, BONE_HEAD, BONE_SHIN_L, BONE_SHIN_R };
    for (int i = 0; i < s->actorCount; i++) {
        if (i == ai) continue;
        const StageActor *b = &s->actors[i];
        bool there = b->post.prop == pi && b->post.kind != SP_STAND && !b->hasGoal;
        for (int k = 0; k < EMOTE_STAGE_MAX_ACTS && !there; k++) {
            const StageAct *o = &s->acts[k];
            /* on the way there: where they'll sit */
            if (o->live && !o->ending && o->actor == i && (o->chans & CH_POSTURE) && o->post.prop == pi &&
                o->post.kind != SP_STAND && o->post.kind != SP_LIE && flat_dist(o->post.anchor, at) < 0.46f * sc)
                return false;
        }
        if (!there) continue;
        if (b->post.kind == SP_LIE || b->post.kind == SP_CRAWL) {
            for (int j = 0; j < (int)(sizeof body / sizeof body[0]) - (i == legsOf ? 2 : 0); j++)
                if (flat_dist(actor_joint(b, body[j]), at) < 0.2f * sc) return false;
        } else if (flat_dist(b->post.anchor, at) < 0.46f * sc || flat_dist(actor_joint(b, BONE_PELVIS), at) < 0.46f * sc) {
            return false;
        }
    }
    return true;
}

/* A place on the edge of prop pi to sit: a side with room to stand in front of it, facing out over
 * it toward the others, near `want`, or, beside someone already on it, next to them. seat: where the
 * hips go (y: the seat's height); face: out over the edge. */
static bool edge_seat(const EmoteStage *s, int ai, int pi, Vector3 want, int beside, Vector3 *seat, Vector3 *face)
{
    const StageActor *a = &s->actors[ai];
    const EmoteStageProp *p = &s->props[pi];
    float sc = a->ch->measure.s;
    Vector3 aud = audience(s, ai);
    bool round = (p->flags & EMOTE_PROP_ROUND) != 0;
    bool besideLying = beside >= 0 && (s->actors[beside].post.kind == SP_LIE || s->actors[beside].post.kind == SP_CRAWL);
    if (beside >= 0) want = actor_joint(&s->actors[beside], BONE_PELVIS);
    float h = p->pos.y + (p->seat > 0.0f ? p->seat : p->top);
    float best = 1e9f;
    int nside = round ? 16 : 4;
    for (int sd = 0; sd < nside; sd++) {
        Vector3 nl;
        float len, depth;
        if (round) {
            float ang = (float)sd * 2.0f * PI / (float)nside;
            nl = v3(sinf(ang), 0, cosf(ang));
            len = 0.0f;
            depth = p->half.x;
        } else {
            nl = sd == 0 ? v3(1, 0, 0) : sd == 1 ? v3(-1, 0, 0) : sd == 2 ? v3(0, 0, 1) : v3(0, 0, -1);
            len = sd < 2 ? p->half.z : p->half.x;
            depth = sd < 2 ? p->half.x : p->half.z;
            if (len < 0.26f) continue;   /* the end of a bench: too short to sit on */
        }
        Vector3 along = v3(nl.z, 0, -nl.x);
        float in = depth <= 0.3f ? depth : fminf(depth, (p->top > 0.7f ? 0.12f : 0.16f) * sc);
        float room = fmaxf(len - 0.24f * sc, 0.0f);
        Vector3 n = rot_y(nl, p->yaw);
        for (float u = -room; u <= room + 1e-3f; u += 0.08f) {
            Vector3 st = prop_to_world(p, vadd(vmul(nl, depth - in), vmul(along, u)));
            st.y = h;
            /* the feet go down in front: room to stand there */
            Vector3 spot = vadd(flatv(st), vmul(n, 0.42f * sc));
            if (s->world.blocked && s->world.blocked(s->world.user, spot, 0.22f)) continue;
            bool ok = true;
            for (int i = 0; i < s->propCount && ok; i++) {
                const EmoteStageProp *q = &s->props[i];
                if (i != pi && (q->flags & EMOTE_PROP_SOLID) && q->holder < 0 && q->pos.y < 0.05f && prop_dist(q, spot) < 0.12f) ok = false;
            }
            for (int i = 0; i < s->actorCount && ok; i++) {
                const StageActor *b = &s->actors[i];
                if (i == ai || i == beside || (b->post.prop == pi && b->post.kind != SP_STAND)) continue;
                if (flat_dist(b->hasGoal ? b->goal : b->ch->position, spot) < 0.36f) ok = false;
            }
            if (!ok || !on_prop_clear(s, ai, pi, st, sc)) continue;
            Vector3 toAud = flatv(vsub(aud, st));
            float facing = vlen(toAud) > 0.2f ? Vector3DotProduct(n, vnorm(toAud)) : 0.0f;
            float d = flat_dist(st, want);
            float score = beside >= 0 ? fabsf(d - (besideLying ? 0.0f : 0.5f * sc)) - 0.3f * facing
                                      : d * 0.5f - 0.6f * facing;
            if (score < best) {
                best = score;
                *seat = st;
                *face = n;
            }
        }
    }
    return best < 1e8f;
}

/* Low and big enough to kneel up on (a bed, a bench, a coffin's lid); not a table. */
static bool kneel_prop_ok(const EmoteStageProp *p)
{
    return (p->flags & (EMOTE_PROP_LIE | EMOTE_PROP_SEAT)) && p->top <= 0.7f && p->holder < 0 &&
           (p->half.x >= 0.3f && p->half.z >= 0.3f) && edge_prop(p);
}

/* ...or, to be at the face of someone bent over a table too long to reach across, up on the table */
static bool kneel_up_ok(const EmoteStageProp *p)
{
    return (p->flags & (EMOTE_PROP_LIE | EMOTE_PROP_SEAT)) && p->top <= 0.85f && p->holder < 0 && p->pos.y < 0.05f &&
           (p->half.x >= 0.3f && p->half.z >= 0.3f);
}

static bool head_part_of(int tp)
{
    return tp == EP_HEAD || tp == EP_FACE || tp == EP_MOUTH || tp == EP_CHEEK || tp == EP_HAIR || tp == EP_CHIN || tp == EP_FOREHEAD;
}

/* Someone bent over a table (b, leaning on its top with the hands), their face toward its far side:
 * how far from the face along that way is the first place clear of it to stand. */
static float across_table(const EmoteStage *s, int bi)
{
    const StageActor *b = &s->actors[bi];
    if (b->post.kind != SP_LEAN_HANDS || b->post.prop < 0 || !posed(b)) return 0.0f;
    const EmoteStageProp *p = &s->props[b->post.prop];
    Vector3 head = flatv(actor_joint(b, BONE_HEAD)), f = vmul(b->post.normal, -1.0f);
    if (vlen(flatv(f)) < 0.5f) f = fwd_of(b->ch->yaw);
    f = vnorm(flatv(f));
    for (float r = 0.0f; r <= 2.0f; r += 0.05f)
        if (prop_dist(p, vadd(head, vmul(f, r))) >= 0.17f) return r;
    return 2.0f;
}

/* Kneeling on a prop rather than the floor: "kneels on the bed"; next to (or over) someone lying
 * on one; getting up on the knees where one sits. -1: the floor. by: who to kneel by (-1). */
static int kneel_on(const EmoteStage *s, const StageAct *x, int *by)
{
    const StageActor *a = &s->actors[x->actor];
    const EmoteCmd *c = &x->cmd;
    *by = -1;
    if (x->prop >= 0 && x->tactor < 0 && (c->rel == EREL_NONE || c->rel == EREL_ON) && kneel_prop_ok(&s->props[x->prop]))
        return x->prop;
    if (x->tactor >= 0) {
        const StageActor *b = &s->actors[x->tactor];
        int bp = on_prop(s, x->tactor);
        bool lying = b->post.kind == SP_LIE || b->post.kind == SP_CRAWL;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !lying; i++) {
            const StageAct *o = &s->acts[i];
            lying = o->live && !o->ending && o->actor == x->tactor && (o->chans & CH_POSTURE) && o->post.kind == SP_LIE;
        }
        if (bp >= 0 && lying && kneel_prop_ok(&s->props[bp])) {
            *by = x->tactor;
            return bp;
        }
        /* "kneels on the table in front of his face", him bent over it */
        if (c->rel == EREL_ON && head_part_of(c->target.part) && b->post.kind == SP_LEAN_HANDS && b->post.prop >= 0 && posed(b) &&
            kneel_up_ok(&s->props[b->post.prop])) {
            *by = x->tactor;
            return b->post.prop;
        }
        return -1;
    }
    if (x->prop < 0 && a->post.prop >= 0 && !a->hasGoal && (a->post.kind == SP_SIT || a->post.kind == SP_LIE || a->post.kind == SP_KNEEL2) &&
        kneel_prop_ok(&s->props[a->post.prop]))
        return a->post.prop;
    return -1;
}

/* where on prop pi to kneel (the knees: the root), and facing which way */
static bool kneel_spot(const EmoteStage *s, StageAct *x, int pi, int by, Vector3 *spot, float *yaw)
{
    const StageActor *a = &s->actors[x->actor];
    const EmoteStageProp *p = &s->props[pi];
    float sc = a->ch->measure.s;
    static const int body[] = { BONE_PELVIS, BONE_CHEST, BONE_HEAD, BONE_SHIN_L, BONE_SHIN_R, BONE_FOOT_L, BONE_FOOT_R };
    Vector3 want = a->post.prop == pi ? a->post.anchor : a->ch->position;
    Vector3 look = audience(s, x->actor);
    if (by >= 0) {
        /* beside the part the text says ("kneels beside his head"), else their hips; facing them */
        int tp = x->cmd.target.part, bone = BONE_PELVIS;
        if (tp == EP_HEAD || tp == EP_FACE || tp == EP_MOUTH || tp == EP_CHEEK || tp == EP_HAIR || tp == EP_NECK || tp == EP_EAR ||
            tp == EP_FOREHEAD || tp == EP_CHIN)
            bone = BONE_HEAD;
        else if (tp == EP_CHEST || tp == EP_SHOULDER || tp == EP_ARM)
            bone = BONE_CHEST;
        else if (tp == EP_LEG || tp == EP_KNEE)
            bone = BONE_SHIN_L;
        else if (tp == EP_FOOT)
            bone = BONE_FOOT_L;
        want = actor_joint(&s->actors[by], bone);
        look = want;
        /* "in front of" someone lying there: between their legs, facing their hips */
        if (x->cmd.rel == EREL_FRONT) {
            const StageActor *b = &s->actors[by];
            Vector3 hips = flatv(actor_joint(b, BONE_PELVIS));
            Vector3 feet = flatv(vmul(vadd(actor_joint(b, BONE_FOOT_L), actor_joint(b, BONE_FOOT_R)), 0.5f));
            Vector3 down = vlen(vsub(feet, hips)) > 0.1f ? vnorm(vsub(feet, hips)) : fwd_of(b->ch->yaw);
            want = vadd(hips, vmul(down, (x->cmd.near > 0.0f ? x->cmd.near + 0.2f : 0.6f) * sc));
            look = hips;
        }
    }
    float best = 1e9f;
    float ix = fmaxf(p->half.x - 0.16f * sc, 0.0f), iz = fmaxf(p->half.z - 0.16f * sc, 0.0f);
    for (float lx = -ix; lx <= ix + 1e-3f; lx += 0.08f) {
        for (float lz = -iz; lz <= iz + 1e-3f; lz += 0.08f) {
            if ((p->flags & EMOTE_PROP_ROUND) && lx * lx + lz * lz > ix * ix) continue;
            Vector3 q = prop_to_world(p, v3(lx, 0, lz));
            q.y = 0.0f;
            bool between = by >= 0 && x->cmd.rel == EREL_FRONT;
            bool ok = on_prop_clear_but(s, x->actor, pi, q, sc, between ? by : -1);
            for (int i = 0; i < s->actorCount && ok; i++) {
                if (i == x->actor) continue;
                const StageActor *b = &s->actors[i];
                /* (between their legs: they part, the knees go there) */
                for (int j = 0; j < (int)(sizeof body / sizeof body[0]) && ok; j++)
                    if (!(between && i == by && j >= 3) && flat_dist(actor_joint(b, body[j]), q) < 0.24f * sc) ok = false;
            }
            /* (and the shins and feet, back behind the knees, not through a wall) */
            float qy = flat_dist(look, q) > 0.1f ? yaw_to(q, look) : a->ch->yaw;
            if (s->world.blocked && s->world.blocked(s->world.user, vsub(q, vmul(fwd_of(qy), 0.45f * sc)), 0.1f)) continue;
            if (!ok) continue;
            float d = flat_dist(q, want);
            float score = by >= 0 && !between ? fabsf(d - 0.3f * sc) : d;
            if (score < best) {
                best = score;
                *spot = q;
                *yaw = flat_dist(look, q) > 0.1f ? yaw_to(q, look) : a->ch->yaw;
            }
        }
    }
    return best < 1e8f;
}

static void setup_sit(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    const EmoteCmd *c = &x->cmd;
    float sc = a->ch->measure.s;
    int pi = x->prop;
    /* "sits on the floor, back against the crate": there, facing away from it */
    if (pi >= 0 && x->tactor < 0 && c->rel == EREL_AGAINST) {
        const EmoteStageProp *by = &s->props[pi];
        Vector3 n, e = prop_side(by, a->ch->position, 0.0f, &n);
        n = vnorm(flatv(n));
        Vector3 at = vadd(flatv(e), vmul(n, 0.31f * sc));
        /* (a side of it with room for the legs) */
        for (int k = 0; k < 4 && !(spot_ok(s, x->actor, at, pi) && floor_fits(s, x->actor, at, atan2f(n.x, n.z), SP_SIT_FLOOR)); k++) {
            e = prop_side(by, vadd(by->pos, vmul(rot_y(v3(0, 0, 1), by->yaw + 0.5f * PI * (float)k), 3.0f)), 0.0f, &n);
            n = vnorm(flatv(n));
            at = vadd(flatv(e), vmul(n, 0.31f * sc));
        }
        x->post.kind = SP_SIT_FLOOR;
        x->post.prop = x->prop = -1;
        go_to(s, x, at, atan2f(n.x, n.z), true);
        return;
    }
    /* "sits by the fire": the free seat nearest it, or down on the floor in front of it */
    if (pi >= 0 && x->tactor < 0 && c->rel == EREL_NEXT_TO) {
        const EmoteStageProp *by = &s->props[pi];
        int seat = -1;
        float bd = 1.1f;
        for (int i = 0; i < s->propCount; i++) {
            const EmoteStageProp *p = &s->props[i];
            if (i == pi || !(p->flags & EMOTE_PROP_SEAT) || p->holder >= 0 || p->top > 0.7f || p->pos.y > 0.05f || (prop_taken(s, i, x->actor) && !edge_prop(p))) continue;
            float d = prop_dist(p, by->pos) - 0.5f * (by->half.x + by->half.z);
            if (d < bd) { bd = d; seat = i; }
        }
        if (seat >= 0) x->prop = seat;
        pi = seat;
        if (seat < 0) {   /* (the legs towards it) */
            Vector3 n, e = prop_side(by, a->ch->position, 0.0f, &n);
            Vector3 spot = find_spot(s, x->actor, flatv(e), n, 0.92f * sc, -1);
            x->post.kind = SP_SIT_FLOOR;
            x->post.prop = -1;
            go_to(s, x, spot, yaw_to(spot, by->pos), true);
            return;
        }
    }
    if (x->tactor >= 0 && c->rel == EREL_ON) {
        /* "sits on his lap", "straddles her", "sits on her knee", "climbs onto his shoulders":
         * where exactly is worked out once they've stopped moving */
        x->post.kind = SP_STRADDLE;
        x->post.prop = -1;
        x->post.onActor = x->tactor;
        x->post.onPart = c->target.part;
        x->post.onSide = c->target.side;
        x->wait |= WAIT_SETTLE;
        x->prop = -1;
        /* a knee to sit on: someone standing goes down on one */
        StageActor *b = &s->actors[x->tactor];
        if ((c->target.part == EP_KNEE || c->target.part == EP_LEG) && upright(b) && !b->hasGoal) {
            EmoteCmd k = plain_cmd(b->cast, EA_KNEEL, EM_HOLD);
            k.implied = true;
            k.eff = EP_KNEE;
            k.effSide = c->target.side == ES_LEFT ? ES_LEFT : ES_RIGHT;
            start_cmd(s, &k);
        }
        return;
    }
    /* "tugs her down onto the stool next to him", the stool over by the far wall: it's dragged
     * over beside him first (beside is where the text has it), to sit facing the way he does */
    int dragBy = -1;
    if (pi >= 0 && !edge_prop(&s->props[pi]) && prop_movable(s, pi) && !s->props[pi].sliding) {
        int by = -1;
        for (int i = 0; i < s->script.count && by < 0; i++) {
            const EmoteCmd *k = &s->script.cmds[i];
            if (k->group == c->group && k->action == EA_PULL && k->target.kind == ER_ACTOR && k->target.id == a->cast &&
                k->obj.kind == ER_PROP && k->obj.id == s->props[pi].castProp)
                by = stage_of(s, k->actor);
        }
        EmoteStageProp *p = &s->props[pi];
        if (by >= 0 && by != x->actor && !s->actors[by].hasGoal && prop_dist(p, s->actors[by].ch->position) > 1.0f) {
            const StageActor *b = &s->actors[by];
            /* (by his hips, far enough out that the knees clear his) */
            Vector3 f = fwd_of(b->ch->yaw), r = v3(f.z, 0, -f.x), base = flatv(actor_joint(b, BONE_PELVIS));
            float sc = b->ch->measure.s;
            for (int k = 0; k < 6; k++) {
                Vector3 to = vadd(vadd(base, vmul(r, (k & 1 ? -1.0f : 1.0f) * (k < 4 ? 0.62f : 0.8f) * sc)), vmul(f, (k < 2 ? 0.0f : 0.2f) * sc));
                to.y = p->pos.y;
                if (!prop_fits_at(s, pi, to)) continue;
                bool clear = true;
                for (int i = 0; i < s->actorCount && clear; i++)
                    if (i != x->actor && !s->actors[i].gone && flat_dist(s->actors[i].ch->position, to) < 0.35f) clear = false;
                if (!clear) continue;
                p->sliding = true;
                p->slideFrom = p->pos;
                p->slideTo = to;
                p->slideT = 0.0f;
                p->slideBy = -1;
                p->pos = to;   /* (where it's sat on: it slides over there as they come) */
                dragBy = by;
                break;
            }
        }
    }
    /* a stool that was pushed out of someone's way: drawn up again to where it stood (at the table)
     * as they sit down on it, or if there's no room for it there now, another one that's in its place */
    if (pi >= 0 && !edge_prop(&s->props[pi]) && flat_dist(s->props[pi].pos, s->props[pi].homePos) > 0.3f &&
        prop_movable(s, pi) && flat_dist(s->props[pi].pos, a->ch->position) > 0.3f) {
        EmoteStageProp *p = &s->props[pi];
        if (prop_fits_at(s, pi, p->homePos)) {
            p->sliding = true;
            p->slideFrom = p->pos;
            p->slideTo = p->homePos;
            p->slideT = 0.0f;
            p->slideBy = x->actor;
        } else
            for (int i = 0; i < s->propCount; i++) {
                const EmoteStageProp *q = &s->props[i];
                if (i != pi && q->castProp == p->castProp && q->holder < 0 && !seat_claimed(s, i, x) && flat_dist(q->pos, q->homePos) < 0.3f) {
                    pi = x->prop = i;
                    break;
                }
            }
    }
    /* "takes a stool" with someone already on the nearer stool, or on their way to it:
     * the free one, if there's one */
    if (pi >= 0 && !edge_prop(&s->props[pi]) && seat_claimed(s, pi, x)) {
        int other = -1;
        float bd = 1e9f;
        for (int i = 0; i < s->propCount; i++) {
            const EmoteStageProp *p = &s->props[i];
            if (i == pi || p->castProp != s->props[pi].castProp || p->holder >= 0 || seat_claimed(s, i, x)) continue;
            float d = flat_dist(p->pos, a->ch->position);
            if (d < bd) { bd = d; other = i; }
        }
        if (other >= 0) pi = x->prop = other;
        else if (prop_taken(s, pi, x->actor)) pi = x->prop = -1;   /* (every one taken: another seat, or the floor) */
    }
    /* "sits next to her on the bed": the bed */
    if (pi < 0 && c->obj.kind == ER_PROP) pi = find_prop(s, c->obj.id, x->actor, false);
    if (pi >= 0) {
        const EmoteStageProp *p = &s->props[pi];
        if (!(p->flags & (EMOTE_PROP_SEAT | EMOTE_PROP_SURFACE)) || p->top > 0.95f || p->holder >= 0) pi = -1;
    }
    bool floor = c->target.kind == ER_SURFACE && c->target.id == EMS_FLOOR;
    /* "unwraps himself from the blanket just enough to sit up": up from the floor, still on it;
     * and "settles cross-legged by the fire", with no fire here: down where they are */
    if (pi < 0 && x->tactor < 0 && !floor && c->obj.kind == ER_NONE &&
        ((c->target.kind == ER_NONE && a->post.prop < 0 && (a->post.kind == SP_LIE || a->post.kind == SP_SIT_FLOOR || a->post.kind == SP_CRAWL)) ||
         (c->target.kind == ER_PROP && c->rel == EREL_NEXT_TO)))
        floor = true;
    int beside = -1;
    if (pi < 0 && !floor && x->tactor < 0) {
        pi = nearest_prop_with(s, x->actor, EMOTE_PROP_SEAT, 1.6f, true);
        if (pi >= 0 && prop_taken(s, pi, x->actor) && !edge_prop(&s->props[pi])) pi = -1;
    }
    if (x->tactor >= 0 && !floor) {
        /* next to someone sitting or lying on something (a bed, a bench): on it, beside them */
        int bp = on_prop(s, x->tactor);
        if (bp >= 0 && (pi < 0 || pi == bp) && (s->props[bp].flags & EMOTE_PROP_SEAT) && edge_prop(&s->props[bp]) &&
            s->props[bp].top <= 0.95f && s->props[bp].holder < 0) {
            pi = bp;
            beside = x->tactor;
        }
    }
    /* (beside someone sitting or lying on the floor: on the floor too) */
    const StageActor *tb = x->tactor >= 0 ? &s->actors[x->tactor] : NULL;
    bool tbFloor = tb && tb->post.prop < 0 && (tb->post.kind == SP_SIT_FLOOR || tb->post.kind == SP_LIE || tb->post.kind == SP_KNEEL ||
                                              tb->post.kind == SP_KNEEL2 || tb->post.kind == SP_SLUMP_WALL);
    if (pi < 0 && x->tactor >= 0 && !tbFloor) {
        /* "sits beside him": a seat near them, or the floor next to them */
        const StageActor *b = &s->actors[x->tactor];
        float bd = 1.4f;
        for (int i = 0; i < s->propCount; i++) {
            const EmoteStageProp *p = &s->props[i];
            if (!(p->flags & EMOTE_PROP_SEAT) || p->holder >= 0 || (prop_taken(s, i, x->actor) && !edge_prop(p))) continue;
            float d = prop_dist(p, b->ch->position);
            if (d < bd) { bd = d; pi = i; }
        }
    }
    Vector3 seat, face;
    if (pi >= 0 && edge_prop(&s->props[pi])) {
        /* on its edge, the legs over the side (no room left on it: the floor) */
        Vector3 want = x->tactor >= 0 ? s->actors[x->tactor].ch->position : a->ch->position;
        if (!edge_seat(s, x->actor, pi, want, beside, &seat, &face)) pi = -1;
    }
    if (pi < 0 && x->tactor >= 0 && !floor) {
        /* no seat by them (or no room left on theirs): the floor next to them */
        const StageActor *b = &s->actors[x->tactor];
        bool facing = c->rel == EREL_FRONT;   /* ("across from her": in front of her, the feet clear of hers) */
        Vector3 spot = facing ? find_spot(s, x->actor, b->ch->position, fwd_of(b->ch->yaw), 1.4f * sc, -1)
                              : find_spot(s, x->actor, b->ch->position, left_of(b->ch->yaw), 0.7f * sc, -1);
        x->post.kind = SP_SIT_FLOOR;
        x->post.prop = -1;
        go_to(s, x, spot, facing ? yaw_to(spot, b->ch->position) : b->ch->yaw, true);
        return;
    }
    if (pi < 0) {
        x->post.kind = SP_SIT_FLOOR;
        x->post.prop = -1;
        return;
    }
    const EmoteStageProp *p = &s->props[pi];
    x->prop = pi;
    if (!edge_prop(p)) {
        /* a stool, a crate, a barrel: in the middle, facing the others */
        Vector3 aud = audience(s, x->actor);
        face = vnorm(flatv(vsub(aud, p->pos)));
        if (vlen(flatv(vsub(aud, p->pos))) < 0.3f) face = fwd_of(a->ch->yaw);
        if (dragBy >= 0) face = fwd_of(s->actors[dragBy].ch->yaw);
        seat = p->pos;
        /* "perches on the box next to him": the legs go where nobody stands (turned from them a
         * little, not into their knees) */
        for (int k = 0; k < 5; k++) {
            static const float TURN[] = { 0.0f, 0.9f, -0.9f, 1.57f, -1.57f };
            Vector3 f = rot_y(face, TURN[k]), knees = vadd(flatv(p->pos), vmul(f, 0.45f * sc));
            bool clear = true;
            for (int i = 0; i < s->actorCount && clear; i++) {
                const StageActor *o = &s->actors[i];
                if (i == x->actor || o->gone) continue;
                if (flat_dist(o->hasGoal ? o->goal : o->ch->position, knees) < 0.38f * sc) clear = false;
            }
            if (clear) {
                face = f;
                break;
            }
        }
        /* (and a hand resting on a box or a stool comes off it when someone sits there) */
        if (p->half.x < 0.35f && p->half.z < 0.35f)
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
                StageAct *o = &s->acts[i];
                if (!o->live || o->ending || o->actor == x->actor || o->tactor >= 0 || o->prop != pi) continue;
                EmoteAction oa = o->cmd.action;
                if (oa == EA_PLACE || oa == EA_PAT || oa == EA_TOUCH || oa == EA_STROKE || oa == EA_LEAN) act_end(s, o, 0.4f);
            }
    }
    seat.y = p->pos.y + (p->seat > 0.0f ? p->seat : p->top);
    /* perched up high (a table, a barrel, a crate): the hands grip the front edge beside the hips,
     * so sit far enough from the corners for both to be on it */
    x->post.hands = false;
    bool perch = seat.y - p->pos.y >= 0.58f * sc && !(p->half.x > p->half.z * 1.8f);
    if (perch && !(p->flags & EMOTE_PROP_ROUND)) {
        Vector3 l = prop_to_local(p, seat), fl = rot_y(face, -p->yaw);
        float room = 0.3f * sc;
        if (fabsf(fl.x) > 0.7f) l.z = clampf(l.z, -fmaxf(p->half.z - room, 0.0f), fmaxf(p->half.z - room, 0.0f));
        else l.x = clampf(l.x, -fmaxf(p->half.x - room, 0.0f), fmaxf(p->half.x - room, 0.0f));
        float y = seat.y;
        seat = prop_to_world(p, l);
        seat.y = y;
    }
    float back = 0.42f * sc;
    Vector3 spot = vadd(flatv(seat), vmul(face, back));
    if (perch) {
        Vector3 fn, e = prop_side(p, vadd(seat, vmul(face, 3.0f)), seat.y, &fn);
        Vector3 left = v3(face.z, 0, -face.x);
        x->post.hands = true;
        for (int side = 0; side < 2; side++)
            x->post.handAt[side] = prop_top(p, vadd(e, vadd(vmul(left, rig_sg(side) * 0.24f * sc), vmul(face, -0.05f * sc))), 0.03f * sc);
    }
    x->post.kind = SP_SIT;
    x->post.prop = pi;
    x->post.anchor = seat;
    x->post.height = seat.y;
    go_to(s, x, spot, atan2f(face.x, face.z), true);
}

static void setup_lie(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    float sc = a->ch->measure.s;
    int pi = x->prop;
    if (pi >= 0 && !(s->props[pi].flags & EMOTE_PROP_LIE)) pi = -1;
    /* already sitting or kneeling on a bed: lying down is on it */
    if (pi < 0 && x->cmd.target.kind == ER_NONE && a->post.prop >= 0 && a->post.kind != SP_STAND && !a->hasGoal &&
        (s->props[a->post.prop].flags & EMOTE_PROP_LIE) && s->props[a->post.prop].holder < 0)
        pi = a->post.prop;
    if (pi < 0 && x->cmd.target.kind == ER_NONE) {
        pi = nearest_prop_with(s, x->actor, EMOTE_PROP_LIE, 1.2f, true);
        if (pi >= 0 && prop_taken(s, pi, x->actor)) pi = -1;
    }
    x->post.kind = SP_LIE;
    x->post.prop = -1;
    if (pi < 0) {
        /* on the floor: lie back where you stand */
        x->post.anchor = vadd(a->ch->position, vmul(fwd_of(a->ch->yaw), -0.05f));
        x->post.height = 0.0f;
        return;
    }
    const EmoteStageProp *p = &s->props[pi];
    x->prop = pi;
    x->post.prop = pi;
    Vector3 aud = audience(s, x->actor);
    /* sit on a long side first (the one toward the others, if there's room to stand there), then
     * lie back along it */
    bool alongX = p->half.x >= p->half.z;
    Vector3 pf = rot_y(alongX ? v3(0, 0, 1) : v3(1, 0, 0), p->yaw), pl = rot_y(alongX ? v3(1, 0, 0) : v3(0, 0, 1), p->yaw);
    float wide = alongX ? p->half.z : p->half.x, len = alongX ? p->half.x : p->half.z;
    Vector3 face = Vector3DotProduct(vsub(aud, p->pos), pf) >= 0 ? pf : vmul(pf, -1.0f);
    for (int k = 0; k < 2; k++) {
        Vector3 sp = vadd(flatv(p->pos), vmul(face, wide + 0.3f * sc));
        if (!(s->world.blocked && s->world.blocked(s->world.user, sp, 0.18f))) break;
        face = vmul(face, -1.0f);
    }
    float top = p->pos.y + p->top;
    Vector3 seat = vadd(p->pos, vmul(face, fmaxf(wide - 0.08f, 0.0f)));
    seat.y = top;
    Vector3 spot = vadd(flatv(seat), vmul(face, 0.42f * sc));
    x->post.anchor = seat;
    x->post.height = top;
    /* lying along it: turn the body a quarter, the pelvis onto the middle, the head toward the end
     * against a wall (a bed's head), or else the end further from the others */
    float yaw = atan2f(face.x, face.z);
    Vector3 mid = rot_y(vsub(flatv(p->pos), spot), -yaw);
    x->post.lieShift = v3(mid.x, 0, mid.z);
    Vector3 e0 = vadd(flatv(p->pos), vmul(pl, len + 0.15f)), e1 = vadd(flatv(p->pos), vmul(pl, -len - 0.15f));
    bool w0 = s->world.blocked && s->world.blocked(s->world.user, e0, 0.1f);
    bool w1 = s->world.blocked && s->world.blocked(s->world.user, e1, 0.1f);
    Vector3 headEnd = w0 != w1 ? (w0 ? pl : vmul(pl, -1.0f))
                    : flat_dist(e0, aud) > flat_dist(e1, aud) ? pl : vmul(pl, -1.0f);
    if (w0 == w1 && fabsf(flat_dist(e0, aud) - flat_dist(e1, aud)) < 0.3f) headEnd = x->seed < 0.5f ? pl : vmul(pl, -1.0f);
    /* lieYaw +90 puts the head toward the body's right (-left) */
    x->post.lieYaw = (Vector3DotProduct(headEnd, left_of(yaw)) < 0.0f ? 1.0f : -1.0f) * PI * 0.5f;
    /* the hips a little toward the head end, so the feet stay on it */
    Vector3 up = rot_y(vmul(headEnd, fminf(0.12f * sc, fmaxf(len - 0.8f * sc, 0.0f))), -yaw);
    x->post.lieShift = vadd(x->post.lieShift, up);
    /* someone lying there already: beside them, on the side they got on from, not on top */
    for (int i = 0; i < s->actorCount; i++) {
        const StageActor *b = &s->actors[i];
        if (i == x->actor || b->post.kind != SP_LIE || b->post.prop != pi) continue;
        x->post.lieShift.z += fmaxf(fminf(wide - 0.14f * sc, 0.4f * sc), 0.0f);
        break;
    }
    go_to(s, x, spot, yaw, true);
}

/* Room to lean on the edge of prop pi at spot: no wall there, no other furniture, and nobody
 * already leaning, bending over it or standing that close. */
static bool lean_room(const EmoteStage *s, int ai, Vector3 spot, int pi)
{
    if (!spot_ok(s, ai, spot, pi)) return false;
    for (int i = 0; i < s->actorCount; i++) {
        const StageActor *b = &s->actors[i];
        if (i != ai && flat_dist(b->hasGoal ? b->goal : b->ch->position, spot) < 0.52f) return false;
    }
    return true;
}

/* Where on the edge of prop pi to lean the backside: the nearest place, or when that's taken (by
 * someone bent over the table there) or in the wall (a bench along it), the nearest one that isn't. */
static Vector3 lean_edge(const EmoteStage *s, int ai, int pi, float off, Vector3 *n)
{
    const StageActor *a = &s->actors[ai];
    const EmoteStageProp *p = &s->props[pi];
    float top = p->pos.y + p->top;
    Vector3 pt = prop_side(p, a->ch->position, top, n), at = pt;
    if (lean_room(s, ai, vadd(flatv(pt), vmul(*n, off)), pi)) return pt;
    float best = 1e9f;
    for (int k = 0; k < 4; k++) {
        bool alongX = k >= 2;   /* (the sides facing z run along x) */
        float len = (p->flags & EMOTE_PROP_ROUND) ? 0.0f : fmaxf((alongX ? p->half.x : p->half.z) - 0.15f, 0.0f), sg = k & 1 ? -1.0f : 1.0f;
        for (int j = -2; j <= 2; j++) {
            if (len < 0.05f && j) continue;
            float along = len * 0.5f * (float)j;
            Vector3 l = alongX ? v3(along, 0, sg * (p->half.z + 0.1f)) : v3(sg * (p->half.x + 0.1f), 0, along), n2;
            Vector3 e = prop_side(p, prop_to_world(p, l), top, &n2), spot = vadd(flatv(e), vmul(n2, off));
            float d = flat_dist(spot, a->ch->position);
            if (d >= best || !lean_room(s, ai, spot, pi)) continue;
            best = d;
            at = e;
            *n = n2;
        }
    }
    return at;
}

/* A place along the side of a table (e, anywhere along it; mid, its middle; half, how far either way) that no
 * one else is at: e moved there, the nearest one. False when there's none. */
static bool room_at_edge(const EmoteStage *s, int ai, Vector3 *e, Vector3 mid, Vector3 n, float half, float back)
{
    Vector3 along = v3(n.z, 0, -n.x);
    float at = Vector3DotProduct(flatv(vsub(*e, mid)), along);
    for (int k = 0; k < 25; k++) {
        float o = at + (float)((k + 1) / 2) * 0.08f * (k % 2 ? 1.0f : -1.0f);
        if (k > 0 && fabsf(o) > half) continue;
        Vector3 q = vadd(*e, vmul(along, o - at)), stand = vadd(flatv(q), vmul(n, back));
        bool clear = true;
        for (int i = 0; i < s->actorCount && clear; i++) {
            const StageActor *b = &s->actors[i];
            clear = i == ai || flat_dist(b->hasGoal ? b->goal : b->ch->position, stand) >= 0.46f;
        }
        if (clear) { *e = q; return true; }
    }
    return false;
}

static void setup_lean(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    const EmoteCmd *c = &x->cmd;
    float sc = a->ch->measure.s;
    Vector3 chest = actor_joint(a, BONE_CHEST);
    Vector3 pt, n;
    bool door;
    /* ("sags against the wall", their back on it already: where they are) */
    if (x->prop < 0 && on_wall(a) && posed(a) && !a->hasGoal && c->obj.kind == ER_NONE && !s->wallHint) {
        x->post = a->post;
        if (c->action == EA_SLUMP) x->post.kind = SP_SLUMP_WALL;
        return;
    }
    if (x->prop >= 0) {
        const EmoteStageProp *p = &s->props[x->prop];
        float top = p->pos.y + p->top;
        if (p->top >= 1.2f) {
            /* back against a pillar */
            pt = prop_side(p, a->ch->position, chest.y, &n);
            x->post.kind = SP_LEAN_BACK;
        } else if ((p->top >= 0.65f || c->rel == EREL_AGAINST) && c->eff != EP_HAND && c->rel != EREL_FRONT) {
            /* backside against a table or barrel ("leans against the crate": a low one too) */
            pt = lean_edge(s, x->actor, x->prop, 0.2f * sc, &n);
            pt.y = top;
            x->post.kind = SP_LEAN_EDGE;
            x->post.height = top;
            Vector3 spot = vadd(flatv(pt), vmul(n, 0.2f * sc));
            x->post.anchor = pt;
            x->post.normal = n;
            x->post.prop = x->prop;
            go_to(s, x, spot, atan2f(n.x, n.z), true);
            return;
        } else {
            /* hands on a low top ("bends over the table": further over it, from closer), from a
             * side with room behind to stand (and for whoever comes up behind) */
            pt = prop_side(p, a->ch->position, top, &n);
            float bestD = 1e9f;
            Vector3 bestN = n;
            for (int k = 0; k < 4; k++) {
                Vector3 dir = rot_y(v3(k == 0 ? 1.0f : k == 1 ? -1.0f : 0.0f, 0, k == 2 ? 1.0f : k == 3 ? -1.0f : 0.0f), p->yaw);
                Vector3 n2, e = prop_side(p, vadd(p->pos, vmul(dir, 4.0f)), top, &n2);
                e = prop_side(p, vadd(e, vmul(n2, 0.1f)), top, &n2);
                /* (bending right over it: as far along that side as is nearest them, off the corners) */
                bool over = c->rel == EREL_FRONT && act_I(x) > 1.2f && !(p->flags & EMOTE_PROP_ROUND);
                if (over) {
                    Vector3 along = v3(n2.z, 0, -n2.x);
                    float half = fmaxf((k < 2 ? p->half.z : p->half.x) - 0.3f * sc, 0.0f);
                    e = vadd(e, vmul(along, clampf(Vector3DotProduct(flatv(vsub(a->ch->position, e)), along), -half, half)));
                }
                Vector3 mid = vsub(e, vmul(v3(n2.z, 0, -n2.x), Vector3DotProduct(flatv(vsub(e, p->pos)), v3(n2.z, 0, -n2.x))));
                float room = fmaxf((k < 2 ? p->half.z : p->half.x) - (over ? 0.3f : 0.15f) * sc, 0.0f);
                bool nearest = Vector3DotProduct(n2, n) > 0.9f && !over;
                if (nearest) e = prop_side(p, a->ch->position, top, NULL);
                bool taken = !room_at_edge(s, x->actor, &e, mid, n2, room, (over ? 0.28f : 0.4f) * sc);
                Vector3 back = vadd(flatv(e), vmul(n2, 0.95f * sc));
                if (s->world.blocked && s->world.blocked(s->world.user, back, 0.2f)) continue;
                bool clear = true;
                for (int i = 0; i < s->propCount && clear; i++) {
                    const EmoteStageProp *q = &s->props[i];
                    if (i != x->prop && (q->flags & EMOTE_PROP_SOLID) && q->holder < 0 && q->pos.y < 0.05f && prop_dist(q, back) < 0.15f) clear = false;
                }
                if (!clear) continue;
                Vector3 near = prop_side(p, vadd(a->ch->position, vmul(n2, 0.0f)), top, NULL);
                float d = Vector3DotProduct(n2, n) > 0.9f ? flat_dist(near, a->ch->position) : flat_dist(e, a->ch->position) + 0.3f;
                /* (bending right over it: from a long side, across the narrow way, not from an end) */
                if (c->rel == EREL_FRONT && act_I(x) > 1.2f && (k < 2 ? p->half.z : p->half.x) < (k < 2 ? p->half.x : p->half.z) - 0.05f)
                    d += 0.7f;
                if (taken) d += 2.0f;   /* (someone's there, and there's no room beside them) */
                if (d < bestD) {
                    bestD = d;
                    pt = e;
                    if (!nearest) bestN = n2;
                }
            }
            n = bestN;
            pt.y = top;
            x->post.kind = SP_LEAN_HANDS;
            x->post.height = top;
            x->post.slouch = (c->rel == EREL_FRONT && act_I(x) > 1.2f) ? 1.0f : 0.0f;
            /* the hands: shoulder width apart (wider when bending right over), in from the edge,
             * and on the top whatever its size or shape (a barrel's lid is smaller than shoulders) */
            Vector3 left = v3(-n.z, 0, n.x);   /* facing -n */
            float spread = (0.19f + 0.06f * x->post.slouch) * sc, in = (0.05f + 0.12f * x->post.slouch) * sc;
            x->post.hands = true;
            for (int side = 0; side < 2; side++)
                x->post.handAt[side] = prop_top(p, vadd(pt, vadd(vmul(left, rig_sg(side) * spread), vmul(n, -in))), 0.06f * sc);
            /* near a corner one hand is pulled in onto the top: stand between them, not off to one side */
            Vector3 mid = vmul(vadd(x->post.handAt[0], x->post.handAt[1]), 0.5f);
            pt = vadd(pt, vmul(left, Vector3DotProduct(vsub(mid, pt), left)));
            Vector3 spot = vadd(flatv(pt), vmul(n, (0.4f - 0.12f * x->post.slouch) * sc));
            /* (a stool at the table there is pushed aside) */
            if (!spot_ok(s, x->actor, spot, x->prop) && make_way(s, x->actor, -1, spot, n, x->prop, false))
                make_way(s, x->actor, -1, spot, n, x->prop, true);
            x->post.anchor = pt;
            x->post.normal = n;
            x->post.prop = x->prop;
            go_to(s, x, spot, atan2f(-n.x, -n.z), true);
            return;
        }
    } else if (s->wallHint) {
        /* pushed against it */
        pt = s->wallHintPt;
        n = s->wallHintN;
        s->wallHint = false;
        x->post.kind = SP_LEAN_BACK;
    } else if (wall_by(s, x, chest, &pt, &n) || wall_near(s, chest, 5.0f, &pt, &n, &door)) {
        x->post.kind = SP_LEAN_BACK;
    } else {
        x->live = false;
        return;
    }
    if (x->cmd.action == EA_SLUMP) x->post.kind = SP_SLUMP_WALL;
    float d = x->post.kind == SP_SLUMP_WALL ? a->ch->measure.buttDepth + 0.06f * sc : a->ch->measure.buttDepth + 0.1f * sc;
    Vector3 spot = vadd(flatv(pt), vmul(n, d));
    if (x->prop < 0) {
        /* a bench or a crate against the wall there: further along the wall */
        Vector3 along = v3(n.z, 0, -n.x);
        for (int k = 0; k < 17; k++) {
            float o = (float)((k + 1) / 2) * 0.25f * (k % 2 ? 1.0f : -1.0f);
            Vector3 q = vadd(pt, vmul(along, o)), sp = vadd(flatv(q), vmul(n, d)), q2, n2;
            bool dd;
            if (k > 0 && (!wall_near(s, sp, d + 0.3f, &q2, &n2, &dd) || Vector3DotProduct(n2, n) < 0.9f || flat_dist(q2, q) > 0.05f)) continue;
            bool clear = true;
            for (int i = 0; i < s->propCount && clear; i++) {
                const EmoteStageProp *p = &s->props[i];
                if ((p->flags & EMOTE_PROP_SOLID) && p->holder < 0 && p->pos.y < 0.05f && prop_dist(p, sp) < 0.2f * sc) clear = false;
            }
            for (int i = 0; i < s->actorCount && clear; i++)
                if (i != x->actor && flat_dist(s->actors[i].hasGoal ? s->actors[i].goal : s->actors[i].ch->position, sp) < 0.42f) clear = false;
            if (clear) {
                pt = q;
                spot = sp;
                break;
            }
        }
    }
    x->post.anchor = pt;
    x->post.normal = n;
    x->post.prop = x->prop;
    go_to(s, x, spot, atan2f(n.x, n.z), true);
}

/* A spot `radius` from the person tactor, toward dir if it's free. Closer than people otherwise
 * keep to each other ("chest nearly flush with yours") is fine for the one they're going to;
 * anyone else in the way, or a wall, and it's the nearest free spot at the usual distance. */
static Vector3 near_spot_at(const EmoteStage *s, int ai, int tactor, Vector3 center, Vector3 dir, float radius, int ignoreProp);
static Vector3 near_spot(const EmoteStage *s, int ai, int tactor, Vector3 center, Vector3 dir, float radius, int ignoreProp)
{
    Vector3 p = near_spot_at(s, ai, tactor, center, dir, radius, ignoreProp);
    /* (not pressed up behind someone else who's right there with them: round to their side) */
    if (tactor < 0 || !crowds(s, ai, tactor, p, center)) return p;
    static const float tries[] = { 25, -25, 50, -50, 80, -80, 115, -115, 150, -150, 180 };
    float sc = s->actors[ai].ch->measure.s;
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < (int)(sizeof tries / sizeof tries[0]); k++) {
            Vector3 q = vadd(flatv(center), vmul(rot_y(vnorm(flatv(dir)), tries[k] * DEG2RAD), fmaxf(radius, 0.42f) + 0.08f * (float)r * sc));
            if (spot_ok(s, ai, q, ignoreProp) && !crowds(s, ai, tactor, q, center)) return q;
        }
    return p;
}

static Vector3 near_spot_at(const EmoteStage *s, int ai, int tactor, Vector3 center, Vector3 dir, float radius, int ignoreProp)
{
    if (radius >= 0.42f) return find_spot(s, ai, center, dir, radius, ignoreProp);
    Vector3 p = vadd(flatv(center), vmul(vnorm(flatv(dir)), radius));
    bool ok = !(s->world.blocked && s->world.blocked(s->world.user, p, 0.22f));
    for (int i = 0; i < s->propCount && ok; i++) {
        const EmoteStageProp *q = &s->props[i];
        if (i != ignoreProp && (q->flags & EMOTE_PROP_SOLID) && q->holder < 0 && prop_dist(q, p) < 0.17f) ok = false;
    }
    for (int i = 0; i < s->actorCount && ok; i++) {
        if (i == ai || i == tactor) continue;
        const StageActor *b = &s->actors[i];
        if (flat_dist(b->hasGoal ? b->goal : b->ch->position, p) < 0.42f) ok = false;
    }
    return ok ? p : find_spot(s, ai, center, dir, 0.45f, ignoreProp);
}

/* How far actor ai can go from where they stand along dir, up to `want`: short of the furniture,
 * the walls and whoever's there. */
static float clear_way(const EmoteStage *s, int ai, Vector3 dir, float want)
{
    Vector3 me = flatv(s->actors[ai].ch->position);
    float got = 0.0f;
    for (float d = 0.1f; d <= want + 0.001f; d += 0.05f) {
        Vector3 p = vadd(me, vmul(dir, d));
        /* (already up against something: away from it is fine) */
        if (!spot_ok(s, ai, p, -1) && (spot_ok(s, ai, me, -1) || d > 0.35f)) break;
        got = d;
    }
    return got;
}

/* A step or more along dir: that way, or the nearest way to it with room, turning up to `most`
 * degrees off it either side. */
static Vector3 step_spot(const EmoteStage *s, int ai, Vector3 dir, float want, float most)
{
    Vector3 best = dir;
    float bestGo = -1.0f;
    for (float off = 0.0f; off <= most + 0.1f; off += 20.0f)
        for (int side = 0; side < (off > 0.0f ? 2 : 1); side++) {
            Vector3 d = rot_y(dir, (side ? -off : off) * DEG2RAD);
            float go = clear_way(s, ai, d, want);
            if (go > bestGo + 0.1f) { bestGo = go; best = d; }
        }
    return vadd(flatv(s->actors[ai].ch->position), vmul(best, fmaxf(bestGo, 0.0f)));
}

/* how far it is from p to the wall (or whatever the level has there) along dir, up to `most` */
static float to_wall(const EmoteStage *s, Vector3 p, Vector3 dir, float most)
{
    for (float d = 0.0f; d < most; d += 0.2f) {
        Vector3 q = vadd(p, vmul(dir, d)), pt, n;
        bool door = false;
        if (s->world.wall && s->world.wall(s->world.user, q, 0.3f, &pt, &n, &door) && Vector3DotProduct(n, dir) < -0.5f) return d;
    }
    return most;
}

/* The middle of the room p is in: halfway between the walls, each way (twice over, for a room that
 * isn't square with where they stand). With no walls about, the middle of what's there. */
static Vector3 room_middle(const EmoteStage *s, Vector3 p)
{
    const float most = 9.0f;
    Vector3 mid = flatv(p);
    int walls = 0;
    for (int k = 0; k < 4; k++) {
        Vector3 dir = k % 2 ? v3(0, 0, 1) : v3(1, 0, 0);
        float a = to_wall(s, mid, dir, most), b = to_wall(s, mid, vmul(dir, -1.0f), most);
        if (a >= most || b >= most) continue;
        mid = vadd(mid, vmul(dir, (a - b) * 0.5f));
        walls++;
    }
    if (walls > 0) return mid;
    Vector3 sum = v3(0, 0, 0);
    int n = 0;
    for (int i = 0; i < s->propCount; i++)
        if (s->props[i].holder < 0) sum = vadd(sum, flatv(s->props[i].pos)), n++;
    for (int i = 0; i < s->actorCount; i++)
        if (!s->actors[i].gone) sum = vadd(sum, flatv(s->actors[i].ch->position)), n++;
    return n > 0 ? vmul(sum, 1.0f / (float)n) : mid;
}

/* where a move ends up, and which way the actor faces there */
static bool move_spot(EmoteStage *s, StageAct *x, Vector3 *spot, float *yaw, bool *keepFacing)
{
    StageActor *a = &s->actors[x->actor];
    const EmoteCmd *c = &x->cmd;
    float sc = a->ch->measure.s;
    Vector3 me = a->ch->position;
    Vector3 f = fwd_of(a->ch->yaw);
    *keepFacing = false;
    EmoteRel rel = c->rel;
    if (c->action == EA_APPROACH) rel = EREL_TO;
    if (c->action == EA_RETREAT) rel = EREL_AWAY;
    /* "comes to stand behind you, his breath warm on your neck": closer, and still behind */
    if (c->action == EA_APPROACH && x->tactor >= 0 && a->behind == x->tactor + 1) rel = EREL_BEHIND;
    if (c->target.kind == ER_DIR) {
        float step = 0.6f * act_I(x);
        switch ((EmoteDir)c->target.id) {
        case ED_FORWARD: case ED_CLOSER: {
            int who = s->focus >= 0 && s->focus != x->actor ? s->focus : -1;
            if (c->target.id == ED_CLOSER && who >= 0) {
                Vector3 bp = s->actors[who].ch->position;
                float d = flat_dist(bp, me);
                Vector3 dir = vnorm(flatv(vsub(bp, me)));
                *spot = vadd(me, vmul(dir, fmaxf(0.0f, fminf(step, d - 0.75f * sc))));
                *yaw = yaw_to(me, bp);
            } else {
                *spot = vadd(me, vmul(f, step));
                *yaw = a->ch->yaw;
            }
            return true;
        }
        case ED_BACK: case ED_AWAY: *spot = step_spot(s, x->actor, vmul(f, -1.0f), step, 60.0f); *yaw = a->ch->yaw; *keepFacing = true; return true;
        case ED_LEFT: case ED_RIGHT: case ED_ASIDE: {
            Vector3 left = left_of(a->ch->yaw);
            float sg = c->target.id == ED_RIGHT ? -1.0f : 1.0f;
            if (c->target.id == ED_ASIDE) {
                /* the side with the more room; as much on both, the side they're already off to */
                float l = clear_way(s, x->actor, left, 1.5f), r = clear_way(s, x->actor, vmul(left, -1.0f), 1.5f);
                int who = s->focus >= 0 && s->focus != x->actor ? s->focus : -1;
                if (fabsf(l - r) > 0.2f) sg = l > r ? 1.0f : -1.0f;
                else if (who >= 0) sg = Vector3DotProduct(vsub(s->actors[who].ch->position, me), left) > 0.0f ? -1.0f : 1.0f;
            }
            *spot = step_spot(s, x->actor, vmul(left, sg), step, 40.0f);
            *yaw = a->ch->yaw;
            *keepFacing = true;
            return true;
        }
        case ED_AROUND: *spot = me; *yaw = a->ch->yaw + PI; return true;
        case ED_MIDDLE: {
            Vector3 mid = room_middle(s, me), from = flatv(vsub(me, mid));
            if (vlen(from) < 0.1f) from = vmul(f, -1.0f);
            *spot = spot_ok(s, x->actor, mid, -1) ? mid : find_spot(s, x->actor, mid, from, 0.6f * sc, -1);
            *yaw = flat_dist(*spot, me) > 0.3f ? yaw_to(me, *spot) : a->ch->yaw;
            return true;
        }
        default: break;
        }
        return false;
    }
    /* the thing it's relative to */
    Vector3 tp;
    float tyaw = 0.0f, radius = 0.0f;
    int ignore = -1;
    if (x->tactor >= 0) {
        tp = s->actors[x->tactor].ch->position;
        tyaw = s->actors[x->tactor].ch->yaw;
        radius = 0.25f;
        /* they're on their way somewhere themself ("follows her to the door", someone dragged
         * along): to where they'll be, not where they were */
        const StageActor *b = &s->actors[x->tactor];
        const StageAct *w = b->hasGoal && b->goalAct >= 0 ? &s->acts[b->goalAct] : NULL;
        bool toUs = w && w->tactor == x->actor && w->cmd.action != EA_RETREAT && w->cmd.rel != EREL_AWAY;
        if (w && !toUs && rel != EREL_AWAY && flat_dist(b->goal, tp) > 0.4f) {
            tp = v3(b->goal.x, tp.y, b->goal.z);
            if (b->goalFace) tyaw = b->goalYaw;
        }
    } else if (x->prop >= 0) {
        const EmoteStageProp *p = &s->props[x->prop];
        tp = p->pos;
        tyaw = p->yaw;
        radius = fmaxf(p->half.x, p->half.z);
        ignore = x->prop;
    } else if (c->target.kind == ER_SURFACE) {
        Vector3 pt, n;
        if (!surface_near(s, c->target.id, actor_joint(a, BONE_CHEST), 6.0f, &pt, &n)) return false;
        *spot = vadd(flatv(pt), vmul(n, 0.45f * sc));
        if (!spot_ok(s, x->actor, *spot, -1)) *spot = find_spot(s, x->actor, flatv(pt), n, 0.45f * sc, -1);
        *yaw = atan2f(-n.x, -n.z);
        if (rel == EREL_AWAY) { *spot = vadd(flatv(pt), vmul(n, 1.8f)); *yaw = atan2f(n.x, n.z); }
        return true;
    } else if (rel == EREL_AWAY || rel == EREL_TO) {
        /* toward (or away from) whoever everyone's on, else whoever they were just touching
         * ("presses forward slowly", behind someone) */
        int who = s->focus >= 0 && s->focus != x->actor ? s->focus : -1;
        if (who < 0 && a->addressee >= 0 && a->addressee != x->actor && a->addressee < s->actorCount) who = a->addressee;
        if (who < 0) {
            *spot = vadd(me, vmul(f, rel == EREL_AWAY ? -1.0f : 0.8f));
            *yaw = a->ch->yaw;
            *keepFacing = rel == EREL_AWAY;
            return true;
        }
        x->tactor = who;
        tp = s->actors[who].ch->position;
        tyaw = s->actors[who].ch->yaw;
        radius = 0.25f;
    } else {
        return false;
    }
    Vector3 fromMe = vnorm(flatv(vsub(me, tp)));
    if (flat_dist(me, tp) < 0.05f) fromMe = vmul(fwd_of(tyaw), 1.0f);
    Vector3 tf = fwd_of(tyaw);
    bool person = x->tactor >= 0;
    Vector3 aud = audience(s, x->actor);
    /* "stands at his head", he bent over the table: in front of him, across it */
    if (rel == EREL_TO && person && s->actors[x->tactor].post.kind == SP_LEAN_HANDS && s->actors[x->tactor].post.prop >= 0 &&
        (c->target.part == EP_HEAD || c->target.part == EP_FACE || c->target.part == EP_MOUTH || c->target.part == EP_HAIR))
        rel = EREL_FRONT;
    switch (rel) {
    case EREL_BEHIND:
        if (person) {
            /* "right up behind him" (near=) is that close */
            float r = c->near > 0.0f ? fminf(0.7f, c->near) : c->action == EA_APPROACH ? 0.48f : 0.7f;
            /* (someone kneeling has their shins and feet out behind them) */
            StagePosture bk = s->actors[x->tactor].post.kind;
            if (bk == SP_KNEEL || bk == SP_KNEEL2) r = fmaxf(r, 0.56f);
            *spot = direct_spot(s, x->actor, x->tactor, tp, vmul(tf, -1.0f), r * sc, ignore);
            *yaw = tyaw;
        } else {
            /* the prop between you and the others */
            Vector3 away = vnorm(flatv(vsub(tp, aud)));
            *spot = direct_spot(s, x->actor, -1, tp, away, radius + 0.35f * sc, ignore);
            *yaw = yaw_to(*spot, aud);
        }
        return true;
    case EREL_FRONT:
        if (person && s->actors[x->tactor].post.kind == SP_LEAN_HANDS && s->actors[x->tactor].post.prop >= 0) {
            /* in front of someone bent over a table: at their head, across it (the nearest
             * clear spot on the line from their head on, facing them) */
            const StageActor *b = &s->actors[x->tactor];
            Vector3 head = flatv(actor_joint(b, BONE_HEAD));
            Vector3 f = vmul(b->post.normal, -1.0f);
            if (vlen(flatv(f)) < 0.5f) f = tf;
            f = vnorm(flatv(f));
            *spot = vadd(head, vmul(f, 0.5f * sc));
            int under = b->post.prop;
            for (float r = 0.2f * sc; r <= 1.6f; r += 0.05f) {
                Vector3 p = vadd(head, vmul(f, r));
                if (s->world.blocked && s->world.blocked(s->world.user, p, 0.22f)) break;
                if (prop_dist(&s->props[under], p) < 0.17f) continue;   /* (still over the table) */
                /* the first spot clear of it: a stool there is nudged aside */
                if (spot_ok(s, x->actor, p, -1)) { *spot = p; break; }
                if (make_way(s, x->actor, x->tactor, p, f, under, false)) {
                    make_way(s, x->actor, x->tactor, p, f, under, true);
                    *spot = p;
                    break;
                }
            }
            *yaw = yaw_to(*spot, head);
            return true;
        }
        if (person) {
            /* (someone sitting has their knees and feet out where they're said to be: from there,
             * "just in front of you" is a hand's width, not another arm's length from their lap) */
            float r = c->near > 0.0f ? fminf(0.85f, c->near) : 0.85f;
            if (posed(&s->actors[x->tactor]) && s->actors[x->tactor].post.kind == SP_SIT) r = fmaxf(0.28f, r - 0.27f);
            *spot = direct_spot(s, x->actor, x->tactor, tp, tf, r * sc, ignore);
            *yaw = yaw_to(*spot, tp);
        } else {
            Vector3 toward = vnorm(flatv(vsub(aud, tp)));
            *spot = direct_spot(s, x->actor, -1, tp, toward, radius + 0.4f * sc, ignore);
            *yaw = yaw_to(*spot, tp);
        }
        return true;
    case EREL_NEXT_TO: {
        Vector3 side = left_of(tyaw);
        /* (the side the text says: "to his left") */
        if (person && (c->target.side == ES_LEFT || c->target.side == ES_RIGHT)) side = vmul(side, c->target.side == ES_LEFT ? 1.0f : -1.0f);
        else if (Vector3DotProduct(side, fromMe) < 0) side = vmul(side, -1.0f);
        if (!person) side = vnorm(vadd(fromMe, vmul(side, 0.3f)));
        float nr = c->near > 0.0f ? fmaxf(0.42f, fminf(0.62f, c->near)) : 0.62f;
        *spot = find_spot(s, x->actor, tp, side, person ? nr * sc : radius + 0.35f * sc, ignore);
        *yaw = person ? yaw_to(*spot, aud) : yaw_to(*spot, aud);
        if (person) {
            /* side by side, facing the same way (or the others) */
            *yaw = tyaw;
        }
        return true;
    }
    case EREL_AWAY: {
        float d = flat_dist(me, tp);
        /* ("steps back" is a step or two, "walks away" is off across the room) */
        float go = c->intensity > 1.5f ? fmaxf(1.2f, 2.2f - d) * act_I(x) : fmaxf(0.9f, 1.6f - d) * act_I(x);
        *spot = step_spot(s, x->actor, fromMe, go, 100.0f);
        /* backing off, eyes on them; or turning their back and going ("walks away": i=2) */
        bool leaving = c->intensity > 1.5f;
        *yaw = leaving ? yaw_to(tp, *spot) : yaw_to(*spot, tp);
        *keepFacing = !leaving;
        return true;
    }
    case EREL_PAST: {
        Vector3 dir = vmul(fromMe, -1.0f);
        *spot = find_spot(s, x->actor, tp, dir, radius + 1.0f, ignore);
        *yaw = atan2f(dir.x, dir.z);
        return true;
    }
    case EREL_BETWEEN: {
        /* "steps between your knees": right in front of you, not between you and somebody else */
        EmotePart bp = c->target.part;
        if (person && (bp == EP_LEG || bp == EP_KNEE || bp == EP_FOOT)) {
            bool seat = posed(&s->actors[x->tactor]) && s->actors[x->tactor].post.kind == SP_SIT;
            *spot = direct_spot(s, x->actor, x->tactor, tp, tf, (seat ? 0.22f : 0.45f) * sc, ignore);
            /* (no room there, with the table in the way: no going off round the other side) */
            if (flat_dist(*spot, tp) > flat_dist(me, tp) + 0.05f) *spot = me;
            *yaw = yaw_to(*spot, tp);
            return true;
        }
        Vector3 other = me;
        if (c->obj.kind == ER_ACTOR && stage_of(s, c->obj.id) >= 0) other = s->actors[stage_of(s, c->obj.id)].ch->position;
        else if (s->focus >= 0 && s->focus != x->actor && s->focus != x->tactor) other = s->actors[s->focus].ch->position;
        Vector3 mid = vmul(vadd(tp, other), 0.5f);
        *spot = mid;
        Vector3 across = vnorm(flatv(vsub(other, tp)));
        *yaw = atan2f(-across.z, across.x);
        return true;
    }
    case EREL_AROUND:
    case EREL_TO:
    default: {
        float r = person ? 0.9f * sc : radius + 0.45f * sc;
        if (person && c->near > 0.0f) r = fminf(r, c->near * sc);
        if (person && c->action == EA_APPROACH) {
            /* "steps closer": nearer than they are, whatever the distance (only so near, unless
             * the text said how near) */
            float d = flat_dist(me, tp);
            if (d <= r + 0.05f) r = fmaxf(c->near > 0.0f ? c->near * sc : (d < 0.62f * sc ? 0.42f : 0.55f) * sc, d - 0.3f * sc * act_I(x));
            if (r >= d - 0.05f) {
                *spot = me;
                *yaw = yaw_to(me, tp);
                return true;
            }
        }
        /* already nearer than that ("walks up to you", from right in front of you): no backing off */
        if (person && c->action == EA_MOVE && c->near <= 0.0f && upright(a) && upright(&s->actors[x->tactor])) {
            float d = flat_dist(me, tp);
            if (d > 0.3f * sc && d < r) r = d;
            if (r >= d - 0.05f) {
                *spot = me;
                *yaw = yaw_to(me, tp);
                return true;
            }
        }
        /* "takes one step nearer" (n=1): a stride that way, from however far off */
        if (person && c->count == 1 && (c->action == EA_APPROACH || c->action == EA_MOVE)) {
            float d = flat_dist(me, tp);
            r = fmaxf(r, d - 0.7f * sc);
            if (r >= d - 0.05f) {
                *spot = me;
                *yaw = yaw_to(me, tp);
                return true;
            }
        }
        *spot = person ? near_spot(s, x->actor, x->tactor, tp, fromMe, r, ignore) : find_spot(s, x->actor, tp, fromMe, r, ignore);
        *yaw = yaw_to(*spot, tp);
        return true;
    }
    }
}

static void straighten(EmoteStage *s, int ai);

/* the pieces that are a way of holding the legs: the crossed ones are posed in apply_cross */
typedef enum CrossLegs { CROSS_NONE, CROSS_LEGS, CROSS_ANKLES, CROSS_KNEE } CrossLegs;

static CrossLegs cross_piece(int ext)
{
    const EmotePiece *pc = emote_piece_get(ext);
    if (!pc) return CROSS_NONE;
    return !strcmp(pc->name, "cross_legs") ? CROSS_LEGS : !strcmp(pc->name, "cross_ankles") ? CROSS_ANKLES
         : !strcmp(pc->name, "ankle_on_knee") ? CROSS_KNEE : CROSS_NONE;
}

static bool legs_piece(int ext)
{
    const EmotePiece *pc = emote_piece_get(ext);
    return pc && (cross_piece(ext) != CROSS_NONE || !strcmp(pc->name, "knees_together") || !strcmp(pc->name, "knees_apart") ||
                  !strcmp(pc->name, "kick_feet"));
}

/* sitting, or on the way to a seat (the wall, the floor) they'll be at next */
static bool seat_next(const EmoteStage *s, const StageAct *x)
{
    const StageActor *a = &s->actors[x->actor];
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *w = &s->acts[i];
        if (w->live && !w->ending && w->actor == x->actor && (w->phase == 0 || (a->hasGoal && a->goalAct == i)) &&
            (w->cmd.action == EA_SIT || w->cmd.action == EA_LIE || w->cmd.action == EA_KNEEL || w->cmd.action == EA_LEAN))
            return true;
    }
    return false;
}

static bool named_piece(int ext, const char *name)
{
    const EmotePiece *pc = emote_piece_get(ext);
    return pc && !strcmp(pc->name, name);
}

/* a hand kept on themself, or their arms held some way (crossed, on the hips, pointing, out to
 * someone) */
static bool on_self(const StageAct *x)
{
    if (x->ending || x->reaction || x->cmd.mode != EM_HOLD || !(x->chans & CH_ARMS)) return false;
    return x->cmd.action == EA_ARMS || x->cmd.action == EA_POINT || x->cmd.action == EA_RAISE_HAND || x->cmd.action == EA_OFFER_HAND ||
           (x->tactor == x->actor && (x->cmd.action == EA_PLACE || x->cmd.action == EA_HOLD));
}

static void stop_cmd(EmoteStage *s, int ai, const EmoteCmd *c)
{
    StageActor *a = &s->actors[ai];
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        StageAct *x = &s->acts[i];
        if (!x->live || x->actor != ai) continue;
        bool hit = c->action == EA_NONE ? (x->cmd.mode == EM_LOOP || (x->chans & CH_LOCO)) : x->cmd.action == c->action;
        /* a piece ends that piece (uncrossed legs don't stop them breathing hard), and any way of
         * holding the legs ends with any other */
        if (c->action == EA_PIECE && hit) hit = x->cmd.ext == c->ext || (legs_piece(x->cmd.ext) && legs_piece(c->ext));
        if (c->action == EA_MOVE || c->action == EA_PACE || c->action == EA_CIRCLE)
            hit |= (x->chans & CH_LOCO) != 0;
        if (c->action == EA_ARMS) hit |= on_self(x);   /* (arms down at their sides: not a hand over the mouth either) */
        /* ("lowers his sword": no longer pointing it at anyone) */
        if (c->action == EA_PIECE && named_piece(c->ext, "draw_blade")) hit |= x->cmd.action == EA_POINT && !x->ending;
        if (hit) act_end(s, x, 0.4f);
    }
    if (c->action == EA_NONE || c->action == EA_MOVE || c->action == EA_PACE || c->action == EA_CIRCLE) {
        a->hasGoal = false;
        a->goalAct = -1;
    }
}

/* ------------------------------------------------------------------ pieces (keyframed, from data files) */

_Static_assert(EMOTE_BONE_COUNT == BONE_COUNT, "emote_vocab bone names follow the skeleton");

#define PIECE_TORSO ((1u << BONE_PELVIS) | (1u << BONE_SPINE) | (1u << BONE_CHEST))
#define PIECE_HEAD  ((1u << BONE_NECK) | (1u << BONE_HEAD))
#define PIECE_ARM_L ((1u << BONE_SHOULDER_L) | (1u << BONE_UPPERARM_L) | (1u << BONE_FOREARM_L) | (1u << BONE_HAND_L))
#define PIECE_ARM_R ((1u << BONE_SHOULDER_R) | (1u << BONE_UPPERARM_R) | (1u << BONE_FOREARM_R) | (1u << BONE_HAND_R))
#define PIECE_LEG_L ((1u << BONE_THIGH_L) | (1u << BONE_SHIN_L) | (1u << BONE_FOOT_L))
#define PIECE_LEG_R ((1u << BONE_THIGH_R) | (1u << BONE_SHIN_R) | (1u << BONE_FOOT_R))
#define PIECE_LIMBS (PIECE_ARM_L | PIECE_ARM_R | PIECE_LEG_L | PIECE_LEG_R)

/* the same bone on the other side (pieces are written for the right; the left mirrors them) */
static int mirror_bone(int b)
{
    if (b >= BONE_SHOULDER_L && b <= BONE_HAND_L) return b + (BONE_SHOULDER_R - BONE_SHOULDER_L);
    if (b >= BONE_SHOULDER_R && b <= BONE_HAND_R) return b - (BONE_SHOULDER_R - BONE_SHOULDER_L);
    if (b >= BONE_THIGH_L && b <= BONE_FOOT_L) return b + (BONE_THIGH_R - BONE_THIGH_L);
    if (b >= BONE_THIGH_R && b <= BONE_FOOT_R) return b - (BONE_THIGH_R - BONE_THIGH_L);
    return b;
}

static unsigned mirror_mask(unsigned m)
{
    unsigned o = 0;
    for (int b = 0; b < BONE_COUNT; b++)
        if (m & (1u << b)) o |= 1u << mirror_bone(b);
    return o;
}

/* each piece as an AnimClip, built the first time it plays (and again when the vocabulary
 * changes): one that ends where it ends, and one whose end runs on into its start */
const AnimClip *emote_stage_piece_clip(int i, bool loop)
{
    static AnimClip *clips;   /* two to a piece: once, loop */
    static bool *built;
    static int count, gen = -1;
    if (gen != emote_vocab_generation()) {
        free(clips);
        free(built);
        count = emote_piece_count();
        clips = calloc((size_t)(count ? count * 2 : 1), sizeof *clips);
        built = calloc((size_t)(count ? count * 2 : 1), sizeof *built);
        gen = emote_vocab_generation();
    }
    const EmotePiece *pc = emote_piece_get(i);
    if (!pc || i >= count || !clips || !built) return NULL;
    AnimClip *c = &clips[i * 2 + (loop ? 1 : 0)];
    if (!built[i * 2 + (loop ? 1 : 0)]) {
        built[i * 2 + (loop ? 1 : 0)] = true;
        clip_init(c, pc->name, pc->length, loop);
        for (int k = 0; k < pc->keyCount; k++) {
            const EmotePieceKey *q = &pc->keys[k];
            clip_key_rot(c, q->bone, q->t, q->x, q->y, q->z);
        }
    }
    return c;
}

/* the channels a piece takes: the bones it keys (none if it only adds on top) and the face */
static unsigned piece_chans(const EmotePiece *pc, int side)
{
    unsigned m = side == 0 ? mirror_mask(pc->bones) : pc->bones, ch = 0;
    if (!pc->additive) {
        if (m & PIECE_TORSO) ch |= CH_TORSO;
        if (m & PIECE_HEAD) ch |= CH_HEAD;
        if (m & PIECE_ARM_L) ch |= CH_ARM_L;
        if (m & PIECE_ARM_R) ch |= CH_ARM_R;
        if (m & (PIECE_LEG_L | PIECE_LEG_R)) ch |= CH_LEGS;
    }
    if (pc->face >= 0) ch |= CH_FACE;
    return ch;
}

static void suppress(StageActor *a, int side, float w);

/* plays a piece's keys onto the bones in `which` (torso, head or limbs: each at its step) */
static void apply_piece(StageActor *a, StageAct *x, Pose *p, unsigned which)
{
    const EmotePiece *pc = emote_piece_get(x->cmd.ext);
    const AnimClip *clip = emote_stage_piece_clip(x->cmd.ext, x->cmd.mode == EM_LOOP || (pc && pc->walk[0]));
    if (!pc || !clip || x->phase == 0 || x->w <= 0.0f) return;
    float t = x->t * act_sp(x), len = pc->length;
    int n = act_count(x, 1);
    if (x->cmd.mode == EM_LOOP) t = fmodf(t, len);
    else if (x->cmd.mode == EM_HOLD || t >= len * (float)n) t = fminf(t, len * (float)n) - len * (float)(n - 1);
    else t = fmodf(t, len);
    if (pc->walk[0]) t = a->gait * len;   /* once a stride, in step with it */
    if (t > len) t = len;
    Pose cp;
    bool mask[MAX_BONES];
    clip_sample(clip, t, &cp, mask);
    float w = x->w * (pc->walk[0] ? a->gaitW : 1.0f), I = act_I(x);
    unsigned touched = 0;
    /* keys that pose the legs are for someone on their feet: down off them (sitting, kneeling), the
     * foot goes up and across as far as it would from the floor, and the posture keeps the leg */
    bool folded = !pc->additive && !upright(a);
    Quaternion thigh[2] = { QuaternionIdentity(), QuaternionIdentity() }, shin[2] = { QuaternionIdentity(), QuaternionIdentity() };
    bool lifts[2] = { false, false };
    for (int b = 1; b < BONE_COUNT; b++) {
        if (!mask[b]) continue;
        int tb = x->side == 0 ? mirror_bone(b) : b;
        if (!(which & (1u << tb))) continue;
        Quaternion q = cp.local[b].r;
        if (x->side == 0) q = rig_mirror(q);
        if (fabsf(I - 1.0f) > 0.01f) q = QuaternionSlerp(QuaternionIdentity(), q, I);
        if (folded && ((1u << tb) & (PIECE_LEG_L | PIECE_LEG_R))) {
            int h = (1u << tb) & PIECE_LEG_L ? 0 : 1;
            if (tb == RIG_THIGH[h]) thigh[h] = q;
            if (tb == RIG_SHIN[h]) shin[h] = q;
            lifts[h] = true;
            continue;
        }
        if (pc->additive) {
            q = QuaternionSlerp(QuaternionIdentity(), q, w);
            p->local[tb].r = QuaternionNormalize(QuaternionMultiply(p->local[tb].r, q));
            if (tb == BONE_THIGH_L || tb == BONE_THIGH_R) {
                /* a leg the posture holds with IK (sitting, kneeling): swing its goal around the
                 * hip instead, so "knees apart" works on someone sitting too */
                StageLimbGoal *g = &a->foot[tb == BONE_THIGH_L ? 0 : 1];
                if (g->on && g->w > 0.01f) {
                    /* the key turns the thigh in its own frame: where the IK will put it (hip to
                     * knee, the knee toward the pole), from hanging straight down */
                    const Character *ch = a->ch;
                    float l1 = Vector3Distance(rig_bind(ch, tb), rig_bind(ch, tb + 1));
                    float l2 = Vector3Distance(rig_bind(ch, tb + 1), rig_bind(ch, tb + 2));
                    Vector3 hip = rig_jpos(a->world, tb), hf = vsub(g->p, hip);
                    float d = clampf(vlen(hf), 0.05f, l1 + l2 - 0.001f);
                    Vector3 u = vnorm(hf), pole = vsub(g->pole, vmul(u, Vector3DotProduct(g->pole, u)));
                    if (vlen(pole) < 1e-3f) pole = v3(0, 0, 1);
                    float along = (l1 * l1 - l2 * l2 + d * d) / (2.0f * d);
                    float up = sqrtf(fmaxf(0.0f, l1 * l1 - along * along));
                    Vector3 thigh = vnorm(vadd(vmul(u, along), vmul(vnorm(pole), up)));
                    Quaternion fr = QuaternionFromVector3ToVector3(v3(0, -1, 0), thigh);
                    Quaternion qm = QuaternionMultiply(QuaternionMultiply(fr, q), QuaternionInvert(fr));
                    g->p = vadd(hip, Vector3RotateByQuaternion(hf, qm));
                    g->pole = Vector3RotateByQuaternion(g->pole, qm);
                }
            }
        } else {
            p->local[tb].r = QuaternionNormalize(QuaternionSlerp(p->local[tb].r, q, w));
        }
        touched |= 1u << tb;
    }
    for (int h = 0; h < 2; h++) {
        if (!lifts[h] || !a->foot[h].on) continue;
        float l1 = Vector3Distance(rig_bind(a->ch, RIG_THIGH[h]), rig_bind(a->ch, RIG_SHIN[h]));
        float l2 = Vector3Distance(rig_bind(a->ch, RIG_SHIN[h]), rig_bind(a->ch, RIG_FOOT[h]));
        Vector3 up = vadd(Vector3RotateByQuaternion(v3(0, -l1, 0), thigh[h]),
                          Vector3RotateByQuaternion(v3(0, -l2, 0), QuaternionMultiply(thigh[h], shin[h])));
        a->foot[h].p = vadd(a->foot[h].p, vmul(vadd(up, v3(0, l1 + l2, 0)), w));
    }
    if (pc->additive) return;
    /* the bones are posed: hand and foot goals (rest poses, held things) let go of them */
    if (touched & PIECE_ARM_L) suppress(a, 0, w);
    if (touched & PIECE_ARM_R) suppress(a, 1, w);
    if (touched & PIECE_LEG_L) a->foot[0].w *= 1.0f - w;
    if (touched & PIECE_LEG_R) a->foot[1].w *= 1.0f - w;
}

static void start_cmd(EmoteStage *s, const EmoteCmd *cmd)
{
    int ai = stage_of(s, cmd->actor);
    if (ai < 0 || cmd->action <= EA_NONE || cmd->action >= EA_COUNT || cmd->action == EA_BEHAVIOUR) return;
    StageActor *a = &s->actors[ai];
    if (cmd->mode == EM_STOP) { stop_cmd(s, ai, cmd); return; }
    /* "shifts closer to you", "giving you room", said of someone sitting: they lean that way, and
     * stay sat (going over to a thing, or "gets up and...", is a real move) */
    /* (or to the very thing they're sitting on: "shifts forward on the mattress") */
    bool onIt = cmd->target.kind == ER_PROP && a->post.prop >= 0 && a->post.prop < s->propCount &&
                s->props[a->post.prop].castProp == cmd->target.id;
    if (cmd->weak && (cmd->action == EA_MOVE || cmd->action == EA_APPROACH || cmd->action == EA_RETREAT) &&
        ((cmd->target.kind != ER_PROP && cmd->target.kind != ER_SURFACE) || onIt) && !a->hasGoal &&
        (a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR || a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2 ||
         a->post.kind == SP_LIE)) {
        if (a->post.kind != SP_SIT && a->post.kind != SP_SIT_FLOOR) return;
        EmoteCmd lc = *cmd;
        lc.weak = false;
        lc.action = EA_LEAN;
        lc.mode = EM_HOLD;
        lc.rel = EREL_NONE;
        memset(&lc.target, 0, sizeof lc.target);
        lc.target.kind = ER_DIR;
        lc.target.id = cmd->action == EA_RETREAT || cmd->rel == EREL_AWAY ? ED_BACK : ED_FORWARD;
        lc.intensity = cmd->intensity * 0.7f;
        /* ("leans in, her breath on his ear": the lean's what brought it there, once) */
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && lc.target.id == ED_FORWARD; i++) {
            const StageAct *o = &s->acts[i];
            if (o->live && !o->ending && o->actor == ai && o->play == s->playId && o->cmd.action == EA_LEAN && o->cmd.target.kind == ER_DIR &&
                o->cmd.target.id == ED_FORWARD)
                return;
        }
        start_cmd(s, &lc);
        return;
    }
    /* "lays her down on the bed", having carried her there: that's letting go of her, not a shove */
    if ((cmd->action == EA_PUSH || cmd->action == EA_PULL) && cmd->rel == EREL_DOWN && cmd->target.kind == ER_ACTOR)
        for (int i = 0; i < s->actorCount; i++)
            if (s->actors[i].cast == cmd->target.id && carried_by(&s->actors[i], (int)(a - s->actors))) {
                if (cmd->obj.kind == ER_PROP) return;   /* (onto something: lying down there is a command of its own, and lets go) */
                EmoteCmd let = *cmd;
                let.action = EA_RELEASE;
                let.mode = EM_ONCE;
                let.rel = EREL_NONE;
                memset(&let.obj, 0, sizeof let.obj);
                start_cmd(s, &let);
                return;
            }
    /* "straightening", said of someone sitting, kneeling, astride or lying: they sit (kneel) up
     * straight where they are (from bent over a table, or a lean on a wall, it's standing up) */
    if (cmd->weak && cmd->action == EA_STAND && !a->hasGoal &&
        (a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR || a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2 ||
         a->post.kind == SP_LIE || a->post.kind == SP_STRADDLE || a->post.kind == SP_CRAWL)) {
        straighten(s, (int)(a - s->actors));
        return;
    }
    /* "the shake in his arms as they push at the rough boards", of someone on all fours or
     * on their knees: their hands are on the floor they're on, or on a wall right there; not a
     * crawl over to the wall */
    if ((cmd->action == EA_HOLD || cmd->action == EA_PLACE || cmd->action == EA_PUSH || cmd->action == EA_TOUCH) &&
        cmd->target.kind == ER_SURFACE && cmd->eff != EP_FOOT &&
        (a->post.kind == SP_CRAWL || a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2)) {
        Vector3 pt, n;
        if (cmd->target.id == EMS_FLOOR ||
            !surface_near(s, cmd->target.id, actor_joint(a, BONE_CHEST), 0.7f * a->ch->measure.s, &pt, &n))
            return;
    }
    /* "lowers into a crouch ... and sets her elbow on the floor": down there for an arm-wrestle, an
     * arm on the floor in front, not leaning back on it (which would be a recline a step away) */
    if (cmd->action == EA_LEAN && cmd->target.kind == ER_SURFACE && cmd->target.id == EMS_FLOOR &&
        (cmd->eff == EP_ELBOW || cmd->eff == EP_FOREARM)) {
        bool low = a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2 || a->post.kind == SP_CROUCH;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !low; i++) {
            const StageAct *o = &s->acts[i];
            low = o->live && !o->ending && o->actor == ai && (o->chans & CH_POSTURE) &&
                  (o->post.kind == SP_KNEEL || o->post.kind == SP_KNEEL2 || o->post.kind == SP_CROUCH);
        }
        if (low) return;
    }
    /* someone on all fours who puts a hand on someone, or whose hand someone takes: up on their
     * knees first, in front of the other ("crawls to her ... she takes his wrist") */
    if (cmd->target.kind == ER_ACTOR && !cmd->implied) {
        bool handy = cmd->action == EA_PLACE || cmd->action == EA_TOUCH || cmd->action == EA_STROKE || cmd->action == EA_HOLD ||
                     cmd->action == EA_PAT || cmd->action == EA_SHAKE || cmd->action == EA_PULL || cmd->action == EA_GIVE ||
                     cmd->action == EA_PUSH || cmd->action == EA_POKE || cmd->action == EA_STRIKE || cmd->action == EA_HUG;
        int ti = stage_of(s, cmd->target.id), up = -1, by = -1;
        /* (or on the way to them on all fours: "crawls over to her and takes her hand") */
        bool crawling = a->post.kind == SP_CRAWL;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !crawling && ti >= 0; i++) {
            const StageAct *o = &s->acts[i];
            crawling = o->live && !o->ending && o->actor == ai && o->cmd.action == EA_CRAWL && o->tactor == ti;
        }
        if (handy && ti >= 0 && ti != ai && crawling && cmd->eff != EP_FOOT && cmd->eff != EP_HEAD)
            up = ai, by = ti;
        else if (handy && ti >= 0 && ti != ai && s->actors[ti].post.kind == SP_CRAWL &&
                 (cmd->target.part == EP_HAND || cmd->target.part == EP_FINGER || cmd->target.part == EP_FOREARM ||
                  cmd->target.part == EP_FIST))
            up = ti, by = ai;
        if (up >= 0) {
            EmoteCmd k;
            memset(&k, 0, sizeof k);
            k.actor = s->actors[up].cast;
            k.action = EA_KNEEL;
            k.mode = EM_HOLD;
            k.target.kind = ER_ACTOR;
            k.target.id = s->actors[by].cast;
            k.rel = EREL_FRONT;
            k.intensity = k.speed = 1.0f;
            k.group = cmd->group;
            k.clause = -1;
            k.implied = true;
            /* (the shoulders or the face of someone standing are out of reach from there: on their feet) */
            EmotePart part = cmd->target.part == EP_NONE || cmd->target.part == EP_BODY ? default_part(cmd->action) : cmd->target.part;
            if (up == ai && upright(&s->actors[by]) &&
                (cmd->action == EA_HUG || head_part(part) || part == EP_SHOULDER || part == EP_NECK)) {
                k.action = EA_STAND;
                memset(&k.target, 0, sizeof k.target);
                k.rel = EREL_NONE;
            }
            start_cmd(s, &k);
        }
    }
    /* someone who has left does something in here (or has something done to them): back in they come */
    bool far = cmd->action == EA_LOOK || cmd->action == EA_GLANCE || cmd->action == EA_LOOK_AWAY || cmd->action == EA_EXPRESS;
    if (a->gone == 2 && !cmd->implied && !far && cmd->action != EA_MOVE) come_back(a);
    if (cmd->target.kind == ER_ACTOR && !cmd->implied && !far && cmd->action != EA_WAVE && cmd->action != EA_POINT && cmd->action != EA_BECKON &&
        cmd->action != EA_TURN && cmd->action != EA_MOVE && cmd->action != EA_APPROACH && cmd->action != EA_PIECE) {
        int ti = stage_of(s, cmd->target.id);
        if (ti >= 0) come_back(&s->actors[ti]);
    }
    StageAct *x = act_new(s);
    x->cmd = *cmd;
    x->actor = ai;
    const EmoteRef *r = &cmd->target;
    if (r->kind == ER_ACTOR) {
        x->tactor = stage_of(s, r->id);
        if (x->tactor == ai && r->part == EP_NONE) x->tactor = -1;
    }
    if (r->kind == ER_PROP) {
        bool preferHeld = cmd->action == EA_DRINK || cmd->action == EA_SHAKE || cmd->action == EA_GIVE || cmd->action == EA_RELEASE;
        x->prop = r->other ? other_prop(s, r->id, ai) : find_prop(s, r->id, ai, preferHeld);
        /* "against the barrel by Mira": of those, the one by her */
        int nearBy = (cmd->action == EA_SIT || cmd->action == EA_LEAN) && cmd->obj.kind == ER_ACTOR ? stage_of(s, cmd->obj.id) : -1;
        if (nearBy >= 0 && nearBy != ai && !r->other) {
            float bd = 1e9f;
            for (int i = 0; i < s->propCount; i++)
                if (s->props[i].castProp == r->id && s->props[i].holder < 0 &&
                    flat_dist(s->props[i].pos, s->actors[nearBy].ch->position) < bd) {
                    bd = flat_dist(s->props[i].pos, s->actors[nearBy].ch->position);
                    x->prop = i;
                }
        }
        x->prop = shelf_book(s, x->prop, ai, act_on_shelf_book(cmd->action));
    }
    if (x->tactor >= 0 && x->tactor != ai) a->addressee = x->tactor;
    float sp = act_sp(x);
    EmoteMode mode = cmd->mode;
    bool hold = mode == EM_HOLD, loop = mode == EM_LOOP;
    float loopDur = s->loopCap;
    const EmoteAction act = cmd->action;
    switch (act) {
    /* ---------------------------------------------------------------- gaze */
    case EA_LOOK: case EA_GLANCE: case EA_LOOK_AWAY:
        x->chans = CH_GAZE;
        x->fadeIn = act == EA_GLANCE ? 0.12f : 0.25f;
        x->fadeOut = 0.5f;
        x->dur = act == EA_GLANCE ? 1.1f / sp : hold ? 0.0f : 2.6f;
        if (r->kind == ER_DIR && r->id == ED_AROUND) x->dur = hold ? 0.0f : 3.5f / sp;
        if (r->kind == ER_SURFACE) {
            Vector3 n;
            x->hasPoint = surface_near(s, r->id, actor_eye(a), 6.0f, &x->point, &n);
        }
        x->block = act == EA_GLANCE ? 0.6f : 0.4f;
        /* "his head falls back", and later "he looks down at you": it comes up (or down) for that */
        if (act == EA_LOOK && !cmd->implied && x->tactor >= 0 && x->tactor != x->actor)
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
                StageAct *o = &s->acts[i];
                if (o->live && !o->ending && o->actor == x->actor && o->play != x->play &&
                    (o->cmd.action == EA_RAISE_HEAD || o->cmd.action == EA_LOWER_HEAD))
                    act_end(s, o, 0.6f);
            }
        break;
    case EA_TURN: case EA_TURN_AWAY:
        if (!upright(a)) {
            /* "turning to face her on the bench": round on the seat, as far as legs over its edge go */
            Vector3 to;
            bool lap = false;
            for (int i = 0; i < s->actorCount; i++) lap |= s->actors[i].post.kind == SP_STRADDLE && s->actors[i].post.onActor == ai;
            if (act == EA_TURN && a->post.kind == SP_SIT && posed(a) && !a->hasGoal && !a->post.hands && !lap && r->kind != ER_DIR && look_point(s, x, &to)) {
                float base = a->ch->yaw - a->seatOff, most = PI * 0.27f;
                /* (to someone sat right beside them: till their knees meet) */
                for (int i = 0; i < s->actorCount; i++) {
                    const StageActor *b = &s->actors[i];
                    if (i == ai || b->post.kind != SP_SIT || b->hasGoal) continue;
                    float apart = flat_dist(b->post.anchor, a->post.anchor) / a->ch->measure.s;
                    if (apart < 0.75f) most = fminf(most, asinf(clampf((apart - 0.36f) / 0.45f, 0.17f, 1.0f)));
                }
                float off = clampf(wrapf(yaw_to(a->post.anchor, to) - base), -most, most);
                a->seatTurn = off - a->seatOff;
            }
            x->chans = CH_GAZE;
            x->cmd.action = act == EA_TURN ? EA_LOOK : EA_LOOK_AWAY;
            x->dur = hold ? 0.0f : 2.5f;
            x->fadeIn = 0.3f;
            break;
        }
        x->chans = CH_LOCO;
        x->dur = hold ? 0.0f : 1.6f;
        x->block = 0.6f;
        /* "turns toward the door": where it is, as for a look (else they'd face straight ahead) */
        if (r->kind == ER_SURFACE) {
            Vector3 n;
            x->hasPoint = surface_near(s, r->id, actor_eye(a), 6.0f, &x->point, &n);
        }
        break;
    /* ---------------------------------------------------------------- head */
    case EA_NOD:
        x->chans = CH_HEAD;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = act_count(x, 1) * 0.55f / sp + 0.15f;
        if (loop) x->dur = 6.0f;
        x->block = fminf(x->dur, 0.9f);
        break;
    case EA_SHAKE_HEAD:
        x->chans = CH_HEAD;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = (loop ? 6.0f : 1.25f * act_count(x, 1)) / sp;
        x->block = fminf(x->dur, 1.0f);
        break;
    case EA_TILT_HEAD: case EA_LOWER_HEAD: case EA_RAISE_HEAD:
        x->chans = CH_HEAD;
        x->fadeIn = 0.35f / sp;
        x->fadeOut = 0.5f;
        x->dur = hold ? 0.0f : 2.4f;
        x->block = 0.4f;
        break;
    /* ---------------------------------------------------------------- face */
    case EA_EXPRESS:
        x->chans = CH_FACE;
        x->fadeIn = 0.22f / sp;
        x->fadeOut = 0.9f;
        x->dur = hold ? 0.0f : 3.6f;
        if (cmd->expr == EE_WINK) { x->dur = 0.6f; x->fadeIn = x->fadeOut = 0.05f; }
        if (cmd->expr == EE_EYEROLL) { x->dur = 1.4f / sp; x->fadeIn = 0.1f; x->fadeOut = 0.3f; }
        if (cmd->expr == EE_CLOSED && !hold) x->dur = 1.8f;
        if (cmd->expr == EE_LICK_LIPS && !hold) { x->dur = 1.3f / sp; x->fadeIn = 0.12f; x->fadeOut = 0.4f; }
        if (loop) x->dur = loopDur;
        x->block = 0.3f;
        break;
    /* ---------------------------------------------------------------- one-arm gestures */
    case EA_WAVE: {
        Vector3 tp = x->tactor >= 0 ? s->actors[x->tactor].ch->position : v3(0, 0, 0);
        x->side = pick_hand(s, ai, cmd, tp, false, 1);
        if (x->side == 2) x->side = 1;
        x->chans = arm_chan(x->side);
        x->fadeIn = x->fadeOut = 0.08f;
        int n = act_count(x, 1);
        x->sub = loop ? 1000 : n;
        x->dur = (3.0f + (n - 1) * 1.2f) / sp;
        if (loop) x->dur = loopDur;
        x->block = fminf(x->dur * 0.6f, 1.8f);
        break;
    }
    case EA_POINT: case EA_BECKON: case EA_SALUTE: case EA_RAISE_HAND: case EA_FIST: case EA_OFFER_HAND:
    case EA_SCRATCH_HEAD: case EA_THINK: case EA_FACEPALM: {
        Vector3 tp = v3(0, 0, 0);
        bool ht = false;
        if (x->tactor >= 0) { tp = actor_eye(&s->actors[x->tactor]); ht = true; }
        else if (x->prop >= 0) { tp = prop_center(&s->props[x->prop]); ht = true; }
        x->side = pick_hand(s, ai, cmd, tp, ht && (act == EA_POINT || act == EA_OFFER_HAND), 1);
        if (x->side == 2) x->side = 1;
        /* "raises both hands": palms out by the shoulders, unless one of them is holding something */
        if (act == EA_RAISE_HAND && cmd->effSide == ES_BOTH && a->held[0] < 0 && a->held[1] < 0) x->side = 2;
        x->chans = arm_chan(x->side);
        if (act == EA_THINK || act == EA_FACEPALM) x->chans |= CH_HEAD;
        /* "props his head on one hand", having lain back in the seat: up and over a little, onto it */
        if (act == EA_THINK && x->cmd.mode == EM_HOLD && !a->hasGoal && (a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR) && a->post.lean < 0.0f) {
            StagePostureState ps = a->post;
            float was = ps.lean;
            ps.lean = 0.15f;
            set_posture(a, ps, 0.8f);
            a->prevPost = a->post;
            a->prevPost.lean = was;
        }
        x->fadeIn = 0.35f / sp;
        x->fadeOut = 0.45f;
        float d = act == EA_BECKON ? 2.2f : act == EA_SALUTE ? 1.9f : act == EA_FACEPALM ? 2.4f : act == EA_THINK ? 3.2f
                : act == EA_SCRATCH_HEAD ? 2.2f : act == EA_FIST ? 1.8f : 2.4f;
        x->dur = (hold && act != EA_BECKON && act != EA_SCRATCH_HEAD && act != EA_SALUTE) ? 0.0f : d / sp;
        if (loop) x->dur = loopDur;
        x->block = fminf(1.2f, x->dur > 0 ? x->dur * 0.6f : 0.6f);
        if (act == EA_POINT && r->kind == ER_DIR) x->hasPoint = false;
        break;
    }
    case EA_DRINK: {
        int pi = x->prop >= 0 && drinkable(&s->props[x->prop]) ? x->prop : -1;
        /* (the cup named, out of reach of the seat they're on: from what's in hand, or none) */
        if (pi >= 0 && s->props[pi].holder < 0 && seated_far(s, x, prop_center(&s->props[pi]))) pi = -1;
        if (pi < 0)
            for (int h = 0; h < 2 && pi < 0; h++)
                if (a->held[h] >= 0 && drinkable(&s->props[a->held[h]])) pi = a->held[h];
        int pend = pi < 0 ? pending_pickup(s, ai, -1, true) : -1;
        if (pend >= 0) {
            /* "picks up the mug and takes a sip": drink once it's in hand */
            wait_for_pickup(s, x, pend);
            x->side = x->side == 2 ? 1 : x->side;
            x->chans = arm_chan(x->side) | CH_HEAD;
            x->fadeIn = 0.45f / sp;
            x->fadeOut = 0.5f;
            x->dur = 2.6f / sp * act_count(x, 1);
            x->block = x->dur * 0.7f;
            break;
        }
        if (pi < 0) {
            /* the nearest cup; from a seat only one in reach ("takes a sip" sitting on the bench
             * doesn't send her across the room for the mug on the table: she drinks from hers) */
            bool seated = seat_now(s, x) >= 0;
            /* (something to drink from: "takes a swig" doesn't pick the skull up off the floor) */
            static const char *const CUPS[] = { "mug", "cup", "goblet", "glass", "tankard", "bottle", "flask", "waterskin", "canteen", "horn",
                                                "chalice", "bowl", "jug", "pitcher", "wineskin", "vial", "stein", "beaker", NULL };
            for (int i = 0, best = -1; i < s->propCount; i++) {
                const EmoteStageProp *p = &s->props[i];
                if (!drinkable(p) || p->holder >= 0) continue;
                bool cup = false;
                for (int k = 0; CUPS[k] && !cup; k++) cup = prop_named(s, p, CUPS[k]);
                if (!cup) continue;
                if (seated ? seated_far(s, x, prop_center(p)) : flat_dist(p->pos, a->ch->position) >= 4.5f) continue;
                if (best < 0 || flat_dist(p->pos, a->ch->position) < flat_dist(s->props[best].pos, a->ch->position)) best = pi = i;
            }
        }
        x->prop = pi;
        int side = 1;
        if (pi >= 0 && s->props[pi].holder == ai) side = a->held[0] == pi ? 0 : 1;
        else side = pick_hand(s, ai, cmd, v3(0, 0, 0), false, 1);
        x->side = side == 2 ? 1 : side;
        x->chans = arm_chan(x->side) | CH_HEAD;
        x->fadeIn = 0.45f / sp;
        x->fadeOut = 0.5f;
        x->dur = 2.6f / sp * act_count(x, 1);
        x->block = x->dur * 0.7f;
        if (pi >= 0 && s->props[pi].holder != ai) {
            StageAct *pick = start_pickup(s, ai, pi, cmd);
            x->dep = act_idx(s, pick);
            x->wait |= WAIT_DEP;
            x->phase = 0;
            x->side = pick->side == 2 ? 1 : pick->side;
            x->chans = arm_chan(x->side) | CH_HEAD;
        }
        break;
    }
    /* ---------------------------------------------------------------- two-arm and body gestures */
    case EA_SHRUG:
        x->chans = CH_ARMS | CH_TORSO;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = 1.5f / sp;
        x->block = 1.0f / sp;
        break;
    case EA_CLAP: {
        x->chans = CH_ARMS;
        x->fadeIn = 0.25f;
        x->fadeOut = 0.3f;
        int n = act_count(x, 4);
        x->dur = loop ? loopDur : (n / 3.2f + 0.45f) / sp;
        x->block = fminf(x->dur, 1.5f);
        break;
    }
    case EA_CHEER:
        x->chans = CH_ARMS | CH_TORSO;
        x->fadeIn = 0.25f;
        x->fadeOut = 0.4f;
        x->dur = loop ? loopDur : 1.9f / sp;
        x->block = 1.2f;
        break;
    case EA_STRETCH:
        x->chans = CH_ARMS | CH_TORSO;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = 2.8f / sp;
        x->block = 2.0f;
        break;
    case EA_BOW:
        x->chans = CH_TORSO;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = 2.0f / sp;
        x->block = 1.5f / sp;
        break;
    case EA_CURTSY:
        x->chans = CH_TORSO | CH_LEGS | CH_ARMS;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = 1.9f / sp;
        x->block = 1.4f / sp;
        feet_first(a, x);
        break;
    case EA_SIGH:
        x->chans = CH_TORSO;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = 2.3f / sp;
        x->block = 1.2f;
        break;
    case EA_LAUGH:
        x->chans = CH_TORSO;
        x->fadeIn = 0.15f;
        x->fadeOut = 0.4f;
        x->dur = loop ? loopDur : 2.2f / sp * act_count(x, 1);
        x->block = 1.2f;
        break;
    case EA_FLINCH:
        x->chans = CH_TORSO;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = 1.1f / sp;
        x->block = 0.6f;
        break;
    case EA_TREMBLE:
        x->chans = CH_TORSO;
        x->fadeIn = 0.4f;
        x->fadeOut = 0.6f;
        x->dur = loop || hold ? loopDur : 2.5f;
        x->block = 0.8f;
        break;
    case EA_STOMP:
        x->chans = CH_LEGS;
        x->side = cmd->effSide == ES_LEFT ? 0 : 1;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = 0.9f / sp * act_count(x, 1);
        x->block = 0.6f;
        if (a->post.kind != SP_SIT && a->post.kind != SP_STRADDLE) feet_first(a, x);   /* (from a seat, a foot stamps as well as standing) */
        break;
    case EA_TAP_FOOT:
        x->chans = CH_LEGS;
        x->side = cmd->effSide == ES_LEFT ? 0 : 1;
        x->fadeIn = 0.2f;
        x->fadeOut = 0.3f;
        x->dur = mode == EM_ONCE ? 2.5f : loopDur;
        x->block = 0.8f;
        break;
    case EA_JUMP:
        x->chans = CH_LEGS | CH_TORSO;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = 0.95f / sp * act_count(x, 1);
        x->block = x->dur;
        if (a->post.kind != SP_SIT && a->post.kind != SP_STRADDLE) feet_first(a, x);   /* (off a seat, it's a start) */
        break;
    case EA_SWAY:
        x->chans = upright(a) ? CH_TORSO : CH_LEGS;
        /* sitting with the feet on the floor (a bench, a chair, a crate): the body sways, the
         * legs stay (swinging them back would put them into the crate); on the knees or crouching
         * too (there it'd be the floor) */
        if (!upright(a) && a->post.kind != SP_LIE) {
            float top = a->post.prop >= 0 ? s->props[a->post.prop].pos.y + s->props[a->post.prop].top : 0.0f;
            if (a->post.kind != SP_SIT || top < 0.66f * a->ch->measure.s) {
                x->chans = 0;   /* added on top, as an added piece is */
                x->sub = 1;
            }
        }
        x->fadeIn = 0.5f;
        x->fadeOut = 0.6f;
        x->dur = mode == EM_ONCE ? 4.0f : loopDur;
        x->block = 0.8f;
        break;
    case EA_ARMS: {
        int arms = cmd->arms;
        bool one = arms == EAR_HIPS ? cmd->effSide == ES_LEFT || cmd->effSide == ES_RIGHT
                 : arms == EAR_HEART || arms == EAR_HILT || (arms == EAR_RAISED && cmd->effSide != ES_ANY && cmd->effSide != ES_BOTH);
        if (one) {
            int def = arms == EAR_HILT ? 0 : 1;
            x->side = cmd->effSide == ES_LEFT ? 0 : cmd->effSide == ES_RIGHT ? 1 : def;
        } else {
            x->side = 2;
        }
        x->chans = arm_chan(x->side);
        x->fadeIn = 0.45f / sp;
        x->fadeOut = 0.5f;
        x->dur = hold ? 0.0f : 3.0f;
        x->block = 0.5f;
        break;
    }
    /* ---------------------------------------------------------------- touching */
    case EA_KISS:
        setup_head_contact(s, x);
        if (!x->live) return;
        x->dur = hold ? 0.0f : loop ? loopDur : 2.1f / sp;
        x->block = x->dur > 0 ? fminf(x->dur * 0.75f, 1.6f) : 1.0f;
        break;
    case EA_PLACE: case EA_TOUCH: case EA_PAT: case EA_STROKE: case EA_POKE: case EA_STRIKE: case EA_KNOCK:
    case EA_PUSH: case EA_PULL: case EA_KICK: case EA_OPEN: case EA_CLOSE: {
        if ((act == EA_PLACE || act == EA_TOUCH) && head_eff(cmd->eff)) {
            setup_head_contact(s, x);
            if (!x->live) return;
            x->dur = hold ? 0.0f : 2.6f / sp;
            x->block = x->dur > 0 ? fminf(x->dur * 0.7f, 1.4f) : 1.0f;
            break;
        }
        if (act == EA_KICK && r->kind == ER_NONE) {
            x->chans = CH_LEGS;
            x->side = cmd->effSide == ES_LEFT ? 0 : 1;
            x->fadeIn = x->fadeOut = 0.05f;
            x->dur = 1.0f / sp;
            x->block = 0.7f;
            if (floor_low(a->post.kind) > 0.0f || a->post.kind == SP_CRAWL) feet_first(a, x);
            break;
        }
        setup_contact(s, x);
        if (!x->live) return;
        if (act == EA_KICK) feet_first(a, x);
        float base = act == EA_PLACE ? 1.6f : act == EA_TOUCH ? 1.3f : act == EA_PAT ? 1.8f : act == EA_STROKE ? 2.4f
                   : act == EA_POKE ? 1.2f : act == EA_STRIKE ? 1.0f : act == EA_KNOCK ? 1.6f : act == EA_PUSH ? 1.4f
                   : act == EA_PULL ? 1.6f : (act == EA_OPEN || act == EA_CLOSE) ? 2.0f : 1.1f;
        if (act == EA_PAT || act == EA_KNOCK) base += (act_count(x, 3) - 3) * 0.3f;
        x->dur = (hold && (act == EA_PLACE || act == EA_TOUCH || act == EA_PULL)) ? 0.0f : base / sp;
        if (loop) x->dur = loopDur;
        if (act == EA_STRIKE || act == EA_KICK) { x->fadeIn = 0.06f; x->fadeOut = 0.35f; }
        if (act == EA_POKE) { x->fadeIn = 0.42f / sp; x->fadeOut = 0.4f; }   /* (the hand has to get there first) */
        x->block = x->dur > 0 ? fminf(x->dur * 0.7f, 1.4f) : 0.6f;
        break;
    }
    case EA_HOLD: case EA_SHAKE: {
        if (carries(x)) {
            const StageActor *b = &s->actors[x->tactor];
            x->side = 2;
            x->chans = CH_ARMS;
            x->fadeIn = 0.4f / sp;
            x->fadeOut = 0.5f;
            x->dur = hold ? 0.0f : 4.0f;
            x->block = 1.5f;
            Vector3 bp = flatv(actor_joint(b, BONE_PELVIS)), dir = flatv(vsub(a->ch->position, bp));
            dir = vlen(dir) > 1e-3f ? vnorm(dir) : fwd_of(b->ch->yaw);
            Vector3 spot = find_spot(s, ai, bp, dir, 0.45f * a->ch->measure.s, -1);
            if (flat_dist(spot, a->ch->position) > 0.12f || !upright(a)) go_to(s, x, spot, yaw_to(spot, bp), true);
            break;
        }
        bool small = x->prop >= 0 && (s->props[x->prop].flags & (EMOTE_PROP_HOLD | EMOTE_PROP_CARRY));
        if (act == EA_SHAKE && x->prop < 0 && x->tactor < 0) {
            /* shake what's in hand, or what's being picked up */
            for (int h = 0; h < 2; h++)
                if (a->held[h] >= 0) x->prop = a->held[h];
            int pend = x->prop < 0 ? pending_pickup(s, ai, -1, false) : -1;
            if (pend >= 0) {
                wait_for_pickup(s, x, pend);
                x->chans = arm_chan(x->side);
                x->dur = loop ? loopDur : 1.8f / sp;
                x->fadeIn = 0.25f;
                x->block = 1.2f;
                break;
            }
            small = x->prop >= 0;
            if (!small) {
                x->cmd.action = EA_FIST;
                x->side = 1;
                x->chans = CH_ARM_R;
                x->dur = 1.8f;
                break;
            }
        }
        if (small && act == EA_SHAKE && s->props[x->prop].holder != ai && pending_pickup(s, ai, s->props[x->prop].castProp, false) >= 0) {
            /* "grabs the bottle and shakes it": the grab is already on its way */
            wait_for_pickup(s, x, pending_pickup(s, ai, s->props[x->prop].castProp, false));
            x->chans = arm_chan(x->side);
            x->dur = loop ? loopDur : 1.8f / sp;
            x->fadeIn = 0.25f;
            x->block = 1.2f;
            break;
        }
        if (small) {
            const EmoteStageProp *p = &s->props[x->prop];
            if (p->holder == ai) {
                x->side = p->hand;
                x->chans = arm_chan(x->side);
                x->dur = act == EA_SHAKE ? (loop ? loopDur : 1.8f / sp) : 0.5f;
                x->fadeIn = 0.25f;
                x->block = fminf(x->dur, 1.2f);
            } else if (p->holder < 0 && seated_far(s, x, prop_center(p))) {
                /* sitting, or sitting down in the same breath, and it's out of reach of the seat
                 * ("sits up and reaches for the mug", "picks up her mug and swirls it", the mug on
                 * the table across the room): not worth getting up for, and the text didn't say
                 * they did */
                x->live = false;
                return;
            } else if (act == EA_HOLD) {
                /* a pick-up is an act of its own; asked for ("picks up the box"), not implied by
                 * something else, so what comes next waits for it: "and carries it to the table"
                 * walks there with the box, not off before it's in hand */
                x->live = false;
                StageAct *pick = start_pickup(s, ai, x->prop, cmd);
                pick->cmd.implied = cmd->implied;
                return;
            } else {
                StageAct *pick = start_pickup(s, ai, x->prop, cmd);
                x->dep = act_idx(s, pick);
                x->wait |= WAIT_DEP;
                x->phase = 0;
                x->side = pick->side;
                x->chans = arm_chan(x->side);
                x->dur = loop ? loopDur : 1.8f / sp;
                x->fadeIn = 0.25f;
                x->block = 1.2f;
            }
            break;
        }
        setup_contact(s, x);
        if (!x->live) return;
        x->dur = act == EA_SHAKE ? (loop ? loopDur : 1.8f / sp) : hold ? 0.0f : 2.5f;
        x->block = 0.8f;
        break;
    }
    case EA_HUG:
        if (x->tactor < 0) {
            x->cmd.action = EA_ARMS;
            x->cmd.arms = EAR_HUG_SELF;
            x->side = 2;
            x->chans = CH_ARMS;
            x->dur = hold ? 0.0f : 3.0f;
            break;
        }
        x->tpart = EP_BACK;
        x->side = 2;
        x->chans = CH_ARMS | CH_TORSO;
        x->fadeIn = 0.6f / sp;
        x->fadeOut = 0.6f;
        x->dur = hold ? 0.0f : 3.0f / sp;
        x->block = 1.6f;
        {
            /* "pulls her into a hug" when she's sitting on a crate: she comes up into it (unless
             * they're both down: a hug side by side on the bench) */
            StageActor *b = &s->actors[x->tactor];
            bool aDown = a->post.kind != SP_STAND && !a->hasGoal;
            if ((b->post.kind == SP_SIT || b->post.kind == SP_SIT_FLOOR || b->post.kind == SP_CROUCH) && !b->hasGoal && !aDown) {
                EmoteCmd up = plain_cmd(b->cast, EA_STAND, EM_HOLD);
                up.implied = true;
                start_cmd(s, &up);
            }
        }
        {
            const StageActor *b = &s->actors[x->tactor];
            Vector3 dir = vnorm(flatv(vsub(a->ch->position, b->ch->position)));
            /* (up against the wall already: from there, the other one is close enough) */
            if (on_wall(a) && !a->hasGoal && flat_dist(a->ch->position, b->ch->position) < 0.6f * a->ch->measure.s) break;
            if (on_wall(b) && !b->hasGoal) dir = fwd_of(b->ch->yaw);
            Vector3 spot = vadd(flatv(b->ch->position), vmul(dir, 0.36f * a->ch->measure.s));
            go_to(s, x, spot, yaw_to(spot, b->ch->position), true);
        }
        break;
    case EA_HANDSHAKE:
        if (x->tactor < 0) {
            x->cmd.action = EA_OFFER_HAND;
            x->side = 1;
            x->chans = CH_ARM_R;
            x->dur = 2.4f;
            break;
        }
        x->side = 1;
        x->chans = CH_ARM_R;
        x->fadeIn = 0.45f;
        x->fadeOut = 0.45f;
        x->dur = 2.6f / sp;
        x->block = 2.0f;
        {
            const StageActor *b = &s->actors[x->tactor];
            float d = flat_dist(a->ch->position, b->ch->position);
            if (d > 0.95f || d < 0.55f) {
                Vector3 dir = vnorm(flatv(vsub(a->ch->position, b->ch->position)));
                Vector3 spot = vadd(flatv(b->ch->position), vmul(dir, 0.78f * a->ch->measure.s));
                go_to(s, x, spot, yaw_to(spot, b->ch->position), true);
            } else {
                go_to(s, x, a->ch->position, yaw_to(a->ch->position, b->ch->position), true);
            }
        }
        break;
    case EA_GIVE: {
        int kind = cmd->obj.kind == ER_PROP ? cmd->obj.id : -1;
        int pi = kind >= 0 ? find_prop(s, kind, ai, true) : -1;
        if (pi < 0)
            for (int h = 0; h < 2; h++)
                if (a->held[h] >= 0) pi = a->held[h];
        int pend = pending_pickup(s, ai, kind, false);
        if (pi < 0 && pend >= 0) pi = s->acts[pend].prop;
        if (x->tactor < 0 && x->prop >= 0 && pi < 0) pi = x->prop;   /* "hands over the mug" */
        x->prop = pi;
        if (x->tactor < 0) {
            int who = a->addressee >= 0 ? a->addressee : s->focus != ai ? s->focus : -1;
            x->tactor = who;
        }
        if (x->tactor < 0 || pi < 0) {
            x->cmd.action = EA_OFFER_HAND;
            x->side = 1;
            x->chans = CH_ARM_R;
            x->dur = 2.4f;
            x->fadeIn = 0.35f;
            break;
        }
        x->fadeIn = 0.5f / sp;
        x->fadeOut = 0.5f;
        x->dur = 2.0f / sp;
        x->block = 1.6f;
        if (pend >= 0 && s->acts[pend].prop == pi) {
            wait_for_pickup(s, x, pend);
        } else if (s->props[pi].holder != ai) {
            StageAct *pick = start_pickup(s, ai, pi, cmd);
            x->dep = act_idx(s, pick);
            x->wait |= WAIT_DEP;
            x->phase = 0;
            x->side = pick->side;
        } else {
            x->side = s->props[pi].hand;
        }
        x->chans = arm_chan(x->side);
        x->sub = 0;
        break;
    }
    case EA_THROW: {
        /* what's thrown: the one named, else what's in hand, else what's being picked up */
        int kind = cmd->obj.kind == ER_PROP ? cmd->obj.id : -1;
        int tprop = x->prop;
        int pi = kind >= 0 ? find_prop(s, kind, ai, true) : -1;
        for (int h = 0; h < 2 && pi < 0; h++)
            if (a->held[h] >= 0 && a->held[h] != tprop) pi = a->held[h];
        int pend = pending_pickup(s, ai, kind, false);
        if (pi < 0 && pend >= 0) pi = s->acts[pend].prop;
        if (pi < 0 || pi == tprop || !(s->props[pi].flags & (EMOTE_PROP_HOLD | EMOTE_PROP_CARRY))) { x->live = false; return; }
        x->fadeIn = 0.3f / sp;
        x->fadeOut = 0.4f;
        x->dur = 1.3f / sp;
        x->block = 1.0f;
        if (pend >= 0 && s->acts[pend].prop == pi) {
            wait_for_pickup(s, x, pend);
        } else if (s->props[pi].holder != ai) {
            StageAct *pick = start_pickup(s, ai, pi, cmd);
            x->dep = act_idx(s, pick);
            x->wait |= WAIT_DEP;
            x->phase = 0;
            x->side = pick->side;
        } else {
            x->side = s->props[pi].hand;
        }
        x->obj = pi;
        x->prop = tprop;
        x->chans = arm_chan(x->side);
        x->sub = 0;
        break;
    }
    case EA_POUR: {
        /* from the bottle named or in hand (or the nearest one), into the cup named, if any */
        int tgt = x->prop;
        int kind = cmd->obj.kind == ER_PROP ? cmd->obj.id : -1;
        int pi = kind >= 0 ? find_prop(s, kind, ai, true) : -1;
        if (pi == tgt) pi = -1;
        for (int h = 0; h < 2 && pi < 0; h++)
            if (a->held[h] >= 0 && a->held[h] != tgt) pi = a->held[h];
        int pend = pi < 0 ? pending_pickup(s, ai, -1, false) : -1;
        if (pend >= 0 && s->acts[pend].prop == tgt) pend = -1;
        if (pi < 0 && pend < 0) {
            float best = 4.5f;
            for (int i = 0; i < s->propCount; i++) {
                const EmoteStageProp *p = &s->props[i];
                if (i == tgt || !(p->flags & EMOTE_PROP_HOLD) || p->holder >= 0 || p->half.y < 0.1f) continue;
                float d = flat_dist(p->pos, a->ch->position);
                if (d < best) { best = d; pi = i; }
            }
        }
        if (pi < 0 && pend < 0) { x->live = false; return; }
        x->dur = (hold ? 4.0f : 3.0f) / sp;
        x->fadeIn = 0.45f / sp;
        x->fadeOut = 0.5f;
        x->block = x->dur * 0.75f;
        if (pend >= 0) {
            wait_for_pickup(s, x, pend);
            pi = x->prop;
        } else if (s->props[pi].holder != ai) {
            StageAct *pick = start_pickup(s, ai, pi, cmd);
            x->dep = act_idx(s, pick);
            x->wait |= WAIT_DEP;
            x->phase = 0;
            x->side = pick->side;
        } else {
            x->side = s->props[pi].hand;
        }
        if (x->side == 2) x->side = 1;
        x->obj = pi;
        x->prop = tgt;
        x->chans = arm_chan(x->side);
        break;
    }
    case EA_RELEASE: {
        int kind = cmd->obj.kind == ER_PROP ? cmd->obj.id : -1;
        int pi = -1;
        for (int h = 0; h < 2; h++)
            if (a->held[h] >= 0 && (kind < 0 || s->props[a->held[h]].castProp == kind)) pi = a->held[h];
        if (pi < 0 && x->prop >= 0 && s->props[x->prop].holder == ai) { pi = x->prop; x->prop = -1; }
        int pend = pi < 0 ? pending_pickup(s, ai, kind, false) : -1;
        if (pend >= 0) {
            /* "turns the mug in his fingers and sets it down": once it's in hand, back where it
             * stood (on the table it was taken from) */
            int it = s->acts[pend].prop;
            int under = prop_under(s, it);
            wait_for_pickup(s, x, pend);
            x->obj = it;
            x->prop = under;
            x->chans = arm_chan(x->side == 2 ? 1 : x->side);
            x->fadeIn = 0.45f / sp;
            x->fadeOut = 0.45f;
            x->dur = 1.4f / sp;
            x->block = 1.1f;
            break;
        }
        if (pi < 0) {
            /* letting go of someone; with no one named ("then lets go", "draws his hand back"), of
             * whoever they hold, or else have a hand on, or else of themselves ("lowers her hand"
             * from her mouth); and with none of that, it's their own hand they pull out of someone
             * else's */
            int mine = 0;
            if (x->tactor >= 0) {
                for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++)
                    if (s->acts[i].live && s->acts[i].actor == ai && s->acts[i].tactor == x->tactor && &s->acts[i] != x) {
                        mine += (s->acts[i].chans & CH_ARMS) != 0 && !s->acts[i].reaction;
                        act_end(s, &s->acts[i], 0.4f);
                    }
            }
            for (int pass = 0; pass < 2 && !mine && x->tactor < 0; pass++)
                for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
                    StageAct *o = &s->acts[i];
                    if (o == x || !o->live || o->ending || o->reaction || o->actor != ai || o->tactor < 0 || o->tactor == ai || o->eff != EP_HAND || carries(o)) continue;
                    EmoteAction oa = o->cmd.action;
                    if (pass ? oa != EA_PLACE && oa != EA_STROKE && oa != EA_TOUCH : oa != EA_HOLD) continue;
                    act_end(s, o, 0.4f);
                    mine++;
                }
            if (!mine && (x->tactor < 0 || x->tactor == ai))
                for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
                    StageAct *o = &s->acts[i];
                    if (o == x || !o->live || o->actor != ai || !on_self(o)) continue;
                    act_end(s, o, 0.4f);
                    mine++;
                }
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !mine; i++) {
                StageAct *o = &s->acts[i];
                if (o->live && !o->ending && !o->reaction && o->cmd.action == EA_HOLD && o->tactor == ai && o->actor != ai && !carries(o) &&
                    (x->tactor < 0 || o->actor == x->tactor) && arm_part(o->tpart))
                    act_end(s, o, 0.4f);
            }
            x->live = false;
            return;
        }
        x->obj = pi;
        x->side = s->props[pi].hand;
        x->chans = arm_chan(x->side);
        if (cmd->intensity > 1.3f) sp *= 1.6f;   /* slammed down */
        x->fadeIn = 0.45f / sp;
        x->fadeOut = 0.45f;
        x->dur = 1.4f / sp;
        x->block = 1.1f;
        /* where it goes: the named surface, else the nearest one, else the floor */
        int surf = x->prop >= 0 && (s->props[x->prop].flags & (EMOTE_PROP_SURFACE | EMOTE_PROP_SEAT)) ? x->prop : -1;
        bool floor = r->kind == ER_SURFACE && r->id == EMS_FLOOR;
        if (surf < 0 && !floor) {
            surf = nearest_prop_with(s, ai, EMOTE_PROP_SURFACE, 1.6f, true);
            if (surf >= 0 && s->props[surf].top > 1.2f) surf = -1;
        }
        x->prop = surf;
        if (surf < 0) {
            x->point = vadd(flatv(a->ch->position), vmul(fwd_of(a->ch->yaw), 0.38f));
            x->normal = v3(0, 1, 0);
            x->hasPoint = true;
        } else {
            const EmoteStageProp *p = &s->props[surf];
            Vector3 c = prop_top(p, a->ch->position, 0.12f);
            Vector3 sh = actor_joint(a, RIG_UPPER[x->side == 2 ? 1 : x->side]);
            /* (from a seat, a lean over the table does it, as it does to pick one up) */
            bool lean = seat_now(s, x) >= 0 && !a->hasGoal && !seated_far(s, x, c);
            if (!lean && Vector3Distance(sh, c) > rig_arm_reach(a->ch) * 0.92f) {
                Vector3 dir = vnorm(flatv(vsub(a->ch->position, c)));
                Vector3 edge = prop_side(p, a->ch->position, c.y, NULL);
                Vector3 spot = vadd(flatv(edge), vmul(dir, 0.34f * a->ch->measure.s));
                if (!spot_ok(s, ai, spot, surf)) spot = find_spot(s, ai, p->pos, dir, fmaxf(p->half.x, p->half.z) + 0.34f, surf);
                go_to(s, x, spot, yaw_to(spot, c), true);
            }
        }
        break;
    }
    /* ---------------------------------------------------------------- postures */
    case EA_STAND:
        x->chans = CH_POSTURE;
        x->dur = 0.0f;
        x->block = 0.9f;
        /* "climbs onto the table", "stands on the crate": to its edge, and up */
        if (cmd->rel == EREL_ON && x->prop >= 0 && stands_on(&s->props[x->prop])) {
            const EmoteStageProp *p = &s->props[x->prop];
            if (a->top == x->prop + 1 && !a->hop.on) { x->live = false; return; }
            Vector3 n, e = prop_side(p, a->ch->position, 0.0f, &n);
            Vector3 spot = find_spot(s, ai, flatv(e), n, 0.24f * a->ch->measure.s, x->prop);
            go_to(s, x, spot, yaw_to(spot, flatv(e)), true);
            x->block = 1.2f;
        } else if (a->top && (cmd->rel == EREL_DOWN || x->prop == a->top - 1)) {
            /* "hops down" */
            hop_down(s, ai, audience(s, ai), sp > 1.15f);
            x->dur = a->hop.dur;
        }
        break;
    case EA_SIT:
        /* "he's seated just right" of someone already astride, or sat: where they are already */
        if (x->tactor < 0 && x->prop < 0 && cmd->obj.kind == ER_NONE && cmd->target.kind == ER_NONE && !a->hasGoal &&
            (a->post.kind == SP_STRADDLE || a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR)) {
            x->live = false;
            return;
        }
        /* "settling onto the mattress" by someone sat on that bed already: where they are */
        if (x->prop >= 0 && x->tactor < 0 && cmd->rel == EREL_NONE && cmd->obj.kind == ER_NONE && !a->hasGoal &&
            a->post.kind == SP_SIT && a->post.prop == x->prop) {
            x->live = false;
            return;
        }
        x->chans = CH_POSTURE;
        setup_sit(s, x);
        if (x->post.prop < 0) after_walk(s, x);
        x->block = 1.1f / sp;
        break;
    case EA_KNEEL: case EA_CROUCH: case EA_COWER: case EA_CRAWL:
        x->chans = CH_POSTURE;
        /* kneeling is on both knees, unless the text says one ("drops to one knee": eff=knee.r) */
        x->post.kind = act == EA_KNEEL ? ((cmd->eff == EP_KNEE && (cmd->effSide == ES_LEFT || cmd->effSide == ES_RIGHT)) ? SP_KNEEL : SP_KNEEL2)
                     : act == EA_CROUCH ? SP_CROUCH : act == EA_COWER ? SP_COWER : SP_CRAWL;
        x->post.prop = -1;
        /* (in front of someone lying on the bed: up on it, between their legs) */
        int kby = -1, kp = act == EA_KNEEL && (cmd->rel != EREL_FRONT || x->tactor >= 0) ? kneel_on(s, x, &kby) : -1;
        Vector3 kspot = a->ch->position;
        float kyaw = a->ch->yaw;
        if (kp >= 0 && kneel_spot(s, x, kp, kby, &kspot, &kyaw)) {
            /* up on it: on both knees, at its height */
            x->post.kind = SP_KNEEL2;
            x->post.prop = kp;
            x->prop = kp;
            x->post.height = s->props[kp].pos.y + s->props[kp].top;
            if (kby >= 0) x->tactor = kby;
            go_to(s, x, kspot, kyaw, true);
        } else if (act == EA_CRAWL && (x->tactor >= 0 || x->prop >= 0 || r->kind == ER_DIR)) {
            /* crawl somewhere: get down first, then go (handled on run) */
            x->sub = 1;
        } else if (x->prop >= 0 && x->tactor < 0 && act != EA_COWER) {
            /* "drops to her knees in front of the table": right at its edge, facing it (as close
             * as the body's reach in front allows) */
            const EmoteStageProp *p = &s->props[x->prop];
            float front = 0.35f, back, side;
            floor_extent(x->post.kind, &front, &back, &side);
            float sc = a->ch->measure.s, want = (front + 0.07f) * sc;
            Vector3 n, e = prop_side(p, a->ch->position, 0.0f, &n);
            float yaw = atan2f(-n.x, -n.z);
            if (fabsf(prop_dist(p, a->ch->position) - want) > 0.12f || fabsf(wrapf(yaw - a->ch->yaw)) > 25.0f * DEG2RAD) {
                Vector3 spot = find_spot(s, ai, flatv(e), n, want, x->prop);
                go_to(s, x, spot, yaw_to(spot, flatv(e)), true);
            }
        } else if (x->tactor >= 0 && act != EA_COWER && act != EA_CRAWL && cmd->rel == EREL_FRONT) {
            /* "kneels in front of her": right there, on the line she faces, facing her (as close
             * as the text says) */
            const StageActor *b = &s->actors[x->tactor];
            float sc = a->ch->measure.s, d = (cmd->near > 0.0f ? cmd->near : 0.6f) * sc;
            Vector3 tp = flatv(b->ch->position);
            /* someone sitting is where their feet are: in front of them is from their hips, close
             * in between their knees (as the text says, or near enough to touch) */
            if (b->post.kind == SP_SIT || b->post.kind == SP_SIT_FLOOR) {
                tp = flatv(actor_joint(b, BONE_PELVIS));
                d = (cmd->near > 0.0f ? fmaxf(cmd->near, 0.42f) : 0.72f) * sc;
            }
            Vector3 spot = direct_spot(s, ai, x->tactor, tp, fwd_of(b->ch->yaw), d, -1);
            float yaw = yaw_to(spot, tp);
            if (flat_dist(spot, a->ch->position) > 0.08f * sc || fabsf(wrapf(yaw - a->ch->yaw)) > 0.3f)
                go_to(s, x, spot, yaw, true);
        } else if ((x->tactor >= 0 || x->prop >= 0) && act != EA_COWER) {
            Vector3 tp = x->tactor >= 0 ? s->actors[x->tactor].ch->position : s->props[x->prop].pos;
            float rad = x->prop >= 0 ? fmaxf(s->props[x->prop].half.x, s->props[x->prop].half.z) : 0.25f;
            float want = (act == EA_KNEEL ? 0.6f : 0.42f) * a->ch->measure.s + rad, slack = 0.3f;
            /* "kneels at her side" while she sits: by her, where her lap is, not a step off */
            if (x->tactor >= 0 && x->prop < 0 && s->actors[x->tactor].post.kind == SP_SIT) {
                tp = flatv(actor_joint(&s->actors[x->tactor], BONE_PELVIS));
                slack = 0.12f;
            }
            if (flat_dist(tp, a->ch->position) > want + slack) {
                Vector3 dir = vnorm(flatv(vsub(a->ch->position, tp)));
                Vector3 spot = find_spot(s, ai, tp, dir, want, x->prop);
                go_to(s, x, spot, yaw_to(spot, tp), true);
            }
        }
        if (x->sub != 1) after_walk(s, x);
        x->block = act == EA_CRAWL ? 1.3f : 0.9f / sp;
        break;
    case EA_LIE:
        x->chans = CH_POSTURE;
        setup_lie(s, x);
        if (x->post.prop < 0) after_walk(s, x);
        x->block = 2.0f / sp;
        break;
    case EA_LEAN: case EA_SLUMP: {
        bool torso = r->kind == ER_DIR || (r->kind == ER_NONE && act == EA_LEAN);
        if (act == EA_SLUMP && r->kind == ER_NONE) {
            if (!upright(a) && a->post.kind != SP_LEAN_BACK) {
                /* slump where you sit */
                StagePostureState ps = a->post;
                ps.slouch = 1.0f;
                set_posture(a, ps, 0.8f);
                a->prevPost = a->post;
                a->prevPost.slouch = 0.0f;
                x->chans = CH_POSTURE;
                x->dur = 0.0f;
                x->block = 0.6f;
                x->sub = 2;
                break;
            }
            torso = true;
        }
        /* "leans back on the bench", "leans forward on the stool, elbows on his knees", "leans
         * back against the wall" from a seat: still sitting, the back against it or the body over
         * the knees (getting up to lean on something is "gets up and leans") */
        /* ...and the same while still on the way to the seat ("sits on the bench beside you,
         * leaning forward with her elbows on the table"): the sitting does it, once there */
        StageAct *sitting = NULL;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && act == EA_LEAN && !sitting; i++) {
            StageAct *o = &s->acts[i];
            if (o != x && o->live && !o->ending && o->actor == x->actor && o->cmd.action == EA_SIT &&
                (o->chans & CH_POSTURE) && (o->post.kind == SP_SIT || o->post.kind == SP_SIT_FLOOR))
                sitting = o;
        }
        /* "leans toward her just enough", from a stool with her across the room: forward in the
         * seat, not up and over to her */
        bool farSeat = act == EA_LEAN && x->tactor >= 0 && x->tactor != ai && !sitting && cmd->mode != EM_HOLD &&
                       (a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR) && posed(a) && !a->hasGoal &&
                       flat_dist(actor_joint(a, BONE_PELVIS), actor_joint(&s->actors[x->tactor], BONE_PELVIS)) > 0.95f * a->ch->measure.s;
        if (act == EA_LEAN && (x->tactor < 0 || farSeat) && (sitting || a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR)) {
            int seat = sitting ? sitting->post.prop : a->post.prop;
            bool here = farSeat || r->kind == ER_NONE || r->kind == ER_DIR || r->kind == ER_SURFACE || x->prop == seat;
            bool ahead = farSeat || cmd->rel == EREL_FRONT || cmd->eff == EP_ELBOW || cmd->eff == EP_FOREARM ||
                         (r->kind == ER_DIR && (r->id == ED_FORWARD || r->id == ED_DOWN || r->id == ED_CLOSER));
            if (!here && x->prop >= 0 && !farSeat) {
                const EmoteStageProp *p = &s->props[x->prop];
                Vector3 hip = sitting ? sitting->post.anchor : actor_joint(a, BONE_PELVIS);
                here = prop_dist(p, hip) < (sitting ? 1.2f : 0.9f) * a->ch->measure.s;
                ahead |= p->top >= 0.65f ||
                         (!sitting && Vector3DotProduct(flatv(vsub(prop_center(p), hip)), fwd_of(a->ch->yaw)) > 0.0f);
            }
            /* tipped at the hips, forward over the knees or back ("leans back slightly" less);
             * with someone's face in the lap, only the back rounds over them (the hips stay
             * where the face is) */
            float lean = (ahead ? 1.0f : -0.7f) * fminf(act_I(x), 1.3f);
            bool lap = false;
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !lap; i++) {
                const StageAct *o = &s->acts[i];
                lap = o->live && !o->ending && o->tactor == x->actor && head_contact(o);
            }
            /* (a sitting that's done, held on: they're in the seat, so it's now) */
            bool onWay = sitting && !(sitting->phase == 1 && a->post.kind == sitting->post.kind &&
                                      a->post.prop == sitting->post.prop && a->postT >= a->postDur);
            if (here && onWay) {
                if (lap) sitting->post.slouch = ahead ? 1.0f : -0.7f;
                else sitting->post.lean = lean;
                x->live = false;
                return;
            }
            if (here && lap) {
                StagePostureState ps = a->post;
                ps.slouch = ahead ? 1.0f : -0.7f;
                set_posture(a, ps, 0.8f);
                a->prevPost = a->post;
                a->prevPost.slouch = 0.0f;
                x->chans = CH_POSTURE;
                x->dur = 0.0f;
                x->block = 0.6f;
                x->sub = 2;
                break;
            }
            if (here) {
                StagePostureState ps = a->post;
                /* a lean for a moment ("leans closer, her breath on your lips") and back as she
                 * was; one that's held stays */
                x->unlean = !hold;
                x->lean0 = ps.lean;
                ps.lean = lean;
                set_posture(a, ps, 0.8f);
                a->prevPost = a->post;
                a->prevPost.lean = x->lean0;
                x->chans = CH_POSTURE;
                x->dur = hold ? 0.0f : 2.6f / sp;
                x->block = 0.6f;
                x->sub = 2;
                break;
            }
        }
        if (act == EA_LEAN && r->kind == ER_NONE) {
            Vector3 pt, n;
            bool door;
            if (wall_near(s, actor_joint(a, BONE_CHEST), 1.2f, &pt, &n, &door)) torso = false;
        }
        if (x->tactor >= 0) {
            /* leaning on someone: close, a hand on their shoulder */
            x->cmd.action = EA_PLACE;
            x->cmd.target.part = EP_SHOULDER;
            setup_contact(s, x);
            if (!x->live) return;
            x->dur = hold ? 0.0f : 2.5f;
            x->chans |= CH_TORSO;
            break;
        }
        if (torso) {
            x->chans = CH_TORSO;
            x->fadeIn = 0.5f / sp;
            x->fadeOut = 0.6f;
            x->dur = hold || act == EA_SLUMP ? 0.0f : 3.0f;
            x->block = 0.5f;
            break;
        }
        x->chans = CH_POSTURE;
        setup_lean(s, x);
        if (!x->live) return;
        x->block = 1.0f;
        break;
    }
    /* ---------------------------------------------------------------- moving */
    case EA_MOVE: case EA_APPROACH: case EA_RETREAT: {
        /* "shifts a little closer to the fire", from the floor, with no fire in the room: nowhere
         * to go, so no getting up to go there */
        if (r->kind == ER_PROP && x->prop < 0 && !upright(a) && a->post.prop < 0 && (act == EA_MOVE || act == EA_APPROACH)) {
            x->live = false;
            return;
        }
        /* "has gone still by the crate", said of someone sitting on the floor a step from it:
         * where she is already */
        if (act == EA_MOVE && cmd->rel == EREL_NEXT_TO && x->prop >= 0 && x->tactor < 0 && !upright(a) && posed(a) && !a->hasGoal &&
            a->post.prop < 0 && (a->post.kind == SP_SIT_FLOOR || a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2 || a->post.kind == SP_LIE) &&
            prop_dist(&s->props[x->prop], a->ch->position) < 1.0f * a->ch->measure.s) {
            x->live = false;
            return;
        }
        /* "steps right up to your face", you bent over the end of a long table: no
         * standing across it from there, so up on it, on the knees in front of the face */
        /* (the same when they're to take him in their mouth just then: "her lips close around him") */
        bool mouthOn = false;
        for (int i = 0; i < s->script.count && act == EA_MOVE && cmd->rel == EREL_FRONT && x->tactor >= 0; i++) {
            const EmoteCmd *k = &s->script.cmds[i];
            mouthOn |= k->group == cmd->group && k->action == EA_KISS && k->mode == EM_HOLD && k->actor == s->actors[x->tactor].cast &&
                       k->target.kind == ER_ACTOR && k->target.id == a->cast && (k->target.part == EP_GROIN || k->target.part == EP_HIP);
        }
        /* (already up there at the face: no getting down to stand across the table instead) */
        if (act == EA_MOVE && cmd->rel == EREL_FRONT && x->tactor >= 0 && x->tactor != ai && (head_part_of(r->part) || mouthOn) &&
            posed(a) && (a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2) && a->post.prop >= 0 &&
            a->post.prop == s->actors[x->tactor].post.prop && s->actors[x->tactor].post.kind == SP_LEAN_HANDS) {
            x->live = false;
            return;
        }
        if (act == EA_MOVE && cmd->rel == EREL_FRONT && x->tactor >= 0 && x->tactor != ai &&
            (head_part_of(r->part) || mouthOn) && across_table(s, x->tactor) > 0.75f * a->ch->measure.s &&
            kneel_up_ok(&s->props[s->actors[x->tactor].post.prop]) && upright(a)) {
            EmoteCmd kc = *cmd;
            kc.action = EA_KNEEL;
            kc.rel = EREL_ON;
            kc.near = 0.0f;
            x->live = false;
            start_cmd(s, &kc);
            return;
        }
        Vector3 spot;
        float yaw;
        bool keep;
        bool byDoor = act == EA_MOVE && r->kind == ER_SURFACE && r->id == EMS_DOOR;
        /* "she leaves, and he follows her": out after her */
        bool after = act == EA_MOVE && cmd->rel == EREL_BEHIND && x->tactor >= 0 && leaving(s, x->tactor);
        if (after || (byDoor && cmd->rel == EREL_PAST)) {
            if (a->gone == 1 || a->gone == 2) { x->live = false; return; }
            if (!door_at(s, a->ch->position, &a->doorPt, &a->doorN)) {
                /* (outdoors: off, away from everyone) */
                EmoteCmd q = plain_cmd(cmd->actor, EA_RETREAT, EM_ONCE);
                q.intensity = 2.0f;
                q.speed = cmd->speed;
                x->live = false;
                start_cmd(s, &q);
                return;
            }
            x->cmd.rel = EREL_PAST;
            x->cmd.target = (EmoteRef){ ER_SURFACE, EMS_DOOR, EP_NONE, ES_ANY, false };
            x->tactor = -1;
            go_to(s, x, vadd(a->doorPt, vmul(a->doorN, 0.45f)), atan2f(-a->doorN.x, -a->doorN.z), true);
            a->speedMul = clampf(sp, 0.5f, 2.2f);
            x->dur = 0.05f;
            x->block = 0.0f;
            x->fadeIn = x->fadeOut = 0.05f;
            break;
        }
        if (byDoor && cmd->rel == EREL_FRONT) {
            /* "comes back in": through the door if they'd gone, else (they're here) a step in */
            if (a->gone == 2 || a->gone == 1) {
                if (a->gone == 1) a->gone = 3;
                come_back(a);
                x->live = false;
                return;
            }
            x->cmd.rel = EREL_NONE;
            x->cmd.target = (EmoteRef){ ER_DIR, ED_FORWARD, EP_NONE, ES_ANY, false };
        }
        /* "she breaks away", "pulls back", with her back against the wall: there's no back to step,
         * it's her face that comes away (a kiss ends) */
        if (act == EA_RETREAT && act_I(x) < 1.5f && !a->hasGoal && on_wall(a) && x->prop < 0 && close_to(s, ai, 1.0f)) {
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
                StageAct *o = &s->acts[i];
                if (o != x && o->live && !o->ending && o->actor == ai && head_contact(o)) act_end(s, o, 0.3f);
            }
            x->live = false;
            return;
        }
        if (!move_spot(s, x, &spot, &yaw, &keep)) { x->live = false; return; }
        /* "crouches close behind her": the crouch, started in the same breath, is for when they're there */
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            StageAct *o = &s->acts[i];
            if (o == x || !o->live || o->ending || o->actor != ai || o->play != x->play || o->phase || o->age > 0.0f || o->wait ||
                !(o->chans & CH_POSTURE) || floor_low(o->post.kind) <= 0.0f || o->post.prop >= 0)
                continue;
            o->dep = act_idx(s, x);
            o->wait |= WAIT_WALK;
        }
        /* a boot up on the bench, and leaning in closer to someone right there: from where they are */
        if (act == EA_APPROACH && x->tactor >= 0 && flat_dist(a->ch->position, s->actors[x->tactor].ch->position) < 1.0f * a->ch->measure.s)
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
                const StageAct *o = &s->acts[i];
                if (o != x && o->live && !o->ending && o->actor == ai && o->eff == EP_FOOT && o->prop >= 0 && o->cmd.mode == EM_HOLD) {
                    x->live = false;
                    return;
                }
            }
        go_to(s, x, spot, yaw, true);
        a->goalKeepFacing = keep;
        if (cmd->rel == EREL_BEHIND && x->tactor >= 0) a->behind = x->tactor + 1;
        a->speedMul = clampf(sp, 0.5f, 2.2f);
        x->dur = 0.05f;
        x->block = 0.0f;
        x->fadeIn = x->fadeOut = 0.05f;
        break;
    }
    case EA_PACE: case EA_CIRCLE: {
        x->chans = CH_LOCO;
        x->fadeIn = x->fadeOut = 0.05f;
        x->dur = mode == EM_ONCE ? 0.0f : loopDur;
        x->block = 1.5f;
        x->center = a->ch->position;
        if (act == EA_CIRCLE) {
            Vector3 c = a->ch->position;
            if (x->tactor >= 0) c = s->actors[x->tactor].ch->position;
            else if (x->prop >= 0) c = s->props[x->prop].pos;
            else c = vadd(a->ch->position, vmul(fwd_of(a->ch->yaw), 0.8f));
            x->center = c;
            x->radius = clampf(flat_dist(c, a->ch->position), 0.9f, 1.6f);
            /* (round someone close: "steps around you, his wing nearly brushing your shoulder") */
            if (cmd->near > 0.0f && x->tactor >= 0) x->radius = clampf(cmd->near * a->ch->measure.s + 0.25f, 0.5f, 1.6f);
            x->ang = atan2f(a->ch->position.x - c.x, a->ch->position.z - c.z);
        } else {
            x->radius = 1.2f * act_I(x);
            x->ang = a->ch->yaw + PI * 0.5f;
        }
        x->sub = 0;
        a->speedMul = clampf(sp * 0.85f, 0.4f, 2.0f);
        /* (the steps are short ones, which someone kneeling would take on their knees) */
        if (a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2) set_posture(a, standing(), 0.9f * rise_time(a));
        break;
    }
    case EA_PIECE: {
        const EmotePiece *pc = emote_piece_get(cmd->ext);
        if (!pc) { x->live = false; return; }
        /* feet swing from a seat; on their feet, it's a shift of the weight */
        if (!strcmp(pc->name, "kick_feet") && a->post.kind == SP_STAND && !seat_next(s, x)) {
            EmoteCmd lc = *cmd;
            lc.action = EA_SWAY;
            lc.intensity *= 0.5f;
            x->live = false;
            start_cmd(s, &lc);
            return;
        }
        /* the same piece again ("lets her thighs fall apart ... wider"): it takes over from the one
         * going, rather than adding on to it (an added piece twice is twice as far) */
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            StageAct *o = &s->acts[i];
            if (o != x && o->live && !o->ending && o->actor == ai && o->cmd.action == EA_PIECE &&
                (o->cmd.ext == cmd->ext || (legs_piece(o->cmd.ext) && legs_piece(cmd->ext))))
                act_end(s, o, 0.3f);
        }
        /* (the sword put away: not pointed at anyone any more) */
        if (named_piece(cmd->ext, "sheathe_blade"))
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
                StageAct *o = &s->acts[i];
                if (o != x && o->live && !o->ending && o->actor == ai && (o->cmd.action == EA_POINT || (o->cmd.action == EA_PIECE && named_piece(o->cmd.ext, "draw_blade"))))
                    act_end(s, o, 0.4f);
            }
        x->side = cmd->effSide == ES_LEFT ? 0 : 1;
        x->chans = piece_chans(pc, x->side);
        if (pc && !strcmp(pc->name, "stand_tall")) straighten(s, ai);
        x->fadeIn = fmaxf(pc->fade, 0.02f) / sp;
        x->fadeOut = fmaxf(pc->fade, 0.02f);
        int n = act_count(x, 1);
        x->dur = hold ? 0.0f : loop ? loopDur : pc->length * (float)n / sp;
        x->block = fminf(pc->length * (float)n / sp * 0.75f, 2.0f);
        if (pc->walk[0]) {   /* as long as the walk (step_act ends it) */
            x->chans &= ~(CH_ARMS | CH_LEGS | CH_FACE);
            x->dur = 0.0f;
            x->block = 0.0f;
        }
        break;
    }
    default:
        x->live = false;
        return;
    }
    if (!x->live) return;
    if (x->dur > 0.0f && x->block > x->dur) x->block = x->dur;
    /* going up to someone, their eyes go there, off whoever they were on ("flicks a hand toward
     * her, then steps closer to you") */
    if ((act == EA_APPROACH || (act == EA_MOVE && (cmd->rel == EREL_TO || cmd->rel == EREL_FRONT))) && x->tactor >= 0 && a->hasGoal)
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            StageAct *o = &s->acts[i];
            if (o != x && o->live && !o->ending && o->actor == ai && o->cmd.action == EA_LOOK && o->tactor >= 0 &&
                o->tactor != x->tactor && o->dur <= 0.0f && (o->play != x->play || o->cmd.group < cmd->group))
                act_end(s, o, 0.4f);
        }
    /* a moment's sigh, laugh or flinch from someone whose mouth is held on someone (a kiss
     * that goes on, a mouth on them in a position): it doesn't take the mouth off them */
    if (x->dur > 0.0f && !(x->chans & (CH_LOCO | CH_POSTURE | CH_ARMS | CH_LEGS)))
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            const StageAct *o = &s->acts[i];
            if (o != x && o->live && !o->ending && o->actor == ai && (o->chans & x->chans) && head_contact(o) &&
                o->dur <= 0.0f) {
                x->live = false;
                return;
            }
        }
    /* a foot on someone whose face is in your lap: there's no way under them to there; nor
     * leaning in to them (down after their face, folded over them) */
    if ((x->eff == EP_FOOT || x->cmd.action == EA_LEAN) && x->tactor >= 0)
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            const StageAct *o = &s->acts[i];
            if (o != x && o->live && !o->ending && o->actor == x->tactor && o->tactor == ai && head_contact(o) &&
                (x->eff == EP_FOOT || o->tpart >= EP_STOMACH)) {
                x->live = false;
                return;
            }
        }
    end_overlapping(s, ai, x->chans, x);
    /* (and their face coming down there takes it off; nor do they go on leaning in to that face,
     * after it down into their own lap) */
    if (head_contact(x) && x->tactor >= 0)
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            StageAct *o = &s->acts[i];
            if (!o->live || o->ending || o->actor != x->tactor || o->tactor != ai) continue;
            if (o->eff == EP_FOOT || (o->cmd.action == EA_LEAN && x->tpart >= EP_STOMACH)) act_end(s, o, 0.6f);
        }
    /* someone getting up, kneeling, climbing onto a lap...: a foot resting on them comes off
     * (a boot pressed to him as he kneels isn't still up there once he's astride her) */
    if ((x->chans & CH_POSTURE) && !cmd->implied)
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            StageAct *o = &s->acts[i];
            if (o->live && !o->ending && o->actor != ai && o->tactor == ai && o->eff == EP_FOOT) act_end(s, o, 0.4f);
        }
    /* sitting, kneeling or lying down: one's own foot resting on a thing comes off it (a boot
     * on the chest, then down onto the bed beside it), unless it came with the sitting ("sits on
     * the bench, a boot propped on the chest") */
    if ((x->chans & CH_POSTURE) && !cmd->implied &&
        (act == EA_SIT || act == EA_KNEEL || act == EA_LIE || act == EA_CROUCH))
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            StageAct *o = &s->acts[i];
            if (o->live && !o->ending && o->actor == ai && o->eff == EP_FOOT && o->tactor < 0 &&
                (o->play != x->play || o->cmd.group < x->cmd.group))
                act_end(s, o, 0.4f);
        }
    /* a mouth going where one's own hand rests ("his hand on her crotch", then his mouth on
     * her): the hand comes off it, or it'd be at his own face */
    /* (there's room on a shoulder or a chest for both) */
    if (head_contact(x) && x->tactor >= 0 && !(x->tpart == EP_SHOULDER || x->tpart == EP_CHEST || x->tpart == EP_BACK))
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            StageAct *o = &s->acts[i];
            if (o != x && o->live && !o->ending && o->actor == ai && o->tactor == x->tactor &&
                (o->eff == EP_HAND || o->eff == EP_FINGER) && o->tpart == x->tpart &&
                (o->cmd.action == EA_PLACE || o->cmd.action == EA_TOUCH || o->cmd.action == EA_HOLD))
                act_end(s, o, 0.5f);
        }
    if (!cmd->implied) s->focus = ai;
}

/* ------------------------------------------------------------------ act steps */

static void react(EmoteStage *s, int who, int by, EmoteAction act, float dur, int side)
{
    if (who < 0) return;
    StageActor *b = &s->actors[who];
    b->reactActor = by;
    b->reactT = 2.5f;
    StageAct *x = act_new(s);
    x->cmd.action = act;
    x->cmd.actor = b->cast;
    x->cmd.mode = EM_ONCE;
    x->cmd.implied = true;
    x->cmd.intensity = 1.0f;
    x->cmd.speed = 1.0f;
    x->actor = who;
    x->tactor = by;
    x->side = side;
    x->dur = dur;
    x->reacted = true;
    x->reaction = true;
    x->play = -1;
    switch (act) {
    case EA_HUG: x->chans = CH_ARMS; x->tpart = EP_BACK; x->fadeIn = 0.7f; x->fadeOut = 0.6f; break;
    case EA_HANDSHAKE: x->chans = CH_ARM_R; x->fadeIn = 0.45f; x->fadeOut = 0.45f; break;
    case EA_GIVE: x->chans = arm_chan(side); x->fadeIn = 0.45f; x->fadeOut = 0.35f; break;
    case EA_SHAKE: x->chans = CH_TORSO; x->fadeIn = 0.1f; x->fadeOut = 0.3f; break;
    case EA_OFFER_HAND: x->chans = arm_chan(side); x->fadeIn = 0.45f; x->fadeOut = 0.45f; x->sub = 1; break;
    case EA_LOWER_HEAD: x->chans = CH_HEAD; x->fadeIn = 0.4f; x->fadeOut = 0.5f; x->cmd.intensity = 0.8f; break;
    case EA_KISS:
        x->chans = CH_HEAD;
        x->eff = EP_HEAD;
        x->sub = x->tpart = EP_MOUTH;
        x->fadeIn = x->fadeOut = 0.6f;
        x->phase = 1;
        break;
    default: x->chans = CH_TORSO; x->fadeIn = 0.05f; x->fadeOut = 0.05f; break;
    }
    /* (not counting itself: it's live already) */
    x->live = false;
    bool busy = chan_busy(s, who, x->chans & (CH_ARMS));
    x->live = true;
    if (!busy || act == EA_FLINCH || act == EA_SHAKE) end_overlapping(s, who, x->chans, x);
    else x->live = false;
}

static void attach(EmoteStage *s, int pi, int ai, int side)
{
    EmoteStageProp *p = &s->props[pi];
    if (p->holder >= 0) {
        StageActor *o = &s->actors[p->holder];
        for (int h = 0; h < 2; h++)
            if (o->held[h] == pi) o->held[h] = -1;
    }
    StageActor *a = &s->actors[ai];
    if (side == 2) { a->held[0] = a->held[1] = pi; }
    else a->held[side] = pi;
    p->holder = ai;
    p->hand = side;
    p->tilt = 0.0f;
}

static void detach(EmoteStage *s, int pi, Vector3 at, float yaw)
{
    EmoteStageProp *p = &s->props[pi];
    if (p->holder >= 0) {
        StageActor *o = &s->actors[p->holder];
        for (int h = 0; h < 2; h++)
            if (o->held[h] == pi) o->held[h] = -1;
    }
    p->holder = -1;
    p->pos = at;
    p->yaw = yaw;
    p->tilt = 0.0f;
    prop_rest_xf(p);
}

static void on_run(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    const EmoteAction act = x->cmd.action;
    float sp = act_sp(x);
    switch (act) {
    case EA_SIT: case EA_KNEEL: case EA_CROUCH: case EA_COWER: case EA_LIE: case EA_LEAN: case EA_SLUMP: case EA_CRAWL:
        if (!(x->chans & CH_POSTURE) || x->sub == 2) break;
        {
            StagePostureState ps = x->post;
            float dur = act == EA_LIE ? 2.2f : act == EA_SIT ? 1.1f : act == EA_CRAWL ? 1.3f : 0.9f;
            if (ps.kind == SP_SIT_FLOOR) {
                ps.anchor = vadd(a->ch->position, vmul(fwd_of(a->ch->yaw), -0.08f));
                dur = 1.4f;
            }
            if (ps.kind == SP_KNEEL || ps.kind == SP_KNEEL2 || ps.kind == SP_CROUCH || ps.kind == SP_COWER || ps.kind == SP_CRAWL)
                ps.anchor = a->ch->position;
            if (ps.kind == SP_LIE && ps.prop < 0) ps.anchor = vadd(a->ch->position, vmul(fwd_of(a->ch->yaw), -0.05f));
            if (ps.kind == SP_STRADDLE) {
                Vector3 spot;
                float yaw;
                ps.onPart = x->post.onPart;
                ps.onSide = x->post.onSide;
                if (x->tactor < 0 || !straddle_geom(s, x->actor, x->tactor, &ps, &spot, &yaw)) {
                    /* they're standing: as close as it gets */
                    if (x->tactor >= 0 && x->refit == 0) {
                        const StageActor *b = &s->actors[x->tactor];
                        Vector3 at = near_spot(s, x->actor, x->tactor, b->ch->position, fwd_of(b->ch->yaw), 0.38f * a->ch->measure.s, -1);
                        x->refit = 9;
                        go_to(s, x, at, yaw_to(at, b->ch->position), true);
                        return;
                    }
                    x->dur = 0.05f;
                    break;
                }
                if (x->refit >= 9) x->refit -= 9;   /* walked up while they stood: now place properly */
                if ((flat_dist(spot, a->ch->position) > 0.06f || fabsf(wrapf(yaw - a->ch->yaw)) > 0.12f) && x->refit < 2) {
                    x->refit++;
                    go_to(s, x, spot, yaw, true);
                    return;   /* runs again on arrival */
                }
            }
            /* on the floor the body needs room: next to a wall someone lying down would put their
             * head through it (and whoever reaches for them would follow). Move over first. */
            if (ps.prop < 0 && x->refit < 2 && !(a->post.kind == ps.kind && a->postT >= a->postDur) &&
                !floor_fits(s, x->actor, a->ch->position, a->ch->yaw, ps.kind)) {
                Vector3 spot = a->ch->position;
                float yaw = a->ch->yaw;
                if (floor_spot(s, x, ps.kind, &spot, &yaw)) {
                    x->refit++;
                    go_to(s, x, spot, yaw, true);
                    /* round to one side of someone standing, to kneel to them: they turn to face
                     * them (it's them they're there for) */
                    if (x->tactor >= 0 && x->cmd.near > 0.0f) {
                        StageActor *b = &s->actors[x->tactor];
                        float to = yaw_to(b->ch->position, spot);
                        if (upright(b) && b->post.kind == SP_STAND && !b->hasGoal && !b->post.hands &&
                            fabsf(wrapf(to - b->ch->yaw)) > 35.0f * DEG2RAD) {
                            b->turnTo = to;
                            b->turning = true;
                        }
                    }
                    return;   /* runs again on arrival */
                }
            }
            if (act == EA_CRAWL && x->sub == 1) x->dur = 0.0f;   /* goes on until it's there (step_act) */
            if (a->post.kind == ps.kind && a->post.prop == ps.prop && a->postT >= a->postDur) break;
            set_posture(a, ps, dur / sp);
            x->block = fminf(x->block, dur / sp);
            if (act == EA_CRAWL && x->sub == 1) x->dur = 0.0f;
            else if (x->cmd.mode != EM_ONCE) x->dur = dur / sp + 0.05f;   /* the posture stays; the act is done */
            else x->dur = dur / sp + 3.0f;
        }
        break;
    case EA_STAND:
        x->dur = 0.95f / sp;
        if (a->post.kind != SP_STAND) {
            float up = rise_time(a) / sp;
            set_posture(a, standing(), up);
            x->dur = up + 0.05f;
        }
        if (x->cmd.rel == EREL_ON && x->prop >= 0 && stands_on(&s->props[x->prop])) {
            /* in the middle of it, or as near as leaves room for whoever's up there already */
            const EmoteStageProp *p = &s->props[x->prop];
            Vector3 at = prop_top(p, a->ch->position, fminf(fminf(p->half.x, p->half.z), 0.26f * a->ch->measure.s));
            for (int i = 0; i < s->actorCount; i++) {
                const StageActor *b = &s->actors[i];
                if (i == x->actor || (b->top != x->prop + 1 && !(b->post.prop == x->prop && b->post.kind != SP_STAND)) || flat_dist(b->ch->position, at) > 0.5f) continue;
                Vector3 away = flatv(vsub(at, b->ch->position)), l = p->half.x > p->half.z ? left_of(p->yaw) : fwd_of(p->yaw);
                at = prop_top(p, vadd(b->ch->position, vmul(l, Vector3DotProduct(away, l) < 0.0f ? -0.55f : 0.55f)), 0.15f);
            }
            at.y = p->pos.y + p->top;
            hop_to(a, at, a->ch->yaw, x->prop + 1, sp > 1.15f);
            x->dur = a->hop.dur;
        }
        break;
    case EA_MOVE:
        /* at the door: on through it */
        if (x->cmd.rel == EREL_PAST && x->cmd.target.kind == ER_SURFACE && x->cmd.target.id == EMS_DOOR && a->gone != 2 && !a->hasGoal) a->gone = 1;
        break;
    case EA_TURN: case EA_TURN_AWAY: {
        Vector3 tp;
        if (look_point(s, x, &tp)) {
            float yaw = yaw_to(a->ch->position, tp);
            if (act == EA_TURN_AWAY) yaw += PI;
            if (x->cmd.target.kind == ER_DIR) {
                float base = a->ch->yaw;
                switch ((EmoteDir)x->cmd.target.id) {
                case ED_LEFT: yaw = base + PI * 0.5f; break;
                case ED_RIGHT: yaw = base - PI * 0.5f; break;
                case ED_AROUND: case ED_BACK: {
                    /* "Brann and Mira turn at once" as you come in: to you, unless they were looking your
                     * way already ("she turns, baring the back of her neck": away) */
                    int who = -1;
                    for (int i = 0; i < s->actorCount; i++) {
                        const StageActor *b = &s->actors[i];
                        if (i == x->actor || (s->cast.actors[a->cast].player ? false : !s->cast.actors[b->cast].player)) continue;
                        if (who < 0 || flat_dist(b->ch->position, a->ch->position) < flat_dist(s->actors[who].ch->position, a->ch->position)) who = i;
                    }
                    yaw = base + PI;
                    if (who >= 0 && x->cmd.count <= 1) {
                        float to = yaw_to(a->ch->position, s->actors[who].ch->position);
                        if (fabsf(wrapf(to - base)) > PI / 3.0f) yaw = to;
                    }
                    break;
                }
                default: break;
                }
            }
            a->turnTo = yaw;
            a->turning = true;
            /* "spins", "twirls" (n=2): all the way round, back to where they faced */
            if (x->cmd.target.kind == ER_DIR && x->cmd.target.id == ED_AROUND && x->cmd.count > 1)
                a->spin = PI * (float)x->cmd.count * (x->seed < 0.5f ? 1.0f : -1.0f);
        }
        break;
    }
    case EA_HOLD: case EA_PLACE: case EA_STROKE: case EA_TOUCH:
        if (carries(x)) lift_up(s, x);
        for (int h = 0; h < 2; h++)
            if ((x->side == 2 || x->side == h) && x->tactor >= 0 && x->tside[h] >= 0 && x->tside[h] < 2 && hand_comes(s, x, x->tside[h])) {
                bool up = false;   /* (already in theirs) */
                for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
                    const StageAct *o = &s->acts[i];
                    up |= o->live && !o->ending && o->reaction && o->cmd.action == EA_OFFER_HAND && o->sub == MEET && o->actor == x->tactor &&
                          o->tactor == x->actor && o->side == x->tside[h];
                }
                if (up) continue;
                /* the two of them turned to each other, near enough */
                StageActor *b = &s->actors[x->tactor];
                float ya = yaw_to(a->ch->position, b->ch->position), yb = yaw_to(b->ch->position, a->ch->position);
                if (!a->hasGoal && !a->turning && fabsf(wrapf(ya - a->ch->yaw)) > 0.6f) a->turnTo = ya, a->turning = true;
                if (!b->hasGoal && !b->turning && fabsf(wrapf(yb - b->ch->yaw)) > 0.9f) b->turnTo = yb, b->turning = true;
                react(s, x->tactor, x->actor, EA_OFFER_HAND, 0.0f, x->tside[h]);
                for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++)
                    if (s->acts[i].live && s->acts[i].serial == s->serial) s->acts[i].sub = MEET;
            }
        break;
    case EA_HUG:
        react(s, x->tactor, x->actor, EA_HUG, x->dur > 0 ? x->dur : s->loopCap, 2);
        break;
    case EA_HANDSHAKE:
        react(s, x->tactor, x->actor, EA_HANDSHAKE, x->dur, 1);
        break;
    case EA_KISS:
        /* on the lips, from in front of them: they lean in to meet it */
        if (x->tactor >= 0 && x->tpart == EP_MOUTH && !x->reaction && !kiss_partner(s, x)) {
            const StageActor *b = &s->actors[x->tactor];
            Vector3 to = flatv(vsub(a->ch->position, b->ch->position));
            if (vlen(to) > 1e-3f && Vector3DotProduct(vnorm(to), fwd_of(b->ch->yaw)) > 0.3f && b->post.kind != SP_LIE)
                react(s, x->tactor, x->actor, EA_KISS, x->dur > 0 ? x->dur : s->loopCap, 1);
        } else if (x->tactor >= 0 && !x->reaction) {
            /* a hand to be kissed is held out to them, palm down; a forehead bows to it */
            float d = x->dur > 0 ? x->dur : s->loopCap;
            if (x->tpart == EP_HAND || x->tpart == EP_FINGER) react(s, x->tactor, x->actor, EA_OFFER_HAND, d, x->tside[0]);
            else if (x->tpart == EP_FOREHEAD || x->tpart == EP_HEAD || x->tpart == EP_HAIR) react(s, x->tactor, x->actor, EA_LOWER_HEAD, d, 1);
        }
        break;
    default: break;
    }
}

/* after a pick-up: the give / drink / shake goes on from where it is */
/* "pushes her against the wall": she goes back against the wall behind her (in the push's
 * direction) and leans there, and the one pushing follows; "pushes him down": he goes down. */
static void push_into(EmoteStage *s, StageAct *x, StageActor *b, Vector3 dir)
{
    StageActor *a = &s->actors[x->actor];
    if (x->cmd.rel == EREL_DOWN) {
        /* bent over something: pressed down flatter over it */
        if (b->post.kind == SP_LEAN_HANDS && b->post.prop >= 0 && !b->hasGoal) {
            StagePostureState ps = b->post;
            ps.slouch = 1.0f;
            set_posture(b, ps, 0.6f);
            b->prevPost = b->post;
            return;
        }
        /* on a bed (sitting, kneeling): down onto it; else the floor */
        EmoteCmd c = plain_cmd(b->cast, EA_LIE, EM_HOLD);
        c.implied = true;
        int on = b->post.kind != SP_STAND && !b->hasGoal ? b->post.prop : -1;
        if (on >= 0 && (s->props[on].flags & EMOTE_PROP_LIE)) {
            c.target.kind = ER_PROP;
            c.target.id = s->props[on].castProp;
        } else {
            c.target.kind = ER_SURFACE;
            c.target.id = EMS_FLOOR;
        }
        start_cmd(s, &c);
        return;
    }
    /* the wall behind them, along the push */
    Vector3 from = actor_joint(b, BONE_CHEST), pt = from, n = v3(0, 0, 0);
    bool found = false, door;
    for (float d = 0.3f; d <= 3.0f && !found && s->world.blocked; d += 0.1f) {
        Vector3 p = vadd(from, vmul(dir, d));
        if (!s->world.blocked(s->world.user, p, 0.05f)) continue;
        found = wall_near(s, vsub(p, vmul(dir, 0.2f)), 0.6f, &pt, &n, &door);
    }
    if (!found && !wall_near(s, from, 2.5f, &pt, &n, &door)) return;
    s->wallHint = true;
    s->wallHintPt = pt;
    s->wallHintN = n;
    EmoteCmd c = plain_cmd(b->cast, EA_LEAN, EM_HOLD);
    c.implied = true;
    c.target.kind = ER_SURFACE;
    c.target.id = EMS_WALL;
    int serial = s->serial;
    start_cmd(s, &c);
    s->wallHint = false;
    if (s->serial == serial || !b->hasGoal) return;
    /* backwards, still facing whoever pushed them, quicker than a walk */
    b->goalKeepFacing = true;
    b->speedMul = 1.7f;
    Vector3 at = vadd(b->goal, vmul(n, 0.42f * a->ch->measure.s));
    if (flat_dist(at, a->ch->position) <= 0.15f) return;
    go_to(s, x, at, yaw_to(at, b->goal), true);
    /* "...and gets on his knees": that happens over there, once they've followed */
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        StageAct *o = &s->acts[i];
        if (o == x || !o->live || o->ending || o->actor != x->actor || o->play != x->play || !(o->chans & CH_POSTURE)) continue;
        o->phase = 0;
        o->t = 0.0f;
        o->wait = (o->wait & ~WAIT_ARRIVE) | WAIT_WALK;
        o->dep = act_idx(s, x);
    }
}

static void after_dep(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    if (x->cmd.action == EA_GIVE && x->tactor >= 0) {
        const StageActor *b = &s->actors[x->tactor];
        float d = flat_dist(a->ch->position, b->ch->position);
        if (d > 1.05f) {
            Vector3 dir = vnorm(flatv(vsub(a->ch->position, b->ch->position)));
            Vector3 spot = vadd(flatv(b->ch->position), vmul(dir, 0.85f * a->ch->measure.s));
            /* not inside the table they're both standing by: they'd never get there to hand it over */
            if (!spot_ok(s, x->actor, spot, -1)) spot = find_spot(s, x->actor, b->ch->position, dir, 0.85f * a->ch->measure.s, -1);
            go_to(s, x, spot, yaw_to(spot, b->ch->position), true);
        }
    }
    if (x->prop >= 0 && s->props[x->prop].holder == x->actor) {
        x->side = s->props[x->prop].hand;
        x->chans = (x->chans & ~CH_ARMS) | arm_chan(x->side);
    }
}

/* "picks her up", "carries him": hold rel=up on a whole person (a part of one is only lifted) */
static bool carries(const StageAct *x)
{
    return x->cmd.action == EA_HOLD && x->cmd.rel == EREL_UP && x->tactor >= 0 && x->tactor != x->actor && !x->reaction &&
           (x->cmd.target.part == EP_NONE || x->cmd.target.part == EP_BODY);
}

/* up into their arms: whatever they were doing with their own legs and arms is over */
static void lift_up(EmoteStage *s, StageAct *x)
{
    StageActor *b = &s->actors[x->tactor];
    x->chans &= ~CH_LOCO;   /* there now: the legs are free to carry them off somewhere */
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        StageAct *o = &s->acts[i];
        if (o != x && o->live && o->actor == x->tactor && (o->chans & (CH_LOCO | CH_POSTURE | CH_ARMS | CH_LEGS))) act_end(s, o, 0.3f);
    }
    b->hasGoal = b->turning = false;
    b->goalAct = -1;
    StagePostureState ps = { 0 };
    ps.kind = SP_STRADDLE;
    ps.prop = -1;
    ps.perch = 3;
    ps.onActor = x->actor;
    ps.height = s->actors[x->actor].ch->measure.waistY + 0.02f * s->actors[x->actor].ch->measure.s;
    ps.anchor = v3(b->ch->position.x, ps.height, b->ch->position.z);
    set_posture(b, ps, 0.9f);
}

static bool waiting_done(EmoteStage *s, StageAct *x)
{
    StageActor *a = &s->actors[x->actor];
    int idx = act_idx(s, x);
    if (x->wait & WAIT_DEP) {
        bool depLive = x->dep >= 0 && s->acts[x->dep].live && !s->acts[x->dep].ending;
        if (depLive) return false;
        x->wait &= ~WAIT_DEP;
        after_dep(s, x);
        if (x->wait) return false;
    }
    if (x->wait & WAIT_WALK) {
        const StageAct *d = x->dep >= 0 ? &s->acts[x->dep] : NULL;
        if (d && d->live && !d->ending && (d->wait & WAIT_ARRIVE)) return false;
        x->wait &= ~WAIT_WALK;
    }
    if (x->wait & WAIT_SETTLE) {
        const StageActor *b = x->tactor >= 0 ? &s->actors[x->tactor] : NULL;
        if (b && (b->hasGoal || b->postT < b->postDur)) return false;
        x->wait &= ~WAIT_SETTLE;
    }
    if (x->wait & WAIT_UP) {
        /* (or down again for something else: then it's as it was, without it) */
        if (a->post.kind != SP_STAND) { act_kill(s, x); return false; }
        if (!upright(a) || (a->hasGoal && a->goalAct != idx)) return false;
        x->wait &= ~WAIT_UP;
    }
    if (x->wait & WAIT_ARRIVE) {
        if (a->arrived == idx) {
            x->wait &= ~WAIT_ARRIVE;
            a->arrived = -1;
        } else if (a->goalAct != idx) {
            /* someone else took the legs: give up */
            act_kill(s, x);
            return false;
        } else {
            return false;
        }
    }
    return x->wait == 0;
}

/* "pushes the crate aside": furniture that can move slides off, away from them (or to the side) */
static void shove_prop(EmoteStage *s, StageAct *x)
{
    const StageActor *a = &s->actors[x->actor];
    int qi = x->prop;
    if (!prop_movable(s, qi)) return;
    EmoteStageProp *q = &s->props[qi];
    Vector3 away = flatv(vsub(q->pos, a->ch->position));
    away = vlen(away) > 1e-3f ? vnorm(away) : fwd_of(a->ch->yaw);
    Vector3 dirs[3];
    int nd = 0;
    if (x->cmd.axis == EX_SIDE) {
        Vector3 side = v3(-away.z, 0, away.x);
        dirs[nd++] = side;
        dirs[nd++] = vmul(side, -1.0f);
    }
    dirs[nd++] = away;
    for (int d = 0; d < nd; d++)
        for (float dist = 0.8f; dist >= 0.29f; dist -= 0.25f) {
            Vector3 np = vadd(q->pos, vmul(dirs[d], dist));
            if (!prop_fits_at(s, qi, np)) continue;
            q->sliding = true;
            q->slideFrom = q->pos;
            q->slideTo = np;
            q->slideT = 0.0f;
            q->slideBy = -1;
            return;
        }
}

/* Where a throw goes: what it hits (someone's chest, a wall, the top of something) and where
 * it ends up after (on the floor below, or on that top). `at` is who's hit, -1. */
static void throw_target(EmoteStage *s, const StageAct *x, Vector3 from, Vector3 *hit, Vector3 *rest, int *at)
{
    const StageActor *a = &s->actors[x->actor];
    Vector3 me = flatv(a->ch->position), fwd = fwd_of(a->ch->yaw);
    *at = -1;
    *hit = *rest = vadd(me, vmul(fwd, 2.6f));
    if (x->tactor >= 0 && x->tactor != x->actor) {
        const StageActor *b = &s->actors[x->tactor];
        *hit = actor_joint(b, BONE_CHEST);
        Vector3 back = flatv(vsub(me, b->ch->position));
        back = vlen(back) > 1e-3f ? vnorm(back) : fwd;
        *rest = vadd(flatv(b->ch->position), vmul(back, 0.35f));
        *at = x->tactor;
    } else if (x->prop >= 0) {
        const EmoteStageProp *q = &s->props[x->prop];
        if ((q->flags & EMOTE_PROP_SURFACE) && q->top < 1.3f) {
            *hit = *rest = prop_top(q, from, 0.1f);
        } else {
            Vector3 n;
            *hit = prop_side(q, from, 0.6f, &n);
            *rest = vadd(flatv(*hit), vmul(n, 0.2f));
        }
    } else if (x->cmd.target.kind == ER_SURFACE && x->cmd.target.id != EMS_FLOOR) {
        Vector3 pt, n;
        if (surface_near(s, x->cmd.target.id, actor_joint(a, BONE_CHEST), 9.0f, &pt, &n)) {
            pt.y = 1.15f;
            *hit = pt;
            *rest = vadd(flatv(pt), vmul(flatv(n), 0.25f));
        }
    } else if (x->cmd.target.kind == ER_SURFACE) {
        *hit = *rest = vadd(me, vmul(fwd, 1.4f));
    }
    rest->y = fmaxf(rest->y, 0.0f);
}

static void step_act(EmoteStage *s, StageAct *x, float dt)
{
    StageActor *a = &s->actors[x->actor];
    const EmoteAction act = x->cmd.action;
    float sp = act_sp(x);
    if (carries(x) && !x->ending && !carried_by(&s->actors[x->tactor], x->actor)) {   /* down again, by themselves */
        act_end(s, x, 0.4f);
        return;
    }
    switch (act) {
    case EA_OFFER_HAND:
        /* in someone's hand: till they let go of it */
        if (x->reaction && x->sub == MEET && !x->ending) {
            bool held = false;
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !held; i++) {
                const StageAct *o = &s->acts[i];
                held = o->live && !o->ending && on_a_hand(o) && o->actor == x->tactor && o->tactor == x->actor &&
                       (o->side == 2 ? o->tside[0] == x->side || o->tside[1] == x->side : o->tside[o->side] == x->side);
            }
            if (!held || !upright(a) || !upright(&s->actors[x->tactor])) act_end(s, x, 0.5f);
        }
        break;
    case EA_PIECE: {
        const EmotePiece *pc = emote_piece_get(x->cmd.ext);
        if (!pc || !pc->walk[0] || x->ending) break;
        /* a way of walking: over when they get there (or if they never set off) */
        if (a->hasGoal) x->sub = 1;
        else if (x->sub == 1 || x->t > 8.0f) act_end(s, x, 0.3f);
        break;
    }
    case EA_HOLD:
        /* the pick-up: grab at the end of the reach */
        if (x->prop >= 0 && x->sub == 0 && x->t >= 0.5f / sp && !x->ending) {
            EmoteStageProp *p = &s->props[x->prop];
            if (p->flags & (EMOTE_PROP_HOLD | EMOTE_PROP_CARRY)) attach(s, x->prop, x->actor, x->side);
            x->sub = 1;
        }
        break;
    case EA_GIVE:
        if (x->sub == 0 && x->t >= 0.05f) {
            int rs = 1;
            const StageActor *b = &s->actors[x->tactor];
            if (b->held[1] >= 0 && b->held[0] < 0) rs = 0;
            react(s, x->tactor, x->actor, EA_GIVE, 1.6f / sp, rs);
            x->sub = 1;
            x->tside[0] = rs;
        }
        if (x->sub == 1 && x->t >= 1.0f / sp && x->prop >= 0 && s->props[x->prop].holder == x->actor) {
            attach(s, x->prop, x->tactor, x->tside[0]);
            x->sub = 2;
        }
        break;
    case EA_RELEASE:
        if (x->sub == 0 && x->t >= 0.65f / sp && x->obj >= 0) {
            EmoteStageProp *p = &s->props[x->obj];
            Vector3 at;
            if (x->prop >= 0) {
                const EmoteStageProp *q = &s->props[x->prop];
                Vector3 c = prop_center(p);
                at = prop_top(q, c, fmaxf(p->half.x, p->half.z) + 0.02f);
            } else {
                at = Vector3Transform(v3(0, 0, 0), p->xf);
                at.y = 0.0f;
            }
            detach(s, x->obj, at, a->ch->yaw);
            x->sub = 1;
        }
        break;
    case EA_OPEN: case EA_CLOSE:
        if (x->prop >= 0 && (s->props[x->prop].flags & EMOTE_PROP_LID) && x->t >= 0.55f / sp && !x->ending) {
            EmoteStageProp *p = &s->props[x->prop];
            float want = act == EA_OPEN ? 1.0f : 0.0f;
            p->lid += clampf(want - p->lid, -dt * sp / 0.8f, dt * sp / 0.8f);
        }
        break;
    case EA_THROW:
        if (x->obj < 0) break;
        if (x->sub == 0) {
            const EmoteStageProp *p = &s->props[x->obj];
            if (p->holder != x->actor) { act_end(s, x, 0.2f); break; }
            x->side = p->hand;
            x->sub = 1;
            Vector3 hit, rest;
            int at;
            throw_target(s, x, p->pos, &hit, &rest, &at);
            if (upright(a) && !a->hasGoal && flat_dist(hit, a->ch->position) > 0.3f) {
                a->turnTo = yaw_to(a->ch->position, hit);
                a->turning = true;
            }
        }
        if (x->sub == 1 && x->t >= 0.5f / sp) {
            EmoteStageProp *p = &s->props[x->obj];
            Vector3 from = p->pos, hit, rest;
            int at;
            throw_target(s, x, from, &hit, &rest, &at);
            detach(s, x->obj, from, p->yaw);
            p->flying = true;
            p->flyFrom = from;
            p->flyHit = hit;
            p->flyRest = rest;
            p->flyT = 0.0f;
            p->flyDur = clampf(Vector3Distance(from, hit) / (5.5f * act_I(x)), 0.22f, 0.9f);
            p->flySpin = (x->seed > 0.5f ? 1.0f : -1.0f) * (7.0f + 4.0f * x->seed);
            p->flyAt = at;
            p->flyBy = x->actor;
            x->sub = 2;
        }
        break;
    case EA_STRIKE: case EA_POKE: case EA_PUSH: case EA_PULL: case EA_KICK: case EA_SHAKE:
        if (act == EA_PUSH && !x->reacted && x->tactor < 0 && x->prop >= 0 && x->t >= 0.6f / sp) {
            shove_prop(s, x);
            x->reacted = true;
        }
        if (!x->reacted && x->tactor >= 0) {
            float hitT = act == EA_STRIKE ? 0.46f / sp : act == EA_KICK ? 0.5f / sp : act == EA_POKE ? 0.45f / sp : 0.6f / sp;
            if (act == EA_SHAKE) {
                react(s, x->tactor, x->actor, EA_SHAKE, x->dur > 0 ? x->dur : 2.0f, 2);
                x->reacted = true;
            } else if (x->t >= hitT) {
                StageActor *b = &s->actors[x->tactor];
                Vector3 dir = vnorm(flatv(vsub(b->ch->position, a->ch->position)));
                if (act == EA_PULL) dir = vmul(dir, -1.0f);
                float push = act == EA_PUSH ? 0.9f : act == EA_PULL ? 0.6f : act == EA_STRIKE ? 0.35f : act == EA_KICK ? 0.5f : 0.1f;
                /* (pulled in as far as chest to chest, no further) */
                if (act == EA_PULL)
                    push *= clampf((flat_dist(a->ch->position, b->ch->position) / a->ch->measure.s - 0.32f) / 0.25f, 0.0f, 1.0f);
                bool onto = x->cmd.rel == EREL_DOWN && x->cmd.obj.kind == ER_PROP;   /* where they end up is a command of its own */
                onto |= x->cmd.rel == EREL_DOWN && b->putN > 0 && b->putAct == act_idx(s, x);   /* (so is kneeling: "down to her knees") */
                bool into = act == EA_PUSH && !onto && (x->cmd.rel == EREL_AGAINST || x->cmd.rel == EREL_DOWN) && upright(b) && !b->hasGoal;
                if (upright(b)) b->shove = vadd(b->shove, vmul(dir, push * act_I(x) * (into || onto ? 0.3f : 1.0f)));
                if (into) push_into(s, x, b, dir);
                if (act != EA_PULL) {
                    b->flinchT = act == EA_POKE ? 0.4f : 0.8f;
                    b->flinchFrom = x->actor;
                    react(s, x->tactor, x->actor, EA_FLINCH, act == EA_POKE ? 0.6f : 1.0f, 2);
                }
                x->reacted = true;
            }
        }
        break;
    case EA_CRAWL:
        /* down on all fours: now crawl over */
        if (x->sub == 1 && !x->ending && a->post.kind == SP_CRAWL && a->postT >= a->postDur) {
            float sc = a->ch->measure.s;
            Vector3 me = a->ch->position, tp = me;
            float stop = 0.0f;
            if (x->tactor >= 0) {
                /* in front of them (behind, if the text says so), the head short of their feet */
                const StageActor *b = &s->actors[x->tactor];
                bool seated = b->post.kind == SP_SIT || b->post.kind == SP_SIT_FLOOR;
                Vector3 bp = seated ? flatv(actor_joint(b, BONE_PELVIS)) : flatv(b->ch->position);
                Vector3 dir = fwd_of(b->ch->yaw);
                if (x->cmd.rel == EREL_BEHIND) dir = vmul(dir, -1.0f);
                Vector3 spot = direct_spot(s, x->actor, x->tactor, bp, dir, (seated ? 1.1f : 0.85f) * sc, -1);
                x->sub = 2;
                if (flat_dist(spot, me) > 0.1f) {
                    go_to(s, x, spot, yaw_to(spot, bp), true);
                    a->speedMul = act_sp(x);
                }
                break;
            }
            else if (x->prop >= 0) {
                const EmoteStageProp *p = &s->props[x->prop];
                tp = p->pos;
                stop = fmaxf(p->half.x, p->half.z) + 0.55f * sc;
            } else if (x->cmd.target.kind == ER_DIR) {
                float dir = x->cmd.target.id == ED_BACK ? PI : x->cmd.target.id == ED_LEFT ? PI * 0.5f : x->cmd.target.id == ED_RIGHT ? -PI * 0.5f : 0.0f;
                tp = vadd(me, vmul(fwd_of(a->ch->yaw + dir), 1.6f));
            }
            Vector3 d = flatv(vsub(tp, me));
            float dist = vlen(d);
            x->sub = 2;
            if (dist > stop + 0.1f) {
                Vector3 spot = vsub(tp, vmul(vnorm(d), stop));
                if (stop > 0.0f && !spot_ok(s, x->actor, spot, x->prop)) spot = find_spot(s, x->actor, tp, vmul(d, -1.0f), stop, x->prop);
                go_to(s, x, spot, yaw_to(spot, tp), true);
                a->speedMul = act_sp(x);
            }
        }
        break;
    case EA_PACE: case EA_CIRCLE:
        /* next waypoint when the last one is reached */
        if (!x->ending && (!a->hasGoal || a->goalAct != act_idx(s, x))) {
            if (act == EA_PACE) {
                if (x->cmd.mode == EM_ONCE && x->sub >= 3) { act_end(s, x, 0.1f); break; }
                float side = (x->sub % 2 == 0) ? 1.0f : -1.0f;
                Vector3 axis = v3(sinf(x->ang), 0, cosf(x->ang));
                Vector3 spot = vadd(x->center, vmul(axis, side * x->radius));
                if (x->sub >= 2 && x->cmd.mode == EM_ONCE) spot = x->center;
                go_to(s, x, spot, 0.0f, false);
                x->phase = 1;
                x->wait = 0;
            } else {
                if (x->cmd.mode == EM_ONCE && x->sub >= 12) { act_end(s, x, 0.1f); break; }
                /* (a bench on the way round: outside it, or inside, or on to the next bit, and not
                 * a foot through it) */
                Vector3 spot = a->ch->position;
                bool clear = false;
                for (int step = 0; step < 4 && !clear; step++) {
                    static const float off[] = { 0.0f, 0.15f, 0.3f, -0.15f, 0.45f, -0.3f, 0.6f };
                    float ang = x->ang + (x->sub + 1) * (PI / 6.0f);
                    Vector3 out = v3(sinf(ang), 0, cosf(ang));
                    if (step == 0) spot = vadd(flatv(x->center), vmul(out, x->radius));
                    for (int i = 0; i < (int)(sizeof off / sizeof off[0]) && !clear; i++) {
                        Vector3 p = vadd(flatv(x->center), vmul(out, x->radius + off[i]));
                        clear = !(s->world.blocked && s->world.blocked(s->world.user, p, 0.22f));
                        for (int j = 0; j < s->propCount && clear; j++) {
                            const EmoteStageProp *q = &s->props[j];
                            if ((q->flags & EMOTE_PROP_SOLID) && q->holder < 0 && q->pos.y < 0.05f) clear = prop_dist(q, p) > 0.28f;
                        }
                        if (clear) spot = p;
                    }
                    if (!clear && step < 3) x->sub++;
                }
                go_to(s, x, spot, 0.0f, false);
                x->phase = 1;
                x->wait = 0;
            }
            x->sub++;
        }
        break;
    default: break;
    }
    (void)dt;
}

/* What someone on their feet is bent double by for as long as it lasts: a hand on a knee, a shin or
 * a foot (their own, or of someone they'd knelt by), or folded over. */
static bool bent_by(const StageAct *x)
{
    if (x->cmd.action == EA_PIECE) return named_piece(x->cmd.ext, "fold_over");
    return (x->cmd.action == EA_PLACE || x->cmd.action == EA_HOLD) && x->tactor >= 0 && x->eff != EP_FOOT && x->eff != EP_HEAD &&
           (x->tpart == EP_KNEE || x->tpart == EP_LEG || x->tpart == EP_FOOT);
}

/* Up, or getting up, or straightening, since act x began ("sits, her hands on her knees", and then
 * "stands"), or walking off with it. */
static bool up_since(const EmoteStage *s, const StageAct *x)
{
    const StageActor *a = &s->actors[x->actor];
    if (a->post.kind != SP_STAND) return false;
    if (a->prevPost.kind != SP_STAND && a->postT < a->postDur && x->t > a->postT + 0.05f) return true;
    if (a->speed > 0.3f && x->t > 0.3f && !seat_next(s, x)) return true;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *o = &s->acts[i];
        if (o->live && !o->ending && o->actor == x->actor && o->phase == 1 && o->cmd.action == EA_STAND && x->t > o->t + 0.3f) return true;
    }
    return false;
}

static void tick_act(EmoteStage *s, StageAct *x, float dt)
{
    x->age += dt;
    /* one of them has moved off ("slips out from under your arm", "steps back"): let go, rather
     * than stretch after them (getting there is the act's own walk) */
    if (x->phase == 1 && !x->ending && holds_on(x) && x->t > 0.3f) {
        const StageActor *a = &s->actors[x->actor], *b = &s->actors[x->tactor];
        bool going = a->hasGoal && a->goalAct == act_idx(s, x);
        float lim = 1.15f * a->ch->measure.s;
        /* (by where the hand is on them: across a table from someone bent over it, his hand in
         * their hair, their feet are well apart) */
        Vector3 pn, on = x->tpart > 0 ? actor_part(b, (EmotePart)x->tpart, x->tside[x->side == 2 ? 0 : x->side], &pn) : b->ch->position;
        if (!going && flat_dist(a->ch->position, b->hasGoal ? b->goal : b->ch->position) > lim &&
            flat_dist(a->ch->position, b->ch->position) > lim && flat_dist(a->ch->position, on) > 0.85f * a->ch->measure.s)
            act_end(s, x, 0.4f);
    }
    /* nor does a hand stay on the table (or the wall) they've walked away from */
    if (x->phase == 1 && !x->ending && x->cmd.action == EA_PLACE && x->tactor < 0 && x->eff == EP_HAND && x->t > 0.3f) {
        const StageActor *a = &s->actors[x->actor];
        bool going = a->hasGoal && a->goalAct == act_idx(s, x);
        float far = x->prop >= 0 ? prop_dist(&s->props[x->prop], a->ch->position)
                  : x->hasPoint && x->cmd.target.kind == ER_SURFACE && x->cmd.target.id != EMS_FLOOR ? flat_dist(x->point, a->ch->position) : 0.0f;
        if (!going && far > 0.62f * a->ch->measure.s) act_end(s, x, 0.35f);
    }
    /* nor legs crossed, or knees pressed together or apart, once they're up and walking */
    if (x->phase == 1 && !x->ending && x->cmd.action == EA_PIECE && x->cmd.mode != EM_ONCE && legs_piece(x->cmd.ext)) {
        const StageActor *a = &s->actors[x->actor];
        /* (not on the way to the seat, or the wall, they're about to cross them at) */
        if (a->post.kind == SP_STAND && !seat_next(s, x) && (a->speed > 0.3f || (a->prevPost.kind == SP_SIT && a->postT < a->postDur + 0.2f)))
            act_end(s, x, 0.35f);
    }
    /* nor hands on their knees, or a foot, once they get up or walk off: they'd go doubled over */
    if (x->phase == 1 && !x->ending && x->cmd.mode != EM_ONCE && bent_by(x) && up_since(s, x)) act_end(s, x, 0.45f);
    if (x->phase == 0) {
        if (!waiting_done(s, x)) {
            if (x->age > 16.0f && x->live) act_kill(s, x);
            return;
        }
        x->phase = 1;
        x->t = 0.0f;
        on_run(s, x);
        if (!x->live || x->phase == 0) return;
    }
    x->t += dt;
    if (!x->ending) {
        x->w = fminf(1.0f, x->w + dt / fmaxf(x->fadeIn, 0.01f));
        if (x->dur > 0.0f && x->t >= x->dur && x->stays) {
            /* the hand was there before, and stays there after */
            x->cmd.action = (EmoteAction)x->stays;
            x->cmd.mode = EM_HOLD;
            x->cmd.intensity = x->cmd.speed = 1.0f;
            x->dur = 0.0f;
            x->stays = 0;
        } else if (x->dur > 0.0f && x->t >= x->dur) act_end(s, x, x->fadeOut);
    } else {
        x->w -= dt / fmaxf(x->fadeOut, 0.01f);
        if (x->w <= 0.0f) { act_kill(s, x); return; }
    }
    step_act(s, x, dt);
}

/* ------------------------------------------------------------------ locomotion */

/* walking or not: the clip under the pose */
static void loco_anim(StageActor *a, bool crawl)
{
    Character *c = a->ch;
    if (!a->hasGoal || a->speed <= 0.0f) a->vel = v3(0, 0, 0);
    bool walk = a->speed > 0.08f && !crawl;
    if (walk && c->anim.base != anim_walk()) animator_set_base(&c->anim, anim_walk(), 0.2f);
    else if (!walk && c->anim.base == anim_walk()) animator_set_base(&c->anim, anim_idle(), 0.3f);
    c->anim.speed = 1.0f;   /* (emote_stage_feet.c keeps the walk in step with the feet) */
}

/* ---- up onto things, and down off them */

/* can someone stand on it? */
static bool stands_on(const EmoteStageProp *p)
{
    return (p->flags & EMOTE_PROP_SOLID) && p->holder < 0 && !p->flying && p->top > 0.12f && p->top < 1.15f && fminf(p->half.x, p->half.z) > 0.13f;
}

/* a jump: down into the knees, a real one's time in the air (a little floaty), and the landing */
#define HOP_DIP  0.34f
#define HOP_LAND 0.42f
#define HOP_G    7.0f
static float hop_peak(float dy) { return fmaxf(dy, 0.0f) + 0.1f; }
static float hop_air(float dy) { return sqrtf(2.0f * hop_peak(dy) / HOP_G) + sqrtf(2.0f * (hop_peak(dy) - dy) / HOP_G); }

static void hop_to(StageActor *a, Vector3 to, float yaw, int top, bool jump)
{
    Character *c = a->ch;
    a->hop.on = true;
    a->hop.jump = jump;
    a->hop.t = 0.0f;
    a->hop.dur = jump ? HOP_DIP + hop_air(to.y - c->position.y) + HOP_LAND : 1.1f + 1.1f * fabsf(to.y - c->position.y);
    a->hop.from = c->position;
    a->hop.to = to;
    a->hop.yaw = yaw;
    a->hop.top = top;
    if (!a->feetSet) stage_feet_reset(a);
    for (int h = 0; h < 2; h++) {
        a->hop.foot[h] = a->feet[h].at;
        a->hop.footYaw[h] = a->feet[h].yaw;
    }
    a->speed = 0.0f;
    a->vel = v3(0, 0, 0);
}

/* down to the floor beside it, on the side toward `want` */
static void hop_down(EmoteStage *s, int ai, Vector3 want, bool jump)
{
    StageActor *a = &s->actors[ai];
    const EmoteStageProp *p = &s->props[a->top - 1];
    Vector3 n, e = prop_side(p, want, 0.0f, &n);
    Vector3 spot = flatv(find_spot(s, ai, flatv(e), n, 0.3f * a->ch->measure.s, -1));
    hop_to(a, spot, yaw_to(a->ch->position, spot), 0, jump);
}

/* a step in it (0..1): from u0 to u1 of the way through, eased */
static float hop_part(float k, float u0, float u1) { return rig_smooth(clampf((k - u0) / (u1 - u0), 0.0f, 1.0f)); }

/* One foot up first, then the body over it, then the other foot; down again the lead foot goes
 * down first. Or a jump: down into the knees, both feet off and up in an arc, and down into the
 * knees again. */
static void hop_tick(StageActor *a, float dt)
{
    Character *c = a->ch;
    a->hop.t = fminf(a->hop.dur, a->hop.t + dt);
    float k = a->hop.t / a->hop.dur;
    Vector3 from = a->hop.from, to = a->hop.to;
    bool up = to.y > from.y;
    float kb, y;
    if (a->hop.jump) {
        float t = a->hop.t - HOP_DIP, air = hop_air(to.y - from.y);
        kb = clampf(t / air, 0.0f, 1.0f);
        t = kb * air;
        y = kb >= 1.0f ? to.y : from.y + sqrtf(2.0f * HOP_G * hop_peak(to.y - from.y)) * t - 0.5f * HOP_G * t * t;
    } else {
        kb = up ? hop_part(k, 0.3f, 0.85f) : hop_part(k, 0.1f, 0.7f);
        y = from.y + (to.y - from.y) * (up ? hop_part(k, 0.34f, 0.85f) : hop_part(k, 0.22f, 0.72f));
    }
    c->position = v3(from.x + (to.x - from.x) * kb, y, from.z + (to.z - from.z) * kb);
    float turn = wrapf(a->hop.yaw - c->yaw);
    c->yaw = wrapf(c->yaw + clampf(turn, -TURN_RATE * dt, TURN_RATE * dt));
    for (int h = 0; h < 2; h++) {
        Vector3 at = vadd(to, vmul(left_of(a->hop.yaw), rig_bind(c, RIG_THIGH[h]).x));
        Vector3 f = a->hop.foot[h];
        if (a->hop.jump) {
            /* under the body, a little drawn up in the middle of it */
            Vector3 under = vadd(c->position, vmul(left_of(c->yaw), rig_bind(c, RIG_THIGH[h]).x));
            under.y += 4.0f * kb * (1.0f - kb) * 0.12f;
            a->feet[h].at = kb <= 0.0f ? f : kb >= 1.0f ? at : under;
            a->feet[h].roll = kb > 0.0f && kb < 1.0f ? 26.0f : 0.0f;
        } else {
            float u = h == 1 ? clampf((k - 0.04f) / 0.42f, 0.0f, 1.0f) : clampf((k - 0.52f) / 0.44f, 0.0f, 1.0f);
            /* clear of the edge: up before it's over it, over it before it's down */
            float over = up ? hop_part(u, 0.25f, 1.0f) : hop_part(u, 0.0f, 0.7f), high = up ? hop_part(u, 0.0f, 0.7f) : hop_part(u, 0.3f, 1.0f);
            at.y = to.y;
            a->feet[h].at = v3(f.x + (at.x - f.x) * over, f.y + (at.y - f.y) * high + 0.07f * sinf(PI * u), f.z + (at.z - f.z) * over);
            a->feet[h].roll = 0.0f;
        }
        a->feet[h].yaw = a->hop.footYaw[h] + wrapf(a->hop.yaw - a->hop.footYaw[h]) * hop_part(k, 0.0f, 0.6f);
        a->feet[h].up = false;
    }
    a->feetPos = c->position;
    a->feetYaw = c->yaw;
    a->feetTurn = 0.0f;
    a->gaitOn = false;
    if (k >= 1.0f) {
        c->position = to;
        a->top = a->hop.top;
        a->hop.on = false;
    }
}

/* the back and the knees going into it (before the legs are solved) */
static void hop_pose(const StageActor *a, Pose *p)
{
    float k = a->hop.t / a->hop.dur, sc = a->ch->measure.s, h = clampf(fabsf(a->hop.to.y - a->hop.from.y) / 0.6f, 0.4f, 1.3f);
    if (a->hop.jump) {
        float t = a->hop.t, land = a->hop.dur - HOP_LAND;
        float low = rig_env(t, 0.0f, 0.22f, 0.24f, HOP_DIP + 0.08f) + 0.8f * rig_env(t, land - 0.04f, land + 0.12f, land + 0.14f, a->hop.dur);
        float air = rig_env(t, HOP_DIP - 0.08f, HOP_DIP + 0.1f, land - 0.12f, land + 0.14f);
        p->local[BONE_PELVIS].t.y -= 0.17f * sc * low;
        rig_add(p, BONE_SPINE, 20.0f * low + 4.0f * air, 0, 0, 1);
        for (int i = 0; i < 2; i++) rig_add_side(p, RIG_UPPER, i, 26.0f * low - 42.0f * air, 0, -16.0f * air, 1);
    } else {
        float e = rig_env(k, 0.05f, 0.4f, 0.6f, 0.95f) * h;
        rig_add(p, BONE_PELVIS, 8.0f * e, 0, 0, 1);
        rig_add(p, BONE_SPINE, 14.0f * e, 0, 0, 1);
        rig_add(p, BONE_HEAD, -8.0f * e, 0, 0, 1);
        for (int i = 0; i < 2; i++) rig_add_side(p, RIG_UPPER, i, (i == 1 ? 14.0f : -22.0f) * e, 0, -12.0f * e, 1);
    }
}

/* ---- out through the door, and back in by it */

static bool door_at(const EmoteStage *s, Vector3 from, Vector3 *pt, Vector3 *n)
{
    if (!s->world.door || !s->world.door(s->world.user, from, pt, n)) return false;
    *pt = flatv(*pt);
    *n = vnorm(flatv(*n));
    return true;
}

bool emote_stage_gone(const EmoteStage *s, int ai) { return ai >= 0 && ai < s->actorCount && s->actors[ai].gone == 2; }

/* on their way out, or gone already */
static bool leaving(const EmoteStage *s, int ai)
{
    if (s->actors[ai].gone == 1 || s->actors[ai].gone == 2) return true;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *x = &s->acts[i];
        if (x->live && !x->ending && x->actor == ai && x->cmd.action == EA_MOVE && x->cmd.rel == EREL_PAST &&
            x->cmd.target.kind == ER_SURFACE && x->cmd.target.id == EMS_DOOR) return true;
    }
    return false;
}

static void come_back(StageActor *a)
{
    if (a->gone != 2) return;
    a->gone = 3;
    a->ch->position = vsub(a->doorPt, vmul(a->doorN, 0.7f));
    a->ch->yaw = atan2f(a->doorN.x, a->doorN.z);
    a->speed = 0.0f;
    a->vel = v3(0, 0, 0);
    stage_feet_reset(a);
}

/* straight through it: the wall's no obstacle there */
static void door_tick(StageActor *a, float dt)
{
    Character *c = a->ch;
    float way = a->gone == 1 ? -1.0f : 1.0f;
    Vector3 to = vadd(a->doorPt, vmul(a->doorN, way < 0.0f ? -0.7f : 0.6f)), d = flatv(vsub(to, c->position));
    float dist = vlen(d), head = atan2f(a->doorN.x * way, a->doorN.z * way);
    c->yaw = wrapf(c->yaw + clampf(wrapf(head - c->yaw), -TURN_RATE * dt, TURN_RATE * dt));
    float want = WALK_SPEED * clampf(a->speedMul > 0.0f ? a->speedMul : 1.0f, 0.6f, 1.8f);
    a->speed += clampf(want - a->speed, -4.0f * dt, 3.0f * dt);
    if (dist <= fmaxf(a->speed * dt, 0.02f)) {
        c->position = to;
        if (a->gone == 1) {
            /* out of sight: kept just inside, for whoever goes to the door after them */
            a->gone = 2;
            a->speed = 0.0f;
            c->position = vadd(a->doorPt, vmul(a->doorN, 0.45f));
            stage_feet_reset(a);
        } else a->gone = 0;
        return;
    }
    c->position = vadd(c->position, vmul(vnorm(d), a->speed * dt));
}

static void loco_tick(EmoteStage *s, int ai, float dt)
{
    StageActor *a = &s->actors[ai];
    Character *c = a->ch;
    if (a->gone == 2) {
        if (!a->hasGoal) { loco_anim(a, false); return; }
        come_back(a);
    }
    if (a->gone) {
        door_tick(a, dt);
        loco_anim(a, false);
        return;
    }
    if (a->hop.on) {
        hop_tick(a, dt);
        loco_anim(a, false);
        return;
    }
    if (a->top) {
        const EmoteStageProp *p = &s->props[a->top - 1];
        /* somewhere else to be (a step on the thing itself is no reason to get down) */
        if (a->top > s->propCount || p->holder >= 0) a->top = 0, c->position.y = 0.0f;
        else if (prop_dist(p, c->position) > 0.1f) {   /* (pushed out from under them) */
            hop_down(s, ai, c->position, true);
            return;
        } else if (a->hasGoal && (prop_dist(p, a->goal) > 0.0f || flat_dist(a->goal, prop_top(p, a->goal, 0.12f)) > 0.05f)) {
            hop_down(s, ai, a->goal, false);
            return;
        }
    }
    if (a->postT < a->postDur) a->postT = fminf(a->postDur, a->postT + dt);
    if (a->postT >= a->postDur) a->prevPost = a->post;
    if (a->post.kind != SP_SIT || a->hasGoal) {
        a->seatTurn = a->seatOff = a->seatVel = 0.0f;
    } else if (a->seatTurn != 0.0f) {
        /* round about the seat, the feet coming along */
        a->seatVel = fminf(a->seatVel + 5.0f * dt, fminf(1.6f, 0.15f + fabsf(a->seatTurn) * 3.5f));
        float d = clampf(a->seatTurn, -a->seatVel * dt, a->seatVel * dt);
        c->position = vadd(flatv(a->post.anchor), rot_y(vsub(flatv(c->position), flatv(a->post.anchor)), d));
        c->yaw = wrapf(c->yaw + d);
        a->seatTurn -= d;
        if (a->seatTurn == 0.0f) a->seatVel = 0.0f;
        a->seatOff += d;
    }
    if (a->flinchT > 0.0f) a->flinchT -= dt;
    if (a->reactT > 0.0f) a->reactT -= dt;
    if (a->post.kind == SP_STRADDLE && a->post.perch == 3 && a->post.onActor >= 0 && a->post.onActor < s->actorCount) {
        /* in someone's arms: across in front of them, wherever they go, until they let go */
        const StageActor *b = &s->actors[a->post.onActor];
        bool carriedThere = false;
        if (a->hasGoal && a->goalAct >= 0) {
            /* put down on something ("lays her on the bed"): lowered straight to it from their arms */
            const StageAct *g = &s->acts[a->goalAct];
            float d = flat_dist(a->goal, c->position), step = 1.5f * dt;
            bool down = g->live && (g->cmd.action == EA_SIT || g->cmd.action == EA_LIE) && g->prop >= 0;
            carriedThere = down && b->hasGoal;   /* (not there yet) */
            if (down && !b->hasGoal && d < 1.8f) {
                c->position = d <= step ? flatv(a->goal) : vadd(c->position, vmul(vnorm(flatv(vsub(a->goal, c->position))), step));
                if (a->goalFace) c->yaw = wrapf(c->yaw + wrapf(a->goalYaw - c->yaw) * fminf(1.0f, step / fmaxf(d, step)));
                a->post.anchor = v3(c->position.x, a->post.height, c->position.z);
                a->speed = 0.0f;
                if (d <= step) {
                    a->arrived = a->goalAct;
                    a->goalAct = -1;
                    a->hasGoal = false;
                }
                return;
            }
        }
        bool held = false;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !held; i++) {
            const StageAct *x = &s->acts[i];
            held = x->live && !x->ending && x->actor == a->post.onActor && x->tactor == ai && carries(x);
        }
        held &= carriedThere || !(a->hasGoal && a->goalAct >= 0);
        Vector3 f = fwd_of(b->ch->yaw);
        if (!held || !upright(b)) {
            set_posture(a, standing(), 0.8f);
            if (a->hasGoal && a->goalAct >= 0) return;   /* (somewhere to go of their own: the bed they're put down on) */
            a->hasGoal = true;
            a->goalAct = -1;
            a->goal = flatv(vadd(b->ch->position, vmul(f, 0.62f * b->ch->measure.s)));
            a->goalYaw = yaw_to(a->goal, b->ch->position);
            a->goalFace = a->goalKeepFacing = true;
            a->speedMul = 1.0f;
        } else {
            float k = a->postT < a->postDur ? 1.0f - expf(-dt * 7.0f) : 1.0f;
            Vector3 to = flatv(vadd(b->ch->position, vmul(f, (b->ch->measure.chestDepth + c->measure.hipHalf + 0.03f) )));
            c->position = Vector3Lerp(c->position, to, k);
            c->yaw = wrapf(c->yaw + wrapf(b->ch->yaw + PI * 0.5f - c->yaw) * k);
            a->post.anchor = v3(c->position.x, a->post.height, c->position.z);
            a->hasGoal &= carriedThere;
            a->turning = false;
            a->shove = v3(0, 0, 0);
            a->speed = 0.0f;
            return;
        }
    }
    if (a->post.kind == SP_STRADDLE && a->postT >= a->postDur && a->post.onActor >= 0 && a->post.onActor < s->actorCount) {
        const StageActor *b = &s->actors[a->post.onActor];
        /* off when the one under them gets up (or, on their shoulders, lies down) */
        bool off = b->hasGoal || b->post.kind == SP_LEAN_BACK;
        if (a->post.perch == 2) off |= b->post.kind == SP_LIE || b->post.kind == SP_CRAWL;
        else off |= b->post.kind == SP_STAND;
        if (off) set_posture(a, standing(), 0.7f);
    }

    /* a shove */
    if (vlen(a->shove) > 0.01f) {
        Vector3 np = vadd(c->position, vmul(a->shove, dt));
        if (!s->world.blocked || !s->world.blocked(s->world.user, np, 0.22f)) c->position = np;
        a->shove = vmul(a->shove, expf(-dt * 6.0f));
    }

    /* stood up on something (off a bed, out of the middle of it): step off */
    if (!a->hasGoal && !a->top && upright(a)) {
        int going = on_prop(s, ai);   /* about to kneel or sit on it */
        for (int i = 0; i < s->propCount; i++) {
            if (i == going) continue;
            const EmoteStageProp *p = &s->props[i];
            if (!(p->flags & EMOTE_PROP_SOLID) || p->holder >= 0 || p->pos.y > 0.05f || prop_dist(p, c->position) > 0.0f) continue;
            const float sc = c->measure.s, room = 0.42f * sc;
            Vector3 n, e = prop_side(p, c->position, 0.0f, &n), wp, wn;
            Vector3 spot = find_spot(s, ai, flatv(e), n, 0.3f * sc, -1);
            bool door = false;
            /* the nearest side, unless that's a squeeze between it and a wall (a bed by the wall)
             * and another side has room: then the nearest of those */
            if (wall_near(s, spot, room, &wp, &wn, &door)) {
                const Vector3 axes[4] = { fwd_of(p->yaw), vmul(fwd_of(p->yaw), -1.0f), left_of(p->yaw), vmul(left_of(p->yaw), -1.0f) };
                float best = 1e9f;
                for (int k = 0; k < 4; k++) {
                    Vector3 n2, e2 = prop_side(p, vadd(c->position, vmul(axes[k], 5.0f)), 0.0f, &n2);
                    Vector3 sp2 = find_spot(s, ai, flatv(e2), n2, 0.3f * sc, -1);
                    if (wall_near(s, sp2, room, &wp, &wn, &door)) continue;
                    float d = flat_dist(sp2, c->position);
                    if (d < best) { best = d; spot = sp2; }
                }
            }
            a->hasGoal = true;
            a->goal = flatv(spot);
            a->goalYaw = c->yaw;
            a->goalFace = false;
            a->goalKeepFacing = false;
            a->goalAct = -1;
            a->arrived = -1;
            a->stuckT = a->bestDist = 0.0f;
            a->waySet = false;
            break;
        }
    }

    bool crawl = a->post.kind == SP_CRAWL;
    /* a step or two on the knees (closer to someone, kneeling in front of them): not up and down */
    bool shuffle = a->hasGoal && (a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2) && a->post.prop < 0 &&
                   a->postT >= a->postDur && flat_dist(a->goal, c->position) < SHUFFLE_MAX * c->measure.s;
    if (a->hasGoal) {
        if (!upright(a) && !(crawl && a->postT >= a->postDur) && !shuffle) {
            if (a->post.kind != SP_STAND && !crawl) set_posture(a, standing(), 0.9f * rise_time(a));
            a->speed = 0.0f;
        } else {
            Vector3 d = flatv(vsub(a->goal, c->position));
            float dist = vlen(d);
            /* round the furniture: the corners first (worked out again now and then, as things
             * and people move). On the knees it's a step or two, straight there. */
            if (dist > 0.3f && !shuffle && !a->top) {
                a->wayT += dt;
                if (!a->waySet || flat_dist(a->wayGoal, a->goal) > 0.05f || a->wayT > 0.8f) {
                    a->wayCount = stage_find_way(s, ai, a->goalAct >= 0 ? s->acts[a->goalAct].tactor : -1, a->goal, a->way, EMOTE_STAGE_MAX_WAY);
                    a->wayNext = 0;
                    a->wayGoal = a->goal;
                    a->waySet = true;
                    a->wayT = 0.0f;
                }
                while (a->wayNext < a->wayCount && flat_dist(a->way[a->wayNext], c->position) < 0.15f) a->wayNext++;
                if (a->wayNext < a->wayCount) {
                    /* `dist` stays how far there is to go, corners and all */
                    d = flatv(vsub(a->way[a->wayNext], c->position));
                    dist = vlen(d);
                    d = vmul(d, 1.0f / fmaxf(dist, 1e-4f));
                    for (int i = a->wayNext; i < a->wayCount; i++) dist += flat_dist(a->way[i], i + 1 < a->wayCount ? a->way[i + 1] : a->goal);
                    d = vmul(d, dist);
                }
            }
            if (dist > 0.035f) {
                /* (backing off or stepping aside: already turning the way they'll face there) */
                float head = !a->goalKeepFacing ? atan2f(d.x, d.z) : a->goalFace ? a->goalYaw : c->yaw;
                float diff = wrapf(head - c->yaw);
                float rate = TURN_RATE * (crawl ? 0.4f : 1.0f);
                c->yaw = wrapf(c->yaw + clampf(diff, -rate * dt, rate * dt));
                float maxSp = (crawl || shuffle ? CRAWL_SPEED : WALK_SPEED) * (a->speedMul > 0 ? a->speedMul : 1.0f);
                if (a->goalKeepFacing) maxSp *= 0.55f;
                float want = (!a->goalKeepFacing && fabsf(diff) > 1.4f) ? 0.0f : fminf(maxSp, dist * 2.4f + 0.12f);
                if (!a->goalKeepFacing) want *= 1.0f - 0.55f * clampf(fabsf(diff) / 1.4f, 0.0f, 1.0f);   /* slower round a corner */
                a->speed += clampf(want - a->speed, -4.0f * dt, 3.0f * dt);
                Vector3 dir = vmul(d, 1.0f / dist);
                /* keep clear of the others and of solid props */
                Vector3 push = v3(0, 0, 0);
                /* the one they're going to (on their lap, into a hug) doesn't keep them off */
                int goalTo = a->goalAct >= 0 ? s->acts[a->goalAct].tactor : -1;
                for (int i = 0; i < s->actorCount; i++) {
                    if (i == ai || s->actors[i].gone || carried_by(&s->actors[i], ai) || (i == goalTo && flat_dist(a->goal, s->actors[i].ch->position) < 0.5f)) continue;
                    Vector3 o = flatv(vsub(c->position, s->actors[i].ch->position));
                    float od = vlen(o);
                    if (od < 0.55f && od > 1e-3f && flat_dist(a->goal, s->actors[i].ch->position) > od * 0.6f)
                        push = vadd(push, vmul(o, (0.55f - od) * 2.5f / od));
                }
                int ignore = a->goalAct >= 0 ? s->acts[a->goalAct].prop : -1;
                for (int i = 0; i < s->propCount; i++) {
                    const EmoteStageProp *p = &s->props[i];
                    if (!(p->flags & EMOTE_PROP_SOLID) || p->holder >= 0 || (i == ignore && dist < 0.8f) || i == a->top - 1) continue;
                    float pd = prop_dist(p, c->position);
                    /* (a corner on the way round is as near as it should be) */
                    float keep = a->wayNext < a->wayCount ? 0.18f : 0.32f;
                    if (pd < keep) {
                        Vector3 o = flatv(vsub(c->position, p->pos));
                        if (vlen(o) > 1e-3f) push = vadd(push, vmul(vnorm(o), (keep - pd) * 3.0f));
                    }
                }
                Vector3 mv = vnorm(vadd(dir, push));
                /* and never right through someone: past them, a shoulder's breadth off (or as near
                 * as where they're going is to them) */
                for (int i = 0; i < s->actorCount; i++) {
                    if (i == ai || s->actors[i].gone || carried_by(&s->actors[i], ai) || carried_by(a, i)) continue;
                    Vector3 o = flatv(vsub(s->actors[i].ch->position, c->position));
                    float od = vlen(o), keep = fminf(0.4f * a->ch->measure.s, flat_dist(a->goal, s->actors[i].ch->position));
                    if (od >= keep || od < 1e-3f || !upright(&s->actors[i])) continue;
                    o = vmul(o, 1.0f / od);
                    float in = Vector3DotProduct(mv, o);
                    if (in <= 0.0f) continue;
                    mv = vsub(mv, vmul(o, in));
                    if (vlen(mv) < 0.35f) mv = vadd(mv, vmul(v3(o.z, 0, -o.x), 0.5f));
                }
                /* sent somewhere else halfway, or shoved off course: they slow down and set off that way,
                 * rather than going one way at full speed and the other in the next frame */
                Vector3 dv = vsub(vmul(mv, a->speed), a->vel);
                float most = 7.0f * dt;
                a->vel = vlen(dv) > most ? vadd(a->vel, vmul(dv, most / vlen(dv))) : vadd(a->vel, dv);
                Vector3 np = vadd(c->position, vmul(a->vel, dt));
                if (s->world.blocked && s->world.blocked(s->world.user, np, 0.22f)) {
                    Vector3 nx = v3(np.x, c->position.y, c->position.z), nz = v3(c->position.x, c->position.y, np.z);
                    if (!s->world.blocked(s->world.user, nx, 0.22f)) np = nx;
                    else if (!s->world.blocked(s->world.user, nz, 0.22f)) np = nz;
                    else np = c->position;
                }
                float moved = flat_dist(np, c->position);
                c->position = np;
                /* (stepping back and forth, pushed off someone next to the spot, isn't getting
                 * there either: only coming nearer than before counts) */
                bool nearer = a->bestDist <= 0.0f || dist < a->bestDist - 0.01f;
                if (nearer) a->bestDist = dist;
                if (moved < a->speed * dt * 0.3f || (want == 0.0f && fabsf(diff) < 0.05f) || !nearer) a->stuckT += dt;
                else a->stuckT = 0.0f;
                if (a->stuckT > 2.5f) {
                    a->goal = c->position;   /* can't get there: stop here */
                }
                if (crawl) a->crawlPhase += moved * 9.0f;
            } else {
                a->speed = 0.0f;
                bool done = true;
                if (a->goalFace) {
                    float diff = wrapf(a->goalYaw - c->yaw);
                    c->yaw = wrapf(c->yaw + clampf(diff, -TURN_RATE * dt, TURN_RATE * dt));
                    done = fabsf(diff) < 0.03f;
                }
                if (done) {
                    a->hasGoal = false;
                    a->arrived = a->goalAct;
                    a->goalAct = -1;
                }
            }
        }
    } else {
        a->speed += clampf(-a->speed, -4.0f * dt, 4.0f * dt);
        if (a->spin != 0.0f) {
            float step = fminf(fabsf(a->spin), (2.2f + 2.6f * fminf(fabsf(a->spin), 2.0f)) * dt) * (a->spin > 0.0f ? 1.0f : -1.0f);
            c->yaw = wrapf(c->yaw + step);
            a->spin -= step;
            if (fabsf(a->spin) < 1e-3f) a->spin = 0.0f;
            a->turnTo = c->yaw;
        } else if (a->turning) {
            float diff = wrapf(a->turnTo - c->yaw);
            float step = clampf(diff, -TURN_RATE * 0.75f * dt, TURN_RATE * 0.75f * dt);
            c->yaw = wrapf(c->yaw + step);
            if (fabsf(diff) < 0.02f) a->turning = false;
        }
    }

    loco_anim(a, crawl);
}

/* ------------------------------------------------------------------ building the pose */

static void set_goal(StageLimbGoal *g, Vector3 p, Vector3 pole, Vector3 palm, Vector3 fwd, float w)
{
    if (w <= 0.0f) return;
    if (!g->on || g->w <= 0.001f) {
        g->on = true;
        g->p = p;
        g->pole = pole;
        g->palm = palm;
        g->fwd = fwd;
        g->w = w;
        g->fist = false;
        g->ownHead = false;
        return;
    }
    g->p = Vector3Lerp(g->p, p, w);
    g->pole = Vector3Lerp(g->pole, pole, w);
    g->palm = vlen(palm) > 1e-4f ? (vlen(g->palm) > 1e-4f ? Vector3Lerp(g->palm, palm, w) : palm) : vmul(g->palm, 1.0f - w);
    g->fwd = vlen(fwd) > 1e-4f ? (vlen(g->fwd) > 1e-4f ? Vector3Lerp(g->fwd, fwd, w) : fwd) : vmul(g->fwd, 1.0f - w);
    g->w = g->w + (1.0f - g->w) * w;
}

static void suppress(StageActor *a, int side, float w)
{
    if (side == 2) { suppress(a, 0, w); suppress(a, 1, w); return; }
    a->hand[side].w *= 1.0f - clampf(w, 0.0f, 1.0f);
}

/* a point given in the bind pose, riding on a bone, in model space */
static Vector3 on(const StageActor *a, int bone, Vector3 bindP) { return rig_on_bone(a->skin, bone, bindP); }
static Vector3 bdir(const StageActor *a, int bone, Vector3 d) { return rig_dir_on_bone(a->world, bone, d); }

/* the head-relative point (x, y, z in head half extents) */
static Vector3 head_pt(const StageActor *a, float x, float y, float z)
{
    const BodyMeasure *m = &a->ch->measure;
    return on(a, BONE_HEAD, vadd(m->headCenter, v3(x * m->headHalfW, y * m->headHalfH, z * m->headHalfD)));
}

/* where a hand holding something rests (model space), side 0/1, or both (2) */
static void held_goal(StageActor *a, int pi, const EmoteStageProp *p, int side, float w)
{
    const BodyMeasure *m = &a->ch->measure;
    float s = m->s;
    if (side == 2) {
        float hx = p->half.x + 0.01f;
        Vector3 c = on(a, BONE_SPINE, v3(0, m->waistY + 0.06f * s, m->waistDepth + p->half.z + 0.07f * s));
        Vector3 r = bdir(a, BONE_SPINE, v3(1, 0, 0));
        for (int h = 0; h < 2; h++) {
            float sg = rig_sg(h);
            set_goal(&a->hand[h], vadd(c, vmul(r, sg * (hx + 0.02f))), v3(sg * 0.8f, -0.5f, -0.3f), vmul(r, -sg), bdir(a, BONE_SPINE, v3(0, -0.2f, 1)), w);
        }
        return;
    }
    float sg = rig_sg(side);
    Vector3 pt = on(a, BONE_SPINE, v3(sg * 0.16f * s, m->waistY + 0.1f * s, m->waistDepth + 0.2f * s));
    set_goal(&a->hand[side], pt, v3(sg * 0.6f, -0.6f, -0.4f), bdir(a, BONE_SPINE, v3(-sg, 0, 0)), bdir(a, BONE_SPINE, v3(0, 0.15f, 1)), w);
    (void)pi;
}

/* torso / leg / posture-level adds, before the gaze */
/* ------------------------------------------------------------------ moving someone else */

static bool head_part(int p)
{
    return p == EP_HEAD || p == EP_FACE || p == EP_HAIR || p == EP_FOREHEAD || p == EP_CHEEK || p == EP_CHIN ||
           p == EP_EAR || p == EP_MOUTH || p == EP_EYES || p == EP_NECK;
}
static bool arm_part(int p)
{
    return p == EP_ARM || p == EP_ELBOW || p == EP_FOREARM || p == EP_HAND || p == EP_FIST || p == EP_FINGER;
}
static bool leg_part(int p) { return p == EP_LEG || p == EP_KNEE || p == EP_FOOT || p == EP_LAP; }

/* How far act x moves the part of x->tactor it holds, this frame (world; zero if it doesn't):
 * shaking or rocking it ("grabs your shoulders and moves them back and forth"), pushing it down
 * ("pushes your head down"), lifting it ("pulls your arm up"). The one being moved bends to it
 * (apply_manip), and the hands on them follow what they hold. */
static Vector3 manip_offset(const EmoteStage *s, const StageAct *x, float *weight)
{
    Vector3 none = v3(0, 0, 0);
    if (weight) *weight = 0.0f;
    if (!x->live || x->phase == 0 || x->w <= 0.0f || x->tactor < 0 || x->tactor == x->actor || x->reaction) return none;
    EmoteAction act = x->cmd.action;
    bool shake = act == EA_SHAKE, lift = act == EA_HOLD && (x->cmd.rel == EREL_UP || x->cmd.rel == EREL_DOWN);
    if (!shake && !lift) return none;
    const StageActor *a = &s->actors[x->actor], *b = &s->actors[x->tactor];
    if (b->hasGoal) return none;
    float sc = b->ch->measure.s, I = act_I(x), sp = act_sp(x), tt = x->t * sp;
    Vector3 d = flatv(vsub(b->ch->position, a->ch->position));
    d = vlen(d) > 0.05f ? vnorm(d) : fwd_of(a->ch->yaw);
    Vector3 side = v3(-d.z, 0, d.x), up = v3(0, 1, 0);
    int part = x->tpart;
    float on = rig_smooth((tt - 0.45f) / 0.5f) * x->w;   /* once the hands are on them */
    if (weight) *weight = on;
    if (shake) {
        bool loop = x->cmd.mode == EM_LOOP;
        Vector3 ax = x->cmd.axis == EX_SIDE ? side : x->cmd.axis == EX_UP_DOWN ? up : d;
        float k = head_part(part) ? 0.6f : arm_part(part) ? 1.6f : 1.0f;
        float f = loop ? 1.1f : 2.8f, amp = (loop ? 0.09f : 0.06f) * sc * I * k;
        return vmul(ax, amp * sinf(fmaxf(0.0f, tt - 0.45f) * 2.0f * PI * f) * on);
    }
    bool down = x->cmd.rel == EREL_DOWN;
    Vector3 o;
    if (arm_part(part)) o = down ? v3(0, -0.12f * sc, 0) : vadd(v3(0, 0.6f * sc, 0), vmul(d, -0.3f * sc));
    else if (head_part(part)) o = v3(0, (down ? -0.1f : 0.08f) * sc, 0);
    else o = down ? vadd(v3(0, -0.12f * sc, 0), vmul(d, 0.04f * sc)) : vmul(d, -0.06f * sc);
    return vmul(o, I * on);
}

/* Bend actor ai to whatever someone holding them is doing (manip_offset): the spine carries
 * the shoulders, the neck the head, an arm goes where its hand is taken. The torso and head
 * first (arms false), the arms with the other hand goals (arms true). True if it did anything. */
static bool apply_manip(EmoteStage *s, int ai, Pose *p, bool arms)
{
    StageActor *a = &s->actors[ai];
    float sc = a->ch->measure.s;
    bool any = false;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        const StageAct *x = &s->acts[i];
        if (!x->live || x->tactor != ai || x->actor == ai) continue;
        if (arms && x->cmd.action == EA_HOLD && x->cmd.rel == EREL_BEHIND && arm_part(x->tpart) && x->phase == 1 && x->w > 0.0f) {
            /* held behind their back: the wrist up between the shoulder blades and the waist */
            const BodyMeasure *m = &a->ch->measure;
            float e = rig_smooth((x->t * act_sp(x) - 0.35f) / 0.6f) * x->w;
            for (int h = 0; h < 2; h++) {
                if (x->side != 2 && x->side != h) continue;
                int bs = x->tside[h] == 0 ? 0 : 1;
                float sg = rig_sg(bs);
                Vector3 g = to_model(a, to_world(a, rig_on_bone(a->skin, BONE_SPINE, v3(sg * 0.035f * sc, m->waistY + 0.09f * sc, -m->backDepth - 0.05f * sc))));
                set_goal(&a->hand[bs], g, v3(sg * 0.9f, -0.15f, -0.55f), v3(0, 0, -1), v3(-sg, 0.35f, 0), e);
            }
            any = true;
            continue;
        }
        float on;
        Vector3 off = manip_offset(s, x, &on);
        if (vlen(off) < 1e-4f) continue;
        Vector3 om = dir_to_model(a, off);
        int part = x->tpart;
        if (!arms) {
            /* whoever has hold of them has their attention */
            a->reactActor = x->actor;
            a->reactT = fmaxf(a->reactT, 0.4f);
        }
        if (arm_part(part)) {
            if (!arms) continue;
            for (int h = 0; h < 2; h++) {
                if (x->side != 2 && x->side != h) continue;
                int bs = x->tside[h] == 0 ? 0 : 1;
                float sg = rig_sg(bs);
                Vector3 base = a->hand[bs].on ? a->hand[bs].p : rig_jpos(a->world, RIG_HAND[bs]), g = vadd(base, om);
                if (x->cmd.action == EA_HOLD && x->cmd.rel == EREL_UP) {
                    /* lifted: the arm straightens out from the shoulder the way it's pulled */
                    Vector3 sh = rig_jpos(a->world, RIG_UPPER[bs]), el = rig_jpos(a->world, RIG_FORE[bs]);
                    float L = (vlen(vsub(el, sh)) + vlen(vsub(rig_jpos(a->world, RIG_HAND[bs]), el))) * 0.92f;
                    g = vadd(sh, vmul(vnorm(vadd(om, v3(sg * 0.08f * sc, 0, 0))), L));
                }
                set_goal(&a->hand[bs], g, v3(sg * 0.8f, -0.5f, -0.3f), v3(-sg * 0.5f, -0.5f, 0), v3(0, 0.3f, 1), on);
                any = true;
            }
            continue;
        }
        if (arms || leg_part(part)) continue;
        if (head_part(part)) {
            /* the head tips with the hand on it: down bows it, up tips the chin up */
            float hn = 0.2f * sc;
            float pitch = clampf(atan2f(om.z - om.y, hn) * RAD2DEG, -40.0f, 45.0f);
            float roll = clampf(atan2f(om.x, hn) * RAD2DEG, -30.0f, 30.0f);
            rig_add(p, BONE_NECK, 0.45f * pitch, 0, -0.45f * roll, 1);
            rig_add(p, BONE_HEAD, 0.55f * pitch, 0, -0.55f * roll, 1);
        } else {
            /* the shoulders go where they're pushed: a bend at the waist, the head lagging */
            float h = 0.45f * sc;
            float fz = om.z - om.y * (om.y < 0.0f ? 1.0f : 0.5f);
            float pitch = clampf(atan2f(fz, h) * RAD2DEG, -25.0f, 40.0f);
            float roll = clampf(atan2f(om.x, h) * RAD2DEG, -25.0f, 25.0f);
            rig_add(p, BONE_SPINE, 0.5f * pitch, 0, -0.5f * roll, 1);
            rig_add(p, BONE_CHEST, 0.5f * pitch, 0, -0.5f * roll, 1);
            rig_add(p, BONE_NECK, -0.3f * pitch, 0, 0.3f * roll, 1);
        }
        any = true;
    }
    return any;
}

static void apply_body(EmoteStage *s, StageActor *a, StageAct *x, Pose *p)
{
    const EmoteAction act = x->cmd.action;
    float t = x->t * act_sp(x), w = x->w, I = act_I(x);
    float sc = a->ch->measure.s;
    if (x->phase == 0 || w <= 0.0f) return;
    switch (act) {
    case EA_PIECE:
        apply_piece(a, x, p, PIECE_TORSO);
        break;
    case EA_BOW: {
        float d = 34.0f * I * rig_env(t, 0.0f, 0.6f, 1.05f, 1.85f) * w;
        rig_add(p, BONE_PELVIS, d * 0.28f, 0, 0, 1);
        rig_add(p, BONE_SPINE, d * 0.34f, 0, 0, 1);
        rig_add(p, BONE_CHEST, d * 0.3f, 0, 0, 1);
        rig_add(p, BONE_NECK, d * 0.12f, 0, 0, 1);
        for (int h = 0; h < 2; h++) rig_add(p, RIG_THIGH[h], -d * 0.28f, 0, 0, 1);
        break;
    }
    case EA_CURTSY: {
        float e = rig_env(t, 0.0f, 0.55f, 1.1f, 1.8f) * w;
        rig_add(p, BONE_SPINE, 8.0f * e * I, 0, 0, 1);
        rig_add(p, BONE_CHEST, 5.0f * e * I, 0, 0, 1);
        rig_add(p, BONE_HEAD, 8.0f * e, 0, 0, 1);
        p->local[BONE_PELVIS].t.y -= 0.075f * sc * e * I;
        p->local[BONE_PELVIS].t.z -= 0.03f * sc * e;
        float legX = rig_bind(a->ch, BONE_THIGH_L).x, A = rig_bind(a->ch, BONE_FOOT_L).y;
        set_goal(&a->foot[0], v3(legX + 0.01f * sc, A, 0.04f * sc), v3(0.15f, 0, 1), v3(0, 1, 0), v3(0.1f, 0, 1), 1.0f);
        /* (behind the other from where it stood, and back there after) */
        set_goal(&a->foot[1], v3(-(legX + 0.01f * sc) + legX * 0.7f * e, A + 0.03f * sc * e, -0.2f * sc * e), v3(-0.1f, -0.2f * e, 1), v3(0, 1, 0), v3(-0.1f + 0.2f * e, -0.3f * e, 1), 1.0f);
        break;
    }
    case EA_SIGH: {
        float in = rig_env(t, 0.0f, 0.6f, 0.7f, 1.1f), out = rig_env(t, 0.75f, 1.25f, 1.6f, 2.3f);
        rig_add(p, BONE_CHEST, (-4.0f * in + 6.0f * out) * I * w, 0, 0, 1);
        rig_add(p, BONE_HEAD, 9.0f * out * w, 0, 0, 1);
        for (int h = 0; h < 2; h++) rig_add_side(p, RIG_CLAV, h, 0, 0, (-6.0f * in + 3.0f * out) * w, 1);
        break;
    }
    case EA_LAUGH: {
        float e = rig_env(t, 0.0f, 0.2f, x->dur * act_sp(x) - 0.4f, x->dur * act_sp(x)) * w;
        float b = sinf(t * 2.0f * PI * 4.5f);
        rig_add(p, BONE_CHEST, (-4.0f + 2.5f * b) * e * I, 0, 0, 1);
        rig_add(p, BONE_SPINE, 1.5f * b * e * I, 0, 0, 1);
        rig_add(p, BONE_HEAD, -7.0f * e * I + 2.0f * b * e, 0, 0, 1);
        for (int h = 0; h < 2; h++) rig_add_side(p, RIG_CLAV, h, 0, 0, -2.5f * (0.5f + 0.5f * b) * e, 1);
        break;
    }
    case EA_FLINCH: {
        float e = rig_env(t, 0.0f, 0.08f, 0.35f, 1.0f) * w * I;
        float away = 1.0f;
        if (x->tactor >= 0) away = to_model(a, s->actors[x->tactor].ch->position).x > 0 ? -1.0f : 1.0f;
        rig_add(p, BONE_SPINE, -7.0f * e, 0, 0, 1);
        rig_add(p, BONE_CHEST, -5.0f * e, 8.0f * away * e, 0, 1);
        rig_add(p, BONE_HEAD, -8.0f * e, 18.0f * away * e, 0, 1);
        for (int h = 0; h < 2; h++) rig_add_side(p, RIG_CLAV, h, 0, 0, -5.0f * e, 1);
        break;
    }
    case EA_TREMBLE: {
        float e = w * I;
        float n1 = sinf(t * 71.0f) * 0.6f + sinf(t * 53.0f + 1.3f) * 0.4f, n2 = sinf(t * 67.0f + 0.7f) * 0.6f + sinf(t * 47.0f) * 0.4f;
        rig_add(p, BONE_CHEST, 1.3f * n1 * e, 0.8f * n2 * e, 0, 1);
        rig_add(p, BONE_NECK, 1.0f * n2 * e, 0, 0.8f * n1 * e, 1);
        for (int h = 0; h < 2; h++) {
            rig_add_side(p, RIG_CLAV, h, 0, 0, (-2.0f + 0.8f * n1) * e, 1);
            rig_add_side(p, RIG_UPPER, h, 1.2f * n2 * e, 0, 0, 1);
        }
        break;
    }
    case EA_SHAKE:
        if (x->tactor >= 0 && !x->reaction) {
            /* shaking someone, rocking them: the back goes with the arms */
            Vector3 om = dir_to_model(a, manip_offset(s, x, NULL));
            float lean = atan2f(om.z, 0.9f * sc) * RAD2DEG;
            rig_add(p, BONE_SPINE, 0.6f * lean, 0, 0, 1);
            rig_add(p, BONE_CHEST, 0.4f * lean, 0, 0, 1);
        }
        break;
    case EA_SHRUG: {
        float e = rig_env(t, 0.0f, 0.3f, 0.75f, 1.35f) * w;
        rig_add(p, BONE_HEAD, 0, 0, 7.0f * e, 1);
        rig_add(p, BONE_CHEST, -2.0f * e, 0, 0, 1);
        break;
    }
    case EA_STRETCH: {
        float e = rig_env(t, 0.0f, 0.8f, 1.8f, 2.7f) * w;
        rig_add(p, BONE_CHEST, -9.0f * e, 0, 0, 1);
        rig_add(p, BONE_SPINE, -5.0f * e, 0, 0, 1);
        rig_add(p, BONE_HEAD, -12.0f * e, 0, 0, 1);
        break;
    }
    case EA_CHEER: {
        float e = w;
        float b = fabsf(sinf(t * 2.0f * PI * 1.6f));
        rig_add(p, BONE_CHEST, -5.0f * e, 0, 0, 1);
        rig_add(p, BONE_HEAD, -6.0f * e, 0, 0, 1);
        p->local[BONE_PELVIS].t.y += 0.03f * sc * b * e * I;
        break;
    }
    case EA_JUMP: {
        /* down, a push off through the toes, up and down again under gravity, onto the balls of the
         * feet, and the knees take it; the hips' speed carries over from one to the next */
        const float down = 0.09f, toes = 0.02f, give = 0.07f, g = 9.8f, tDown = 0.24f, tUp = 0.3f;
        float v = sqrtf(2.0f * g * 0.2f * fmaxf(I, 0.2f)), tPush = 2.0f * (down + toes) / v, tAir = 2.0f * v / g, tLand = 2.0f * (give + toes) / v;
        float total = tDown + tPush + tAir + tLand + tUp;
        float tt = fmodf(t, 0.95f) / 0.95f * total, h, up = 0.0f, tip = 0.0f;   /* the hips, the feet off the floor, toes down */
        if (tt < tDown) h = -down * rig_smooth(tt / tDown);
        else if ((tt -= tDown) < tPush) { h = -down + 0.5f * v / tPush * tt * tt; tip = rig_smooth(tt / tPush); }
        else if ((tt -= tPush) < tAir) { up = v * tt - 0.5f * g * tt * tt; h = toes + up; tip = 1.0f; }
        else if ((tt -= tAir) < tLand) { h = toes - v * tt + 0.5f * v / tLand * tt * tt; tip = 1.0f - rig_smooth(tt / tLand); }
        else h = -give * (1.0f - rig_smooth((tt - tLand) / tUp));
        p->local[BONE_PELVIS].t.y += h * sc * w;
        rig_add(p, BONE_SPINE, (h < 0 ? 6.0f * fminf(1.0f, -h / 0.06f) : -3.0f * fminf(1.0f, h / 0.1f)) * w, 0, 0, 1);
        if (upright(a)) {
            float legX = rig_bind(a->ch, BONE_THIGH_L).x, A = rig_bind(a->ch, BONE_FOOT_L).y, pitch = 32.0f * DEG2RAD * tip * w;
            float ball = 0.105f * sc;   /* the ankle goes up and over the ball of the foot, which stays where it is */
            for (int k = 0; k < 2; k++)
                set_goal(&a->foot[k], v3(rig_sg(k) * (legX + 0.01f), A * cosf(pitch) + up * sc * w + ball * sinf(pitch),
                                             0.02f + ball * (1.0f - cosf(pitch)) + A * sinf(pitch)),
                         v3(rig_sg(k) * 0.1f, 0, 1), v3(0, cosf(pitch), sinf(pitch)), v3(0, -sinf(pitch), cosf(pitch)), 1.0f);
        }
        break;
    }
    case EA_SWAY:
        if (x->sub == 1) {   /* sitting: the chest and the head only */
            float b = sinf(x->t * 2.0f * PI * 0.45f) * w * I;
            rig_add(p, BONE_SPINE, 0, 1.5f * b, 3.0f * b, 1);
            rig_add(p, BONE_CHEST, 0, 1.0f * b, 2.0f * b, 1);
        } else if (x->chans & CH_TORSO) {
            float b = sinf(x->t * 2.0f * PI * 0.55f) * w * I;
            rig_add(p, BONE_PELVIS, 0, 2.0f * b, 3.0f * b, 1);
            rig_add(p, BONE_CHEST, 0, -1.5f * b, -2.5f * b, 1);
            for (int h = 0; h < 2; h++) rig_add(p, RIG_THIGH[h], 0, -2.0f * b, -3.0f * b, 1);
        }
        break;
    case EA_LEAN: case EA_SLUMP:
        if (x->chans & CH_TORSO && !(x->chans & CH_ARMS)) {
            float e = w * I;
            float pitch = 12.0f;
            if (act == EA_SLUMP) {
                rig_add(p, BONE_SPINE, 8.0f * e, 0, 0, 1);
                rig_add(p, BONE_CHEST, 10.0f * e, 0, 0, 1);
                rig_add(p, BONE_HEAD, 12.0f * e, 0, 0, 1);
                for (int h = 0; h < 2; h++) rig_add_side(p, RIG_CLAV, h, 0, 8.0f * e, 4.0f * e, 1);
                break;
            }
            if (x->cmd.target.kind == ER_DIR) {
                switch ((EmoteDir)x->cmd.target.id) {
                case ED_BACK: case ED_AWAY: pitch = -9.0f; break;
                case ED_LEFT: rig_add(p, BONE_SPINE, 0, 0, -8.0f * e, 1); rig_add(p, BONE_CHEST, 0, 0, -5.0f * e, 1); pitch = 0; break;
                case ED_RIGHT: rig_add(p, BONE_SPINE, 0, 0, 8.0f * e, 1); rig_add(p, BONE_CHEST, 0, 0, 5.0f * e, 1); pitch = 0; break;
                default: pitch = 14.0f; break;
                }
            } else if (x->cmd.target.kind == ER_NONE) {
                pitch = -6.0f;
            }
            rig_add(p, BONE_PELVIS, pitch * 0.25f * e, 0, 0, 1);
            rig_add(p, BONE_SPINE, pitch * 0.4f * e, 0, 0, 1);
            rig_add(p, BONE_CHEST, pitch * 0.35f * e, 0, 0, 1);
            rig_add(p, BONE_HEAD, -pitch * 0.3f * e, 0, 0, 1);
            if (upright(a)) for (int h = 0; h < 2; h++) rig_add(p, RIG_THIGH[h], -pitch * 0.25f * e, 0, 0, 1);
        }
        break;
    case EA_STAND:
        if (upright(a) && x->t > 0.9f) {
            /* "stands up straight": chest out */
            float e = w * 0.8f;
            rig_add(p, BONE_CHEST, -4.0f * e, 0, 0, 1);
            rig_add(p, BONE_HEAD, -3.0f * e, 0, 0, 1);
            for (int h = 0; h < 2; h++) rig_add_side(p, RIG_CLAV, h, 0, -4.0f * e, 0, 1);
        }
        break;
    case EA_HUG:
        if (!x->reacted) rig_add(p, BONE_CHEST, 5.0f * w, 0, 0, 1);
        break;
    case EA_STOMP: case EA_KICK: {
        if (act == EA_KICK && x->tactor < 0 && x->prop < 0 && !x->hasPoint) break;
        break;
    }
    default: break;
    }
}

/* the angle between two rotations */
static float quat_angle(Quaternion a, Quaternion b)
{
    return 2.0f * acosf(clampf(fabsf(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w), 0.0f, 1.0f));
}

/* No body goes from one pose to another in a single frame, whatever the acts ask of it (one ends
 * and another starts, a posture is left halfway for the next). When the back or the hips are asked
 * to jump, the difference to how they were is kept, and goes over the next moments: they start out
 * from where they were seen last. */
static void smooth_body(StageActor *a, Pose *p, float dt)
{
    static const int BONES[5] = { BONE_PELVIS, BONE_SPINE, BONE_CHEST, BONE_NECK, BONE_HEAD };
    if (dt <= 0.0f) return;
    const float turn = 330.0f * DEG2RAD * dt, slide = 3.0f * a->ch->measure.s * dt;   /* the fastest that isn't a jump */
    for (int i = 0; i < 5; i++) {
        Quaternion q = QuaternionNormalize(p->local[BONES[i]].r);
        if (a->calmOn) {
            float d = quat_angle(q, a->calm[i].raw);
            a->calm[i].t += dt;
            if (d > turn) {
                a->calm[i].off = QuaternionNormalize(QuaternionMultiply(a->calm[i].shown, QuaternionInvert(q)));
                float ang = 2.0f * acosf(clampf(fabsf(a->calm[i].off.w), 0.0f, 1.0f));
                a->calm[i].dur = clampf(ang / (110.0f * DEG2RAD), 0.2f, 0.7f);
                a->calm[i].t = dt;
            }
        } else a->calm[i].dur = 0.0f;
        a->calm[i].raw = q;
        if (a->calm[i].t < a->calm[i].dur) {
            Quaternion o = a->calm[i].off;
            if (o.w < 0.0f) o = (Quaternion){ -o.x, -o.y, -o.z, -o.w };
            o = QuaternionSlerp(o, QuaternionIdentity(), rig_smooth(a->calm[i].t / a->calm[i].dur));
            q = QuaternionNormalize(QuaternionMultiply(o, q));
            p->local[BONES[i]].r = q;
        }
        a->calm[i].shown = q;
    }
    Vector3 t = p->local[BONE_PELVIS].t;
    if (a->calmOn) {
        a->calmHips.t += dt;
        if (Vector3Distance(t, a->calmHips.raw) > slide) {
            a->calmHips.off = vsub(a->calmHips.shown, t);
            a->calmHips.dur = clampf(vlen(a->calmHips.off) / (0.6f * a->ch->measure.s), 0.2f, 0.7f);
            a->calmHips.t = dt;
        }
    } else a->calmHips.dur = 0.0f;
    a->calmHips.raw = t;
    if (a->calmHips.t < a->calmHips.dur) t = vadd(t, vmul(a->calmHips.off, 1.0f - rig_smooth(a->calmHips.t / a->calmHips.dur)));
    p->local[BONE_PELVIS].t = a->calmHips.shown = t;
    a->calmOn = true;
}

/* One limb, bone by bone, eased over a jump: what was asked of it is kept, and shown from where it
 * was seen last. `jumps`: it's somewhere else already, however little its joints turned; `swings`:
 * it's hitting or kicking something, as fast as it goes. */
static void ease_limb(StageCalm *k, Pose *p, const int *bones, int n, bool on, bool jumps, bool swings, float dt)
{
    /* a jump is a turn out of nowhere, a good deal more than in the frame before it (a slap or a kick
     * is as quick, but gets up to speed), or one no arm or leg makes at all */
    const float turn = (swings ? 1000.0f : 840.0f) * DEG2RAD * dt, never = (swings ? 1700.0f : 1000.0f) * DEG2RAD * dt;
    Quaternion raw[4];
    if (!on) k->dur = 0.0f, jumps = false;
    k->t += dt;
    for (int i = 0; i < n; i++) {
        raw[i] = QuaternionNormalize(p->local[bones[i]].r);
        /* (a hand turned over with the wrist where it was, an elbow swung round to the other side) */
        float d = on ? quat_angle(raw[i], k->raw[i]) : 0.0f;
        /* (nor does a wrist on its own, the last of an arm's four, turn that fast) */
        if (d > never || (d > turn && (d > k->turned[i] * 1.8f || (i == 3 && !swings)))) jumps = true;
        k->turned[i] = d;
        k->raw[i] = raw[i];
    }
    if (jumps) {
        float most = 0.0f;
        for (int i = 0; i < n; i++) {
            k->off[i] = QuaternionNormalize(QuaternionMultiply(k->shown[i], QuaternionInvert(raw[i])));
            most = fmaxf(most, 2.0f * acosf(clampf(fabsf(k->off[i].w), 0.0f, 1.0f)));
        }
        k->dur = clampf(most / (200.0f * DEG2RAD), 0.18f, 0.5f);
        k->t = dt;
    }
    if (k->t < k->dur) {
        /* (what's asked goes on moving meanwhile, and the two together no faster than an arm goes from
         * one thing to the next: held to that, and eased again from there) */
        const float most = 600.0f * DEG2RAD * dt;
        Quaternion q[4];
        float over = 1.0f, left = 0.0f;
        for (int i = 0; i < n; i++) {
            Quaternion o = k->off[i];
            if (o.w < 0.0f) o = (Quaternion){ -o.x, -o.y, -o.z, -o.w };
            q[i] = QuaternionNormalize(QuaternionMultiply(QuaternionSlerp(o, QuaternionIdentity(), rig_smooth(k->t / k->dur)), raw[i]));
            over = fmaxf(over, quat_angle(q[i], k->shown[i]) / most);
        }
        for (int i = 0; i < n; i++) {
            if (over > 1.0f) {
                q[i] = QuaternionNormalize(QuaternionSlerp(k->shown[i], q[i], 1.0f / over));
                k->off[i] = QuaternionNormalize(QuaternionMultiply(q[i], QuaternionInvert(raw[i])));
                left = fmaxf(left, quat_angle(q[i], raw[i]));
            }
            p->local[bones[i]].r = raw[i] = q[i];
        }
        if (over > 1.0f) {
            k->dur = clampf(left / (200.0f * DEG2RAD), 0.1f, 0.5f);
            k->t = 0.0f;
        }
    }
    for (int i = 0; i < n; i++) k->shown[i] = raw[i];
}

/* The same for the arms and the legs, once they've been worked out: a hand that's been given
 * somewhere else to be (one thing let go for another, back to the side) goes there, it isn't
 * suddenly there; nor does it, or a foot, turn over in one frame. */
static void smooth_limbs(StageActor *a, Pose *p, float dt)
{
    if (dt <= 0.0f) return;
    for (int h = 0; h < 2; h++) {
        const int arm[4] = { RIG_CLAV[h], RIG_UPPER[h], RIG_FORE[h], RIG_HAND[h] };
        const int leg[3] = { RIG_THIGH[h], RIG_SHIN[h], RIG_FOOT[h] };
        Vector3 at = vsub(rig_jpos(a->world, RIG_HAND[h]), rig_jpos(a->world, BONE_CHEST));
        const float quick = 6.5f * a->ch->measure.s * dt;
        float went = Vector3Distance(at, a->wristWas[h]);
        bool jumps = went > 1.6f * quick || (went > quick && went > a->wristWent[h] * 1.8f);
        a->wristWas[h] = at;
        a->wristWent[h] = went;
        ease_limb(&a->calmArm[h], p, arm, 4, a->limbsOn, jumps, a->swings[h], dt);
        ease_limb(&a->calmLeg[h], p, leg, 3, a->limbsOn, false, a->swings[2 + h], dt);
    }
    a->limbsOn = true;
}

/* how far down a hand has to reach: bend the back, and the knees for the floor */
static void reach_low(StageActor *a, Vector3 targetM, float w)
{
    float Sy = rig_bind(a->ch, BONE_UPPERARM_L).y, P = rig_bind(a->ch, BONE_PELVIS).y;
    float reach = rig_arm_reach(a->ch);
    float drop = Sy - targetM.y - reach * 0.6f;
    if (drop <= 0.0f) return;
    float L = Sy - P;
    float crouch = clampf((drop - L * 0.55f) / (0.35f * a->ch->measure.s), 0.0f, 1.0f);
    float bend = acosf(clampf(1.0f - fminf(drop, L * 0.55f) / L, 0.3f, 1.0f));
    a->bend = fmaxf(a->bend, bend * w);
    a->crouchW = fmaxf(a->crouchW, crouch * w);
}

/* how far out in front a hand has to reach, past the arm's length: lean over to it, from the waist
 * ("one hand in his hair" across the table from him) */
static float reach_out(const StageActor *a, Vector3 targetM)
{
    float Sy = rig_bind(a->ch, BONE_UPPERARM_L).y, Sz = rig_bind(a->ch, BONE_UPPERARM_L).z, P = rig_bind(a->ch, BONE_PELVIS).y;
    float reach = rig_arm_reach(a->ch), L = Sy - P;
    float fwd = targetM.z - Sz, extra = fwd - reach * 0.85f;
    if (extra <= 0.0f || targetM.y > Sy - 0.05f || extra > 0.45f * a->ch->measure.s || L <= 0.0f) return 0.0f;
    return asinf(clampf(extra / L, 0.0f, 0.75f));
}

/* `now`, but no more than `up` more, or `down` less, a second than in the last frame */
static float follow(float *was, float now, float up, float down, float dt)
{
    float d = now - *was;
    if (d < 0.0f) d = -fminf(-d * fminf(dt * 9.0f, 1.0f) + 0.02f * dt, down * dt);
    *was = fmaxf(*was + fminf(d, up * dt), 0.0f);
    return *was;
}

static void apply_bend(StageActor *a, Pose *p)
{
    if (a->bend <= 0.0f && a->crouchW <= 0.0f) return;
    float d = a->bend * RAD2DEG;
    float sc = a->ch->measure.s;
    rig_add(p, BONE_PELVIS, d * 0.3f, 0, 0, 1);
    rig_add(p, BONE_SPINE, d * 0.35f, 0, 0, 1);
    rig_add(p, BONE_CHEST, d * 0.3f, 0, 0, 1);
    rig_add(p, BONE_NECK, -d * 0.15f, 0, 0, 1);
    rig_add(p, BONE_HEAD, -d * 0.15f, 0, 0, 1);
    if (!upright(a)) {   /* (what's left of it as they kneel or sit down from it) */
        p->local[BONE_PELVIS].t.y -= a->crouchW * rig_leg_len(a->ch) * 0.4f * (1.0f - clampf(a->postT / fmaxf(a->postDur, 0.1f), 0.0f, 1.0f));
        return;
    }
    float legX = rig_bind(a->ch, BONE_THIGH_L).x, A = rig_bind(a->ch, BONE_FOOT_L).y;
    float leg = rig_leg_len(a->ch);
    p->local[BONE_PELVIS].t.y -= a->crouchW * leg * 0.4f;
    p->local[BONE_PELVIS].t.z -= (a->bend * 0.08f + a->crouchW * 0.08f) * sc;
    for (int h = 0; h < 2; h++)
        set_goal(&a->foot[h], v3(rig_sg(h) * (legX + 0.03f * sc), A, 0.03f * sc), v3(rig_sg(h) * 0.3f, 0.1f, 1), v3(0, 1, 0), v3(rig_sg(h) * 0.1f, 0, 1), 1.0f);
}

/* Hands that should be on something low and can't get there (leaning on a barrel, a hand on
 * someone's knee) stop short in the air. Bend forward at the waist, from the spine up, until the
 * lowest such hand is in reach: the smallest bend that does it, up to 55 degrees more. */
static float clear_of_others(const EmoteStage *s, int ai);

/* `v` on its way to `want`: at most `up` (or `down`) a second, getting up to speed and slowing down
 * again rather than changing direction from one frame to the next (what's wanted can depend on
 * someone else who's moving, and on where this put them the frame before) */
static float eased(float v, float *vel, float want, float rate, float up, float down, float dt)
{
    *vel += (clampf((want - v) * rate, -down, up) - *vel) * fminf(dt * 14.0f, 1.0f);
    v += *vel * dt;
    if (v < 0.0f) v = *vel = 0.0f;
    return v;
}

static void reach_fix(EmoteStage *s, int ai, Pose *p, float dt)
{
    StageActor *a = &s->actors[ai];
    /* leaning on the hands solves its own bend (rig_posture), and more on top of it folded the
     * body past flat with the head under the table. Sitting, they lean forward from the seat to
     * someone standing in front of them, not only down to something low. */
    bool seated = (a->post.kind == SP_SIT || a->post.kind == SP_SIT_FLOOR) && posed(a) && !a->hasGoal;
    Character *c = a->ch;
    /* How far is worked out on a copy, and the body goes there at a bending pace: the hand it's
     * for can be on someone it also moves (a fist in his hair tipping his head back), and a bend
     * snapped to each frame's answer rocked back and forth from one frame to the next. */
    float want = 0.0f;
    Pose q = *p;
    for (int pass = 0; pass < 2 && (upright(a) || seated); pass++) {
        Vector3 piv = rig_jpos(a->world, BONE_SPINE);
        float need = 0.0f, wt = 0.0f;
        for (int h = 0; h < 2; h++) {
            const StageLimbGoal *g = &a->hand[h];
            if (!g->on || g->w < 0.05f || a->chaseHand[h]) continue;
            Vector3 sh = rig_jpos(a->world, RIG_UPPER[h]);
            if ((g->p.y > sh.y - 0.12f * c->measure.s && !seated) || g->p.z < piv.z) continue;   /* only low (or sat) and in front */
            float L = (vlen(c->skel.bones[RIG_FORE[h]].bindOffset) + vlen(c->skel.bones[RIG_HAND[h]].bindOffset)) * 0.97f;
            if (vlen(vsub(g->p, sh)) <= L) continue;
            /* the shoulder swings forward and down about the spine joint: till it's in reach, or as
             * far as that brings it nearer (folding double under a hand held high gets no closer) */
            float th = 0.0f, near = vlen(vsub(g->p, sh));
            Vector3 r0 = vsub(sh, piv);
            for (int k = 1; k <= (seated ? 20 : 28) && near > L; k++) {
                float at = (float)k * 2.0f * DEG2RAD;
                Vector3 r = v3(r0.x, r0.y * cosf(at) - r0.z * sinf(at), r0.y * sinf(at) + r0.z * cosf(at));
                float d = vlen(vsub(g->p, vadd(piv, r)));
                if (d > near - 0.002f * c->measure.s) break;
                near = d;
                th = at;
            }
            need = fmaxf(need, th);
            wt = fmaxf(wt, clampf(g->w, 0.0f, 1.0f));
        }
        if (need <= 0.0f) break;
        float d = need * RAD2DEG * wt;
        want += d;
        rig_add(&q, BONE_SPINE, d * 0.55f, 0, 0, 1);
        rig_add(&q, BONE_CHEST, d * 0.45f, 0, 0, 1);
        rig_add(&q, BONE_NECK, -d * 0.2f, 0, 0, 1);
        rig_compute(c, &q, a->world, NULL);
    }
    /* Not bending down onto someone to get there, though: the head and chest keep a hand's
     * breadth off anyone else's (or no nearer than they were), and the hand stops short. Down
     * past someone kneeling with their face in her lap to his groin behind it, she folded flat
     * over his back. */
    float cap = 90.0f;
    if (want > 0.0f && s->actorCount > 1) {
        const float gap = 0.06f * c->measure.s;
        rig_compute(c, p, a->world, NULL);
        float floor0 = fmaxf(-gap, clear_of_others(s, ai));
        for (float d = want; d > 0.0f; d -= 4.0f) {
            Pose r = *p;
            rig_add(&r, BONE_SPINE, d * 0.55f, 0, 0, 1);
            rig_add(&r, BONE_CHEST, d * 0.45f, 0, 0, 1);
            rig_add(&r, BONE_NECK, -d * 0.2f, 0, 0, 1);
            rig_compute(c, &r, a->world, NULL);
            if (clear_of_others(s, ai) <= floor0 + 0.002f) break;
            cap = fmaxf(d - 4.0f, 0.0f);
        }
    }
    /* (the limit eased too: worked out afresh each frame it came out a step one way, then the
     * other, and the head snapped back and forth with it) */
    a->reachCut += (90.0f - cap - a->reachCut) * fminf(dt * 4.0f, 1.0f);
    want = fminf(want, 90.0f - a->reachCut);
    /* (towards it smoothly, at most 90 degrees a second; letting go is a little quicker) */
    a->reachLean = eased(a->reachLean, &a->reachVel, want, 6.0f, 90.0f, 120.0f, dt);
    if (a->reachLean < 0.05f) {
        a->reachLean = 0.0f;
        rig_compute(c, p, a->world, NULL);
        return;
    }
    float d = a->reachLean;
    rig_add(p, BONE_SPINE, d * 0.55f, 0, 0, 1);
    rig_add(p, BONE_CHEST, d * 0.45f, 0, 0, 1);
    rig_add(p, BONE_NECK, -d * 0.2f, 0, 0, 1);
    rig_compute(c, p, a->world, NULL);
}

/* ------------------------------------------------------------------ the body as capsules */

/* each person as a few capsules (round-ended rods), for telling when two bodies, or an arm and its
 * own body, have gone into each other: the head, the torso, the thighs and shins, the upper arms
 * and the forearms with the hand */
enum { BS_HEAD, BS_TORSO, BS_THIGH_L, BS_THIGH_R, BS_SHIN_L, BS_SHIN_R, BS_UPARM_L, BS_UPARM_R, BS_FOREARM_L, BS_FOREARM_R, BS_COUNT };
typedef struct BodySeg { Vector3 a, b; float r; } BodySeg;

static const char *const BODY_SEG_NAME[BS_COUNT] = { "head", "torso", "left thigh", "right thigh", "left shin", "right shin",
                                                     "left upper arm", "right upper arm", "left forearm", "right forearm" };

static void body_segs(const StageActor *a, BodySeg *g)
{
    float sc = a->ch->measure.s;
    Vector3 neck = actor_joint(a, BONE_NECK), head = actor_joint(a, BONE_HEAD);
    Vector3 up = vnorm(vsub(head, neck));
    g[BS_HEAD] = (BodySeg){ vadd(head, vmul(up, 0.05f * sc)), vadd(head, vmul(up, 0.14f * sc)), 0.115f * sc };   /* (with the hair) */
    g[BS_TORSO] = (BodySeg){ actor_joint(a, BONE_SPINE), neck, 0.11f * sc };
    for (int h = 0; h < 2; h++) {
        int th = h ? BONE_THIGH_R : BONE_THIGH_L, sh = h ? BONE_SHIN_R : BONE_SHIN_L, ft = h ? BONE_FOOT_R : BONE_FOOT_L;
        int ua = h ? BONE_UPPERARM_R : BONE_UPPERARM_L, fa = h ? BONE_FOREARM_R : BONE_FOREARM_L, hd = h ? BONE_HAND_R : BONE_HAND_L;
        Vector3 hand = actor_joint(a, hd), elbow = actor_joint(a, fa);
        g[BS_THIGH_L + h] = (BodySeg){ actor_joint(a, th), actor_joint(a, sh), 0.075f * sc };
        g[BS_SHIN_L + h] = (BodySeg){ actor_joint(a, sh), actor_joint(a, ft), 0.05f * sc };
        g[BS_UPARM_L + h] = (BodySeg){ actor_joint(a, ua), elbow, 0.045f * sc };
        /* (to the knuckles: past the wrist joint) */
        g[BS_FOREARM_L + h] = (BodySeg){ elbow, vadd(hand, vmul(vnorm(vsub(hand, elbow)), 0.07f * sc)), 0.035f * sc };
    }
}

/* the shortest distance between two segments */
static float seg_dist(Vector3 p1, Vector3 q1, Vector3 p2, Vector3 q2)
{
    Vector3 d1 = vsub(q1, p1), d2 = vsub(q2, p2), r = vsub(p1, p2);
    float a = Vector3DotProduct(d1, d1), e = Vector3DotProduct(d2, d2), f = Vector3DotProduct(d2, r);
    float s = 0.0f, t = 0.0f;
    if (a <= 1e-8f && e <= 1e-8f) return vlen(r);
    if (a <= 1e-8f) t = clampf(f / e, 0.0f, 1.0f);
    else {
        float c = Vector3DotProduct(d1, r);
        if (e <= 1e-8f) s = clampf(-c / a, 0.0f, 1.0f);
        else {
            float b = Vector3DotProduct(d1, d2), den = a * e - b * b;
            s = den > 1e-8f ? clampf((b * f - c * e) / den, 0.0f, 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) { t = 0.0f; s = clampf(-c / a, 0.0f, 1.0f); }
            else if (t > 1.0f) { t = 1.0f; s = clampf((b - c) / a, 0.0f, 1.0f); }
        }
    }
    return vlen(vsub(vadd(p1, vmul(d1, s)), vadd(p2, vmul(d2, t))));
}

/* which pairs count: two people, every pair (a hand on someone rests on them, it doesn't sink
 * in, so even forearms count, a little less); one person, an arm in their own torso or head, a
 * head in their own thighs */
static float seg_overlap(int u, int v, bool self)
{
    bool armU = u >= BS_UPARM_L, armV = v >= BS_UPARM_L;
    if (!self) return armU || armV ? 0.6f : 1.0f;
    if (armU == armV) return 0.0f;
    int other = armU ? v : u, arm = armU ? u : v;
    if (other == BS_TORSO) return arm >= BS_FOREARM_L ? 1.0f : 0.0f;   /* (the upper arm hangs against the side) */
    if (other == BS_HEAD) return 1.0f;
    return 0.0f;
}

/* Two bodies don't go into each other: a head or torso that a bend has put into someone else's
 * head, torso or thighs (leaning in over someone kneeling close, reaching for their hair, a
 * forward lean with someone on their lap) straightens up, back past upright a little if it has
 * to, until it's clear. Not toward someone their own mouth is on (a kiss, a mouth on them): that
 * closeness is the point. Worked out on a copy and eased into, like reach_fix. */
static float clear_of_others(const EmoteStage *s, int ai)
{
    BodySeg g[BS_COUNT], o[BS_COUNT];
    body_segs(&s->actors[ai], g);
    float worst = -1.0f;   /* (less than nothing: that far clear) */
    for (int bi = 0; bi < s->actorCount; bi++) {
        if (bi == ai || s->actors[bi].gone) continue;
        bool mouth = false;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !mouth; i++) {
            const StageAct *x = &s->acts[i];
            mouth = x->live && x->w > 0.0f && x->actor == ai && x->tactor == bi && head_contact(x);   /* (till it's off them) */
        }
        if (mouth) continue;
        body_segs(&s->actors[bi], o);
        static const int MINE[] = { BS_HEAD, BS_TORSO }, THEIRS[] = { BS_HEAD, BS_TORSO, BS_THIGH_L, BS_THIGH_R };
        for (int u = 0; u < 2; u++)
            for (int v = 0; v < 4; v++) {
                const BodySeg *p = &g[MINE[u]], *q = &o[THEIRS[v]];
                worst = fmaxf(worst, p->r + q->r - seg_dist(p->a, p->b, q->a, q->b));
            }
    }
    return worst;
}

static void body_clear(EmoteStage *s, int ai, Pose *p, float dt)
{
    StageActor *a = &s->actors[ai];
    Character *c = a->ch;
    StagePosture k = a->post.kind;
    float want = 0.0f;
    const float allow = 0.015f * c->measure.s;
    bool bends = k == SP_STAND || k == SP_SIT || k == SP_SIT_FLOOR || k == SP_KNEEL || k == SP_KNEEL2 || k == SP_STRADDLE;
    if (bends && s->actorCount > 1 && clear_of_others(s, ai) > allow) {
        /* the least straightening that clears it; the most it can (leaning back 12 degrees past
         * upright) if nothing does */
        Matrix keep[BONE_COUNT];
        memcpy(keep, a->world, sizeof keep);
        Vector3 pv = rig_jpos(a->world, BONE_PELVIS), nk = rig_jpos(a->world, BONE_NECK);
        float pitch = atan2f(nk.z - pv.z, nk.y - pv.y) * RAD2DEG, most = fmaxf(pitch + 12.0f, 0.0f);
        float best = 1e9f;
        for (float d = 4.0f; d <= most + 0.01f; d += 4.0f) {
            Pose q = *p;
            rig_add(&q, BONE_SPINE, -d * 0.55f, 0, 0, 1);
            rig_add(&q, BONE_CHEST, -d * 0.45f, 0, 0, 1);
            rig_compute(c, &q, a->world, NULL);
            float in = clear_of_others(s, ai);
            if (in < best - 0.005f) best = in, want = d;
            if (in <= allow) break;
        }
        memcpy(a->world, keep, sizeof keep);
    }
    /* legs in someone else's legs (kneeling close, then sat back, the other's knees together
     * again): whoever's on their own feet or knees, not on their way somewhere, shifts back out
     * of them, a little at a time */
    bool free = (k == SP_STAND || k == SP_KNEEL || k == SP_KNEEL2 || k == SP_CROUCH) && !a->hasGoal && posed(a) &&
                a->post.prop < 0 && a->post.height <= 0.01f;   /* (on the floor: not shuffled about on a bed) */
    for (int bi = 0; bi < s->actorCount && free; bi++) {
        if (bi == ai || s->actors[bi].gone) continue;
        const StageActor *b = &s->actors[bi];
        if ((b->post.kind == SP_STRADDLE && b->post.onActor == ai) || b->post.kind == SP_LIE) continue;
        /* (not out of someone they've just come in close to on purpose: "kneels close", a
         * position's "near") */
        bool mouth = false;
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !mouth; i++) {
            const StageAct *x = &s->acts[i];
            if (!x->live || x->ending) continue;
            /* (from when they set off for it: else the one whose shoulder it is backs away) */
            mouth = (head_contact(x) && ((x->actor == ai && x->tactor == bi) || (x->actor == bi && x->tactor == ai))) ||
                    (x->actor == ai && x->tactor == bi && x->cmd.near > 0.0f && ((x->chans & CH_POSTURE) || x->cmd.action == EA_MOVE));
            /* (nor out of someone they hold close up behind, by the hips or the neck) */
            mouth |= x->actor == ai && x->tactor == bi && x->cmd.mode == EM_HOLD && (x->cmd.eff == EP_HAND || x->cmd.eff == EP_NONE) &&
                     (x->cmd.action == EA_PLACE || x->cmd.action == EA_HOLD) &&
                     Vector3DotProduct(flatv(vsub(c->position, b->ch->position)), fwd_of(b->ch->yaw)) <
                         -0.6f * fmaxf(flat_dist(c->position, b->ch->position), 1e-3f);
            /* (nor from a boot they've put up on the seat between someone's legs) */
            mouth |= x->actor == ai && x->cmd.eff == EP_FOOT && x->cmd.action == EA_PLACE && x->prop >= 0 &&
                     x->cmd.obj.kind == ER_ACTOR && stage_of(s, x->cmd.obj.id) == bi && x->cmd.obj.side == ES_BOTH;
        }
        if (mouth) continue;
        BodySeg g[BS_COUNT], o[BS_COUNT];
        body_segs(a, g);
        body_segs(b, o);
        static const int MINE[] = { BS_TORSO, BS_THIGH_L, BS_THIGH_R, BS_SHIN_L, BS_SHIN_R }, THEIRS[] = { BS_THIGH_L, BS_THIGH_R, BS_SHIN_L, BS_SHIN_R };
        float in = 0.0f;
        for (int u = 0; u < 5; u++)
            for (int v = 0; v < 4; v++)
                in = fmaxf(in, g[MINE[u]].r + o[THEIRS[v]].r - seg_dist(g[MINE[u]].a, g[MINE[u]].b, o[THEIRS[v]].a, o[THEIRS[v]].b));
        if (in <= 0.02f * c->measure.s) continue;
        Vector3 away = flatv(vsub(actor_joint(a, BONE_PELVIS), actor_joint(b, BONE_PELVIS)));
        if (vlen(away) < 1e-3f) away = fwd_of(c->yaw + PI);
        a->shove = vadd(a->shove, vmul(vnorm(away), fminf(in * 3.0f, 0.4f) * dt * 6.0f));
    }
    /* (quick to get out of someone, slower to come back) */
    a->clearLean = eased(a->clearLean, &a->clearVel, want, 8.0f, 160.0f, 60.0f, dt);
    if (a->clearLean < 0.05f) {
        a->clearLean = 0.0f;
        return;
    }
    rig_add(p, BONE_SPINE, -a->clearLean * 0.55f, 0, 0, 1);
    rig_add(p, BONE_CHEST, -a->clearLean * 0.45f, 0, 0, 1);
    rig_compute(c, p, a->world, NULL);
}

/* How far an arm (as it is in a->world now) is in a body: its own torso and head (the forearm;
 * the upper arm only the head, it hangs against the side), or anyone else's torso and head (up to
 * the wrist: a hand on them rests there). */
static float arm_in_body(const EmoteStage *s, int ai, int h, bool ownHead)
{
    const StageActor *a = &s->actors[ai];
    float sc = a->ch->measure.s;
    BodySeg g[BS_COUNT];
    body_segs(a, g);
    const BodySeg *up = &g[BS_UPARM_L + h], *fa = &g[BS_FOREARM_L + h];
    Vector3 wrist = actor_joint(a, h ? BONE_HAND_R : BONE_HAND_L);
    float in = 0.0f;
    in = fmaxf(in, fa->r + g[BS_TORSO].r - seg_dist(fa->a, fa->b, g[BS_TORSO].a, g[BS_TORSO].b));
    if (!ownHead) in = fmaxf(in, fa->r + g[BS_HEAD].r - seg_dist(fa->a, fa->b, g[BS_HEAD].a, g[BS_HEAD].b));
    in = fmaxf(in, up->r + g[BS_HEAD].r - seg_dist(up->a, up->b, g[BS_HEAD].a, g[BS_HEAD].b));
    for (int bi = 0; bi < s->actorCount; bi++) {
        if (bi == ai || s->actors[bi].gone) continue;
        BodySeg o[BS_COUNT];
        body_segs(&s->actors[bi], o);
        for (int v = BS_HEAD; v <= BS_TORSO; v++) {
            in = fmaxf(in, fa->r + o[v].r - seg_dist(fa->a, wrist, o[v].a, o[v].b) - 0.02f * sc);
            in = fmaxf(in, up->r + o[v].r - seg_dist(up->a, up->b, o[v].a, o[v].b) - 0.02f * sc);
        }
    }
    return in;
}

/* The arm reaching for its goal, the elbow swung round (about the line from the shoulder to the
 * hand, the hand staying where it's going) as little as gets the arm out of a body: reaching up
 * across the face to someone's hair, a hand down past the belly. Eased like the bends. */
static void arm_ik_clear(EmoteStage *s, int ai, Pose *p, int h, float dt)
{
    StageActor *a = &s->actors[ai];
    Character *c = a->ch;
    StageLimbGoal g = a->hand[h];
    if (!g.on || g.w <= 0.001f) {
        a->armSwivel[h] = 0.0f;
        return;
    }
    float sg = rig_sg(h);
    Vector3 pole0 = vlen(g.pole) > 1e-4f ? vnorm(g.pole) : vnorm(v3(sg * 0.5f, -0.3f, -1.0f));
    Vector3 axis = vsub(g.p, rig_jpos(a->world, RIG_UPPER[h]));
    float want = 0.0f;
    if (vlen(axis) > 1e-3f) {
        axis = vnorm(axis);
        Matrix keep[BONE_COUNT];
        memcpy(keep, a->world, sizeof keep);
        const float allow = 0.01f * c->measure.s;
        /* nearest to where the elbow is now first, so it doesn't flip from side to side */
        float best = 1e9f, cur = a->armSwivel[h];
        float tries[13];
        int nt = 0;
        tries[nt++] = cur;
        for (int k = 1; k <= 6; k++) {
            tries[nt++] = cur + (float)k * 0.35f;
            tries[nt++] = cur - (float)k * 0.35f;
        }
        for (int i = 0; i < nt; i++) {
            float th = clampf(tries[i], -2.1f, 2.1f);
            Pose q = *p;
            StageLimbGoal g2 = g;
            g2.pole = Vector3RotateByAxisAngle(pole0, axis, th);
            rig_arm_ik(c, &q, a->world, h, &g2);
            float in = arm_in_body(s, ai, h, g.ownHead);
            memcpy(a->world, keep, sizeof keep);
            if (i == 0 && in <= allow) { best = in; want = th; break; }
            if (in < best - 0.004f) best = in, want = th;
            if (in <= allow) break;
        }
        /* (back toward the way it'd go of itself when nothing's in the way) */
        if (best > allow && fabsf(want) < 1e-3f) want = 0.0f;
        if (best <= allow && want == cur && fabsf(cur) > 1e-3f) {
            Pose q = *p;
            StageLimbGoal g2 = g;
            float back = cur * (1.0f - fminf(dt * 2.0f, 1.0f));
            g2.pole = Vector3RotateByAxisAngle(pole0, axis, back);
            rig_arm_ik(c, &q, a->world, h, &g2);
            if (arm_in_body(s, ai, h, g.ownHead) <= allow) want = back;
            memcpy(a->world, keep, sizeof keep);
        }
    }
    float diff = want - a->armSwivel[h], step = fminf(fabsf(diff) * fminf(dt * 12.0f, 1.0f), 8.0f * dt);
    a->armSwivel[h] += diff > 0.0f ? step : -step;
    g.pole = vlen(axis) > 1e-3f ? Vector3RotateByAxisAngle(pole0, axis, a->armSwivel[h]) : pole0;
    rig_arm_ik(c, p, a->world, h, &g);
}

/* A head contact: bends the back, chest, neck and head (yaw and pitch, or roll and pitch for
 * the side of the head) until the point of ours (x->sub: lips, forehead, the side of the head)
 * is on the target, a few passes measuring where it got to. A kiss on the lips tilts the head
 * so the noses pass, and when they lean in too they meet halfway. */
static void apply_head_contact(EmoteStage *s, StageActor *a, StageAct *x, Pose *p, float dt)
{
    if (!head_contact(x) || x->phase == 0 || x->w <= 0.0f) return;
    Vector3 tw, tn;
    if (!head_target(s, x, &tw, &tn)) return;
    Character *c = a->ch;
    const float sc = c->measure.s;
    bool lips = x->cmd.action == EA_KISS && x->tpart == EP_MOUTH && x->tactor >= 0;
    if (lips) {
        /* both leaning in: the middle */
        const StageActor *b = &s->actors[x->tactor];
        for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
            const StageAct *o = &s->acts[i];
            if (o->live && o != x && o->actor == x->tactor && o->tactor == x->actor && o->cmd.action == EA_KISS && o->w > 0.0f) {
                Vector3 mine = actor_part(a, EP_MOUTH, 1, NULL);
                tw = vadd(mine, vmul(vsub(tw, mine), 0.5f * o->w + (1.0f - o->w)));
                break;
            }
        }
        (void)b;
    }
    /* lying back with someone astride the face: the mouth is where it is, under them (the bends
     * below are for someone upright, and lying they lifted the head off the bed past them) */
    if (a->post.kind == SP_LIE && posed(a)) {
        Vector3 mp = actor_part(a, (EmotePart)x->sub, 1, NULL);
        if (Vector3Distance(mp, tw) < 0.3f * sc) return;
    }
    Vector3 tm = to_model(a, vadd(tw, vmul(tn, (lips ? 0.004f : 0.012f) * sc)));
    /* kneeling to something low (a lap, someone seated): back onto the heels first, the hips
     * down and back, and the bend from there (from upright knees the mouth can't come down
     * to a seat's height, and the chest went into the one sat there) */
    if ((a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2) && posed(a)) {
        float low = rig_jpos(a->world, BONE_SPINE).y - tm.y;
        if (low > -0.1f * sc) {
            float drop = clampf(low + 0.12f * sc, 0.0f, 0.3f * sc) * rig_smooth(x->w);
            p->local[BONE_PELVIS].t.y -= drop;
            p->local[BONE_PELVIS].t.z -= drop * 0.0f;
            rig_compute(c, p, a->world, a->skin);
        }
    }
    bool side = x->sub == EP_EAR || x->sub == EP_CHEEK;
    int hs = side ? (tm.x >= 0.0f ? 0 : 1) : 1;   /* the side of our head toward it */
    static const int J[4] = { BONE_SPINE, BONE_CHEST, BONE_NECK, BONE_HEAD };
    static const float SH[4] = { 0.3f, 0.3f, 0.22f, 0.18f };
    float tilt = lips ? 13.0f : 0.0f;
    Pose base = *p;
    /* up to someone above (sat with them astride her lap): the chin comes up to them. Bent
     * forward from the waist only, the head level, the forehead got there first, into his face. */
    float up = 0.0f;
    if (!side) {
        Vector3 hp0;
        rig_part(c, a->skin, (EmotePart)x->sub, hs, &hp0, NULL);
        Vector3 d = vsub(tm, hp0);
        up = clampf(atan2f(d.y, sqrtf(d.x * d.x + d.z * d.z) + 0.05f * sc) * RAD2DEG * 0.8f, 0.0f, 35.0f);
    }
    bool deep = (a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2) && posed(a) && !side &&
                tm.y < rig_jpos(a->world, BONE_SPINE).y - 0.05f * sc;
    float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
    for (int it = 0; it < 6; it++) {
        *p = base;
        for (int j = 0; j < 4; j++) rig_add(p, J[j], pitch * SH[j] * RAD2DEG, yaw * SH[j] * RAD2DEG, roll * SH[j] * RAD2DEG, 1);
        if (tilt > 0.0f) rig_add(p, BONE_HEAD, 0, 0, tilt, 1);
        if (up > 0.0f) rig_add(p, BONE_NECK, -up * 0.4f, 0, 0, 1), rig_add(p, BONE_HEAD, -up * 0.6f, 0, 0, 1);
        rig_compute(c, p, a->world, a->skin);
        Vector3 hp;
        rig_part(c, a->skin, (EmotePart)x->sub, hs, &hp, NULL);
        Vector3 piv = rig_jpos(a->world, BONE_SPINE);
        Vector3 v = vsub(hp, piv), u = vsub(tm, piv);
        float dYaw = 0.0f, dRoll = 0.0f, dPitch;
        if (side) {
            dPitch = atan2f(u.z, u.y) - atan2f(v.z, v.y);
            dRoll = atan2f(-u.x, u.y) - atan2f(-v.x, v.y);
        } else {
            dYaw = wrapf(atan2f(u.x, u.z) - atan2f(v.x, v.z));
            dPitch = atan2f(sqrtf(u.x * u.x + u.z * u.z), u.y) - atan2f(sqrtf(v.x * v.x + v.z * v.z), v.y);
        }
        yaw = clampf(yaw + dYaw, -0.9f, 0.9f);
        /* (kneeling, down to something lower than the hips, someone lying there: folded over
         * the knees, the head down past them) */
        pitch = clampf(pitch + dPitch, -0.4f, deep ? 2.1f : 1.5f);
        roll = clampf(roll + dRoll, -0.75f, 0.75f);
        if (fabsf(dYaw) + fabsf(dPitch) + fabsf(dRoll) < 0.002f) break;
    }
    /* (eased toward it: two people each aiming at the other's moving head, a kiss and the
     * other's gaze, chased each other back and forth a frame behind) */
    if (!x->hcSet) {
        x->hcPitch = pitch, x->hcYaw = yaw, x->hcRoll = roll, x->hcUp = up;
        x->hcSet = true;
    } else {
        float k = fminf(dt * 10.0f, 1.0f);
        x->hcPitch += (pitch - x->hcPitch) * k;
        x->hcYaw += (yaw - x->hcYaw) * k;
        x->hcRoll += (roll - x->hcRoll) * k;
        x->hcUp += (up - x->hcUp) * k;
    }
    pitch = x->hcPitch, yaw = x->hcYaw, roll = x->hcRoll, up = x->hcUp;
    float e = rig_smooth(x->w);
    *p = base;
    for (int j = 0; j < 4; j++) rig_add(p, J[j], pitch * SH[j] * RAD2DEG * e, yaw * SH[j] * RAD2DEG * e, roll * SH[j] * RAD2DEG * e, 1);
    if (tilt > 0.0f) rig_add(p, BONE_HEAD, 0, 0, tilt * e, 1);
    if (up > 0.0f) rig_add(p, BONE_NECK, -up * 0.4f * e, 0, 0, 1), rig_add(p, BONE_HEAD, -up * 0.6f * e, 0, 0, 1);
    (void)sc;
}

/* head gestures, after the gaze */
static void apply_head(EmoteStage *s, StageActor *a, StageAct *x, Pose *p)
{
    const EmoteAction act = x->cmd.action;
    float t = x->t * act_sp(x), w = x->w, I = act_I(x);
    if (x->phase == 0 || w <= 0.0f) return;
    switch (act) {
    case EA_PIECE:
        apply_piece(a, x, p, PIECE_HEAD);
        break;
    case EA_NOD: {
        int n = act_count(x, 1);
        if (x->cmd.mode == EM_LOOP) n = 100;
        float T = 0.55f;
        if (t < n * T) {
            float ph = fmodf(t, T) / T;
            float d = 14.0f * I * sinf(PI * ph) * w;
            rig_add(p, BONE_HEAD, d * 0.65f, 0, 0, 1);
            rig_add(p, BONE_NECK, d * 0.35f, 0, 0, 1);
        }
        break;
    }
    case EA_SHAKE_HEAD: {
        float dur = x->dur * act_sp(x);
        float e = rig_env(t, 0.0f, 0.12f, dur - 0.2f, dur) * w;
        float d = 17.0f * I * sinf(t * 2.0f * PI * 2.2f) * e;
        rig_add(p, BONE_HEAD, 0, d * 0.7f, 0, 1);
        rig_add(p, BONE_NECK, 0, d * 0.3f, 0, 1);
        break;
    }
    case EA_TILT_HEAD: {
        float dir = x->cmd.effSide == ES_LEFT || (x->cmd.target.kind == ER_DIR && x->cmd.target.id == ED_LEFT) ? -1.0f : 1.0f;
        rig_add(p, BONE_HEAD, 0, 0, 14.0f * I * w * dir, 1);
        rig_add(p, BONE_NECK, 0, 0, 4.0f * I * w * dir, 1);
        break;
    }
    case EA_LOWER_HEAD:
        rig_add(p, BONE_HEAD, 17.0f * I * w, 0, 0, 1);
        rig_add(p, BONE_NECK, 11.0f * I * w, 0, 0, 1);
        break;
    case EA_RAISE_HEAD:
        rig_add(p, BONE_HEAD, -12.0f * I * w, 0, 0, 1);
        rig_add(p, BONE_NECK, -6.0f * I * w, 0, 0, 1);
        break;
    case EA_THINK:
        rig_add(p, BONE_HEAD, -4.0f * w, 0, 6.0f * w, 1);
        break;
    case EA_FACEPALM:
        rig_add(p, BONE_HEAD, 14.0f * w * rig_env(t, 0.2f, 0.6f, 1.8f, 2.3f), 0, 0, 1);
        break;
    case EA_DRINK:
        rig_add(p, BONE_HEAD, -12.0f * w * rig_env(t, 0.45f, 0.8f, 1.6f, 2.1f), 0, 0, 1);
        break;
    case EA_SCRATCH_HEAD:
        rig_add(p, BONE_HEAD, 3.0f * w, 0, (x->side == 0 ? -6.0f : 6.0f) * w, 1);
        break;
    default: break;
    }
    (void)s;
}

static void wave_fk(StageActor *a, StageAct *x, Pose *p)
{
    static const int R[4] = { BONE_SHOULDER_R, BONE_UPPERARM_R, BONE_FOREARM_R, BONE_HAND_R };
    static const int L[4] = { BONE_SHOULDER_L, BONE_UPPERARM_L, BONE_FOREARM_L, BONE_HAND_L };
    float t = x->t * act_sp(x);
    int n = x->sub > 0 ? x->sub : 1;
    float extra = (n - 1) * 1.2f;
    if (x->sub >= 1000) extra = fmaxf(0.0f, x->dur * act_sp(x) - 3.0f);
    float tc;
    if (t < 1.35f) tc = t;
    else if (t < 1.35f + extra) tc = 0.75f + fmodf(t - 0.75f, 0.6f);
    else tc = fminf(t - extra, 2.999f);
    if (x->ending) tc = fmaxf(tc, 2.3f + (1.0f - x->w) * 0.6f);   /* cut short: lower the arm */
    Pose cp;
    bool mask[MAX_BONES];
    clip_sample(anim_wave(), tc, &cp, mask);
    float w = x->ending ? 1.0f : x->w;
    if (x->ending && x->t * act_sp(x) < 2.3f) w = x->w;
    for (int k = 0; k < 4; k++) {
        Quaternion q = cp.local[R[k]].r;
        int b = x->side == 0 ? L[k] : R[k];
        if (x->side == 0) q = rig_mirror(q);
        p->local[b].r = QuaternionNormalize(QuaternionSlerp(p->local[b].r, q, w));
    }
    suppress(a, x->side, w);
}

/* arms and legs: FK gestures straight into the pose, the rest as IK goals */
static void apply_limbs(EmoteStage *s, StageActor *a, StageAct *x, Pose *p)
{
    const EmoteAction act = x->cmd.action;
    float sp = act_sp(x), t = x->t * sp, w = x->w, I = act_I(x);
    const BodyMeasure *m = &a->ch->measure;
    float sc = m->s, reach = rig_arm_reach(a->ch);
    if (x->phase == 0 || w <= 0.0f) return;
    int side = x->side == 2 ? 1 : x->side;
    float sg = rig_sg(side);
    Vector3 S = rig_jpos(a->world, RIG_UPPER[side]);
    switch (act) {
    case EA_PIECE:
        apply_piece(a, x, p, PIECE_LIMBS);
        break;
    case EA_WAVE:
        wave_fk(a, x, p);
        break;
    case EA_POINT: {
        Vector3 tp;
        Vector3 dir = v3(0, 0, 1);
        if (x->tactor >= 0 || x->prop >= 0 || x->cmd.target.kind != ER_NONE) {
            StageAct tmp = *x;
            if (tmp.cmd.action == EA_POINT) tmp.cmd.action = EA_LOOK;
            if (look_point(s, &tmp, &tp)) dir = vnorm(vsub(to_model(a, tp), S));
        }
        float e = x->dur > 0 ? rig_env(t, 0.0f, 0.35f, x->dur * sp - 0.45f, x->dur * sp) : 1.0f;
        Vector3 g = vadd(S, vmul(dir, reach * 0.9f));
        Vector3 palm = vsub(v3(0, -1, 0), vmul(dir, -dir.y));
        set_goal(&a->hand[side], g, v3(sg * 0.6f, -0.7f, -0.3f), palm, dir, w * e);
        break;
    }
    case EA_BECKON: {
        Vector3 dir = v3(0, -0.15f, 1);
        Vector3 tp;
        if (x->tactor >= 0 && look_point(s, x, &tp)) dir = vnorm(vsub(to_model(a, tp), S));
        dir = vnorm(vadd(flatv(dir), v3(0, -0.25f, 0)));
        float e = rig_env(t, 0.0f, 0.35f, x->dur * sp - 0.4f, x->dur * sp);
        float curl = 0.5f + 0.5f * sinf(t * 2.0f * PI * 1.6f);
        Vector3 g = vadd(S, vmul(dir, reach * (0.78f - 0.28f * curl)));
        set_goal(&a->hand[side], g, v3(sg * 0.5f, -1, -0.3f), v3(0, 1, 0), vnorm(vadd(dir, v3(0, 0.6f * curl, 0))), w * e);
        break;
    }
    case EA_SALUTE: {
        float e = rig_env(t, 0.0f, 0.3f, x->dur * sp - 0.5f, x->dur * sp);
        Vector3 g = head_pt(a, sg * 0.75f, 0.42f, 1.05f);
        g = vsub(g, vmul(bdir(a, BONE_HEAD, v3(-sg, 0.1f, 0.2f)), m->handLen * 0.45f));
        set_goal(&a->hand[side], g, v3(sg * 1.0f, -0.1f, 0.2f), bdir(a, BONE_HEAD, v3(0, -0.6f, 0.8f)), bdir(a, BONE_HEAD, v3(-sg, 0.35f, 0.2f)), w * e);
        break;
    }
    case EA_RAISE_HAND: {
        float e = x->dur > 0 ? rig_env(t, 0.0f, 0.3f, x->dur * sp - 0.4f, x->dur * sp) : 1.0f;
        if (x->side == 2) {
            for (int h = 0; h < 2; h++) {
                float g = rig_sg(h);
                Vector3 at = vadd(rig_jpos(a->world, RIG_UPPER[h]), v3(g * 0.14f * sc, reach * (0.2f + 0.14f * fminf(I, 1.5f)), 0.2f * sc));
                set_goal(&a->hand[h], at, v3(g * 0.7f, -1, -0.1f), v3(0, 0, 1), v3(g * 0.12f, 1, 0), w * e);
            }
            break;
        }
        Vector3 g = vadd(S, v3(sg * 0.1f * sc, reach * 0.88f, 0.08f * sc));
        set_goal(&a->hand[side], g, v3(sg * 1, -0.3f, 0), v3(0, 0, 1), v3(0, 1, 0), w * e);
        break;
    }
    case EA_FIST: {
        float e = x->dur > 0 ? rig_env(t, 0.0f, 0.3f, x->dur * sp - 0.4f, x->dur * sp) : 1.0f;
        float shake = I > 1.2f ? 0.03f * sinf(t * 2.0f * PI * 3.5f) : 0.0f;
        Vector3 g = vadd(S, v3(-sg * 0.04f * sc, -0.1f * sc + shake, reach * 0.55f));
        set_goal(&a->hand[side], g, v3(sg * 0.6f, -1, 0), v3(-sg, 0, 0), v3(0, 0.8f, 0.4f), w * e);
        a->hand[side].fist = true;
        break;
    }
    case EA_OFFER_HAND: {
        Vector3 dir = v3(0, 0, 1);
        Vector3 tp;
        if (x->tactor >= 0 && look_point(s, x, &tp)) dir = vnorm(flatv(vsub(to_model(a, tp), S)));
        float e = x->dur > 0 ? rig_env(t, 0.0f, 0.35f, x->dur * sp - 0.45f, x->dur * sp) : 1.0f;
        if (x->reaction && x->sub == MEET) {
            Vector3 at = to_model(a, meet_point(s, x->tactor, x->actor, side));
            set_goal(&a->hand[side], vsub(at, vmul(dir, a->ch->measure.handLen * 0.5f)), v3(sg * 0.5f, -1, -0.3f), v3(-sg * 0.5f, 0.85f, 0), dir, w);
            break;
        }
        bool toKiss = x->reaction && x->sub == 1;
        Vector3 g = vadd(vadd(S, vmul(dir, reach * 0.7f)), v3(0, -0.22f * sc, 0));
        if (toKiss) g = to_model(a, hand_to_kiss(s, x->actor, x->tactor, side));
        /* held out to be kissed (react): palm down, the fingers to them */
        Vector3 palm = toKiss ? v3(0, -1, 0) : v3(0, 1, 0);
        set_goal(&a->hand[side], g, v3(sg * 0.5f, -1, -0.3f), palm, dir, w * e);
        break;
    }
    case EA_SCRATCH_HEAD: {
        float e = rig_env(t, 0.0f, 0.4f, x->dur * sp - 0.45f, x->dur * sp);
        float k = 0.012f * sinf(t * 2.0f * PI * 4.5f);
        Vector3 g = head_pt(a, sg * 0.85f, 0.5f + k * 8.0f, -0.2f);
        Vector3 palm = bdir(a, BONE_HEAD, v3(-sg, -0.2f, 0));
        g = vsub(g, vmul(bdir(a, BONE_HEAD, v3(0, 0.7f, -0.3f)), m->handLen * 0.45f));
        set_goal(&a->hand[side], g, v3(sg * 1, 0.4f, 0.1f), palm, bdir(a, BONE_HEAD, v3(0, 0.7f, -0.3f)), w * e);
        break;
    }
    case EA_THINK: {
        float e = x->dur > 0 ? rig_env(t, 0.0f, 0.45f, x->dur * sp - 0.5f, x->dur * sp) : 1.0f;
        Vector3 g = head_pt(a, sg * 0.35f, -1.05f, 1.2f);
        g = vsub(g, vmul(bdir(a, BONE_HEAD, v3(0, 0.6f, 0.2f)), m->handLen * 0.55f));
        set_goal(&a->hand[side], g, v3(sg * 0.5f, -0.8f, 0.5f), bdir(a, BONE_HEAD, v3(0, 0.1f, -1)), bdir(a, BONE_HEAD, v3(0, 1, 0.2f)), w * e);
        break;
    }
    case EA_FACEPALM: {
        float e = rig_env(t, 0.0f, 0.4f, x->dur * sp - 0.5f, x->dur * sp);
        Vector3 g = head_pt(a, 0, 0.3f, 1.15f);
        g = vsub(g, vmul(bdir(a, BONE_HEAD, v3(sg * 0.2f, 1, 0)), m->handLen * 0.5f));
        set_goal(&a->hand[side], g, v3(sg * 0.6f, -0.8f, 0.2f), bdir(a, BONE_HEAD, v3(0, 0, -1)), bdir(a, BONE_HEAD, v3(sg * 0.2f, 1, 0)), w * e);
        break;
    }
    case EA_DRINK: {
        float e = rig_env(t, 0.0f, 0.55f, 1.6f, 2.3f);
        Vector3 g = head_pt(a, sg * 0.1f, -0.75f, 1.6f);
        set_goal(&a->hand[side], vadd(g, v3(0, -0.05f * sc, 0)), v3(sg * 0.6f, -1, -0.2f), v3(0, 0, 0), v3(0, 0, 0), w * e);
        if (x->prop >= 0 && s->props[x->prop].holder == x->actor) s->props[x->prop].tilt = 70.0f * DEG2RAD * rig_env(t, 0.5f, 0.85f, 1.5f, 1.9f) * w;
        break;
    }
    case EA_SHRUG: {
        float e = rig_env(t, 0.0f, 0.3f, 0.75f, 1.35f) * w * I;
        for (int h = 0; h < 2; h++) {
            rig_add_side(p, RIG_CLAV, h, 0, 0, -13.0f * e, 1);
            rig_add_side(p, RIG_UPPER, h, -10.0f * e, 0, -14.0f * e, 1);
            rig_add_side(p, RIG_FORE, h, -62.0f * e, 0, 0, 1);
            rig_add_side(p, RIG_HAND, h, 0, -80.0f * e, 0, 1);
        }
        suppress(a, 2, e);
        break;
    }
    case EA_CLAP: {
        float dur = x->dur * sp;
        float e = x->cmd.mode == EM_LOOP ? 1.0f : rig_env(t, 0.0f, 0.25f, dur - 0.3f, dur);
        Vector3 c = on(a, BONE_CHEST, v3(0, m->bustY - 0.04f * sc, m->chestDepth + 0.2f * sc));
        float ph = fmaxf(0.0f, t - 0.25f);
        float sep = 0.012f * sc + 0.085f * sc * (0.5f + 0.5f * cosf(ph * 2.0f * PI * 3.2f));
        Vector3 r = bdir(a, BONE_CHEST, v3(1, 0, 0));
        for (int h = 0; h < 2; h++) {
            float g = rig_sg(h);
            set_goal(&a->hand[h], vadd(c, vmul(r, g * (sep + m->handLen * 0.0f))), v3(g * 0.8f, -0.6f, -0.2f), vmul(r, -g),
                     bdir(a, BONE_CHEST, v3(0, 0.6f, 1)), w * e);
        }
        break;
    }
    case EA_CHEER: {
        float b = fabsf(sinf(t * 2.0f * PI * 1.6f));
        for (int h = 0; h < 2; h++) {
            float g = rig_sg(h);
            Vector3 Sh = rig_jpos(a->world, RIG_UPPER[h]);
            set_goal(&a->hand[h], vadd(Sh, v3(g * 0.2f * sc, reach * (0.8f + 0.06f * b), 0.1f * sc)), v3(g, -0.2f, 0), v3(0, 0, 1), v3(0, 1, 0), w);
            a->hand[h].fist = true;
        }
        break;
    }
    case EA_STRETCH: {
        float e = rig_env(t, 0.0f, 0.8f, 1.8f, 2.7f) * w;
        for (int h = 0; h < 2; h++) {
            float g = rig_sg(h);
            Vector3 Sh = rig_jpos(a->world, RIG_UPPER[h]);
            set_goal(&a->hand[h], vadd(Sh, v3(g * 0.1f * sc, reach * 0.93f, -0.04f * sc)), v3(g, 0, -0.2f), v3(0, 1, 0), v3(-g * 0.3f, 0, 1), e);
        }
        break;
    }
    case EA_CURTSY: {
        float e = rig_env(t, 0.0f, 0.55f, 1.1f, 1.8f) * w;
        for (int h = 0; h < 2; h++) {
            rig_add_side(p, RIG_UPPER, h, -6.0f * e, 0, -20.0f * e, 1);
            rig_add_side(p, RIG_FORE, h, -22.0f * e, 0, 0, 1);
        }
        suppress(a, 2, e);
        break;
    }
    case EA_ARMS:
        switch ((EmoteArms)x->cmd.arms) {
        case EAR_CROSSED: {
            /* right forearm over the left */
            Vector3 rr = on(a, BONE_CHEST, v3(m->chestHalf * 0.55f, m->bustY - 0.1f * sc, m->chestDepth + 0.09f * sc));
            Vector3 ll = on(a, BONE_CHEST, v3(-m->chestHalf * 0.62f, m->bustY - 0.13f * sc, m->chestDepth + 0.05f * sc));
            set_goal(&a->hand[1], rr, v3(-1, -0.7f, -0.1f), bdir(a, BONE_CHEST, v3(0, -0.2f, -1)), bdir(a, BONE_CHEST, v3(1, 0.1f, 0)), w);
            set_goal(&a->hand[0], ll, v3(1, -0.8f, -0.1f), bdir(a, BONE_CHEST, v3(0, -0.3f, -1)), bdir(a, BONE_CHEST, v3(-1, 0.1f, 0)), w);
            break;
        }
        case EAR_HIPS:
            for (int h = 0; h < 2; h++) {
                if (x->side != 2 && x->side != h) continue;
                float g = rig_sg(h);
                Vector3 pt = on(a, BONE_SPINE, v3(g * (m->waistHalf + 0.03f * sc), m->waistY, -0.01f * sc));
                set_goal(&a->hand[h], pt, v3(g * 1, 0, -0.3f), v3(-g, 0, 0), bdir(a, BONE_SPINE, v3(0, -0.45f, 1)), w);
            }
            break;
        case EAR_BEHIND:
            for (int h = 0; h < 2; h++) {
                float g = rig_sg(h);
                Vector3 pt = on(a, BONE_PELVIS, v3(g * 0.04f * sc, m->hipY + 0.04f * sc, -(m->buttDepth + 0.08f * sc)));
                set_goal(&a->hand[h], pt, v3(g * 0.7f, -0.2f, -0.7f), v3(-g, 0, -0.3f), v3(0, -1, 0), w);
            }
            break;
        case EAR_CLASPED:
            for (int h = 0; h < 2; h++) {
                float g = rig_sg(h);
                Vector3 pt = on(a, BONE_SPINE, v3(g * 0.03f * sc, m->waistY - 0.07f * sc, m->waistDepth + 0.13f * sc));
                set_goal(&a->hand[h], pt, v3(g * 0.8f, -0.6f, -0.3f), v3(-g, 0, 0), bdir(a, BONE_SPINE, v3(0, -0.4f, 1)), w);
            }
            break;
        case EAR_HEART: {
            Vector3 pt = on(a, BONE_CHEST, v3(-sg * 0.07f * sc, m->bustY + 0.03f * sc, m->chestDepth + 0.03f * sc));
            set_goal(&a->hand[side], pt, v3(sg * 0.8f, -0.6f, 0), bdir(a, BONE_CHEST, v3(0, 0, -1)), bdir(a, BONE_CHEST, v3(-sg, 0.3f, 0)), w);
            break;
        }
        case EAR_HILT: {
            /* the hand on its own hip, where a scabbard hangs */
            Vector3 pt = on(a, BONE_PELVIS, v3(sg * (m->hipHalf + 0.05f * sc), m->hipY - 0.02f * sc, 0.05f * sc));
            set_goal(&a->hand[side], pt, v3(sg * 1, 0, -0.4f), v3(-sg, 0, 0), bdir(a, BONE_PELVIS, v3(0, -0.6f, 0.8f)), w);
            a->hand[side].fist = true;
            break;
        }
        case EAR_RAISED:
            for (int h = 0; h < 2; h++) {
                if (x->side != 2 && x->side != h) continue;
                float g = rig_sg(h);
                Vector3 Sh = rig_jpos(a->world, RIG_UPPER[h]);
                set_goal(&a->hand[h], vadd(Sh, v3(g * 0.24f * sc, 0.33f * sc, 0.06f * sc)), v3(g * 1, -0.5f, 0), v3(0, 0, 1), v3(0, 1, 0), w);
            }
            break;
        case EAR_SPREAD:
            for (int h = 0; h < 2; h++) {
                float g = rig_sg(h);
                Vector3 Sh = rig_jpos(a->world, RIG_UPPER[h]);
                set_goal(&a->hand[h], vadd(Sh, v3(g * reach * 0.68f, -0.18f * sc, reach * 0.48f)), v3(g * 0.2f, -1, -0.3f), v3(0, 1, 0), v3(g * 0.7f, 0, 0.7f), w);
            }
            break;
        case EAR_FISTS:
            for (int h = 0; h < 2; h++) {
                rig_add_side(p, RIG_FORE, h, -24.0f * w, 0, 0, 1);
                rig_add_side(p, RIG_UPPER, h, -4.0f * w, 0, -3.0f * w, 1);
                a->hand[h].fist = true;
            }
            suppress(a, 2, w);
            break;
        case EAR_HUG_SELF:
            for (int h = 0; h < 2; h++) {
                float g = rig_sg(h);
                /* this hand on the other arm */
                Vector3 pt = on(a, BONE_CHEST, v3(-g * m->shoulderHalf * 0.85f, m->shoulderY - (0.14f + 0.03f * h) * sc, 0.06f * sc));
                set_goal(&a->hand[h], pt, v3(g * 0.3f, -1, 0.3f), v3(-g, 0, 0), bdir(a, BONE_CHEST, v3(-g, 0, -0.3f)), w);
            }
            break;
        case EAR_COVER_FACE:
            for (int h = 0; h < 2; h++) {
                float g = rig_sg(h);
                Vector3 pt = head_pt(a, g * 0.35f, -0.2f, 1.25f);
                pt = vsub(pt, vmul(bdir(a, BONE_HEAD, v3(-g * 0.2f, 1, 0)), m->handLen * 0.45f));
                set_goal(&a->hand[h], pt, v3(g * 0.5f, -1, 0.3f), bdir(a, BONE_HEAD, v3(0, 0, -1)), bdir(a, BONE_HEAD, v3(-g * 0.2f, 1, 0)), w);
            }
            break;
        default: break;
        }
        break;
    case EA_STOMP: case EA_TAP_FOOT: case EA_KICK: case EA_SWAY:
        /* legs: see apply_legs */
        break;
    case EA_HUG: {
        if (x->tactor < 0) break;
        const StageActor *b = &s->actors[x->tactor];
        for (int h = 0; h < 2; h++) {
            float g = rig_sg(h);
            /* around their back (or waist, for whoever hugs back) */
            const BodyMeasure *bm = &b->ch->measure;
            float y = x->reacted ? bm->waistY + 0.04f * bm->s : bm->chestY;
            Vector3 bp = rig_on_bone(b->skin, x->reacted ? BONE_SPINE : BONE_CHEST, v3(-g * 0.11f * bm->s, y, -bm->backDepth - 0.03f * bm->s));
            /* -g: our left hand goes to their right side when we face each other */
            Vector3 pt = to_model(a, to_world(b, bp));
            Vector3 n = dir_to_model(a, dir_to_world(b, rig_dir_on_bone(b->world, BONE_CHEST, v3(0, 0, -1))));
            set_goal(&a->hand[h], pt, v3(g * 1, -0.4f, -0.2f), vmul(n, -1.0f), v3(-g, 0, 0), w);
        }
        break;
    }
    case EA_HANDSHAKE: {
        if (x->tactor < 0) break;
        const StageActor *b = &s->actors[x->tactor];
        Vector3 mid = vmul(vadd(a->ch->position, b->ch->position), 0.5f);
        Vector3 across = vnorm(flatv(vsub(b->ch->position, a->ch->position)));
        Vector3 rightW = v3(-across.z, 0, across.x);   /* the initiator's right */
        StageActor *init = x->reacted ? (StageActor *)b : a;
        Vector3 iAcross = vnorm(flatv(vsub(x->reacted ? a->ch->position : b->ch->position, init->ch->position)));
        rightW = v3(-iAcross.z, 0, iAcross.x);
        Vector3 M = vadd(mid, vmul(rightW, 0.04f * sc));
        M.y = m->waistY + 0.12f * sc;
        float pump = rig_env(x->t, 0.45f, 0.6f, 1.8f, 2.0f) * 0.035f * sc * sinf(x->t * 2.0f * PI * 2.2f);
        M.y += pump;
        Vector3 Mm = to_model(a, M);
        Vector3 g0 = vsub(Mm, v3(0, 0, m->handLen * 0.45f));
        set_goal(&a->hand[1], g0, v3(-0.6f, -1, -0.2f), v3(1, 0, 0), v3(0, 0, 1), w);
        (void)across;
        break;
    }
    case EA_GIVE: {
        if (x->tactor < 0) break;
        const StageActor *b = &s->actors[x->tactor];
        Vector3 ca = actor_joint(a, BONE_CHEST), cb = actor_joint(b, BONE_CHEST);
        Vector3 M = vmul(vadd(ca, cb), 0.5f);
        M.y = fminf(ca.y, cb.y) - 0.16f * sc;
        Vector3 Mm = to_model(a, M);
        float e = x->reacted ? 1.0f : rig_env(x->t * sp, 0.0f, 0.5f, 1.15f, 1.9f);
        Vector3 g0 = vsub(Mm, vmul(vnorm(flatv(Mm)), m->handLen * 0.5f));
        set_goal(&a->hand[side], g0, v3(sg * 0.6f, -1, -0.3f), v3(0, 1, 0), vnorm(flatv(Mm)), w * e);
        break;
    }
    case EA_RELEASE: {
        Vector3 pt;
        if (x->prop >= 0) {
            const EmoteStageProp *q = &s->props[x->prop];
            pt = prop_top(q, a->ch->position, 0.14f);
            if (x->obj >= 0) pt.y += s->props[x->obj].half.y;
        } else {
            pt = x->point;
            if (x->obj >= 0) pt.y += s->props[x->obj].half.y;
        }
        Vector3 pm = to_model(a, pt);
        float e = rig_env(x->t * sp, 0.0f, 0.55f, 0.75f, 1.35f);
        reach_low(a, pm, w * e);
        Vector3 g0 = vadd(pm, v3(-sg * 0.03f * sc, 0.04f * sc, -m->handLen * 0.3f));
        set_goal(&a->hand[side], g0, v3(sg * 0.6f, -0.4f, -0.6f), v3(0, 0, 0), v3(0, 0, 0), w * e);
        if (x->side == 2) {
            set_goal(&a->hand[0], vadd(g0, v3(0.2f * sc, 0, 0)), v3(0.6f, -0.4f, -0.6f), v3(-1, 0, 0), v3(0, -0.3f, 1), w * e);
            set_goal(&a->hand[1], vadd(g0, v3(-0.2f * sc, 0, 0)), v3(-0.6f, -0.4f, -0.6f), v3(1, 0, 0), v3(0, -0.3f, 1), w * e);
        }
        break;
    }
    case EA_THROW: {
        if (x->obj < 0 || x->sub == 0) break;
        /* back past the shoulder, then a whip forward and up toward where it goes */
        Vector3 hit, rest;
        int at;
        throw_target(s, x, actor_joint(a, BONE_CHEST), &hit, &rest, &at);
        Vector3 dir = vnorm(vadd(flatv(vsub(to_model(a, hit), S)), v3(0, 0.35f, 0)));
        float e = rig_env(t, 0.0f, 0.3f, 0.85f, 1.3f);
        float fly = rig_smooth((t - 0.32f) / 0.2f);
        if (x->side == 2) {
            Vector3 c = vadd(rig_jpos(a->world, BONE_CHEST), v3(0, 0.0f, 0.1f * sc));
            Vector3 back = vadd(c, v3(0, 0.45f * sc, -0.08f * sc)), out = vadd(c, vadd(vmul(dir, reach * 0.85f), v3(0, 0.2f * sc, 0)));
            Vector3 g = Vector3Lerp(back, out, fly);
            for (int h = 0; h < 2; h++) {
                float gg = rig_sg(h);
                set_goal(&a->hand[h], vadd(g, v3(gg * 0.2f * sc, 0, 0)), v3(gg * 0.8f, -0.4f, -0.3f), v3(-gg, 0, 0), v3(0, 0.3f, 1), w * e);
            }
        } else {
            Vector3 back = vadd(S, v3(sg * 0.12f * sc, 0.16f * sc, -0.24f * sc)), out = vadd(S, vmul(dir, reach * 0.92f));
            Vector3 g = Vector3Lerp(back, out, fly);
            set_goal(&a->hand[side], g, v3(sg * 0.8f, -0.4f, -0.3f), v3(0, 0, 0), v3(0, 0, 0), w * e);
        }
        break;
    }
    case EA_POUR: {
        float dur = x->dur * sp;
        float e = rig_env(t, 0.0f, 0.6f, dur - 0.6f, dur);
        Vector3 g = vadd(S, v3(-sg * 0.12f * sc, -0.2f * sc, reach * 0.62f));
        if (x->prop >= 0) {
            /* over the cup's rim, if it's in reach */
            const EmoteStageProp *q = &s->props[x->prop];
            Vector3 c = prop_center(q);
            c.y += q->half.y + 0.16f * sc;
            Vector3 cm = to_model(a, c);
            if (Vector3Distance(cm, S) < reach * 0.95f) g = vadd(cm, v3(0, 0, -0.04f * sc));
        }
        set_goal(&a->hand[side], g, v3(sg * 0.7f, -0.8f, -0.2f), v3(0, 0, 0), v3(0, 0, 0), w * e);
        if (x->obj >= 0 && s->props[x->obj].holder == x->actor)
            s->props[x->obj].tilt = -105.0f * DEG2RAD * rig_env(t, 0.6f, 1.05f, dur - 1.0f, dur - 0.55f) * w;
        break;
    }
    case EA_HOLD: case EA_SHAKE: case EA_PLACE: case EA_TOUCH: case EA_PAT: case EA_STROKE: case EA_POKE:
    case EA_STRIKE: case EA_KNOCK: case EA_PUSH: case EA_PULL: case EA_LEAN: case EA_OPEN: case EA_CLOSE: {
        if (carries(x)) {
            /* one arm under the back, the other under the knees */
            const StageActor *b = &s->actors[x->tactor];
            Vector3 back = to_model(a, actor_joint(b, BONE_CHEST));
            Vector3 knee = to_model(a, vmul(vadd(actor_joint(b, BONE_SHIN_L), actor_joint(b, BONE_SHIN_R)), 0.5f));
            Vector3 hip = to_model(a, actor_joint(b, BONE_PELVIS));
            back = vadd(Vector3Lerp(back, hip, 0.15f), v3(0, -0.06f * sc, 0.09f * sc));
            knee = vadd(Vector3Lerp(knee, hip, 0.2f), v3(0, -0.09f * sc, 0.09f * sc));
            set_goal(&a->hand[1], back, v3(-0.5f, -1, -0.3f), v3(0, 1, -0.2f), v3(0.5f, 0.1f, 1), w);
            set_goal(&a->hand[0], knee, v3(0.5f, -1, -0.3f), v3(0, 1, -0.2f), v3(-0.5f, 0.1f, 1), w);
            break;
        }
        if (act == EA_SHAKE && x->reaction) break;
        if (x->eff == EP_FOOT || x->eff == EP_HEAD) break;
        bool pickup = act == EA_HOLD && x->prop >= 0 && (s->props[x->prop].flags & (EMOTE_PROP_HOLD | EMOTE_PROP_CARRY));
        bool heldShake = act == EA_SHAKE && x->prop >= 0 && s->props[x->prop].holder == x->actor;
        if (pickup) {
            /* reach for it, grab, bring it in */
            const EmoteStageProp *q = &s->props[x->prop];
            float reachT = 0.5f, k = rig_smooth((x->t * sp - reachT) / 0.5f);
            if (x->sub == 0 || x->t * sp < reachT) {
                Vector3 c = to_model(a, prop_center(q));
                reach_low(a, c, w);
                if (x->side == 2) {
                    Vector3 r = dir_to_model(a, rot_y(v3(1, 0, 0), q->yaw));
                    if (r.x < 0) r = vmul(r, -1.0f);
                    for (int h = 0; h < 2; h++) {
                        float g = rig_sg(h);
                        set_goal(&a->hand[h], vadd(c, vmul(r, g * (q->half.x + 0.02f))), v3(g * 0.8f, -0.4f, -0.4f), vmul(r, -g), v3(0, -0.3f, 1), w);
                    }
                } else {
                    Vector3 g0 = vadd(c, v3(sg * (q->half.x + 0.015f), 0, -0.02f));
                    set_goal(&a->hand[side], g0, v3(sg * 0.6f, -0.5f, -0.5f), v3(-sg, 0, 0), v3(0, -0.2f, 1), w);
                }
            } else {
                /* lifting: blend from where it was to the carry pose */
                (void)k;
            }
            break;
        }
        if (heldShake) {
            const EmoteStageProp *q = &s->props[x->prop];
            Vector3 axis = v3(0, 1, 0);
            if (x->cmd.axis == EX_FWD_BACK) axis = v3(0, 0, 1);
            else if (x->cmd.axis == EX_SIDE) axis = v3(1, 0, 0);
            float amp = 0.07f * sc * I * sinf(x->t * 2.0f * PI * 3.0f);
            held_goal(a, x->prop, q, x->side, 1.0f);
            for (int h = 0; h < 2; h++)
                if (x->side == 2 || x->side == h) a->hand[h].p = vadd(a->hand[h].p, vmul(axis, amp * w));
            break;
        }
        for (int h = 0; h < 2; h++) {
            if (x->side != 2 && x->side != h) continue;
            Vector3 pt, n;
            if (!contact_point(s, x, h, &pt, &n)) continue;
            Vector3 pm = to_model(a, pt), nm = dir_to_model(a, n);
            float g = rig_sg(h);
            Vector3 Sh = rig_jpos(a->world, RIG_UPPER[h]);
            /* fingers along the surface, away from the shoulder */
            Vector3 along = vsub(pm, Sh);
            along = vsub(along, vmul(nm, Vector3DotProduct(along, nm)));
            if (vlen(along) < 1e-3f) along = v3(0, 0, 1);
            along = vnorm(along);
            bool own = x->tactor == x->actor;
            if (own && x->tpart == EP_NECK) {
                /* one's own throat: across the front of it, not at the side with the wrist in the shoulder */
                Vector3 fn, l = to_model(a, actor_part(a, EP_NECK, 0, NULL)), r = to_model(a, actor_part(a, EP_NECK, 1, NULL));
                actor_part(a, EP_MOUTH, 0, &fn);
                nm = dir_to_model(a, fn);
                Vector3 lr = vsub(l, r), up = Vector3CrossProduct(nm, vnorm(lr));
                pm = vadd(vmul(vadd(l, r), 0.5f), vmul(nm, m->neckR));
                along = vnorm(vadd(vmul(vnorm(lr), -g * 0.9f), vmul(up, 0.4f)));
            } else if (own && x->tpart == EP_EAR) {
                /* over one's own ears, the fingers up and a little back */
                Vector3 fn;
                actor_part(a, EP_MOUTH, 0, &fn);
                fn = dir_to_model(a, fn);
                along = vnorm(vsub(vmul(vnorm(Vector3CrossProduct(fn, vmul(nm, g))), 0.95f), vmul(fn, 0.3f)));
                pm = vadd(pm, vmul(nm, 0.035f * sc));   /* (over the hair) */
            }
            float e = 1.0f, off = 0.0f;
            Vector3 slide = v3(0, 0, 0);
            float tt = x->t * sp;
            switch (act) {
            case EA_PAT: off = 0.05f * sc * fabsf(sinf(fmaxf(0.0f, tt - 0.35f) * PI * 2.8f)); break;
            case EA_STROKE: slide = vmul(along, 0.06f * sc * sinf(fmaxf(0.0f, tt - 0.4f) * PI * 1.6f)); break;
            case EA_KNOCK: off = 0.06f * sc * (1.0f - fabsf(sinf(fmaxf(0.0f, tt - 0.3f) * PI * 3.2f))); break;
            case EA_POKE: off = 0.06f * sc * (1.0f - fabsf(sinf(fmaxf(0.0f, tt - 0.35f) * PI * 2.5f))); break;
            case EA_PUSH: off = -0.06f * sc * rig_env(tt, 0.4f, 0.65f, 0.9f, 1.2f); break;
            case EA_PULL: slide = vmul(dir_to_model(a, vnorm(flatv(vsub(a->ch->position, pt)))), 0.12f * sc * rig_env(tt, 0.45f, 0.8f, 5.0f, 6.0f)); break;
            case EA_STRIKE: {
                /* wind up beside the head, then a fast swing through: a fifth of a second of it, or
                 * the hand's asked to be there quicker than an arm swings, and lands late */
                float up = rig_smooth(tt / 0.24f);
                a->swings[h] = tt < 0.6f;
                e = rig_smooth((tt - 0.26f) / 0.2f);
                Vector3 back = vadd(Sh, v3(g * 0.18f * sc, 0.12f * sc, -0.05f * sc));
                Vector3 hit = vadd(pm, vmul(nm, 0.02f * sc));
                Vector3 gp = Vector3Lerp(back, hit, e);
                gp = Vector3Lerp(gp, vadd(Sh, v3(0, -0.1f, 0.25f)), rig_smooth((tt - 0.54f) / 0.4f) * 0.6f);
                set_goal(&a->hand[h], gp, v3(g * 1, -0.3f, -0.2f), vmul(nm, -1.0f), along, w * up);
                continue;
            }
            default: break;
            }
            Vector3 palm = vmul(nm, -1.0f);
            Vector3 wrist = vadd(vadd(pm, vmul(nm, 0.022f * sc + off)), vsub(slide, vmul(along, m->handLen * 0.45f)));
            if (act == EA_KNOCK || act == EA_POKE || x->cmd.eff == EP_FIST) a->hand[h].fist = true;
            reach_low(a, pm, w * e);
            Vector3 pole = v3(g * 0.7f, -0.6f, -0.4f);
            if (pm.y > rig_bind(a->ch, BONE_UPPERARM_L).y) pole = v3(g * 1, -0.2f, -0.2f);
            /* (a hand at one's own cheek, chin or throat: the elbow hangs under it, a little out in front) */
            /* (an arm round someone: behind their back) */
            if (x->cmd.eff == EP_ARM && act == EA_PLACE && x->tactor >= 0 && !own && x->tside[h] == h) pole = v3(g * 0.4f, -0.5f, -1);
            bool ownHead = own && (x->tpart == EP_NECK || x->tpart == EP_CHEEK || x->tpart == EP_CHIN || x->tpart == EP_FACE || x->tpart == EP_EAR);
            if (ownHead) pole = x->tpart == EP_EAR ? v3(g, -0.7f, 0.5f) : v3(g * 0.35f, -1, 0.9f);
            set_goal(&a->hand[h], wrist, pole, palm, along, w * e);
            a->hand[h].ownHead |= ownHead;
        }
        break;
    }
    default: break;
    }
}

/* sitting (or standing) up straight ends a slump and a lean on nothing */
static void straighten(EmoteStage *s, int ai)
{
    StageActor *a = &s->actors[ai];
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        StageAct *x = &s->acts[i];
        if (x->live && !x->ending && x->actor == ai && (x->cmd.action == EA_SLUMP || x->cmd.action == EA_LEAN) && x->phase != 0 &&
            (x->cmd.target.kind == ER_NONE || x->cmd.target.kind == ER_DIR))
            act_end(s, x, 0.5f);
    }
    if (a->hasGoal || (a->post.slouch == 0.0f && a->post.lean == 0.0f)) return;
    StagePostureState ps = a->post;
    ps.slouch = ps.lean = 0.0f;
    set_posture(a, ps, 0.6f);
    a->prevPost = a->post;
}

/* Legs crossed. On a seat one thigh lies over the other, the shin hanging down past its knee (or
 * the ankle rests on it: ankle_on_knee); on the floor both feet are drawn in under the knees; on
 * their feet, or at the ankles, one foot stands across the other. What this sets are goals, before
 * the hands' own acts, so the hands lie on the upper leg unless they've something to do. */
static void apply_cross(StageActor *a, const StageAct *x)
{
    if (x->phase == 0 || x->w <= 0.0f || x->cmd.action != EA_PIECE) return;
    CrossLegs how = cross_piece(x->cmd.ext);
    if (how == CROSS_NONE || a->hasGoal || a->hop.on || !posed(a)) return;
    const Character *c = a->ch;
    const BodyMeasure *m = &c->measure;
    float sc = m->s, w = x->w, A = rig_bind(c, BONE_FOOT_L).y;
    int up = x->side == 0 ? 0 : 1, lo = 1 - up;                /* the leg on top, and the one under it */
    float sg = rig_sg(up);
    Vector3 hipU = rig_jpos(a->world, RIG_THIGH[up]), hipL = rig_jpos(a->world, RIG_THIGH[lo]);
    float thigh = vlen(c->skel.bones[RIG_SHIN[up]].bindOffset), shin = vlen(c->skel.bones[RIG_FOOT[up]].bindOffset);
    if (a->post.kind == SP_SIT && how != CROSS_ANKLES) {
        /* the lower leg stands as it does sitting, straight under its knee */
        Vector3 footL = a->foot[lo].on ? a->foot[lo].p : v3(-sg * m->hipHalf * 0.5f, A, hipL.z + thigh);
        Vector3 kneeL = v3(footL.x, hipL.y - 0.01f * sc, hipL.z + thigh * 0.95f);
        if (how == CROSS_KNEE) {
            /* the ankle on the other knee, this one out to the side */
            Vector3 ank = vadd(kneeL, v3(sg * 0.03f * sc, m->thighR + m->calfR * 0.75f, -0.05f * sc));
            set_goal(&a->foot[up], ank, v3(sg * 1.0f, 0.25f, 0.55f), v3(sg * 0.75f, 0.6f, 0.1f), v3(-sg * 0.25f, 0.25f, 1), w);
            set_goal(&a->hand[up], vadd(ank, v3(sg * 0.13f * sc, m->calfR + 0.03f * sc, 0)), v3(sg * 0.8f, -0.2f, -0.6f), v3(0, -1, 0),
                     v3(-sg * 0.4f, 0, 1), w * 0.85f);
            return;
        }
        Vector3 over = vadd(kneeL, v3(sg * 0.015f * sc, m->thighR * 1.75f, 0.01f * sc));
        Vector3 knee = vadd(hipU, vmul(vnorm(vsub(over, hipU)), thigh));
        Vector3 ank = vadd(knee, vmul(vnorm(v3(-sg * 0.30f, -0.88f, 0.36f)), shin));
        set_goal(&a->foot[up], ank, vsub(knee, hipU), v3(0, 0.8f, 0.45f), v3(-sg * 0.25f, -0.45f, 1), w);
        if (a->post.hands) return;                              /* (they grip the edge they sit on) */
        for (int h = 0; h < 2; h++) {
            Vector3 at = Vector3Lerp(hipU, knee, h == up ? 0.62f : 0.80f);
            set_goal(&a->hand[h], vadd(at, v3(rig_sg(h) * 0.035f * sc, m->thighR * 0.92f + (h == up ? 0.0f : 0.022f) * sc, 0)),
                     v3(rig_sg(h) * 0.8f, -0.15f, -0.6f), v3(0, -1, 0), v3(-rig_sg(h) * 0.75f, -0.1f, 0.7f), w * 0.85f);
        }
        return;
    }
    if (a->post.kind == SP_SIT_FLOOR && how != CROSS_ANKLES) {
        /* the knees out to the sides and low, each foot under the other shin */
        for (int h = 0; h < 2; h++) {
            float g = rig_sg(h);
            set_goal(&a->foot[h], v3(-g * 0.13f * sc, m->calfR + 0.015f * sc, hipU.z + (h == up ? 0.30f : 0.21f) * sc),
                     v3(g * 1.0f, 0.22f, 0.45f), v3(g * 0.75f, 0.45f, 0.1f), v3(-g * 0.9f, 0, 0.45f), w);
            set_goal(&a->hand[h], v3(g * (m->hipHalf + 0.13f * sc), hipU.y + 0.10f * sc, hipU.z + thigh * 0.62f),
                     v3(g * 0.8f, -0.1f, -0.6f), v3(0, -1, 0), v3(g * 0.2f, -0.2f, 1), w * 0.85f);
        }
        return;
    }
    if (a->post.kind != SP_SIT && a->post.kind != SP_SIT_FLOOR && a->post.kind != SP_STAND &&
        a->post.kind != SP_LEAN_BACK && a->post.kind != SP_LEAN_EDGE) return;
    /* at the ankles: one foot over in front of the other */
    if (!a->foot[lo].on || !a->foot[up].on) return;
    Vector3 under = a->foot[lo].p, at = v3(under.x - sg * 0.055f * sc, under.y, under.z + 0.10f * sc);
    if (a->post.kind == SP_SIT_FLOOR) at = v3(under.x - sg * 0.02f * sc, under.y + 0.05f * sc, under.z + 0.02f * sc);
    set_goal(&a->foot[up], at, v3(sg * 0.1f, 0.2f, 1), v3(0, 1, 0), v3(-sg * 0.1f, 0, 1), w);
}

/* legs: foot goals, before the IK */
static void apply_legs(EmoteStage *s, StageActor *a, StageAct *x)
{
    const EmoteAction act = x->cmd.action;
    float sp = act_sp(x), t = x->t * sp, w = x->w, I = act_I(x);
    float sc = a->ch->measure.s;
    if (x->phase == 0 || w <= 0.0f) return;
    int side = x->side == 2 ? 1 : x->side;
    float sg = rig_sg(side);
    float legX = rig_bind(a->ch, BONE_THIGH_L).x, A = rig_bind(a->ch, BONE_FOOT_L).y;
    Vector3 plant = v3(sg * (legX + 0.01f), A, 0.02f * sc);
    switch (act) {
    case EA_STOMP: {
        float tt = fmodf(t, 0.9f);
        float lift = tt < 0.3f ? rig_smooth(tt / 0.3f) : tt < 0.4f ? 1.0f - rig_smooth((tt - 0.3f) / 0.1f) : 0.0f;
        if (!upright(a)) {   /* sitting: up off the floor where it is, and down again */
            if (a->foot[side].on) a->foot[side].p.y += 0.12f * sc * lift * I * w;
            break;
        }
        a->swings[2 + side] = true;
        Vector3 g = vadd(plant, v3(0, 0.17f * sc * lift * I, 0.07f * sc * lift));
        set_goal(&a->foot[side], g, v3(sg * 0.1f, 0.3f, 1), v3(0, 1, 0), v3(0, 0, 1), w);
        set_goal(&a->foot[1 - side], v3(-sg * (legX + 0.01f), A, 0.0f), v3(-sg * 0.1f, 0, 1), v3(0, 1, 0), v3(0, 0, 1), w);
        break;
    }
    case EA_KICK: {
        if (!upright(a)) {   /* sitting (or lying): the foot flies up from where it is */
            float up = rig_env(t, 0.1f, 0.32f, 0.4f, 0.85f) * w;
            if (a->foot[side].on && a->post.kind != SP_STRADDLE)
                a->foot[side].p = vadd(a->foot[side].p, v3(0, 0.26f * sc * up, a->post.kind == SP_SIT ? 0.3f * sc * up : 0.0f));
            break;
        }
        Vector3 tp = vadd(plant, v3(0, 0.35f * sc, 0.55f * sc));
        if (x->tactor >= 0 || x->prop >= 0 || x->hasPoint) {
            Vector3 pt, n;
            if (x->tactor >= 0) pt = actor_part(&s->actors[x->tactor], EP_LEG, 1, &n);
            else if (contact_point(s, x, side, &pt, &n)) { }
            tp = to_model(a, pt);
        }
        a->swings[2 + side] = true;
        float back = rig_env(t, 0.0f, 0.25f, 0.28f, 0.4f), fwd = rig_env(t, 0.3f, 0.45f, 0.55f, 0.95f);
        Vector3 g = vadd(plant, v3(0, 0.12f * sc * back, -0.18f * sc * back));
        g = Vector3Lerp(g, tp, fwd);
        set_goal(&a->foot[side], g, v3(sg * 0.1f, 0.2f, 1), v3(0, 0, 0), v3(0, 0, 0), w);
        set_goal(&a->foot[1 - side], v3(-sg * (legX + 0.01f), A, 0.0f), v3(-sg * 0.1f, 0, 1), v3(0, 1, 0), v3(0, 0, 1), w);
        break;
    }
    case EA_PLACE: case EA_TOUCH: case EA_PUSH: case EA_POKE: case EA_STROKE: case EA_PAT: case EA_KNOCK: {
        if (x->eff != EP_FOOT) break;
        Vector3 pt, n;
        if (!contact_point(s, x, side, &pt, &n)) break;
        Vector3 pm = to_model(a, pt);
        Vector3 g = vadd(pm, v3(0, A * 0.6f + 0.02f * sc, -0.07f * sc));
        set_goal(&a->foot[side], g, v3(sg * 0.15f, 0.5f, 1), dir_to_model(a, n), v3(0, 0, 1), w);
        if (upright(a)) {
            set_goal(&a->foot[1 - side], v3(-sg * (legX + 0.02f), A, -0.04f * sc), v3(-sg * 0.1f, 0, 1), v3(0, 1, 0), v3(0, 0, 1), w);
            /* lean into it */
            float up = fmaxf(0.0f, pm.y - 0.25f);
            a->ch->pose.local[BONE_PELVIS].t.y -= 0.04f * sc * w * up;
        }
        break;
    }
    case EA_SWAY:
        if (x->chans & CH_LEGS) {
            /* sitting: swing the legs */
            for (int h = 0; h < 2; h++) {
                a->foot[h].w *= 1.0f - w * 0.85f;
                float b = sinf(x->t * 2.0f * PI * 1.1f + h * PI) * I;
                rig_add(&a->ch->pose, RIG_SHIN[h], 16.0f * b * w, 0, 0, 1);
            }
        }
        break;
    default: break;
    }
}

/* fine tweaks after the IK */
static void apply_post(EmoteStage *s, StageActor *a, StageAct *x, Pose *p)
{
    float w = x->w;
    if (x->phase == 0 || w <= 0.0f) return;
    if (x->cmd.action == EA_TAP_FOOT) {
        int side = x->side == 2 ? 1 : x->side;
        float tap = fmaxf(0.0f, sinf(x->t * 2.0f * PI * 2.2f * act_sp(x)));
        rig_add(p, RIG_FOOT[side], -17.0f * tap * w, 0, 0, 1);
    }
    (void)s;
}

/* the crawl: hands and knees step in diagonal pairs while moving */
static void crawl_cycle(StageActor *a)
{
    if (a->post.kind != SP_CRAWL || a->postT < a->postDur || a->speed < 0.02f) {
        if (a->post.kind != SP_CRAWL) return;
    }
    if (a->speed < 0.02f) return;
    float sc = a->ch->measure.s;
    for (int h = 0; h < 2; h++) {
        float ph = a->crawlPhase + (h == 0 ? 0.0f : PI);
        float stride = sinf(ph), lift = fmaxf(0.0f, cosf(ph));
        if (a->hand[h].on) { a->hand[h].p.z += 0.07f * sc * stride; a->hand[h].p.y += 0.04f * sc * lift; }
        int o = 1 - h;
        if (a->foot[o].on) { a->foot[o].p.z += 0.06f * sc * stride; a->foot[o].p.y += 0.02f * sc * lift; }
    }
}

/* ------------------------------------------------------------------ gaze and the face */

static bool default_gaze(EmoteStage *s, int ai, Vector3 *pt)
{
    StageActor *a = &s->actors[ai];
    int who = -1;
    if (a->reactT > 0.0f && a->reactActor >= 0 && a->reactActor != ai) who = a->reactActor;
    else if (s->focus >= 0 && s->focus != ai) who = s->focus;
    else {
        if (a->addressee >= 0 && a->addressee != ai) who = a->addressee;
        else {
            int l = stage_of(s, s->cast.listener);
            if (l >= 0 && l != ai) who = l;
            else {
                float bd = 1e9f;
                for (int i = 0; i < s->actorCount; i++) {
                    if (i == ai) continue;
                    float d = flat_dist(s->actors[i].ch->position, a->ch->position);
                    if (d < bd) { bd = d; who = i; }
                }
            }
        }
    }
    if (who < 0) return false;
    /* little glances about */
    a->idleT -= 1.0f / 60.0f;
    if (a->idleT <= 0.0f) {
        a->idleT = 1.5f + frand(s) * 2.5f;
        a->idleOff = v3((frand(s) - 0.5f) * 0.3f, (frand(s) - 0.5f) * 0.12f, (frand(s) - 0.5f) * 0.3f);
        if (frand(s) < 0.3f) a->idleOff = v3(0, 0, 0);
    }
    *pt = vadd(actor_eye(&s->actors[who]), a->idleOff);
    return true;
}

static void gaze_update(EmoteStage *s, int ai, StageAct **acts, int n, Pose *p, float dt)
{
    StageActor *a = &s->actors[ai];
    Vector3 want = v3(0, 0, 0), pt;
    float ww = 0.0f;
    bool have = false, over = false;
    for (int i = 0; i < n; i++) {
        StageAct *x = acts[i];
        if (!(x->chans & CH_GAZE) || x->phase == 0 || x->w <= 0.0f) continue;
        if (!look_point(s, x, &pt)) continue;
        /* (someone they had their eyes on who's gone round behind them: a look over the shoulder,
         * not a turn to face them, which would undo it) */
        over = x->cmd.implied && x->tactor >= 0 && s->actors[x->tactor].behind == ai + 1;
        want = have ? Vector3Lerp(want, pt, x->w) : pt;
        ww = have ? ww + (1.0f - ww) * x->w : x->w;
        have = true;
    }
    Vector3 def;
    bool hasDef = default_gaze(s, ai, &def);
    if (!have) {
        if (hasDef) { want = def; ww = 0.75f; }
        else { want = vadd(actor_eye(a), vmul(fwd_of(a->ch->yaw), 3.0f)); ww = 0.0f; }
    } else if (ww < 1.0f && hasDef) {
        want = Vector3Lerp(def, want, ww);
        ww = 0.75f + 0.25f * ww;
    }
    /* walking: eyes where you're going */
    if (a->hasGoal && a->speed > 0.3f && !a->goalKeepFacing) {
        Vector3 ahead = vadd(actor_eye(a), vmul(fwd_of(a->ch->yaw), 3.0f));
        float k = clampf(flat_dist(a->goal, a->ch->position) - 0.8f, 0.0f, 1.0f) * 0.6f;
        want = Vector3Lerp(want, ahead, k);
    }
    if (!a->gazeInit) { a->gazePt = want; a->gazeInit = true; }
    a->gazePt = Vector3Lerp(a->gazePt, want, 1.0f - expf(-dt * 7.0f));
    a->gazeW += (ww - a->gazeW) * (1.0f - expf(-dt * 4.0f));
    a->eyeTarget = want;

    /* too far round: turn the feet */
    if (upright(a) && !a->hasGoal && !a->turning && !chan_busy(s, ai, CH_LOCO) && have && !over) {
        float rel = wrapf(yaw_to(a->ch->position, want) - a->ch->yaw);
        if (fabsf(rel) > 80.0f * DEG2RAD && flat_dist(want, a->ch->position) > 0.3f) {
            a->turnTo = a->ch->yaw + rel - (rel > 0 ? 1.0f : -1.0f) * 30.0f * DEG2RAD;
            a->turning = true;
        }
    }
    float scale = a->post.kind == SP_LIE ? 0.5f : a->post.kind == SP_CRAWL ? 0.7f : 1.0f;
    rig_gaze(a->ch, p, a->world, to_model(a, a->gazePt), clampf(a->gazeW, 0.0f, 1.0f) * scale);
}

static void face_update(EmoteStage *s, int ai, StageAct **acts, int n, float dt)
{
    StageActor *a = &s->actors[ai];
    Character *c = a->ch;
    FaceParams *f = &c->face;
    float lx = 0, ly = 0;
    rig_eyes(c, a->world, to_model(a, a->eyeTarget), &lx, &ly);
    f->lookX = lx * clampf(a->gazeW * 1.3f, 0.0f, 1.0f);
    f->lookY = ly * clampf(a->gazeW * 1.3f, 0.0f, 1.0f);
    FaceParams tgt;
    for (int i = 0; i < n; i++) {
        StageAct *x = acts[i];
        if (x->phase == 0 || x->w <= 0.0f) continue;
        float w = x->w, t = x->t * act_sp(x);
        switch (x->cmd.action) {
        case EA_PIECE: {
            const EmotePiece *pc = emote_piece_get(x->cmd.ext);
            if (!pc || pc->face < 0) break;
            rig_face_target(pc->face, &c->faceRest, &tgt);
            rig_face_mix(f, &tgt, w * clampf(act_I(x), 0.3f, 1.3f));
            break;
        }
        case EA_EXPRESS: {
            int e = x->cmd.expr;
            float k = w * clampf(act_I(x), 0.3f, 1.3f);
            if (e == EE_WINK) k = rig_env(x->t, 0.0f, 0.08f, 0.32f, 0.5f);
            rig_face_target(e, &c->faceRest, &tgt);
            if (e == EE_LICK_LIPS) {   /* from one corner to the other, and in */
                float T = 1.15f, u = x->cmd.mode == EM_ONCE ? clampf(t / T, 0.0f, 1.0f) : fmodf(t, 2.4f) / T;
                tgt.tongue = u < 1.0f ? 0.55f * sinf(u * PI) : 0.0f;
                tgt.tongueX = cosf(fminf(u, 1.0f) * PI) * (x->seed < 0.5f ? 1.0f : -1.0f);
            }
            if (e == EE_EYEROLL) {
                float u = clampf(t / 1.2f, 0.0f, 1.0f);
                tgt.lookY = 1.0f * sinf(u * PI);
                tgt.lookX = 0.8f * sinf(u * PI * 2.0f) * (x->seed < 0.5f ? 1 : -1);
                f->lookX *= 1.0f - w;
                f->lookY *= 1.0f - w;
            }
            rig_face_mix(f, &tgt, k);
            break;
        }
        case EA_LAUGH: {
            rig_face_target(EE_LAUGH, &c->faceRest, &tgt);
            tgt.mouthOpen = 0.45f + 0.35f * fabsf(sinf(t * 2.0f * PI * 4.5f));
            rig_face_mix(f, &tgt, w * 0.9f);
            break;
        }
        case EA_SIGH: {
            float out = rig_env(t, 0.75f, 1.25f, 1.6f, 2.3f);
            rig_face_target(EE_SAD, &c->faceRest, &tgt);
            tgt.lidTop[0] = tgt.lidTop[1] = 0.35f;
            tgt.mouthOpen = 0.15f;
            tgt.lookY = 0.0f;
            rig_face_mix(f, &tgt, out * w * 0.7f);
            break;
        }
        case EA_FLINCH: {
            float e = rig_env(t, 0.0f, 0.06f, 0.4f, 1.0f);
            rig_face_target(EE_PAIN, &c->faceRest, &tgt);
            rig_face_mix(f, &tgt, e * w);
            break;
        }
        case EA_STRETCH: {
            float e = rig_env(t, 0.6f, 1.0f, 1.7f, 2.4f);
            rig_face_target(EE_CLOSED, &c->faceRest, &tgt);
            tgt.mouthOpen = 0.65f;
            tgt.mouthWidth = 0.8f;
            rig_face_mix(f, &tgt, e * w * 0.9f);
            break;
        }
        case EA_SHRUG: {
            float e = rig_env(t, 0.0f, 0.3f, 0.75f, 1.35f);
            rig_face_target(EE_BROW, &c->faceRest, &tgt);
            tgt.brow[0] = tgt.brow[1] = 0.05f;
            tgt.mouthCurve = -0.06f;
            rig_face_mix(f, &tgt, e * w);
            break;
        }
        case EA_CHEER: {
            rig_face_target(EE_GRIN, &c->faceRest, &tgt);
            tgt.mouthOpen = 0.6f;
            rig_face_mix(f, &tgt, w);
            break;
        }
        case EA_FACEPALM: {
            rig_face_target(EE_CLOSED, &c->faceRest, &tgt);
            rig_face_mix(f, &tgt, w * rig_env(t, 0.3f, 0.6f, 1.8f, 2.2f));
            break;
        }
        case EA_KISS: {
            rig_face_target(EE_CLOSED, &c->faceRest, &tgt);
            tgt.mouthOpen = 0.0f;
            tgt.mouthWidth = 0.55f;
            tgt.mouthCurve = 0.05f;
            rig_face_mix(f, &tgt, w * w);
            break;
        }
        case EA_THINK: {
            tgt = *f;
            tgt.lookY = 0.35f;
            tgt.lookX = 0.2f;
            rig_face_mix(f, &tgt, w * 0.6f);
            break;
        }
        case EA_COWER: case EA_TREMBLE:
            if (x->cmd.action == EA_COWER || x->w > 0) {
                rig_face_target(EE_SCARED, &c->faceRest, &tgt);
                rig_face_mix(f, &tgt, w * (x->cmd.action == EA_COWER ? 0.8f : 0.4f));
            }
            break;
        default: break;
        }
    }
    if (a->post.kind == SP_COWER) {
        rig_face_target(EE_SCARED, &c->faceRest, &tgt);
        rig_face_mix(f, &tgt, 0.7f * clampf(a->postT / fmaxf(a->postDur, 0.01f), 0.0f, 1.0f));
    }
    /* talking */
    if (a->talkT > 0.0f) {
        a->talkT -= dt;
        a->talkPhase += dt * 12.0f;
        float env = clampf(a->talkT * 4.0f, 0.0f, 1.0f);
        float o = (0.08f + 0.42f * fabsf(sinf(a->talkPhase)) * (0.55f + 0.45f * sinf(a->talkPhase * 0.31f + 1.0f))) * env;
        f->mouthOpen = fmaxf(f->mouthOpen, o);
        f->mouthWidth = f->mouthWidth * (1.0f - 0.15f * o);
    }
    rig_face_clamp(f);
}

/* ------------------------------------------------------------------ one actor, one frame */

static void pose_actor(EmoteStage *s, int ai, float dt)
{
    StageActor *a = &s->actors[ai];
    Character *c = a->ch;
    if (!s->bindPose && !a->hop.on) stage_feet_step(a, dt);
    character_animate(c, dt, s->bindPose);
    if (s->bindPose) {
        character_finish(c, dt);
        return;
    }
    Pose *p = &c->pose;
    Matrix xf = axf(a);
    StageLimbGoal stood[2];
    if (a->hop.on) hop_pose(a, p);
    bool onFeet = stage_feet_pose(a, p, stood);
    for (int h = 0; h < 2; h++) {
        memset(&a->hand[h], 0, sizeof a->hand[h]);
        memset(&a->foot[h], 0, sizeof a->foot[h]);
    }
    memset(a->swings, 0, sizeof a->swings);
    a->bend = a->crouchW = 0.0f;
    float kneelBend = 0.0f;   /* (leaning in from the knees to reach someone) */

    /* posture */
    float pt = a->postDur > 0.0f ? clampf(a->postT / a->postDur, 0.0f, 1.0f) : 1.0f;
    rig_posture_blend(c, &a->prevPost, &a->post, pt, p, a->foot, a->hand, &xf);
    crawl_cycle(a);
    /* on their feet: they stay where they are, whatever the hips do from here on */
    if (onFeet && upright(a)) for (int h = 0; h < 2; h++) a->foot[h] = stood[h];

    StageAct *acts[EMOTE_STAGE_MAX_ACTS];
    int n = acts_of(s, ai, acts);

    /* torso and legs */
    rig_compute(c, p, a->world, a->skin);
    for (int i = 0; i < n; i++) apply_body(s, a, acts[i], p);
    /* reaches that go low bend the back first (computed from last frame's targets) */
    a->chaseHand[0] = a->chaseHand[1] = false;
    for (int i = 0; i < n; i++) {
        StageAct *x = acts[i];
        if (x->phase == 0 || x->w <= 0.0f) continue;
        if (on_hand_on_me(s, x, ai)) {
            if (x->side != 1) a->chaseHand[0] = true;
            if (x->side != 0) a->chaseHand[1] = true;
            continue;
        }
        if (x->cmd.action == EA_PLACE || x->cmd.action == EA_TOUCH || x->cmd.action == EA_PAT || x->cmd.action == EA_KNOCK ||
            x->cmd.action == EA_STROKE || x->cmd.action == EA_PUSH || x->cmd.action == EA_POKE ||
            x->cmd.action == EA_OPEN || x->cmd.action == EA_CLOSE || (x->cmd.action == EA_HOLD && x->sub == 0)) {
            if (x->eff == EP_FOOT || x->eff == EP_HEAD) continue;
            Vector3 cp, cn;
            if (x->cmd.action == EA_HOLD && x->prop >= 0 && (s->props[x->prop].flags & (EMOTE_PROP_HOLD | EMOTE_PROP_CARRY))) cp = prop_center(&s->props[x->prop]);
            else if (!contact_point(s, x, x->side == 2 ? 1 : x->side, &cp, &cn)) continue;
            reach_low(a, to_model(a, cp), x->w);
            /* (kneeling, the same: "kneels between them, a hand on each") */
            if (x->tactor >= 0 && x->tactor != ai && !a->hasGoal) {
                if (upright(a)) a->bend = fmaxf(a->bend, reach_out(a, to_model(a, cp)) * x->w);
                else if (posed(a) && (a->post.kind == SP_KNEEL || a->post.kind == SP_KNEEL2) && a->post.prop < 0)
                    kneelBend = fmaxf(kneelBend, reach_out(a, to_model(a, cp)) * x->w);
            }
        }
        if (x->cmd.action == EA_RELEASE) {
            Vector3 tp = x->prop >= 0 ? prop_top(&s->props[x->prop], a->ch->position, 0.14f) : x->point;
            reach_low(a, to_model(a, tp), x->w * rig_env(x->t * act_sp(x), 0.0f, 0.55f, 0.75f, 1.35f));
        }
    }
    /* (the thing's in their hand, nothing's low any more: they straighten up, not in one frame) */
    a->bend = follow(&a->bendWas, upright(a) ? a->bend : kneelBend, 5.0f, 2.2f, dt);
    a->crouchW = follow(&a->crouchWas, upright(a) ? a->crouchW : 0.0f, 5.0f, 2.2f, dt);
    apply_bend(a, p);
    rig_compute(c, p, a->world, a->skin);

    /* gaze, then nods and shakes on top */
    gaze_update(s, ai, acts, n, p, dt);
    for (int i = 0; i < n; i++) apply_head(s, a, acts[i], p);
    apply_manip(s, ai, p, false);   /* someone holding them moves them */
    rig_compute(c, p, a->world, a->skin);
    for (int i = 0; i < n; i++) apply_head_contact(s, a, acts[i], p, dt);
    rig_compute(c, p, a->world, a->skin);

    smooth_body(a, p, dt);
    rig_compute(c, p, a->world, a->skin);

    /* hands holding things rest in front of the body */
    for (int h = 0; h < 2; h++) {
        int pi = a->held[h];
        if (pi < 0) continue;
        const EmoteStageProp *q = &s->props[pi];
        if (q->hand == 2) { if (h == 0) held_goal(a, pi, q, 2, 1.0f); }
        else held_goal(a, pi, q, h, 1.0f);
    }
    for (int i = 0; i < n; i++) apply_cross(a, acts[i]);
    for (int i = 0; i < n; i++) apply_limbs(s, a, acts[i], p);
    for (int i = 0; i < n; i++) apply_legs(s, a, acts[i]);
    apply_manip(s, ai, p, true);
    rig_compute(c, p, a->world, NULL);
    reach_fix(s, ai, p, dt);
    body_clear(s, ai, p, dt);

    for (int h = 0; h < 2; h++) arm_ik_clear(s, ai, p, h, dt);
    for (int h = 0; h < 2; h++) rig_leg_ik(c, p, a->world, h, &a->foot[h]);
    for (int i = 0; i < n; i++) apply_post(s, a, acts[i], p);
    rig_compute(c, p, a->world, NULL);
    if (!a->hop.on && !a->gone) {
        /* down on the floor, or on the way there or back: nothing of them goes through it. Knees
         * carry the rest of them on the way from one to the other (swung aside instead they'd go a
         * long way for a centimetre) */
        const float ground = -c->position.y, knee = ground + 0.01f * c->measure.s, soft = 0.02f * c->measure.s;
        float lift = 0.0f;
        for (int h = 0; h < 2; h++) {
            float y = rig_jpos(a->world, RIG_SHIN[h]).y;
            lift = fmaxf(lift, rig_rest_on(y, knee, soft) - y);
        }
        lift *= rig_smooth((1.0f - pt) / 0.2f);
        const float step = 0.7f * c->measure.s * dt;   /* (up and down again no quicker than a body goes) */
        lift = a->kneeLift = clampf(lift, a->kneeLift - step, a->kneeLift + step);
        if (lift > 0.0f) {
            p->local[BONE_PELVIS].t.y += lift;
            rig_compute(c, p, a->world, NULL);
        }
        for (int h = 0; h < 2; h++) {
            rig_off_floor(c, p, a->world, RIG_UPPER[h], RIG_FORE[h], RIG_HAND[h], ground, &a->offFloor[h]);
            rig_off_floor(c, p, a->world, RIG_THIGH[h], RIG_SHIN[h], RIG_FOOT[h], knee, NULL);
        }
    }
    smooth_limbs(a, p, dt);
    rig_compute(c, p, a->world, a->skin);

    face_update(s, ai, acts, n, dt);
    character_finish(c, dt);

    /* what it holds goes with the hands */
    for (int pi = 0; pi < s->propCount; pi++) {
        EmoteStageProp *q = &s->props[pi];
        if (q->holder != ai) continue;
        Vector3 at, nrm;
        if (q->hand == 2) {
            Vector3 l = actor_part(a, EP_HAND, 0, NULL), r = actor_part(a, EP_HAND, 1, NULL);
            at = vmul(vadd(l, r), 0.5f);
        } else {
            at = actor_part(a, EP_HAND, q->hand, &nrm);
            /* sits in the palm: inward from the back of the hand */
            at = vsub(at, vmul(nrm, fmaxf(q->half.x, q->half.z) * 0.7f + 0.012f));
        }
        Matrix m = MatrixMultiply(MatrixTranslate(0, -q->half.y, 0), MatrixRotateX(-q->tilt));
        m = MatrixMultiply(m, MatrixRotateY(c->yaw + q->heldYaw));
        q->xf = MatrixMultiply(m, MatrixTranslate(at.x, at.y, at.z));
        q->pos = Vector3Transform(v3(0, 0, 0), q->xf);
        if (q->tilt > 0.0f) q->tilt = fmaxf(0.0f, q->tilt - dt * 0.5f);
        else if (q->tilt < 0.0f) q->tilt = fminf(0.0f, q->tilt + dt * 0.5f);
    }
}

/* ------------------------------------------------------------------ scheduling */

static bool act_blocks(const EmoteStage *s, const StageAct *x)
{
    if (!x->live || x->ending || x->cmd.implied || x->reacted || x->play != s->playId) return false;
    if (x->phase == 0) return true;
    return x->t < x->block;
}

/* Says one line: through the voice if there is one, else just the mouth for as long as it'd take.
 * A description is told by the narrator instead. */
static void start_line(EmoteStage *s, const StageLine *L)
{
    if (L->told) {
        float d;
        if (s->tell) d = s->tell(s->tellUser, L->actor, s->lineText + L->off, L->len);
        else d = emote_speech_estimate(s->lineText + L->off, L->len);
        if (d < 0.3f) d = 0.3f;
        s->lineActor = -1;
        s->lineCovers = L->with ? L->lastGroup : -1;
        s->lineLeft = d + 0.25f;
        return;
    }
    s->lineCovers = -1;
    int who = L->actor;
    if (who < 0) who = s->cast.speaker;
    if (who < 0)   /* the narrator didn't say: whoever the group after is about */
        for (int i = 0; i < s->script.count && who < 0; i++)
            if (s->script.cmds[i].group == L->slot && !s->script.cmds[i].implied) who = s->script.cmds[i].actor;
    for (int i = 0; i < s->actorCount && who < 0; i++)
        if (!s->cast.actors[s->actors[i].cast].player) who = s->actors[i].cast;
    float d;
    if (L->off < 0) d = (float)L->len * 0.055f;
    else if (s->say && who >= 0) d = s->say(s->sayUser, who, s->lineText + L->off, L->len);
    else d = emote_speech_estimate(s->lineText + L->off, L->len);
    if (d < 0.3f) d = 0.3f;
    int ai = stage_of(s, who);
    s->lineActor = ai;
    if (ai >= 0) {
        s->actors[ai].talkT = fmaxf(s->actors[ai].talkT, d);
        s->focus = ai;
    }
    s->lineLeft = d + 0.2f;   /* and a breath */
}

/* "pushes her onto the bed": two commands, his push and her lying down. She goes down when his hands
 * reach her, not as he sets off: hers waits for the push in the same step */
static bool waits_for_push(EmoteStage *s, int idx)
{
    const EmoteCmd *c = &s->script.cmds[idx];
    if (c->action != EA_SIT && c->action != EA_LIE && c->action != EA_LEAN && c->action != EA_KNEEL) return false;
    for (int i = 0; i < s->actorCount; i++) {
        StageActor *b = &s->actors[i];
        if (b->cast != c->actor) continue;
        if (b->putN > 0 && b->putN < (int)(sizeof b->putCmd / sizeof b->putCmd[0])) {
            b->putCmd[b->putN++] = idx;
            return true;
        }
        if (c->action == EA_LEAN) return false;
        for (int k = 0; k < EMOTE_STAGE_MAX_ACTS; k++) {
            const StageAct *x = &s->acts[k];
            if (!x->live || x->ending || x->reacted || x->play != s->playId || x->tactor != i || x->cmd.group != c->group ||
                (x->cmd.action != EA_PUSH && x->cmd.action != EA_PULL) || x->cmd.rel != EREL_DOWN || (x->cmd.obj.kind != ER_PROP && c->action != EA_KNEEL))
                continue;
            b->putCmd[0] = idx;
            b->putN = 1;
            b->putAct = k;
            b->putSerial = x->serial;
            return true;
        }
    }
    return false;
}

static void put_down(EmoteStage *s)
{
    for (int i = 0; i < s->actorCount; i++) {
        StageActor *b = &s->actors[i];
        if (b->putN <= 0) continue;
        const StageAct *x = &s->acts[b->putAct];
        if (x->live && !x->ending && !x->reacted && x->serial == b->putSerial) continue;
        int n = b->putN;
        b->putN = 0;
        for (int k = 0; k < n; k++) start_cmd(s, &s->script.cmds[b->putCmd[k]]);
        /* it's a few steps off: whoever pushed them goes along */
        StageAct *w = &s->acts[b->putAct];
        StageActor *a = &s->actors[w->actor];
        if (!w->live || w->ending || w->serial != b->putSerial || !w->reacted || !b->hasGoal || a->hasGoal || !upright(a)) continue;
        Vector3 to = flatv(vsub(a->ch->position, b->goal));
        if (vlen(to) < 1.2f) continue;
        Vector3 at = vadd(b->goal, vmul(vnorm(to), 0.75f * a->ch->measure.s));
        if (spot_ok(s, w->actor, at, -1)) go_to(s, w, at, yaw_to(at, b->goal), true);
    }
}

static void schedule(EmoteStage *s, float dt)
{
    put_down(s);
    if (s->lineLeft > 0.0f) {
        s->lineLeft -= dt;
        if (s->lineLeft <= 0.0f) s->lineActor = s->lineCovers = -1;
    }
    if (!s->playing) return;
    s->groupClock += dt;
    if (!s->waiting) {
        if (s->nextGroup > 0) {
            bool busy = false;
            for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !busy; i++)
                if (s->acts[i].cmd.group == s->nextGroup - 1 && act_blocks(s, &s->acts[i])) busy = true;
            if (busy && s->groupClock < 12.0f) return;
        }
        s->waiting = true;
        s->pauseLeft = s->nextGroup < s->script.groups ? s->script.delay[s->nextGroup] : 0.0f;
    }
    bool voiceBusy = s->lineLeft > 0.0f;
    while (s->lineNext < s->lineCount && s->lines[s->lineNext].with && s->lines[s->lineNext].slot < s->nextGroup)
        s->lineNext++;   /* told with a group that's been and gone */
    /* the words (and descriptions with nobody acting) before this group, one after the other */
    if (s->lineNext < s->lineCount && !s->lines[s->lineNext].with && s->lines[s->lineNext].slot <= s->nextGroup) {
        if (!voiceBusy) start_line(s, &s->lines[s->lineNext++]);
        return;
    }
    /* whatever's being said or told is let finish, unless it's telling this group too */
    if (voiceBusy && !(s->lineCovers >= s->nextGroup && s->nextGroup < s->script.groups)) return;
    if (s->pauseLeft > 0.0f) {
        s->pauseLeft -= dt;
        return;
    }
    s->waiting = false;
    if (s->nextGroup >= s->script.groups) {
        s->playing = false;
        return;
    }
    /* a description of what they're doing is told as they start doing it */
    if (s->lineNext < s->lineCount && s->lines[s->lineNext].with && s->lines[s->lineNext].slot == s->nextGroup)
        start_line(s, &s->lines[s->lineNext++]);
    for (int i = 0; i < s->script.count; i++)
        if (s->script.cmds[i].group == s->nextGroup && !waits_for_push(s, i)) start_cmd(s, &s->script.cmds[i]);
    s->nextGroup++;
    s->groupClock = 0.0f;
}

/* ------------------------------------------------------------------ API */

void emote_stage_init(EmoteStage *s, const EmoteCast *cast)
{
    memset(s, 0, sizeof *s);
    if (cast) s->cast = *cast;
    for (int i = 0; i < EMOTE_MAX_ACTORS; i++) s->castToStage[i] = -1;
    s->focus = -1;
    s->lineActor = s->lineCovers = -1;
    s->loopCap = 20.0f;
    s->rng = 0x9e3779b9u;
    s->actRng = ACT_RNG_START;
}

void emote_stage_set_voice(EmoteStage *s, EmoteSayFn say, void *user)
{
    s->say = say;
    s->sayUser = user;
}

void emote_stage_set_narrator(EmoteStage *s, EmoteTellFn tell, void *user)
{
    s->tell = tell;
    s->tellUser = user;
}

int emote_stage_speaker(const EmoteStage *s) { return s->lineLeft > 0.0f ? s->lineActor : -1; }

void emote_stage_hush(EmoteStage *s)
{
    s->lineNext = s->lineCount;
    s->lineLeft = 0.0f;
    s->lineActor = s->lineCovers = -1;
    for (int i = 0; i < s->actorCount; i++) s->actors[i].talkT = 0.0f;
}

void emote_stage_set_cast(EmoteStage *s, const EmoteCast *cast) { s->cast = *cast; }
void emote_stage_set_world(EmoteStage *s, EmoteStageWorld world) { s->world = world; }

int emote_stage_add_actor(EmoteStage *s, int castActor, Character *c)
{
    if (s->actorCount >= EMOTE_MAX_ACTORS || !c) return -1;
    int i = s->actorCount++;
    StageActor *a = &s->actors[i];
    memset(a, 0, sizeof *a);
    a->ch = c;
    a->cast = castActor;
    a->homePos = c->position;
    a->homeYaw = c->yaw;
    a->goalAct = a->arrived = a->reactActor = a->addressee = a->flinchFrom = -1;
    a->held[0] = a->held[1] = -1;
    a->post = a->prevPost = standing();
    a->idleT = 0.5f + 0.4f * (float)i;
    rig_compute(c, &c->pose, a->world, a->skin);
    if (castActor >= 0 && castActor < EMOTE_MAX_ACTORS) s->castToStage[castActor] = i;
    return i;
}

int emote_stage_add_prop(EmoteStage *s, const EmoteStageProp *p)
{
    if (s->propCount >= EMOTE_STAGE_MAX_PROPS) return -1;
    int i = s->propCount++;
    EmoteStageProp *q = &s->props[i];
    *q = *p;
    q->homePos = q->pos;
    q->homeYaw = q->yaw;
    q->homeLid = q->lid;
    q->flying = false;
    q->holder = -1;
    q->hand = 1;
    q->tilt = 0.0f;
    q->heldYaw = 0.0f;
    q->sliding = false;
    prop_rest_xf(q);
    return i;
}

void emote_stage_clear_props(EmoteStage *s)
{
    s->propCount = 0;
    for (int i = 0; i < s->actorCount; i++) {
        s->actors[i].held[0] = s->actors[i].held[1] = -1;
        s->actors[i].post.prop = s->actors[i].prevPost.prop = -1;
    }
}

static bool is_quote_at(const char *t, int i, int end)
{
    const unsigned char *u = (const unsigned char *)t;
    if (u[i] == '"') return true;
    return i + 2 < end && u[i] == 0xE2 && u[i + 1] == 0x80 && (u[i + 2] == 0x9C || u[i + 2] == 0x9D);
}

/* A description as it's told: its stretch of the text without the words said in it (and their
 * quote marks), tidied: one space at a time, none before punctuation, no stray quotes or
 * asterisks, a capital at the start and a full stop at the end. Returns the length. */
static int told_text(const EmoteScript *sc, const char *text, const EmoteNarration *nr, char *out, int size)
{
    int n = 0, end = nr->start + nr->len;
    for (int i = nr->start; i < end && n < size - 2;) {
        bool skip = false;
        for (int k = 0; k < sc->clauseCount && !skip; k++) {
            const EmoteClause *cl = &sc->clauses[k];
            if (cl->said && i >= cl->start && i < cl->start + cl->len) { i = cl->start + cl->len; skip = true; }
        }
        if (skip) continue;
        if (is_quote_at(text, i, end)) { i += text[i] == '"' ? 1 : 3; continue; }
        char c = text[i++];
        if (c == '*' || c == '\n' || c == '\r' || c == '\t') c = ' ';
        if (c == ' ' && (n == 0 || out[n - 1] == ' ')) continue;
        if (strchr(",.;:!?", c) && n > 0 && out[n - 1] == ' ') n--;
        if (strchr(",;:", c) && n > 0 && strchr(",;:", out[n - 1])) continue;
        if (strchr(".!?", c) && n > 0 && strchr(",;:", out[n - 1])) n--;
        out[n++] = c;
    }
    while (n > 0 && out[n - 1] == ' ') n--;
    int s0 = 0;
    while (s0 < n && strchr(" ,;:.-", out[s0])) s0++;
    if (s0) { memmove(out, out + s0, (size_t)(n - s0)); n -= s0; }
    if (n == 0) { out[0] = 0; return 0; }
    if (out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 'a' + 'A');
    if (strchr(",;:", out[n - 1])) out[n - 1] = '.';
    else if (!strchr(".!?", out[n - 1]) && n < size - 1) out[n++] = '.';
    out[n] = 0;
    return n;
}

static void add_line(EmoteStage *s, StageLine L)
{
    if (s->lineCount >= EMOTE_STAGE_MAX_LINES) return;
    /* in order of when they come: by group (the ones told with a group after the ones before it),
     * then as written */
    int key = L.slot * 2 + (L.with ? 1 : 0);
    int j = s->lineCount++;
    while (j > 0) {
        const StageLine *p = &s->lines[j - 1];
        int pk = p->slot * 2 + (p->with ? 1 : 0);
        if (pk < key || (pk == key && p->at <= L.at)) break;
        s->lines[j] = *p;
        j--;
    }
    s->lines[j] = L;
}

static void play_lines(EmoteStage *s, const EmoteScript *script, const char *text, bool told)
{
    /* a new message: a hand on someone, stroking them, goes on through it until the text stops
     * it, not because loopCap seconds went by while the messages before it played ("strokes him
     * through his trousers", then his answer, the hand still there) */
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) {
        StageAct *x = &s->acts[i];
        if (x->live && !x->ending && x->cmd.mode == EM_LOOP && x->dur > 0.0f && x->dur <= s->loopCap + 0.01f &&
            x->tactor >= 0 && x->tactor != x->actor && (x->chans & CH_ARMS))
            x->dur = fmaxf(x->dur, x->t + s->loopCap);
    }
    s->script = *script;
    s->playId++;
    s->playing = true;
    s->nextGroup = 0;
    for (int i = 0; i < EMOTE_MAX_ACTORS; i++) s->actors[i].putN = 0;
    s->groupClock = 0.0f;
    s->waiting = false;
    s->pauseLeft = 0.0f;
    s->lineCount = s->lineNext = 0;
    int used = 0;
    for (int i = 0; i < script->clauseCount; i++) {
        const EmoteClause *cl = &script->clauses[i];
        if (cl->status != ECS_SPEECH || !cl->said) continue;
        StageLine L = { cl->group, cl->actor, -1, cl->len, false, false, cl->group, cl->start };
        if (L.slot < 0) L.slot = 0;
        if (L.slot > script->groups) L.slot = script->groups;
        if (text && used + cl->len < EMOTE_STAGE_LINE_TEXT) {
            L.off = used;
            for (int k = 0; k < cl->len; k++)   /* (a stressed word's asterisks aren't said) */
                if (text[cl->start + k] != '*') s->lineText[used++] = text[cl->start + k];
            L.len = used - L.off;
            s->lineText[used++] = 0;
        }
        add_line(s, L);
    }
    for (int i = 0; told && text && i < script->narrCount; i++) {
        const EmoteNarration *nr = &script->narr[i];
        if (used + nr->len + 2 >= EMOTE_STAGE_LINE_TEXT) break;
        int n = told_text(script, text, nr, s->lineText + used, EMOTE_STAGE_LINE_TEXT - used);
        if (n == 0) continue;
        StageLine L = { nr->group, nr->with ? nr->actor : -1, used, n, true, nr->with, nr->lastGroup, nr->start };
        if (L.slot < 0) L.slot = 0;
        if (L.slot > script->groups) L.slot = script->groups;
        if (L.with && L.slot >= script->groups) L.with = false;
        used += n + 1;
        add_line(s, L);
    }
}

void emote_stage_play_text(EmoteStage *s, const EmoteScript *script, const char *text) { play_lines(s, script, text, false); }
void emote_stage_play_told(EmoteStage *s, const EmoteScript *script, const char *text) { play_lines(s, script, text, true); }

void emote_stage_play(EmoteStage *s, const EmoteScript *script) { emote_stage_play_text(s, script, NULL); }

/* everything stops; with `home` everyone and everything goes back where they started, else
 * people just stand up where they are and only what was in their hands goes back */
static void reset_stage(EmoteStage *s, bool home)
{
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++) s->acts[i].live = false;
    s->playing = false;
    s->waiting = false;
    s->lineCount = s->lineNext = 0;
    s->lineLeft = 0.0f;
    s->lineActor = -1;
    for (int i = 0; i < s->propCount; i++) {
        EmoteStageProp *p = &s->props[i];
        if (!home && p->holder < 0 && !p->sliding && !p->flying) continue;
        p->holder = -1;
        p->pos = p->homePos;
        p->yaw = p->homeYaw;
        p->tilt = 0.0f;
        p->sliding = false;
        p->flying = false;
        if (home) p->lid = p->homeLid;
        prop_rest_xf(p);
    }
    for (int i = 0; i < s->actorCount; i++) {
        StageActor *a = &s->actors[i];
        Character *c = a->ch;
        if (home) {
            c->position = a->homePos;
            c->yaw = a->homeYaw;
        } else {
            c->position.y = a->homePos.y;   /* down off a seat or someone's shoulders */
        }
        Vector3 hp = a->homePos;
        float hy = a->homeYaw;
        int cast = a->cast;
        memset(a, 0, sizeof *a);
        a->ch = c;
        a->cast = cast;
        a->homePos = hp;
        a->homeYaw = hy;
        a->goalAct = a->arrived = a->reactActor = a->addressee = a->flinchFrom = -1;
        a->held[0] = a->held[1] = -1;
        a->post = a->prevPost = standing();
        animator_set_base(&c->anim, anim_idle(), 0.0f);
        c->anim.speed = 1.0f;
        pose_identity(&c->pose);
        rig_compute(c, &c->pose, a->world, a->skin);
    }
    s->focus = -1;
}

void emote_stage_reset(EmoteStage *s)
{
    reset_stage(s, true);
    s->actRng = ACT_RNG_START;   /* the same messages from here make the same choices */
}
void emote_stage_reset_poses(EmoteStage *s) { reset_stage(s, false); }

void emote_stage_set_focus(EmoteStage *s, int castActor) { s->focus = stage_of(s, castActor); }

void emote_stage_update(EmoteStage *s, float dt)
{
    if (dt > 0.1f) dt = 0.1f;
    s->time += dt;
    schedule(s, dt);
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++)
        if (s->acts[i].live) tick_act(s, &s->acts[i], dt);
    for (int i = 0; i < s->actorCount; i++) loco_tick(s, i, dt);
    slide_props(s, dt);
    fly_props(s, dt);
    for (int i = 0; i < s->actorCount; i++) pose_actor(s, i, dt);
    for (int i = 0; i < s->propCount; i++)
        if (s->props[i].holder < 0 && !s->props[i].flying) prop_rest_xf(&s->props[i]);
}

bool emote_stage_busy(const EmoteStage *s)
{
    if (s->playing || s->lineLeft > 0.0f) return true;
    for (int i = 0; i < s->actorCount; i++)
        if (s->actors[i].hasGoal || s->actors[i].hop.on || s->actors[i].gone == 1 || s->actors[i].gone == 3) return true;
    return false;
}

static EmoteCmd plain_cmd(int castActor, EmoteAction action, EmoteMode mode)
{
    EmoteCmd c;
    memset(&c, 0, sizeof c);
    c.actor = castActor;
    c.action = action;
    c.mode = mode;
    c.intensity = 1.0f;
    c.speed = 1.0f;
    c.clause = -1;
    return c;
}

void emote_stage_settle(EmoteStage *s)
{
    s->playing = false;
    s->waiting = false;
    s->lineNext = s->lineCount;   /* a line being said is finished; the rest aren't */
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++)
        if (s->acts[i].live) act_end(s, &s->acts[i], 0.5f);
    for (int i = 0; i < s->actorCount; i++) {
        StageActor *a = &s->actors[i];
        if (a->hasGoal) {   /* stop where they are */
            a->hasGoal = false;
            a->goalAct = -1;
        }
        come_back(a);
        if (a->gone == 1) a->gone = 3;
        if (a->top && !a->hop.on) hop_down(s, i, audience(s, i), false);
        for (int h = 0; h < 2; h++) {
            int pi = a->held[h];
            if (pi < 0 || (h == 1 && a->held[0] == pi)) continue;
            EmoteCmd c = plain_cmd(a->cast, EA_RELEASE, EM_ONCE);
            c.obj = (EmoteRef){ ER_PROP, s->props[pi].castProp, EP_NONE, ES_ANY };
            start_cmd(s, &c);
        }
        if (a->post.kind != SP_STAND) {
            EmoteCmd c = plain_cmd(a->cast, EA_STAND, EM_HOLD);
            start_cmd(s, &c);
        }
    }
}

bool emote_stage_settled(const EmoteStage *s)
{
    if (s->playing) return false;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS; i++)
        if (s->acts[i].live) return false;
    for (int i = 0; i < s->actorCount; i++) {
        const StageActor *a = &s->actors[i];
        if (a->hasGoal || a->held[0] >= 0 || a->held[1] >= 0 || a->gone || a->top || a->hop.on) return false;
        if (a->post.kind != SP_STAND || a->postT < a->postDur) return false;
    }
    return true;
}

static const char *posture_name(StagePosture k)
{
    static const char *const names[SP_COUNT] = { "standing", "sitting", "sitting on the floor", "kneeling", "kneeling",
                                                 "crouching", "lying down", "crawling", "leaning back", "leaning on it",
                                                 "leaning on the edge", "slumped", "cowering", "astride someone" };
    return k >= 0 && k < SP_COUNT ? names[k] : "?";
}

float emote_stage_wall_clip(const EmoteStage *s, int ai, int *boneOut)
{
    if (boneOut) *boneOut = -1;
    if (ai < 0 || ai >= s->actorCount || !s->world.wall || s->actors[ai].gone) return 0.0f;
    const StageActor *a = &s->actors[ai];
    float worst = 0.0f, sc = a->ch->measure.s;
    for (int b = BONE_PELVIS; b < BONE_COUNT; b++) {
        if (b == BONE_SHOULDER_L || b == BONE_SHOULDER_R) continue;
        Vector3 p = actor_joint(a, b), pt, n;
        bool door = false;
        if (!s->world.wall(s->world.user, p, 3.0f, &pt, &n, &door)) continue;
        n = vnorm(flatv(n));
        float flesh = (b == BONE_HEAD ? 0.11f : b <= BONE_CHEST ? 0.1f : 0.05f) * sc;
        float in = flesh - Vector3DotProduct(flatv(vsub(p, pt)), n);
        if (in > worst) {
            worst = in;
            if (boneOut) *boneOut = b;
        }
    }
    return worst;
}

Vector3 emote_stage_part_point(const EmoteStage *s, int ai, EmotePart part, int side)
{
    if (ai < 0 || ai >= s->actorCount) return (Vector3){ 0 };
    return actor_part(&s->actors[ai], part, side, NULL);
}

float emote_stage_body_overlap(const EmoteStage *s, int ai, int bi, const char **partA, const char **partB)
{
    if (partA) *partA = NULL;
    if (partB) *partB = NULL;
    if (ai < 0 || bi < 0 || ai >= s->actorCount || bi >= s->actorCount || s->actors[ai].gone || s->actors[bi].gone) return 0.0f;
    BodySeg ga[BS_COUNT], gb[BS_COUNT];
    body_segs(&s->actors[ai], ga);
    body_segs(&s->actors[bi], gb);
    bool self = ai == bi;
    /* (a mouth on someone is meant to be there: that head against them doesn't count) */
    bool mouthA = false, mouthB = false;
    for (int i = 0; i < EMOTE_STAGE_MAX_ACTS && !self; i++) {
        const StageAct *x = &s->acts[i];
        if (!x->live || x->w <= 0.0f || !head_contact(x)) continue;   /* (one ending still: till it's off them) */
        mouthA |= x->actor == ai && x->tactor == bi;
        mouthB |= x->actor == bi && x->tactor == ai;
    }
    float worst = 0.0f;
    for (int u = 0; u < BS_COUNT; u++)
        for (int v = self ? u + 1 : 0; v < BS_COUNT; v++) {
            float w = seg_overlap(u, v, self);
            if (w <= 0.0f || (mouthA && u == BS_HEAD) || (mouthB && v == BS_HEAD)) continue;
            float in = (ga[u].r + gb[v].r - seg_dist(ga[u].a, ga[u].b, gb[v].a, gb[v].b)) * w;
            if (in > worst) {
                worst = in;
                if (partA) *partA = BODY_SEG_NAME[u];
                if (partB) *partB = BODY_SEG_NAME[v];
            }
        }
    return worst;
}

static const char *joint_name(int b)
{
    static const char *const names[BONE_COUNT] = { "root", "pelvis", "spine", "chest", "neck", "head", "left shoulder",
        "left upper arm", "left elbow", "left hand", "right shoulder", "right upper arm", "right elbow", "right hand",
        "left hip", "left knee", "left foot", "right hip", "right knee", "right foot" };
    return b >= 0 && b < BONE_COUNT ? names[b] : "?";
}

int emote_stage_describe(const EmoteStage *s, int ai, char *buf, int size)
{
    if (ai < 0 || ai >= s->actorCount || size <= 0) return 0;
    const StageActor *a = &s->actors[ai];
    if (a->gone == 2) return snprintf(buf, (size_t)size, "gone");
    int n = snprintf(buf, (size_t)size, "%s", posture_name(a->post.kind));
    if (a->top && a->post.kind == SP_STAND && n < size) {
        int cp = s->props[a->top - 1].castProp;
        if (cp >= 0 && cp < s->cast.propCount) n += snprintf(buf + n, (size_t)(size - n), " (%s)", s->cast.props[cp].name);
    }
    if (a->post.prop >= 0 && a->post.kind != SP_STAND && a->post.prop < s->propCount) {
        int cp = s->props[a->post.prop].castProp;
        if (cp >= 0 && cp < s->cast.propCount && n < size) n += snprintf(buf + n, (size_t)(size - n), " (%s)", s->cast.props[cp].name);
    }
    if (a->hasGoal && n < size) n += snprintf(buf + n, (size_t)(size - n), ", walking");
    for (int h = 0; h < 2; h++) {
        int pi = a->held[h];
        if (pi < 0 || (h == 1 && a->held[0] == pi)) continue;
        int cp = s->props[pi].castProp;
        if (cp >= 0 && cp < s->cast.propCount && n < size) n += snprintf(buf + n, (size_t)(size - n), ", holding %s", s->cast.props[cp].name);
    }
    StageAct *acts[EMOTE_STAGE_MAX_ACTS];
    int k = acts_of(s, ai, acts);
    for (int i = 0; i < k && n < size; i++) {
        const StageAct *x = acts[i];
        if (x->ending) continue;
        const char *nm = emote_cmd_action_name(&x->cmd);
        if (x->cmd.action == EA_EXPRESS) nm = emote_expr_name(x->cmd.expr);
        else if (x->cmd.action == EA_ARMS) nm = emote_arms_name(x->cmd.arms);
        if (!nm) continue;
        n += snprintf(buf + n, (size_t)(size - n), ", %s%s", nm, x->phase == 0 ? " (on the way)" : "");
        if (n >= size) n = size - 1;
    }
    int bone;
    float clip = emote_stage_wall_clip(s, ai, &bone);
    if (clip > 0.03f && n < size) n += snprintf(buf + n, (size_t)(size - n), ", THROUGH THE WALL (%s, %.2f m)", joint_name(bone), clip);
    if (n >= size) n = size - 1;
    return n;
}
