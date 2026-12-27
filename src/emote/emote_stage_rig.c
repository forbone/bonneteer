/* emote_stage_rig.c - IK, gaze, body anchor points, postures and faces for the emote stage.
 *
 * Bone conventions (character/skeleton.h): every bone's bind frame is world aligned, local
 * rotations are relative to the bind pose, and a bone's model-space rotation is
 * Q_parent * q_local (raylib's QuaternionMultiply(parent, local)).
 */
#include "emote/emote_stage_rig.h"

#include <math.h>
#include <string.h>
#include "raymath.h"

const int RIG_CLAV[2]  = { BONE_SHOULDER_L, BONE_SHOULDER_R };
const int RIG_UPPER[2] = { BONE_UPPERARM_L, BONE_UPPERARM_R };
const int RIG_FORE[2]  = { BONE_FOREARM_L, BONE_FOREARM_R };
const int RIG_HAND[2]  = { BONE_HAND_L, BONE_HAND_R };
const int RIG_THIGH[2] = { BONE_THIGH_L, BONE_THIGH_R };
const int RIG_SHIN[2]  = { BONE_SHIN_L, BONE_SHIN_R };
const int RIG_FOOT[2]  = { BONE_FOOT_L, BONE_FOOT_R };

static Vector3 v3(float x, float y, float z) { return (Vector3){ x, y, z }; }
static Vector3 vadd(Vector3 a, Vector3 b) { return Vector3Add(a, b); }
static Vector3 vsub(Vector3 a, Vector3 b) { return Vector3Subtract(a, b); }
static Vector3 vmul(Vector3 a, float s) { return Vector3Scale(a, s); }
static float vdot(Vector3 a, Vector3 b) { return Vector3DotProduct(a, b); }
static Vector3 vcross(Vector3 a, Vector3 b) { return Vector3CrossProduct(a, b); }
static float vlen(Vector3 a) { return Vector3Length(a); }
static Vector3 vnorm(Vector3 a)
{
    float l = vlen(a);
    return l > 1e-6f ? vmul(a, 1.0f / l) : v3(0, 0, 1);
}

float rig_env(float t, float a, float b, float c, float d)
{
    if (t <= a || t >= d) return 0.0f;
    if (t < b) return b > a ? rig_smooth((t - a) / (b - a)) : 1.0f;
    if (t <= c) return 1.0f;
    return d > c ? rig_smooth((d - t) / (d - c)) : 0.0f;
}

/* ------------------------------------------------------------------ bones */

Vector3 rig_jpos(const Matrix *w, int b) { return v3(w[b].m12, w[b].m13, w[b].m14); }
Quaternion rig_jrot(const Matrix *w, int b) { return QuaternionNormalize(QuaternionFromMatrix(w[b])); }
Vector3 rig_bind(const Character *c, int b) { return c->skel.bones[b].bindPos; }

void rig_compute(const Character *c, const Pose *p, Matrix *world, Matrix *skin)
{
    skeleton_compute(&c->skel, p, world, skin);
}

Quaternion rig_euler(float x, float y, float z) { return quat_from_euler_deg(x, y, z); }

void rig_add(Pose *p, int bone, float x, float y, float z, float w)
{
    if (w == 0.0f) return;
    Quaternion q = rig_euler(x * w, y * w, z * w);
    p->local[bone].r = QuaternionNormalize(QuaternionMultiply(p->local[bone].r, q));
}

void rig_add_side(Pose *p, const int bones[2], int side, float x, float y, float z, float w)
{
    if (side == 0) rig_add(p, bones[0], x, -y, -z, w);
    else rig_add(p, bones[1], x, y, z, w);
}

void rig_set_world(const Character *c, Pose *p, Matrix *w, int bone, Quaternion q, float weight)
{
    if (weight <= 0.0f) return;
    int par = c->skel.bones[bone].parent;
    Quaternion qp = par >= 0 ? rig_jrot(w, par) : QuaternionIdentity();
    Quaternion local = QuaternionNormalize(QuaternionMultiply(QuaternionInvert(qp), q));
    p->local[bone].r = weight >= 0.999f ? local : QuaternionNormalize(QuaternionSlerp(p->local[bone].r, local, weight));
    rig_compute(c, p, w, NULL);
}

static void ortho(Vector3 a, Vector3 b, Vector3 *x, Vector3 *y, Vector3 *z)
{
    *x = vnorm(a);
    Vector3 bb = vsub(b, vmul(*x, vdot(b, *x)));
    if (vlen(bb) < 1e-5f) {
        bb = fabsf(x->y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0);
        bb = vsub(bb, vmul(*x, vdot(bb, *x)));
    }
    *y = vnorm(bb);
    *z = vcross(*x, *y);
}

