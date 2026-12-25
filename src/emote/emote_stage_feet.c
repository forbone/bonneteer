/* emote_stage_feet.c - where the feet go when someone's on them.
 *
 * The body is moved by the stage (emote_stage.c: loco_tick); this has the feet follow it the way
 * feet do: one is on the floor, and stays exactly where it was put, while the other swings to
 * where the body will be when it comes down. That's one mechanism for walking, backing off,
 * stepping aside, turning on the spot, being shoved and gathering the feet after a stop, and
 * nothing slides in any of them.
 *
 * Moving, the steps are timed by a gait: quicker and longer with speed. Standing, a foot steps
 * when it's no longer under the hip or no longer points where the body does. The walk clip gives
 * the upper body (and the hips' sway), in time with the steps and as large as they are; the legs
 * are solved from the feet, the hips coming down as far as the legs need.
 *
 * Feet are kept in the world, flat on the floor under the ankle; `roll` tips them over the heel
 * (coming down) or the ball (pushing off), which is all the contact ever moves.
 */
#include "emote/emote_stage_rig.h"

#include <math.h>
#include <string.h>
#include "raymath.h"

#define HEEL_BACK 0.04f    /* from under the ankle, at 1.75 m */
#define BALL_AHEAD 0.105f

static Vector3 v3(float x, float y, float z) { return (Vector3){ x, y, z }; }
static float wrapf(float a) { return remainderf(a, 2.0f * PI); }
static Vector3 ahead_of(float yaw) { return v3(sinf(yaw), 0, cosf(yaw)); }
static Vector3 left_of(float yaw) { return v3(cosf(yaw), 0, -sinf(yaw)); }
static float flat_len(Vector3 a) { return sqrtf(a.x * a.x + a.z * a.z); }

/* the share of a stride each foot is down */
static float stance_share(float speed) { return rig_clamp(0.66f - 0.07f * speed, 0.5f, 0.62f); }

/* how far through its own stride a foot is (0 = it comes down) */
static float foot_phase(const StageActor *a, int i)
{
    float p = a->gait + (i == 1 ? 0.0f : 0.5f);
    return p - floorf(p);
}

/* where foot i belongs with the body at `body`, turned to yaw */
static Vector3 foot_home(const StageActor *a, int i, Vector3 body, float yaw)
{
    float x = rig_bind(a->ch, RIG_THIGH[i]).x * (1.0f - 0.35f * a->gaitW);   /* closer together walking */
    Vector3 h = Vector3Add(body, Vector3Scale(left_of(yaw), x));
    h.y = body.y;   /* (the floor, or what they're standing on) */
    return h;
}

void stage_feet_reset(StageActor *a)
{
    const Character *c = a->ch;
    a->gaitW = 0.0f;
    a->gaitOn = false;
    for (int i = 0; i < 2; i++) {
        memset(&a->feet[i], 0, sizeof a->feet[i]);
        a->feet[i].at = foot_home(a, i, c->position, c->yaw);
        a->feet[i].yaw = c->yaw;
    }
    a->feetPos = c->position;
    a->feetYaw = c->yaw;
    a->feetTurn = 0.0f;
    a->feetSet = true;
}

/* a foot doesn't come down across the other one, or on it (one a stride ahead of it, or behind,
 * isn't: setting off in a turn, that would put it back where the body came from) */
static Vector3 keep_apart(const StageActor *a, int i, Vector3 to, float yaw)
{
    const float sc = a->ch->measure.s;
    float least = 0.12f * sc, sg = rig_sg(i);
    Vector3 d = Vector3Subtract(to, a->feet[1 - i].at);
    float gap = Vector3DotProduct(d, left_of(yaw)) * sg;
    if (gap >= least) return to;
    float near = 1.0f - rig_clamp((flat_len(d) - 0.2f * sc) / (0.2f * sc), 0.0f, 1.0f);
    return Vector3Add(to, Vector3Scale(left_of(yaw), sg * (least - gap) * near));
}

static void lift(StageFoot *f, float dur)
{
    f->up = true;
    f->t = 0.0f;
    f->dur = dur;
    f->from = f->at;
    f->fromYaw = f->yaw;
}

