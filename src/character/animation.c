#include "character/animation.h"

#include <math.h>
#include <string.h>

static float clamp01(float t) { return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t); }
static float smooth01(float t) { t = clamp01(t); return t * t * (3.0f - 2.0f * t); }

Quaternion quat_from_euler_deg(float x, float y, float z)
{
    Quaternion qx = QuaternionFromAxisAngle((Vector3){ 1, 0, 0 }, x * DEG2RAD);
    Quaternion qy = QuaternionFromAxisAngle((Vector3){ 0, 1, 0 }, y * DEG2RAD);
    Quaternion qz = QuaternionFromAxisAngle((Vector3){ 0, 0, 1 }, z * DEG2RAD);
    /* q = qx * qy * qz  -> rotates by Z first, then Y, then X */
    return QuaternionNormalize(QuaternionMultiply(qx, QuaternionMultiply(qy, qz)));
}

void clip_init(AnimClip *c, const char *name, float duration, bool loop)
{
    memset(c, 0, sizeof *c);
    strncpy(c->name, name, sizeof c->name - 1);
    c->duration = duration;
    c->loop = loop;
}

static BoneTrack *track_for(AnimClip *c, int bone)
{
    for (int i = 0; i < c->trackCount; i++) {
        if (c->tracks[i].bone == bone) return &c->tracks[i];
    }
    if (c->trackCount >= ANIM_MAX_TRACKS) return NULL;
    BoneTrack *t = &c->tracks[c->trackCount++];
    memset(t, 0, sizeof *t);
    t->bone = bone;
    return t;
}

void clip_key_rot(AnimClip *c, int bone, float time, float x, float y, float z)
{
    BoneTrack *t = track_for(c, bone);
    if (!t || t->rotCount >= ANIM_MAX_KEYS) return;
    /* insert sorted by time */
    int i = t->rotCount++;
    while (i > 0 && t->rot[i - 1].time > time) { t->rot[i] = t->rot[i - 1]; i--; }
    t->rot[i] = (RotKey){ time, quat_from_euler_deg(x, y, z) };
}

void clip_key_pos(AnimClip *c, int bone, float time, Vector3 offset)
{
    BoneTrack *t = track_for(c, bone);
    if (!t || t->posCount >= ANIM_MAX_KEYS) return;
    int i = t->posCount++;
    while (i > 0 && t->pos[i - 1].time > time) { t->pos[i] = t->pos[i - 1]; i--; }
    t->pos[i] = (PosKey){ time, offset };
}

/* ---- generic key sampling (works on 4-float values: quaternions or vec3 + pad) ---- */

typedef struct GKey { float t; float v[4]; } GKey;

static void key_at(const GKey *k, int n, int i, bool loop, float dur, float *time, float *v)
{
    float off = 0.0f;
    if (loop) {
        while (i < 0)  { i += n; off -= dur; }
        while (i >= n) { i -= n; off += dur; }
    } else {
        if (i < 0) i = 0;
        if (i >= n) i = n - 1;
    }
    *time = k[i].t + off;
    memcpy(v, k[i].v, sizeof(float) * 4);
}

/* the slope of the curve at key b, between a and c: the two segments' own slopes, each weighted by
 * how near it is in time (Catmull-Rom for keys that aren't evenly spaced). Flat where either side
 * is a hold: a pose keyed twice stays put, instead of drifting off and back between the two. */
static void key_slope(const float *a, float ta, const float *b, float tb, const float *c, float tc, float *m)
{
    float d0 = tb - ta, d1 = tc - tb, in = 0.0f, out = 0.0f;
    for (int j = 0; j < 4; j++) {
        m[j] = 0.0f;
        in += (b[j] - a[j]) * (b[j] - a[j]);
        out += (c[j] - b[j]) * (c[j] - b[j]);
    }
    const float still = 1e-7f;   /* about 0.04 degrees */
    if (d0 < 1e-6f || d1 < 1e-6f || in < still || out < still) return;
    for (int j = 0; j < 4; j++) m[j] = ((b[j] - a[j]) / d0 * d1 + (c[j] - b[j]) / d1 * d0) / (d0 + d1);
}

static void sample_keys(const GKey *k, int n, bool isQuat, float time, float dur, bool loop, float *out)
{
    /* a loop written with its first key again at the end: that's one moment, not two */
    if (loop && n > 1 && k[n - 1].t >= dur - 1e-4f) n--;
    if (n == 1) { memcpy(out, k[0].v, sizeof(float) * 4); return; }

    int i1 = -1;
    if (loop) {
        time = fmodf(time, dur);
        if (time < 0.0f) time += dur;
        for (int i = 0; i < n; i++) if (k[i].t <= time) i1 = i;
    } else {
        if (time <= k[0].t)     { memcpy(out, k[0].v, sizeof(float) * 4); return; }
        if (time >= k[n - 1].t) { memcpy(out, k[n - 1].v, sizeof(float) * 4); return; }
        i1 = 0;
        for (int i = 0; i < n - 1; i++) if (k[i].t <= time) i1 = i;
    }

    float t0, t1, t2, t3, p0[4], p1[4], p2[4], p3[4];
    key_at(k, n, i1 - 1, loop, dur, &t0, p0);
    key_at(k, n, i1,     loop, dur, &t1, p1);
    key_at(k, n, i1 + 1, loop, dur, &t2, p2);
    key_at(k, n, i1 + 2, loop, dur, &t3, p3);

    float seg = t2 - t1;
    float u = seg > 1e-6f ? (time - t1) / seg : 0.0f;
    u = clamp01(u);

    if (isQuat) {
        /* keep all four on the same hemisphere as p1 */
        float d;
        d = p0[0]*p1[0] + p0[1]*p1[1] + p0[2]*p1[2] + p0[3]*p1[3];
        if (d < 0.0f) for (int j = 0; j < 4; j++) p0[j] = -p0[j];
        d = p2[0]*p1[0] + p2[1]*p1[1] + p2[2]*p1[2] + p2[3]*p1[3];
        if (d < 0.0f) for (int j = 0; j < 4; j++) p2[j] = -p2[j];
        d = p3[0]*p2[0] + p3[1]*p2[1] + p3[2]*p2[2] + p3[3]*p2[3];
        if (d < 0.0f) for (int j = 0; j < 4; j++) p3[j] = -p3[j];
    }

    /* cubic Hermite from p1 to p2 (the ends of a clip that doesn't loop start and stop at rest) */
    float m1[4], m2[4];
    key_slope(p0, t0, p1, t1, p2, t2, m1);
    key_slope(p1, t1, p2, t2, p3, t3, m2);
    float u2 = u * u, u3 = u2 * u;
    for (int j = 0; j < 4; j++)
        out[j] = (2.0f * u3 - 3.0f * u2 + 1.0f) * p1[j] + (u3 - 2.0f * u2 + u) * seg * m1[j] +
                 (3.0f * u2 - 2.0f * u3) * p2[j] + (u3 - u2) * seg * m2[j];
    if (isQuat) {
        float len = sqrtf(out[0]*out[0] + out[1]*out[1] + out[2]*out[2] + out[3]*out[3]);
        if (len > 1e-8f) for (int j = 0; j < 4; j++) out[j] /= len;
    }
}