static Quaternion quat_from_m3(float m[3][3])
{
    Quaternion q;
    float tr = m[0][0] + m[1][1] + m[2][2];
    if (tr > 0.0f) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (m[2][1] - m[1][2]) / s;
        q.y = (m[0][2] - m[2][0]) / s;
        q.z = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        float s = sqrtf(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
        q.w = (m[2][1] - m[1][2]) / s;
        q.x = 0.25f * s;
        q.y = (m[0][1] + m[1][0]) / s;
        q.z = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        float s = sqrtf(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
        q.w = (m[0][2] - m[2][0]) / s;
        q.x = (m[0][1] + m[1][0]) / s;
        q.y = 0.25f * s;
        q.z = (m[1][2] + m[2][1]) / s;
    } else {
        float s = sqrtf(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
        q.w = (m[1][0] - m[0][1]) / s;
        q.x = (m[0][2] + m[2][0]) / s;
        q.y = (m[1][2] + m[2][1]) / s;
        q.z = 0.25f * s;
    }
    return QuaternionNormalize(q);
}

Quaternion rig_basis(Vector3 a0, Vector3 b0, Vector3 a1, Vector3 b1)
{
    Vector3 x0, y0, z0, x1, y1, z1;
    ortho(a0, b0, &x0, &y0, &z0);
    ortho(a1, b1, &x1, &y1, &z1);
    const float A[3][3] = { { x0.x, y0.x, z0.x }, { x0.y, y0.y, z0.y }, { x0.z, y0.z, z0.z } };
    const float B[3][3] = { { x1.x, y1.x, z1.x }, { x1.y, y1.y, z1.y }, { x1.z, y1.z, z1.z } };
    float m[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) m[i][j] = B[i][0] * A[j][0] + B[i][1] * A[j][1] + B[i][2] * A[j][2];
    return quat_from_m3(m);
}

Quaternion rig_mirror(Quaternion q) { return (Quaternion){ q.x, -q.y, -q.z, q.w }; }

/* ------------------------------------------------------------------ IK */

static float bone_len(const Character *c, int b) { return vlen(c->skel.bones[b].bindOffset); }

float rig_arm_reach(const Character *c)
{
    return bone_len(c, BONE_FOREARM_L) + bone_len(c, BONE_HAND_L) + c->measure.handLen * 0.45f;
}

float rig_leg_len(const Character *c) { return bone_len(c, BONE_SHIN_L) + bone_len(c, BONE_FOOT_L); }

/* Solves a two-bone chain b0 -> b1 -> b2 (joints S, E, T) so T reaches the target, bending
 * toward pole; hinge0 is the bend axis in the bind pose. */
static void two_bone(const Character *c, Pose *p, Matrix *w, int b0, int b1, int b2, Vector3 target,
                     Vector3 pole, Vector3 bendDir0, float weight)
{
    const Skeleton *sk = &c->skel;
    Vector3 S = rig_jpos(w, b0);
    float a = vlen(sk->bones[b1].bindOffset), b = vlen(sk->bones[b2].bindOffset);
    Vector3 d = vsub(target, S);
    float dist = vlen(d);
    if (dist < 1e-4f || a < 1e-4f || b < 1e-4f) return;
    Vector3 u = vmul(d, 1.0f / dist);
    dist = rig_clamp(dist, fabsf(a - b) * 1.02f + 0.01f, (a + b) * 0.9995f);
    float cosA = rig_clamp((a * a + dist * dist - b * b) / (2.0f * a * dist), -1.0f, 1.0f);
    float sinA = sqrtf(1.0f - cosA * cosA);
    Vector3 wv = vsub(pole, vmul(u, vdot(pole, u)));
    if (vlen(wv) < 1e-3f) {
        wv = vcross(u, v3(1, 0, 0));
        if (vlen(wv) < 1e-3f) wv = vcross(u, v3(0, 0, 1));
    }
    wv = vnorm(wv);
    Vector3 E = vadd(S, vadd(vmul(u, a * cosA), vmul(wv, a * sinA)));
    Vector3 T = vadd(S, vmul(u, dist));
    Vector3 hinge1 = vnorm(vcross(wv, u));

    Vector3 d0u = vnorm(sk->bones[b1].bindOffset), d0f = vnorm(sk->bones[b2].bindOffset);
    Vector3 hinge0 = vnorm(vcross(d0u, bendDir0));
    rig_set_world(c, p, w, b0, rig_basis(d0u, hinge0, vsub(E, S), hinge1), weight);
    Vector3 E2 = rig_jpos(w, b1);
    Vector3 hingeF0 = vnorm(vcross(d0f, bendDir0));
    rig_set_world(c, p, w, b1, rig_basis(d0f, hingeF0, vsub(T, E2), hinge1), weight);
}

void rig_arm_ik(const Character *c, Pose *p, Matrix *w, int side, const StageLimbGoal *g)
{
    if (!g->on || g->w <= 0.001f) return;
    float sg = rig_sg(side);
    Vector3 pole = vlen(g->pole) > 1e-4f ? vnorm(g->pole) : vnorm(v3(sg * 0.5f, -0.3f, -1.0f));
    float wt = rig_clamp(g->w, 0.0f, 1.0f);
    /* out at the end of its reach an arm straightens gently: the elbow would go through its last
     * thirty degrees in the last centimetre, all in a frame or two */
    Vector3 S = rig_jpos(w, RIG_UPPER[side]), to = vsub(g->p, S);
    float d = vlen(to), full = vlen(c->skel.bones[RIG_FORE[side]].bindOffset) + vlen(c->skel.bones[RIG_HAND[side]].bindOffset);
    float soft = 0.96f * full, rest = full - soft;
    if (d > soft && rest > 1e-4f) to = vmul(to, (soft + rest * (1.0f - expf(-(d - soft) / rest))) / d);
    two_bone(c, p, w, RIG_UPPER[side], RIG_FORE[side], RIG_HAND[side], vadd(S, to), pole, v3(0, 0, 1), wt);
    if (vlen(g->palm) > 1e-4f) {
        Vector3 d0 = vnorm(c->skel.bones[RIG_HAND[side]].bindOffset);
        Vector3 fwd = vlen(g->fwd) > 1e-4f ? g->fwd : vsub(rig_jpos(w, RIG_HAND[side]), rig_jpos(w, RIG_FORE[side]));
        /* the fingers can't point back into the palm: keep them off the palm normal */
        Vector3 palm = vnorm(g->palm);
        fwd = vsub(fwd, vmul(palm, vdot(fwd, palm)));
        if (vlen(fwd) < 1e-3f) fwd = vsub(rig_jpos(w, RIG_HAND[side]), rig_jpos(w, RIG_FORE[side]));
        rig_set_world(c, p, w, RIG_HAND[side], rig_basis(d0, v3(-sg, 0, 0), fwd, palm), wt);
    }
}

void rig_leg_ik(const Character *c, Pose *p, Matrix *w, int side, const StageLimbGoal *g)
{
    if (!g->on || g->w <= 0.001f) return;
    float sg = rig_sg(side);
    Vector3 pole = vlen(g->pole) > 1e-4f ? vnorm(g->pole) : vnorm(v3(sg * 0.12f, 0.0f, 1.0f));
    float wt = rig_clamp(g->w, 0.0f, 1.0f);
    two_bone(c, p, w, RIG_THIGH[side], RIG_SHIN[side], RIG_FOOT[side], g->p, pole, v3(0, 0, -1), wt);
    if (vlen(g->palm) > 1e-4f) {
        Vector3 up = vnorm(g->palm);
        Vector3 fwd = vlen(g->fwd) > 1e-4f ? g->fwd : v3(0, 0, 1);
        rig_set_world(c, p, w, RIG_FOOT[side], rig_basis(v3(0, 0, 1), v3(0, 1, 0), fwd, up), wt);
    }
}

/* The turn that takes one direction to another, by the shortest way. */
static Quaternion turn_to(Vector3 from, Vector3 to)
{
    return QuaternionFromVector3ToVector3(vnorm(from), vnorm(to));
}

float rig_rest_on(float y, float floor, float soft)
{
    float over = y - floor;
    return over >= soft ? y : floor + soft * expf((over - soft) / soft);
}

bool rig_off_floor(const Character *c, Pose *p, Matrix *w, int b0, int b1, int b2, float floor, float *side)
{
    Vector3 S = rig_jpos(w, b0), E = rig_jpos(w, b1), T = rig_jpos(w, b2);
    const float soft = 0.02f * c->measure.s;
    if (T.y >= floor + soft && (!side || E.y >= floor + soft)) {
        if (side) *side = 0.0f;
        return false;
    }
    float a = vlen(c->skel.bones[b1].bindOffset), b = vlen(c->skel.bones[b2].bindOffset);
    Quaternion end = rig_jrot(w, b2);
    /* the end of it up onto the floor, as far out as it was where the limb's long enough for that */
    Vector3 to = T;
    to.y = rig_rest_on(to.y, floor, soft);
    float dy = to.y - S.y, far = (a + b) * 0.999f, near = fabsf(a - b) * 1.02f + 0.01f;
    Vector3 out = v3(to.x - S.x, 0, to.z - S.z);
    float flat = vlen(out), most = sqrtf(fmaxf(0.0f, far * far - dy * dy));
    if (flat > most && flat > 1e-4f) out = vmul(out, most / flat);
    to = vadd(S, v3(out.x, dy, out.z));
    Vector3 d = vsub(to, S);
    float dist = rig_clamp(vlen(d), near, far);
    if (vlen(d) < 1e-3f) return false;
    Vector3 u = vnorm(d);
    to = vadd(S, vmul(u, dist));
    /* the joint between swings about the line from end to end, no further than takes it off the floor */
    float cosA = rig_clamp((a * a + dist * dist - b * b) / (2.0f * a * dist), -1.0f, 1.0f), r = a * sqrtf(1.0f - cosA * cosA);
    Vector3 mid = vadd(S, vmul(u, a * cosA)), way = vsub(E, S);
    way = vsub(way, vmul(u, vdot(way, u)));
    Vector3 up = vsub(v3(0, 1, 0), vmul(u, u.y));
    float rises = vlen(up);
    if (vlen(way) < 1e-4f) way = rises > 1e-3f ? up : v3(1, 0, 0);
    way = vnorm(way);
    float high = mid.y + r * way.y;
    if (side && rises > 1e-3f && r > 1e-4f && high < floor + soft) {
        up = vmul(up, 1.0f / rises);
        Vector3 across = vcross(u, up);
        float cosT = rig_clamp((rig_rest_on(high, floor, soft) - mid.y) / (r * rises), -1.0f, 1.0f);
        if (*side == 0.0f) *side = vdot(way, across) < 0.0f ? -1.0f : 1.0f;   /* (and stays on that side) */
        float sinT = sqrtf(1.0f - cosT * cosT) * *side;
        way = vadd(vmul(up, cosT), vmul(across, sinT));
    }
    Vector3 knee = vadd(mid, vmul(way, r));
    rig_set_world(c, p, w, b0, QuaternionMultiply(turn_to(vsub(E, S), vsub(knee, S)), rig_jrot(w, b0)), 1.0f);
    E = rig_jpos(w, b1);
    T = rig_jpos(w, b2);
    rig_set_world(c, p, w, b1, QuaternionMultiply(turn_to(vsub(T, E), vsub(to, E)), rig_jrot(w, b1)), 1.0f);
    rig_set_world(c, p, w, b2, end, 1.0f);
    return true;
}

/* ------------------------------------------------------------------ gaze */

Vector3 rig_eye_point(const Character *c, const Matrix *w)
{
    const BodyMeasure *m = &c->measure;
    Vector3 off = vsub(vadd(m->headCenter, v3(0, m->headHalfH * 0.1f, m->headHalfD * 0.55f)), rig_bind(c, BONE_HEAD));
    return vadd(rig_jpos(w, BONE_HEAD), Vector3RotateByQuaternion(off, rig_jrot(w, BONE_HEAD)));
}

Vector3 rig_head_fwd(const Matrix *w) { return Vector3RotateByQuaternion(v3(0, 0, 1), rig_jrot(w, BONE_HEAD)); }

void rig_gaze(const Character *c, Pose *p, Matrix *w, Vector3 target, float weight)
{
    if (weight <= 0.001f) return;
    static const int bones[3] = { BONE_CHEST, BONE_NECK, BONE_HEAD };
    static const float frac[3] = { 0.2f, 0.4f, 1.0f };
    static const float maxYaw[3] = { 22.0f, 32.0f, 55.0f }, maxPitch[3] = { 8.0f, 18.0f, 34.0f };
    Vector3 up = Vector3RotateByQuaternion(v3(0, 1, 0), rig_jrot(w, BONE_SPINE));
    for (int k = 0; k < 3; k++) {
        Vector3 eye = rig_eye_point(c, w);
        Vector3 f = rig_head_fwd(w);
        Vector3 d = vsub(target, eye);
        if (vlen(d) < 0.05f) return;
        d = vnorm(d);
        Vector3 fp = vsub(f, vmul(up, vdot(f, up))), dp = vsub(d, vmul(up, vdot(d, up)));
        float yaw = 0.0f, flat = vlen(dp);
        if (vlen(fp) > 1e-3f && flat > 1e-3f) {
            fp = vnorm(fp);
            dp = vnorm(dp);
            yaw = atan2f(vdot(vcross(fp, dp), up), vdot(fp, dp));
            /* Fade the turn where it's ill-defined, so a breath can't swing the head across:
             * looking nearly straight up or down the spine, and looking "over the top" (bent
             * over, someone standing above: the target is behind the spine's axis, at about
             * +-180 degrees, and the sign flips with every breath). Both ends go to no turn. */
            float a = fabsf(yaw);
            float over = a <= PI * 0.5f ? 1.0f : (PI - a) / (PI * 0.5f);
            yaw *= over * rig_smooth((flat - 0.04f) / 0.26f);
        }
        float pitch = asinf(rig_clamp(vdot(d, up), -1, 1)) - asinf(rig_clamp(vdot(f, up), -1, 1));
        float y = rig_clamp(yaw * frac[k], -maxYaw[k] * DEG2RAD, maxYaw[k] * DEG2RAD) * weight;
        float x = rig_clamp(pitch * frac[k], -maxPitch[k] * DEG2RAD, maxPitch[k] * DEG2RAD) * weight;
        Vector3 right = vcross(f, up);
        Quaternion r = QuaternionFromAxisAngle(up, y);
        if (vlen(right) > 1e-3f) r = QuaternionMultiply(r, QuaternionFromAxisAngle(vnorm(right), x));
        rig_set_world(c, p, w, bones[k], QuaternionMultiply(r, rig_jrot(w, bones[k])), 1.0f);
    }
}

void rig_eyes(const Character *c, const Matrix *w, Vector3 target, float *lookX, float *lookY)
{
    Vector3 d = vsub(target, rig_eye_point(c, w));
    if (vlen(d) < 0.05f) { *lookX = *lookY = 0.0f; return; }
    Vector3 l = Vector3RotateByQuaternion(vnorm(d), QuaternionInvert(rig_jrot(w, BONE_HEAD)));
    float yaw = atan2f(l.x, l.z), pitch = atan2f(l.y, sqrtf(l.x * l.x + l.z * l.z));
    if (l.z < -0.2f) yaw = 0.0f;   /* behind: don't roll the eyes into the back of the head */
    *lookX = rig_clamp(yaw / (30.0f * DEG2RAD), -1.0f, 1.0f);
    *lookY = rig_clamp(pitch / (24.0f * DEG2RAD), -1.0f, 1.0f);
}

/* ------------------------------------------------------------------ points on the body */

Vector3 rig_on_bone(const Matrix *skin, int bone, Vector3 p) { return Vector3Transform(p, skin[bone]); }

Vector3 rig_dir_on_bone(const Matrix *w, int bone, Vector3 d) { return Vector3RotateByQuaternion(d, rig_jrot(w, bone)); }

int rig_part(const Character *c, const Matrix *skin, EmotePart part, int side, Vector3 *point, Vector3 *normal)
{
    const BodyMeasure *m = &c->measure;
    const float sg = rig_sg(side), s = m->s;
    const Vector3 hc = m->headCenter;
    const float hw = m->headHalfW, hh = m->headHalfH, hd = m->headHalfD;
    int bone = BONE_CHEST;
    Vector3 p = v3(0, m->chestY, m->chestDepth), n = v3(0, 0, 1);
    Vector3 sh = rig_bind(c, RIG_UPPER[side]), el = rig_bind(c, RIG_FORE[side]), wr = rig_bind(c, RIG_HAND[side]);
    Vector3 hip = rig_bind(c, RIG_THIGH[side]), knee = rig_bind(c, RIG_SHIN[side]), ank = rig_bind(c, RIG_FOOT[side]);
    switch (part) {
    case EP_HEAD:     bone = BONE_HEAD; p = vadd(hc, v3(0, hh * 0.92f, -hd * 0.1f)); n = v3(0, 1, 0); break;
    case EP_HAIR:     bone = BONE_HEAD; p = vadd(hc, v3(sg * hw * 0.3f, hh * 0.8f, -hd * 0.35f)); n = vnorm(v3(sg * 0.3f, 1, -0.4f)); break;
    case EP_FOREHEAD: bone = BONE_HEAD; p = vadd(hc, v3(0, hh * 0.42f, hd * 0.95f)); n = v3(0, 0.3f, 1); break;
    case EP_FACE:     bone = BONE_HEAD; p = vadd(hc, v3(0, -hh * 0.05f, hd * 1.02f)); n = v3(0, 0, 1); break;
    case EP_CHEEK:    bone = BONE_HEAD; p = vadd(hc, v3(sg * hw * 0.74f, -hh * 0.22f, hd * 0.7f)); n = vnorm(v3(sg * 0.8f, 0, 0.6f)); break;
    case EP_CHIN:     bone = BONE_HEAD; p = vadd(hc, v3(0, -hh * 0.92f, hd * 0.72f)); n = vnorm(v3(0, -0.6f, 0.8f)); break;
    case EP_EAR:      bone = BONE_HEAD; p = vadd(hc, v3(sg * hw * 1.02f, 0.02f * hh, -0.05f * hd)); n = v3(sg, 0, 0); break;
    case EP_MOUTH:    bone = BONE_HEAD; p = vadd(hc, v3(0, -hh * 0.5f, hd * 0.98f)); n = v3(0, 0, 1); break;
    case EP_EYES:     bone = BONE_HEAD; p = vadd(hc, v3(sg * hw * 0.36f, hh * 0.06f, hd * 0.98f)); n = v3(0, 0, 1); break;
    case EP_NECK: {
        bone = BONE_NECK;
        Vector3 a = rig_bind(c, BONE_NECK), b = rig_bind(c, BONE_HEAD);
        p = vadd(vmul(vadd(a, b), 0.5f), v3(sg * m->neckR * 0.95f, 0, 0));
        n = v3(sg, 0, 0);
        break;
    }
    case EP_SHOULDER: bone = RIG_CLAV[side]; p = vadd(sh, v3(-sg * m->armR * 0.2f, m->armR * 1.05f, 0)); n = vnorm(v3(sg * 0.25f, 1, 0)); break;
    case EP_ARM:      bone = RIG_UPPER[side]; p = vadd(Vector3Lerp(sh, el, 0.45f), v3(sg * m->armR, 0, 0)); n = v3(sg, 0, 0); break;
    case EP_ELBOW:    bone = RIG_UPPER[side]; p = vadd(el, v3(sg * m->foreR * 0.6f, 0, -m->foreR * 0.8f)); n = vnorm(v3(sg, 0, -1)); break;
    case EP_FOREARM:  bone = RIG_FORE[side]; p = vadd(Vector3Lerp(el, wr, 0.55f), v3(sg * m->foreR, 0, 0)); n = v3(sg, 0, 0); break;
    case EP_HAND: case EP_FIST: case EP_FINGER:
        bone = RIG_HAND[side];
        p = vadd(wr, vmul(vnorm(vsub(wr, el)), m->handLen * 0.45f));
        n = v3(sg, 0, 0);
        break;
    case EP_CHEST:    bone = BONE_CHEST; p = v3(sg * 0.05f * s, m->bustY, m->chestDepth * 0.98f); n = v3(0, 0, 1); break;
    case EP_BACK:     bone = BONE_CHEST; p = v3(sg * 0.04f * s, m->chestY + (m->shoulderY - m->chestY) * 0.25f, -m->backDepth); n = v3(0, 0, -1); break;
    case EP_STOMACH:  bone = BONE_SPINE; p = v3(0, m->waistY + 0.03f * s, m->waistDepth * 0.98f); n = v3(0, 0, 1); break;
    case EP_WAIST:    bone = BONE_SPINE; p = v3(sg * m->waistHalf, m->waistY, 0); n = v3(sg, 0, 0); break;
    case EP_HIP:      bone = BONE_PELVIS; p = v3(sg * m->hipHalf, m->hipY + 0.02f * s, 0); n = v3(sg, 0, 0); break;
    case EP_GROIN:    bone = BONE_PELVIS; p = v3(0, m->hipY - 0.06f * s, m->hipDepth * 0.75f); n = v3(0, -0.2f, 1); break;
    case EP_REAR:     bone = BONE_PELVIS; p = v3(0, m->hipY - 0.04f * s, -m->buttDepth * 0.98f); n = v3(0, 0, -1); break;
    case EP_LEG:      bone = RIG_THIGH[side]; p = vadd(Vector3Lerp(hip, knee, 0.5f), v3(sg * m->thighR * 0.8f, 0, m->thighR * 0.5f)); n = vnorm(v3(sg, 0, 0.6f)); break;
    case EP_KNEE:     bone = RIG_SHIN[side]; p = vadd(knee, v3(0, 0.02f * s, m->thighR * 0.9f)); n = v3(0, 0, 1); break;
    case EP_FOOT:     bone = RIG_FOOT[side]; p = vadd(ank, v3(0, -ank.y * 0.2f, 0.07f * s)); n = v3(0, 1, 0); break;
    case EP_LAP:      bone = RIG_THIGH[side]; p = vadd(Vector3Lerp(hip, knee, 0.45f), v3(0, 0, m->thighR)); n = v3(0, 0, 1); break;
    default: break;
    }
    *point = rig_on_bone(skin, bone, p);
    Matrix r = skin[bone];
    r.m12 = r.m13 = r.m14 = 0.0f;
    if (normal) *normal = vnorm(Vector3Transform(vnorm(n), r));
    return bone;
}

/* ------------------------------------------------------------------ postures */

typedef struct Bind { float s, P, Hj, K, A, legX, thighLen, shinLen; } Bind;

static Bind bind_of(const Character *c)
{
    Bind b;
    b.s = c->measure.s;
    b.P = rig_bind(c, BONE_PELVIS).y;
    b.Hj = rig_bind(c, BONE_THIGH_L).y;
    b.K = rig_bind(c, BONE_SHIN_L).y;
    b.A = rig_bind(c, BONE_FOOT_L).y;
    b.legX = rig_bind(c, BONE_THIGH_L).x;
    b.thighLen = b.Hj - b.K;
    b.shinLen = b.K - b.A;
    return b;
}

static void goal(StageLimbGoal *g, Vector3 p, Vector3 pole, Vector3 palm, Vector3 fwd, float w)
{
    g->on = true;
    g->p = p;
    g->pole = pole;
    g->palm = palm;
    g->fwd = fwd;
    g->w = w;
    g->fist = false;
}

static void set_rot(Pose *t, int bone, float x, float y, float z) { t->local[bone].r = rig_euler(x, y, z); }

/* sitting: on a seat of height h (or the floor, h = 0) with the seat point at seatM */
static void sit_pose(const Character *c, const Bind *b, Pose *t, float h, Vector3 seatM, float slouch, float lean,
                     bool floor, StageLimbGoal foot[2], StageLimbGoal hand[2])
{
    const BodyMeasure *m = &c->measure;
    float hipT = h + m->thighR * 0.85f;
    t->local[BONE_PELVIS].t = v3(seatM.x, hipT - b->Hj, seatM.z + 0.04f * b->s);
    /* slouch rounds the back over the hips; lean tips the body at the hips (the legs stay put:
     * their feet are goals), forward toward someone in front or back from them, the head
     * staying up to them */
    float fwd = lean > 0.0f ? lean : 0.0f, back = lean < 0.0f ? -lean : 0.0f;
    rig_add(t, BONE_PELVIS, -6.0f - 8.0f * slouch + 22.0f * fwd - 14.0f * back, 0, 0, 1);
    rig_add(t, BONE_SPINE, 4.0f + 10.0f * slouch + 6.0f * fwd - 3.0f * back, 0, 0, 1);
    rig_add(t, BONE_CHEST, 3.0f + 9.0f * slouch + 4.0f * fwd, 0, 0, 1);
    rig_add(t, BONE_NECK, 2.0f + 5.0f * slouch - 8.0f * fwd + 4.0f * back, 0, 0, 1);
    rig_add(t, BONE_HEAD, -6.0f * fwd + 4.0f * back, 0, 0, 1);
    for (int side = 0; side < 2; side++) {
        float sg = rig_sg(side);
        float z0 = seatM.z + 0.04f * b->s;
        if (!floor) {
            goal(&foot[side], v3(sg * (b->legX + 0.035f * b->s), b->A, z0 + b->thighLen * 0.93f + 0.05f * b->s),
                 v3(sg * 0.12f, 0.4f, 1), v3(0, 1, 0), v3(sg * 0.08f, 0, 1), 1);
            goal(&hand[side], v3(sg * (b->legX + 0.01f * b->s), hipT + m->thighR * 1.1f + 0.02f * b->s, z0 + b->thighLen * 0.5f),
                 v3(sg * 0.7f, -0.2f, -0.6f), v3(0, -1, 0), v3(sg * -0.15f, 0, 1), 0.85f);
        } else {
            /* knees up, leaning back a little on the hands */
            goal(&foot[side], v3(sg * (b->legX + 0.06f * b->s), b->A, z0 + (b->thighLen + b->shinLen) * 0.72f),
                 v3(sg * 0.3f, 1, 0.3f), v3(0, 1, 0), v3(sg * 0.1f, 0, 1), 1);
            goal(&hand[side], v3(sg * 0.2f * b->s, 0.05f * b->s, z0 - 0.17f * b->s),
                 v3(sg * 0.3f, 0.1f, -1), v3(0, -1, 0), v3(sg * 0.25f, 0, -1), 0.8f);
        }
    }
}

static Vector3 to_model(const Matrix *xf, Vector3 p)
{
    Matrix inv = MatrixInvert(*xf);
    return Vector3Transform(p, inv);
}

static void blend_goals(StageLimbGoal *dst, const StageLimbGoal *a, const StageLimbGoal *b, float t)
{
    /* a -> b; either may be off */
    if (!a->on && !b->on) { dst->on = false; return; }
    if (!a->on) { *dst = *b; dst->w = b->w * t; return; }
    if (!b->on) { *dst = *a; dst->w = a->w * (1.0f - t); return; }
    dst->on = true;
    dst->p = Vector3Lerp(a->p, b->p, t);
    dst->pole = Vector3Lerp(a->pole, b->pole, t);
    dst->palm = Vector3Lerp(a->palm, b->palm, t);
    dst->fwd = Vector3Lerp(a->fwd, b->fwd, t);
    dst->w = rig_lerp(a->w, b->w, t);
    dst->fist = b->fist;
}

/* The way a foot goes from one place to another, t 0..1: along the floor in a low step (the
 * further it goes the higher), turning over through "toes down" when it ends up the other way up
 * (kneeling, the toes point back): halfway between the two soles there's no telling which way
 * round, and the foot would flip over in one frame. */
static void blend_foot(StageLimbGoal *dst, const StageLimbGoal *a, const StageLimbGoal *b, float t)
{
    if (!a->on || !b->on) { blend_goals(dst, a, b, t); return; }
    StageLimbGoal g = *b;
    Vector3 way = vsub(b->p, a->p);
    way.y = 0.0f;
    g.p = Vector3Lerp(a->p, b->p, t);
    g.p.y += fminf(0.07f, vlen(way) * 0.3f) * sinf(PI * t);
    g.pole = Vector3Lerp(vnorm(a->pole), vnorm(b->pole), t);
    Vector3 pa = vnorm(a->palm), pb = vnorm(b->palm), fa = vnorm(a->fwd), fb = vnorm(b->fwd);
    if (vdot(pa, pb) < -0.8f) {
        const Vector3 pm = v3(0, 0, 1), fm = v3(0, -1, 0);
        bool first = t < 0.5f;
        float u = first ? t * 2.0f : t * 2.0f - 1.0f;
        g.palm = Vector3Lerp(first ? pa : pm, first ? pm : pb, u);
        g.fwd = Vector3Lerp(first ? fa : fm, first ? fm : fb, u);
    } else {
        g.palm = Vector3Lerp(pa, pb, t);
        g.fwd = Vector3Lerp(fa, fb, t);
    }
    g.w = rig_lerp(a->w, b->w, t);
    *dst = g;
}

/* both feet from a to b: one steps, then the other, if they've any way to go (t is the plain 0..1
 * of the change, not eased) */
static void step_feet(StageLimbGoal dst[2], const StageLimbGoal a[2], const StageLimbGoal b[2], float t)
{
    for (int i = 0; i < 2; i++) {
        Vector3 way = vsub(b[i].p, a[i].p);
        way.y = 0.0f;
        /* how far apart the two steps are: not at all for a shuffle of a few centimetres */
        float apart = 0.3f * rig_clamp((vlen(way) - 0.05f) / 0.15f, 0.0f, 1.0f);
        float from = i == 0 ? 0.0f : apart;
        blend_foot(&dst[i], &a[i], &b[i], rig_smooth((t - from) / (1.0f - apart)));
    }
}

/* the feet where a pose has them, as goals (so that they can go somewhere from there) */
static void feet_of(const Character *c, const Pose *p, StageLimbGoal foot[2])
{
    Matrix w[MAX_BONES];
    rig_compute(c, p, w, NULL);
    for (int i = 0; i < 2; i++) {
        Quaternion q = rig_jrot(w, RIG_FOOT[i]);
        Vector3 hip = rig_jpos(w, RIG_THIGH[i]), knee = rig_jpos(w, RIG_SHIN[i]), ankle = rig_jpos(w, RIG_FOOT[i]);
        /* the knee where it is, or ahead (or up, on their back) if the leg's straight */
        Vector3 out = vsub(knee, vmul(vadd(hip, ankle), 0.5f));
        Vector3 ahead = Vector3RotateByQuaternion(v3(0, 0, 1), rig_jrot(w, RIG_THIGH[i]));
        goal(&foot[i], ankle, vadd(vmul(out, 8.0f), vmul(ahead, 0.3f)), Vector3RotateByQuaternion(v3(0, 1, 0), q),
             Vector3RotateByQuaternion(v3(0, 0, 1), q), 1.0f);
    }
}

/* leaning on the hands: the back bent forward by deg, spread from the hips to the chest, the
 * neck and head tipped back so the eyes stay ahead; the hips go back as the chest goes forward */
static void lean_hands_bend(Pose *t, float deg, float over, float s)
{
    rig_add(t, BONE_PELVIS, deg * 0.2f, 0, 0, 1);
    rig_add(t, BONE_SPINE, deg * 0.38f, 0, 0, 1);
    rig_add(t, BONE_CHEST, deg * 0.42f, 0, 0, 1);
    rig_add(t, BONE_NECK, -deg * 0.32f, 0, 0, 1);
    rig_add(t, BONE_HEAD, -deg * 0.3f, 0, 0, 1);
    t->local[BONE_PELVIS].t = v3(0, 0, -0.07f * s * sinf(deg * DEG2RAD) - 0.04f * s * over);
}

/* the full posture (amount 1) into t */
static void posture_full(const Character *c, const StagePostureState *ps, Pose *t, StageLimbGoal foot[2],
                         StageLimbGoal hand[2], const Matrix *xf, float lieStage)
{
    const BodyMeasure *m = &c->measure;
    Bind b = bind_of(c);
    const float s = b.s;
    Vector3 anchorM = to_model(xf, ps->anchor);
    for (int i = 0; i < 2; i++) foot[i].on = hand[i].on = false;
    switch (ps->kind) {
    case SP_SIT:
        sit_pose(c, &b, t, ps->height, v3(anchorM.x, ps->height, anchorM.z), ps->slouch, ps->lean, false, foot, hand);
        if (ps->hands) {
            /* up on a table or a barrel: hands gripping its edge either side, fingers over it */
            for (int side = 0; side < 2; side++) {
                float sg = rig_sg(side);
                Vector3 hp = to_model(xf, ps->handAt[side]);
                goal(&hand[side], v3(hp.x, ps->height + 0.03f * s, hp.z), v3(sg * 0.8f, 0, -0.5f), v3(0, -1, 0),
                     v3(sg * 0.2f, -0.3f, 1), 1.0f);
            }
        }
        break;
    case SP_SIT_FLOOR:
        sit_pose(c, &b, t, 0.0f, v3(anchorM.x, 0, anchorM.z), ps->slouch, ps->lean, true, foot, hand);
        break;
    case SP_SLUMP_WALL:
        sit_pose(c, &b, t, 0.0f, v3(anchorM.x, 0, anchorM.z), 1.0f, 0.0f, true, foot, hand);
        rig_add(t, BONE_HEAD, 14, 0, 0, 1);
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            foot[side].p = v3(sg * (b.legX + 0.07f * s), b.A, anchorM.z + (b.thighLen + b.shinLen) * 0.6f);
            goal(&hand[side], v3(sg * (b.legX + 0.05f * s), b.thighLen * 0.72f + m->thighR, anchorM.z + (b.thighLen + b.shinLen) * 0.33f),
                 v3(sg * 0.6f, 0, -0.6f), v3(0, -1, 0), v3(0, -0.3f, 1), 0.85f);
        }
        break;
    case SP_KNEEL: {
        /* on the floor, or up on something (a bed): ps->height */
        float up = ps->prop >= 0 ? ps->height : 0.0f;
        float hipT = up + m->calfR * 0.9f + b.thighLen * 0.93f;
        t->local[BONE_PELVIS].t = v3(0, hipT - b.Hj, -0.05f * s);
        rig_add(t, BONE_SPINE, 3, 0, 0, 1);
        rig_add(t, BONE_HEAD, 8, 0, 0, 1);
        /* left foot planted forward, right knee on the floor */
        goal(&foot[0], v3(b.legX + 0.02f * s, up + b.A, b.thighLen * 0.9f), v3(0.15f, 0.3f, 1), v3(0, 1, 0), v3(0, 0, 1), 1);
        goal(&foot[1], v3(-b.legX - 0.01f * s, up + m->calfR + 0.035f * s, -0.05f * s - b.shinLen * 0.86f), v3(0, -0.4f, 1),
             v3(0, 0.6f, 0.8f), v3(0, -0.8f, 0.6f), 1);
        goal(&hand[0], v3(b.legX + 0.03f * s, hipT + m->thighR + 0.03f * s, b.thighLen * 0.8f), v3(0.6f, 0, -0.6f),
             v3(0, -1, 0), v3(0, 0, 1), 0.85f);
        break;
    }
    case SP_KNEEL2: {
        float up = ps->prop >= 0 ? ps->height : 0.0f;
        float hipT = up + m->calfR * 0.9f + b.thighLen * 0.96f;
        t->local[BONE_PELVIS].t = v3(0, hipT - b.Hj, 0.02f * s);
        rig_add(t, BONE_HEAD, 6, 0, 0, 1);
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            goal(&foot[side], v3(sg * b.legX, up + m->calfR + 0.025f * s, -b.shinLen * 0.9f), v3(sg * 0.05f, -0.3f, 1),
                 v3(0, -1, 0.15f), v3(0, 0.15f, -1), 1);
            goal(&hand[side], v3(sg * (b.legX + 0.03f * s), hipT - 0.13f * s, m->thighR + 0.06f * s), v3(sg * 0.6f, 0, -0.5f),
                 v3(0, 0, -1), v3(0, -1, 0.2f), 0.85f);
        }
        break;
    }
    case SP_CROUCH: case SP_COWER: {
        bool cower = ps->kind == SP_COWER;
        float hipT = b.A + (b.thighLen + b.shinLen) * (cower ? 0.42f : 0.52f);
        t->local[BONE_PELVIS].t = v3(0, hipT - b.Hj, -0.11f * s);
        rig_add(t, BONE_SPINE, cower ? 30.0f : 22.0f, 0, 0, 1);
        rig_add(t, BONE_CHEST, cower ? 16.0f : 10.0f, 0, 0, 1);
        rig_add(t, BONE_NECK, cower ? 8.0f : -12.0f, 0, 0, 1);
        rig_add(t, BONE_HEAD, cower ? 12.0f : -14.0f, 0, 0, 1);
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            goal(&foot[side], v3(sg * (b.legX + 0.05f * s), b.A, 0.06f * s), v3(sg * 0.35f, 0.2f, 1), v3(0, 1, 0), v3(sg * 0.12f, 0, 1), 1);
            if (!cower)
                goal(&hand[side], v3(sg * (b.legX + 0.03f * s), hipT + 0.03f * s, 0.3f * s), v3(sg * 0.5f, 0, -0.5f),
                     v3(0, -1, 0), v3(-sg * 0.2f, 0, 1), 0.85f);
        }
        if (cower) {
            /* arms over the head */
            Matrix w[MAX_BONES], sk[MAX_BONES];
            rig_compute(c, t, w, sk);
            for (int side = 0; side < 2; side++) {
                float sg = rig_sg(side);
                Vector3 hp = rig_on_bone(sk, BONE_HEAD, vadd(m->headCenter, v3(sg * m->headHalfW * 0.5f, m->headHalfH * 0.75f, m->headHalfD * 0.5f)));
                goal(&hand[side], hp, v3(sg * 1.0f, 0.1f, -0.2f), rig_dir_on_bone(w, BONE_HEAD, v3(0, -1, -0.2f)),
                     rig_dir_on_bone(w, BONE_HEAD, v3(-sg * 0.6f, 0, 1)), 1.0f);
            }
        }
        break;
    }
    case SP_LIE: {
        /* sit first (on the floor or the bench edge), then lie back */
        bool onProp = ps->height > 0.05f;
        if (lieStage <= 0.0f) {
            sit_pose(c, &b, t, ps->height, v3(anchorM.x, ps->height, anchorM.z), 0.0f, 0.0f, !onProp, foot, hand);
            break;
        }
        Pose sit = *t;
        StageLimbGoal sf[2] = { 0 }, shd[2] = { 0 };
        sit_pose(c, &b, &sit, ps->height, v3(anchorM.x, ps->height, anchorM.z), 0.0f, 0.0f, !onProp, sf, shd);
        Pose lie = *t;
        lie.local[BONE_ROOT].r = QuaternionFromAxisAngle(v3(0, 1, 0), ps->lieYaw);
        lie.local[BONE_ROOT].t = ps->lieShift;
        lie.local[BONE_PELVIS].t = v3(0, ps->height + m->buttDepth * 0.95f - b.P, 0);
        set_rot(&lie, BONE_PELVIS, -90, 0, 0);
        set_rot(&lie, BONE_SPINE, 0, 0, 0);
        set_rot(&lie, BONE_CHEST, 0, 0, 0);
        set_rot(&lie, BONE_NECK, -8, 0, 0);
        set_rot(&lie, BONE_HEAD, 0, 0, 0);
        for (int side = 0; side < 2; side++) {
            set_rot(&lie, RIG_THIGH[side], 0, 0, rig_sg(side) * 3.0f);
            set_rot(&lie, RIG_SHIN[side], 4, 0, 0);
            set_rot(&lie, RIG_FOOT[side], -40, 0, 0);
            set_rot(&lie, RIG_UPPER[side], 0, 0, rig_sg(side) * 6.0f);
            set_rot(&lie, RIG_FORE[side], -12, 0, 0);
        }
        float k = rig_smooth(lieStage);
        pose_blend(&sit, &lie, k, t);
        /* the feet slide out from under the knees to where they lie */
        StageLimbGoal lf[2];
        feet_of(c, &lie, lf);
        for (int i = 0; i < 2; i++) {
            blend_foot(&foot[i], &sf[i], &lf[i], k);
            hand[i] = shd[i];
            hand[i].w *= 1.0f - rig_smooth(lieStage * 2.0f);
        }
        break;
    }
    case SP_CRAWL: {
        float hipT = m->calfR * 0.9f + b.thighLen * 0.97f;
        t->local[BONE_PELVIS].t = v3(0, hipT - b.Hj, 0);
        set_rot(t, BONE_PELVIS, 80, 0, 0);
        set_rot(t, BONE_SPINE, -4, 0, 0);
        set_rot(t, BONE_CHEST, -4, 0, 0);
        set_rot(t, BONE_NECK, -38, 0, 0);
        set_rot(t, BONE_HEAD, -28, 0, 0);
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            goal(&foot[side], v3(sg * b.legX, m->calfR + 0.03f * s, -b.shinLen * 0.9f), v3(sg * 0.05f, -0.3f, 1),
                 v3(0, -1, 0.15f), v3(0, 0.15f, -1), 1);
        }
        Matrix w[MAX_BONES];
        rig_compute(c, t, w, NULL);
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            Vector3 sh = rig_jpos(w, RIG_UPPER[side]);
            goal(&hand[side], v3(sh.x + sg * 0.02f * s, m->handLen * 0.15f + 0.015f * s, sh.z + 0.05f * s), v3(sg * 0.3f, 0.1f, -1),
                 v3(0, -1, 0), v3(sg * 0.15f, 0, 1), 1.0f);
        }
        break;
    }
    case SP_LEAN_BACK: {
        t->local[BONE_PELVIS].t = v3(0, -0.02f * s, -0.09f * s);
        rig_add(t, BONE_PELVIS, -5, 0, 0, 1);
        rig_add(t, BONE_CHEST, -3, 0, 0, 1);
        rig_add(t, BONE_HEAD, 3, 0, 0, 1);
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            goal(&foot[side], v3(sg * (b.legX + 0.02f * s), b.A, 0.1f * s), v3(sg * 0.1f, 0, 1), v3(0, 1, 0), v3(sg * 0.12f, 0, 1), 1);
        }
        break;
    }
    case SP_LEAN_HANDS: {
        /* facing a low surface, weight forward on both hands */
        float top = ps->height;
        float over = ps->slouch;   /* "bends over it" */
        Vector3 hp[2];
        float L[2];
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            hp[side] = ps->hands ? to_model(xf, ps->handAt[side])
                                 : v3(anchorM.x + sg * (0.19f + 0.08f * over) * s, 0, anchorM.z + (0.05f + 0.12f * over) * s);
            hp[side].y = top + 0.035f * s;
            L[side] = (vlen(c->skel.bones[RIG_FORE[side]].bindOffset) + vlen(c->skel.bones[RIG_HAND[side]].bindOffset)) * 0.93f;
        }
        /* The smallest bend at the waist that puts both hands on the top, from the hips up
         * through the chest, the neck and head tipping back to look ahead. Bending right over
         * starts well forward, and nothing goes past the torso lying flat, so the head stays up
         * over the top instead of hanging below it. */
        Pose base = *t;
        Matrix w[MAX_BONES];
        float minDeg = 62.0f * over, maxDeg = over > 0.5f ? 80.0f : 62.0f, deg = maxDeg;
        for (float d = minDeg; d <= maxDeg + 0.01f; d += 3.0f) {
            *t = base;
            lean_hands_bend(t, d, over, s);
            rig_compute(c, t, w, NULL);
            bool ok = true;
            for (int side = 0; side < 2 && ok; side++)
                if (vlen(vsub(hp[side], rig_jpos(w, RIG_UPPER[side]))) > L[side]) ok = false;
            if (ok) { deg = d; break; }
        }
        *t = base;
        lean_hands_bend(t, deg, over, s);
        rig_compute(c, t, w, NULL);
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            goal(&foot[side], v3(sg * (b.legX + 0.02f * s), b.A, -0.02f * s - 0.05f * s * over), v3(sg * 0.1f, 0, 1), v3(0, 1, 0),
                 v3(sg * 0.1f, 0, 1), 1);
            /* still out of reach (a wide top, or stood back from it): the hand comes in toward
             * the shoulder along the top */
            Vector3 sh = rig_jpos(w, RIG_UPPER[side]), h = hp[side];
            float dy = sh.y - h.y, flat = sqrtf((h.x - sh.x) * (h.x - sh.x) + (h.z - sh.z) * (h.z - sh.z));
            float most = sqrtf(fmaxf(0.0f, L[side] * L[side] - dy * dy));
            if (flat > most && flat > 1e-4f) {
                float k = most / flat;
                h.x = sh.x + (h.x - sh.x) * k;
                h.z = sh.z + (h.z - sh.z) * k;
            }
            goal(&hand[side], h, v3(sg * 0.6f, 0, -0.7f), v3(0, -1, 0), v3(-sg * 0.15f, 0, 1), 1.0f);
        }
        break;
    }
    case SP_STRADDLE: {
        if (ps->perch == 1) {
            /* on someone's knee, as on a seat */
            sit_pose(c, &b, t, ps->height, v3(anchorM.x, ps->height, anchorM.z), 0.15f, 0.0f, false, foot, hand);
            break;
        }
        if (ps->perch == 2) {
            /* on someone's shoulders: thighs either side of their neck, shins down their chest,
             * hands on their head */
            float hipT = ps->height + m->thighR * 0.6f;
            t->local[BONE_PELVIS].t = v3(anchorM.x, hipT - b.Hj, anchorM.z);
            rig_add(t, BONE_SPINE, 4, 0, 0, 1);
            rig_add(t, BONE_CHEST, 3, 0, 0, 1);
            for (int side = 0; side < 2; side++) {
                float sg = rig_sg(side);
                goal(&foot[side], v3(anchorM.x + sg * (b.legX + 0.1f * s), hipT - b.thighLen * 0.55f - b.shinLen * 0.9f, anchorM.z + b.thighLen * 0.62f),
                     v3(sg * 0.25f, 0.2f, 1), v3(0, 0.2f, -1), v3(sg * 0.15f, -1, 0.2f), 1);
                goal(&hand[side], v3(anchorM.x + sg * 0.075f * s, ps->height + 0.22f * s, anchorM.z + 0.1f * s),
                     v3(sg * 0.8f, 0.1f, -0.4f), v3(0, -1, 0.1f), v3(-sg * 0.2f, 0, 1), 1.0f);
            }
            break;
        }
        if (ps->perch == 3) {
            /* in someone's arms: lying back across them, their arms under the back and the knees
             * (they stand to the left), the near arm round their neck */
            t->local[BONE_PELVIS].t = v3(anchorM.x, ps->height - b.Hj, anchorM.z);
            set_rot(t, BONE_PELVIS, -58, 0, 0);
            set_rot(t, BONE_SPINE, 8, 0, 0);
            set_rot(t, BONE_CHEST, 10, 0, 0);
            set_rot(t, BONE_NECK, 10, 12, 0);
            set_rot(t, BONE_HEAD, 6, 16, 0);
            for (int side = 0; side < 2; side++) {
                set_rot(t, RIG_THIGH[side], -44 - 4 * side, 0, rig_sg(side) * -2.0f);
                set_rot(t, RIG_SHIN[side], 80 - 10 * side, 0, 0);
                set_rot(t, RIG_FOOT[side], 24, 0, 0);
            }
            feet_of(c, t, foot);
            goal(&hand[0], v3(anchorM.x + 0.27f * s, m->shoulderY + 0.03f * s, anchorM.z - 0.13f * s), v3(0.7f, -0.2f, -0.6f), v3(-0.6f, -0.6f, 0), v3(0.3f, -0.1f, 1), 1.0f);
            goal(&hand[1], v3(anchorM.x + 0.02f * s, ps->height + 0.2f * s, anchorM.z + 0.02f * s), v3(-0.8f, 0.2f, -0.4f), v3(0, -1, 0), v3(0.6f, 0, 0.6f), 1.0f);
            break;
        }
        /* astride someone: a knee down either side of them (on the floor, or on the bench they sit
         * on), the pelvis on their lap or their hips, leaning in a little */
        float under = ps->under;
        float kneelTop = under + m->calfR * 0.9f + b.thighLen * 0.96f;
        float hipT = rig_clamp(ps->height + m->thighR * 0.85f, under + m->calfR + 0.2f * s, kneelTop);
        t->local[BONE_PELVIS].t = v3(anchorM.x, hipT - b.Hj, anchorM.z);
        rig_add(t, BONE_PELVIS, -4, 0, 0, 1);
        rig_add(t, BONE_SPINE, 6, 0, 0, 1);
        rig_add(t, BONE_CHEST, 3, 0, 0, 1);
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            goal(&foot[side], v3(anchorM.x + sg * (b.legX + 0.2f * s), under + m->calfR + 0.03f * s, anchorM.z - b.shinLen * 0.75f),
                 v3(sg * 0.7f, -0.2f, 1), v3(0, -1, 0.15f), v3(sg * 0.1f, 0.15f, -1), 1);
        }
        break;
    }
    case SP_LEAN_EDGE: {
        /* backside against a table or barrel edge */
        float hipT = fminf(b.Hj - 0.03f * s, ps->height + 0.02f * s);
        t->local[BONE_PELVIS].t = v3(0, hipT - b.Hj, anchorM.z + m->buttDepth * 0.7f);
        rig_add(t, BONE_PELVIS, -4, 0, 0, 1);
        rig_add(t, BONE_CHEST, 2, 0, 0, 1);
        for (int side = 0; side < 2; side++) {
            float sg = rig_sg(side);
            goal(&foot[side], v3(sg * (b.legX + 0.03f * s), b.A, 0.16f * s), v3(sg * 0.1f, 0, 1), v3(0, 1, 0), v3(sg * 0.1f, 0, 1), 1);
            goal(&hand[side], v3(sg * (m->hipHalf + 0.07f * s), ps->height + 0.035f * s, anchorM.z + 0.03f * s),
                 v3(sg * 0.4f, 0, -1), v3(0, -1, 0), v3(sg * 0.1f, 0, 1), 0.85f);
        }
        break;
    }
    default: break;
    }
}