/* The swinging foot, on its way to `to`. No faster than a foot goes: when where they're off to
 * changes at the last moment it comes down short, and the next step makes up for it. */
static void swing(StageFoot *f, Vector3 to, float yaw, float speed, float dt)
{
    float k = rig_smooth(f->t * (speed > 0.1f ? 1.0f : 1.15f)), most = (3.0f + 2.5f * speed) * dt;   /* (turning on the spot: there just before it touches) */
    Vector3 d = Vector3Subtract(Vector3Lerp(f->from, to, k), f->at);
    float len = flat_len(d);
    if (len > most) d = Vector3Scale(d, most / len);
    f->at = Vector3Add(f->at, d);
    f->yaw += rig_clamp(wrapf(f->fromYaw + wrapf(yaw - f->fromYaw) * k - f->yaw), -9.0f * dt, 9.0f * dt);
    if (f->t >= 1.0f) f->up = false;
}

/* This frame's steps, once the stage has moved the body. Before character_animate: it sets where
 * the walk clip is in its stride. */
void stage_feet_step(StageActor *a, float dt)
{
    Character *c = a->ch;
    const float sc = c->measure.s;
    const bool onFeet = a->post.kind == SP_STAND ? a->postT >= a->postDur || a->prevPost.kind == SP_STAND
                                                 : a->prevPost.kind == SP_STAND && a->postT < a->postDur;
    if (!a->feetSet || !onFeet || flat_len(Vector3Subtract(c->position, a->feetPos)) > 0.5f) {
        stage_feet_reset(a);
        return;
    }
    if (dt <= 0.0f) return;
    Vector3 v = Vector3Scale(Vector3Subtract(c->position, a->feetPos), 1.0f / dt);
    v.y = 0.0f;
    a->feetTurn += (wrapf(c->yaw - a->feetYaw) / dt - a->feetTurn) * fminf(1.0f, 15.0f * dt);
    float turn = a->feetTurn;
    a->feetPos = c->position;
    a->feetYaw = c->yaw;
    float speed = flat_len(v);
    Vector3 dir = speed > 1e-4f ? Vector3Scale(v, 1.0f / speed) : ahead_of(c->yaw);
    float along = Vector3DotProduct(dir, ahead_of(c->yaw));   /* 1 forward, -1 back, 0 sideways */

    /* quicker and longer steps with speed; short quick ones sideways, where the legs can't pass */
    float hz = sqrtf(fmaxf(speed, 0.05f) / sc);
    hz *= 1.0f + 0.6f * (1.0f - fabsf(along));
    float period = 1.0f / rig_clamp(hz, 0.75f, 1.9f);
    float down = stance_share(speed);

    bool walking = speed > (a->gaitOn ? 0.1f : 0.18f);
    if (walking && !a->gaitOn) {
        /* off with a foot that's already up, or the one that has the furthest to go: sideways, the
         * one on that side */
        int first = a->feet[0].up ? 0 : a->feet[1].up ? 1 : -1;
        float u = first >= 0 ? a->feet[first].t : 0.0f;
        if (first < 0) {
            float l = Vector3DotProduct(a->feet[0].at, dir), r = Vector3DotProduct(a->feet[1].at, dir);
            first = fabsf(l - r) < 0.03f ? 1 - a->lastFoot : l < r ? 0 : 1;
            if (fabsf(along) < 0.6f) first = Vector3DotProduct(dir, left_of(c->yaw)) > 0.0f ? 0 : 1;
        }
        float ph = down + u * (1.0f - down);
        a->gait = first == 1 ? ph : ph - 0.5f;
        a->gait -= floorf(a->gait);
    }
    a->gaitOn = walking;
    /* how much of a full walk this is: the swing of the arms, the roll of the feet */
    float full = walking ? rig_clamp(speed * period / (1.1f * sc), 0.0f, 1.0f) * fabsf(along) : 0.0f;
    a->gaitW += rig_clamp(full - a->gaitW, -4.0f * dt, 4.0f * dt);

    if (walking) {
        /* a foot left further behind than a stride leaves one (setting off slowly, or turning into
         * it) is picked up sooner, or the hips sink after it and pop back up when it lifts */
        float hurry = 0.0f;
        for (int i = 0; i < 2; i++) {
            if (a->feet[i].up || foot_phase(a, i) >= down) continue;
            float behind = Vector3DotProduct(Vector3Subtract(foot_home(a, i, c->position, c->yaw), a->feet[i].at), dir);
            float most = 0.55f * down * period * speed + 0.04f * sc;
            hurry = fmaxf(hurry, rig_clamp((behind - most) / (0.08f * sc), 0.0f, 1.5f));
        }
        a->gait += dt / period * (1.0f + hurry);
        a->gait -= floorf(a->gait);
        /* (no further than they're going) */
        float left = 9.0f;
        if (a->hasGoal) left = flat_len(Vector3Subtract(a->goal, c->position));
        for (int i = 0; i < 2; i++) {
            StageFoot *f = &a->feet[i];
            float ph = foot_phase(a, i);
            float air = (1.0f - down) * period;
            if (ph >= down) {
                if (!f->up) lift(f, air);
                f->t = fmaxf(f->t, (ph - down) / (1.0f - down));
            } else if (f->up) {
                f->t = 1.0f;
            }
            if (!f->up) continue;
            /* where the body will be when it comes down, and on to the middle of its stance */
            float wait = (1.0f - f->t) * air;
            float on = fminf(speed * (wait + 0.45f * down * period), left);
            float yaw = c->yaw + rig_clamp(turn * (wait + 0.15f), -0.7f, 0.7f);
            Vector3 to = foot_home(a, i, Vector3Add(c->position, Vector3Scale(dir, on)), yaw);
            swing(f, keep_apart(a, i, to, yaw), yaw, speed, dt);
            if (!f->up) a->lastFoot = i;
        }
    } else {
        bool turning = fabsf(turn) > 0.4f;
        int up = a->feet[0].up ? 0 : a->feet[1].up ? 1 : -1;
        if (up < 0) {
            /* the foot that's furthest from where it belongs steps, once it's far enough off */
            float worst = 1.0f;
            for (int i = 0; i < 2; i++) {
                StageFoot *f = &a->feet[i];
                float off = flat_len(Vector3Subtract(foot_home(a, i, c->position, c->yaw), f->at)) / (sc * (turning ? 0.12f : 0.03f));
                float twist = fabsf(wrapf(c->yaw - f->yaw)) / (turning ? 0.4f : 0.14f);
                float bad = fmaxf(off, twist);
                if (bad > worst) { worst = bad; up = i; }
            }
            if (up >= 0) lift(&a->feet[up], turning ? 0.2f : 0.3f);
        }
        for (int i = 0; i < 2; i++) {
            StageFoot *f = &a->feet[i];
            if (!f->up) continue;
            f->t = fminf(1.0f, f->t + dt / f->dur);
            float yaw = c->yaw + rig_clamp(turn * ((1.0f - f->t) * f->dur + 0.12f), -0.9f, 0.9f);
            Vector3 body = Vector3Add(c->position, Vector3Scale(v, (1.0f - f->t) * f->dur));
            swing(f, keep_apart(a, i, foot_home(a, i, body, yaw), yaw), yaw, speed, dt);
            if (!f->up) a->lastFoot = i;
        }
    }

    /* over the heel as it comes down, over the ball as it leaves: the other way round backwards */
    float strike = -17.0f * along, off = along > 0.0f ? 34.0f * along : 10.0f * along;
    for (int i = 0; i < 2; i++) {
        StageFoot *f = &a->feet[i];
        float want = f->up && !walking ? 10.0f * sinf(PI * f->t) : 0.0f;
        if (walking) {
            float ph = foot_phase(a, i);
            if (ph < down) {
                float s = ph / down;
                want = s < 0.2f ? strike * (1.0f - s / 0.2f) : s > 0.5f ? off * rig_smooth((s - 0.5f) / 0.5f) : 0.0f;
            } else {
                float u = (ph - down) / (1.0f - down);
                want = off * (1.0f - rig_smooth(u / 0.7f)) + strike * rig_smooth((u - 0.4f) / 0.6f);
            }
            want *= a->gaitW;
        }
        f->roll += (want - f->roll) * fminf(1.0f, 25.0f * dt);
    }

    /* the walk clip in step with it: its stride starts as the right foot comes down in front;
     * backwards it runs the other way, and that foot comes down behind */
    if (c->anim.base == anim_walk()) {
        float t = along >= -0.2f ? a->gait : 0.5f - a->gait;
        c->anim.baseTime = (t - floorf(t)) * anim_walk()->duration - dt * c->anim.speed;
    }
}