void clip_sample(const AnimClip *c, float time, Pose *out, bool *mask)
{
    pose_identity(out);
    if (mask) memset(mask, 0, sizeof(bool) * MAX_BONES);
    if (!c) return;

    GKey tmp[ANIM_MAX_KEYS];
    for (int ti = 0; ti < c->trackCount; ti++) {
        const BoneTrack *tr = &c->tracks[ti];
        if (tr->bone < 0 || tr->bone >= MAX_BONES) continue;
        float v[4];
        if (tr->rotCount > 0) {
            for (int i = 0; i < tr->rotCount; i++) {
                tmp[i].t = tr->rot[i].time;
                tmp[i].v[0] = tr->rot[i].q.x; tmp[i].v[1] = tr->rot[i].q.y;
                tmp[i].v[2] = tr->rot[i].q.z; tmp[i].v[3] = tr->rot[i].q.w;
            }
            sample_keys(tmp, tr->rotCount, true, time, c->duration, c->loop, v);
            out->local[tr->bone].r = (Quaternion){ v[0], v[1], v[2], v[3] };
        }
        if (tr->posCount > 0) {
            for (int i = 0; i < tr->posCount; i++) {
                tmp[i].t = tr->pos[i].time;
                tmp[i].v[0] = tr->pos[i].v.x; tmp[i].v[1] = tr->pos[i].v.y;
                tmp[i].v[2] = tr->pos[i].v.z; tmp[i].v[3] = 0.0f;
            }
            sample_keys(tmp, tr->posCount, false, time, c->duration, c->loop, v);
            out->local[tr->bone].t = (Vector3){ v[0], v[1], v[2] };
        }
        if (mask) mask[tr->bone] = true;
    }
}

/* ---------------------------------------------------------------------------------- */

void animator_init(Animator *a, const AnimClip *base)
{
    memset(a, 0, sizeof *a);
    a->base = base;
    a->speed = 1.0f;
}

void animator_set_base(Animator *a, const AnimClip *clip, float fade)
{
    if (clip == a->base) return;
    a->prevBase = a->base;
    a->prevTime = a->baseTime;
    a->base = clip;
    a->baseTime = 0.0f;
    a->fadeT = 0.0f;
    a->fadeDur = fade;
}

void animator_play_action(Animator *a, const AnimClip *clip, float fade, float delay)
{
    a->action = clip;
    a->actionTime = -delay;
    a->actionFade = fade;
}

bool animator_action_active(const Animator *a)
{
    return a->action != NULL;
}

void animator_update(Animator *a, float dt, Pose *out)
{
    dt *= a->speed;
    Pose p;

    if (a->base) {
        a->baseTime += dt;
        if (a->base->loop && a->base->duration > 0.0f) a->baseTime = fmodf(a->baseTime, a->base->duration);
        clip_sample(a->base, a->baseTime, &p, NULL);
    } else {
        pose_identity(&p);
    }

    if (a->prevBase) {
        a->fadeT += dt;
        a->prevTime += dt;
        if (a->fadeT >= a->fadeDur) {
            a->prevBase = NULL;
        } else {
            Pose q;
            clip_sample(a->prevBase, a->prevTime, &q, NULL);
            pose_blend(&q, &p, smooth01(a->fadeT / a->fadeDur), &p);
        }
    }

    if (a->action) {
        a->actionTime += dt;
        float dur = a->action->duration;
        if (a->actionTime >= dur) {
            a->action = NULL;
        } else if (a->actionTime > 0.0f) {
            Pose ap;
            bool mask[MAX_BONES];
            clip_sample(a->action, a->actionTime, &ap, mask);
            float w = 1.0f;
            if (a->actionFade > 0.0f) {
                w = fminf(a->actionTime / a->actionFade, (dur - a->actionTime) / a->actionFade);
                w = smooth01(w);
            }
            for (int b = 0; b < MAX_BONES; b++) {
                if (!mask[b]) continue;
                p.local[b].r = QuaternionSlerp(p.local[b].r, ap.local[b].r, w);
                p.local[b].t = Vector3Lerp(p.local[b].t, ap.local[b].t, w);
            }
        }
    }

    *out = p;
}