void rig_posture(const Character *c, const StagePostureState *ps, float amount, Pose *p,
                 StageLimbGoal foot[2], StageLimbGoal hand[2], const Matrix *xf)
{
    for (int i = 0; i < 2; i++) foot[i].on = hand[i].on = false;
    if (ps->kind == SP_STAND || amount <= 0.0f) return;
    amount = rig_clamp(amount, 0.0f, 1.0f);
    Pose t = *p;
    if (ps->kind == SP_LIE && amount > 0.5f) {
        /* the first half sits down, the second lies back */
        posture_full(c, ps, &t, foot, hand, xf, (amount - 0.5f) * 2.0f);
        *p = t;
        return;
    }
    if (ps->kind == SP_LIE) amount *= 2.0f;
    /* The legs aren't blended between the two poses: halfway down, straight legs hang through the
     * floor. The hips come down and the feet go from where they stand to where they're going. */
    StageLimbGoal from[2], to[2];
    feet_of(c, p, from);
    posture_full(c, ps, &t, to, hand, xf, ps->kind == SP_LIE ? 0.0f : 1.0f);
    float k = rig_smooth(amount);
    pose_blend(p, &t, k, p);
    /* the weight goes over the feet on the way down and on the way up: bent forward at the hips,
     * the further down the more, the head staying up */
    float bend = ps->kind == SP_SIT ? 26.0f : ps->kind == SP_SIT_FLOOR || ps->kind == SP_LIE ? 44.0f : ps->kind == SP_KNEEL || ps->kind == SP_KNEEL2 ? 12.0f : 0.0f;
    bend *= sinf(PI * amount);
    if (bend > 0.0f) {
        rig_add(p, BONE_PELVIS, 0.4f * bend, 0, 0, 1);
        rig_add(p, BONE_SPINE, 0.6f * bend, 0, 0, 1);
        rig_add(p, BONE_HEAD, -0.5f * bend, 0, 0, 1);
    }
    step_feet(foot, from, to, amount);
    for (int i = 0; i < 2; i++) hand[i].w *= k;
}