/* The legs, from the feet, on this frame's pose (idle or walk); `hold` (optional): the feet as
 * goals, for whatever moves the hips after this. False if they aren't on their feet. */
bool stage_feet_pose(StageActor *a, Pose *p, StageLimbGoal hold[2])
{
    const Character *c = a->ch;
    const float sc = c->measure.s;
    if (a->post.kind != SP_STAND && !(a->prevPost.kind == SP_STAND && a->postT < a->postDur)) return false;
    if (!a->feetSet) stage_feet_reset(a);
    /* the walk clip is a long stride: as much of it as this one is */
    if (c->anim.base == anim_walk() || c->anim.prevBase == anim_walk()) {
        Pose rest;
        clip_sample(anim_idle(), 0.0f, &rest, NULL);
        pose_blend(&rest, p, rig_clamp(0.15f + 0.85f * a->gaitW, 0.0f, 1.0f), p);
    }

    const float ankle = rig_bind(c, BONE_FOOT_L).y;
    StageLimbGoal g[2];
    for (int i = 0; i < 2; i++) {
        const StageFoot *f = &a->feet[i];
        float yaw = f->yaw - c->yaw, r = f->roll * DEG2RAD;
        Vector3 m = Vector3Subtract(f->at, c->position);
        m = Vector3RotateByAxisAngle(v3(m.x, 0, m.z), v3(0, 1, 0), -c->yaw);
        /* tipped over the ball, or the heel: the ankle goes round it */
        float pivot = (r > 0.0f ? BALL_AHEAD : -HEEL_BACK) * sc;
        float z = -pivot, y = ankle;
        float az = pivot + z * cosf(r) + y * sinf(r), ay = y * cosf(r) - z * sinf(r);
        float up = f->up ? sinf(PI * f->t) * (0.035f + 0.05f * a->gaitW) * sc : 0.0f;
        Vector3 fw = ahead_of(yaw);
        g[i].on = true;
        g[i].p = Vector3Add(v3(m.x, ay + up + (f->at.y - c->position.y), m.z), Vector3Scale(fw, az));
        g[i].fwd = v3(fw.x * cosf(r), -sinf(r), fw.z * cosf(r));
        g[i].palm = v3(fw.x * sinf(r), cosf(r), fw.z * sinf(r));
        g[i].pole = Vector3Add(Vector3Add(fw, v3(0, 0, 1)), v3(rig_sg(i) * 0.12f, 0, 0));
        g[i].w = 1.0f;
        g[i].fist = false;
    }

    /* the hips as low as the legs need to reach the floor, and a little give in the knees */
    Matrix w[MAX_BONES];
    rig_compute(c, p, w, NULL);
    float len = rig_leg_len(c) * 0.998f, drop = 0.0f;
    for (int i = 0; i < 2; i++) {
        Vector3 d = Vector3Subtract(rig_jpos(w, RIG_THIGH[i]), g[i].p);
        float h = flat_len(d);
        drop = fmaxf(drop, d.y - sqrtf(fmaxf(len * len - h * h, 0.01f)));
    }
    p->local[BONE_PELVIS].t.y -= fminf(drop, 0.2f * sc) + 0.008f * sc * a->gaitW;
    rig_compute(c, p, w, NULL);
    for (int i = 0; i < 2; i++) rig_leg_ik(c, p, w, i, &g[i]);
    if (hold) for (int i = 0; i < 2; i++) hold[i] = g[i];
    return true;
}