void rig_posture_blend(const Character *c, const StagePostureState *a, const StagePostureState *b, float t,
                       Pose *p, StageLimbGoal foot[2], StageLimbGoal hand[2], const Matrix *xf)
{
    t = rig_clamp(t, 0.0f, 1.0f);
    if (a->kind == SP_STAND) rig_posture(c, b, t, p, foot, hand, xf);
    else if (b->kind == SP_STAND) rig_posture(c, a, 1.0f - t, p, foot, hand, xf);
    else {
        Pose pa = *p, pb = *p;
        StageLimbGoal fa[2], fb[2], ha[2], hb[2];
        rig_posture(c, a, 1.0f, &pa, fa, ha, xf);
        rig_posture(c, b, 1.0f, &pb, fb, hb, xf);
        float k = rig_smooth(t);
        pose_blend(&pa, &pb, k, p);
        step_feet(foot, fa, fb, t);
        for (int i = 0; i < 2; i++) blend_goals(&hand[i], &ha[i], &hb[i], k);
    }
    /* once they're lying down the pose has the legs: nothing holds the feet */
    if (b->kind == SP_LIE && t >= 1.0f) foot[0].w = foot[1].w = 0.0f;
}

/* ------------------------------------------------------------------ faces */

void rig_face_target(int e, const FaceParams *rest, FaceParams *f)
{
    *f = *rest;
    f->lookX = f->lookY = 0.0f;   /* offsets on top of the gaze */
#define LIDS(t, b) (f->lidTop[0] = f->lidTop[1] = (t), f->lidBot[0] = f->lidBot[1] = (b))
#define BROWS(v) (f->brow[0] = f->brow[1] = (v))
    switch ((EmoteExpr)e) {
    case EE_NEUTRAL: break;
    case EE_SMILE:     LIDS(0.70f, 0.45f); BROWS(0.015f); f->mouthCurve = 0.34f; f->mouthWidth = 1.4f; f->mouthOpen = 0.0f; break;
    case EE_GRIN:      LIDS(0.64f, 0.36f); BROWS(0.025f); f->mouthCurve = 0.44f; f->mouthWidth = 1.55f; f->mouthOpen = 0.32f; break;
    case EE_LAUGH:     LIDS(0.12f, 0.12f); f->happyEyes = 1.0f; BROWS(0.035f); f->mouthCurve = 0.42f; f->mouthWidth = 1.45f; f->mouthOpen = 0.75f; break;
    case EE_SMIRK:     LIDS(0.66f, 0.58f); f->brow[0] = 0.035f; f->brow[1] = -0.005f; f->mouthCurve = 0.16f; f->mouthWidth = 1.12f; f->mouthSkew = 0.85f; break;
    case EE_FROWN:     LIDS(0.70f, 0.66f); BROWS(-0.018f); f->browAngle = 0.22f; f->mouthCurve = -0.16f; f->mouthWidth = 0.9f; break;
    case EE_ANGRY:     LIDS(0.60f, 0.58f); BROWS(-0.032f); f->browAngle = 0.5f; f->mouthCurve = -0.22f; f->mouthWidth = 0.96f; f->pupil = 0.85f; f->mouthOpen = 0.08f; break;
    case EE_SAD:       LIDS(0.58f, 0.70f); BROWS(0.02f); f->browAngle = -0.42f; f->mouthCurve = -0.2f; f->mouthWidth = 0.84f; f->lookY = -0.35f; break;
    case EE_SURPRISED: LIDS(1.0f, 1.0f); BROWS(0.07f); f->pupil = 0.72f; f->mouthCurve = 0.0f; f->mouthWidth = 0.58f; f->mouthOpen = 0.85f; break;
    case EE_SCARED:    LIDS(1.0f, 0.95f); BROWS(0.06f); f->browAngle = -0.38f; f->pupil = 0.6f; f->mouthCurve = -0.12f; f->mouthWidth = 1.15f; f->mouthOpen = 0.42f; break;
    case EE_DISGUST:   LIDS(0.55f, 0.42f); BROWS(-0.02f); f->browAngle = 0.3f; f->mouthCurve = -0.15f; f->mouthSkew = -0.6f; f->mouthWidth = 0.86f; f->mouthOpen = 0.1f; break;
    case EE_BLUSH:     f->blush = 1.0f; LIDS(0.66f, 0.55f); f->mouthCurve = 0.22f; f->mouthWidth = 1.1f; f->lookY = -0.45f; break;
    case EE_NARROW:    LIDS(0.42f, 0.48f); BROWS(-0.02f); f->browAngle = 0.2f; break;
    case EE_WIDE:      LIDS(1.0f, 1.0f); BROWS(0.05f); f->pupil = 0.9f; break;
    case EE_BROW:      f->brow[0] = 0.075f; f->brow[1] = 0.0f; f->lidTop[0] = 0.9f; f->browAngle = -0.05f; break;
    case EE_CLOSED:    LIDS(0.02f, 0.02f); break;
    case EE_WINK:      f->lidTop[1] = 0.02f; f->lidBot[1] = 0.1f; f->lidBot[0] = 0.5f; f->mouthCurve = 0.26f; f->mouthSkew = 0.35f; f->mouthWidth = 1.15f; break;
    case EE_EYEROLL:   f->lidTop[0] = f->lidTop[1] = 0.55f; f->lookY = 1.0f; f->mouthCurve = 0.0f; break;
    case EE_POUT:      f->mouthCurve = -0.1f; f->mouthWidth = 0.62f; f->mouthOpen = 0.04f; BROWS(0.02f); f->browAngle = -0.25f; f->lidTop[0] = f->lidTop[1] = 0.66f; break;
    case EE_PAIN:      LIDS(0.28f, 0.38f); BROWS(-0.025f); f->browAngle = -0.32f; f->mouthCurve = -0.24f; f->mouthWidth = 1.2f; f->mouthOpen = 0.22f; break;
    case EE_BITE_LIP:  LIDS(0.62f, 0.5f); BROWS(0.015f); f->browAngle = -0.18f; f->bite = 1.0f; f->mouthOpen = 0.0f; f->mouthCurve = 0.12f; f->mouthWidth = 1.1f; break;
    case EE_TONGUE:    LIDS(0.5f, 0.5f); BROWS(0.03f); f->tongue = 1.0f; f->mouthOpen = 0.0f; f->mouthCurve = 0.2f; f->mouthWidth = 1.15f; break;
    case EE_LICK_LIPS: LIDS(0.62f, 0.5f); f->tongue = 0.5f; f->mouthOpen = 0.0f; f->mouthCurve = 0.18f; f->mouthWidth = 1.2f; break;
    default: break;
    }
#undef LIDS
#undef BROWS
}

void rig_face_mix(FaceParams *f, const FaceParams *t, float w)
{
    if (w <= 0.0f) return;
    for (int i = 0; i < 2; i++) {
        f->lidTop[i] = rig_lerp(f->lidTop[i], t->lidTop[i], w);
        f->lidBot[i] = rig_lerp(f->lidBot[i], t->lidBot[i], w);
        f->brow[i] = rig_lerp(f->brow[i], t->brow[i], w);
    }
    f->browAngle = rig_lerp(f->browAngle, t->browAngle, w);
    f->pupil = rig_lerp(f->pupil, t->pupil, w);
    f->mouthCurve = rig_lerp(f->mouthCurve, t->mouthCurve, w);
    f->mouthOpen = rig_lerp(f->mouthOpen, t->mouthOpen, w);
    f->mouthWidth = rig_lerp(f->mouthWidth, t->mouthWidth, w);
    f->mouthSkew = rig_lerp(f->mouthSkew, t->mouthSkew, w);
    f->blush = rig_lerp(f->blush, t->blush, w);
    f->happyEyes = rig_lerp(f->happyEyes, t->happyEyes, w);
    f->bite = rig_lerp(f->bite, t->bite, w);
    f->tongue = rig_lerp(f->tongue, t->tongue, w);
    f->tongueX = rig_lerp(f->tongueX, t->tongueX, w);
    f->lookX += t->lookX * w;
    f->lookY += t->lookY * w;
}

void rig_face_clamp(FaceParams *f)
{
    for (int i = 0; i < 2; i++) {
        f->lidTop[i] = rig_clamp(f->lidTop[i], 0.0f, 1.0f);
        f->lidBot[i] = rig_clamp(f->lidBot[i], 0.0f, 1.0f);
        f->brow[i] = rig_clamp(f->brow[i], -0.05f, 0.09f);
    }
    f->browAngle = rig_clamp(f->browAngle, -0.6f, 0.7f);
    f->pupil = rig_clamp(f->pupil, 0.4f, 1.4f);
    f->mouthCurve = rig_clamp(f->mouthCurve, -0.4f, 0.5f);
    f->mouthOpen = rig_clamp(f->mouthOpen, 0.0f, 1.0f);
    f->mouthWidth = rig_clamp(f->mouthWidth, 0.4f, 1.8f);
    f->mouthSkew = rig_clamp(f->mouthSkew, -1.0f, 1.0f);
    f->blush = rig_clamp(f->blush, 0.0f, 1.0f);
    f->happyEyes = rig_clamp(f->happyEyes, 0.0f, 1.0f);
    f->bite = rig_clamp(f->bite, 0.0f, 1.0f);
    f->tongue = rig_clamp(f->tongue, 0.0f, 1.0f);
    f->tongueX = rig_clamp(f->tongueX, -1.0f, 1.0f);
    f->lookX = rig_clamp(f->lookX, -1.0f, 1.0f);
    f->lookY = rig_clamp(f->lookY, -1.0f, 1.0f);
}
