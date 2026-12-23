/* animation.h - keyframed skeletal animation clips and a small layered animator.
 *
 * Clips store per-bone rotation (and optional translation) keys relative to the bind pose.
 * Sampling uses Catmull-Rom interpolation (for keys any time apart), so motion flows smoothly
 * through keys and holds still between two that are the same.
 *
 * The Animator has two layers:
 *   base   - a looping clip (idle, later walk/run...) with crossfades between clips.
 *   action - a one-shot clip (wave, attack, ...) that overrides only the bones it has
 *            tracks for, fading in and out on top of the base layer.
 */
#ifndef CHARACTER_ANIMATION_H
#define CHARACTER_ANIMATION_H

#include <stdbool.h>
#include "character/skeleton.h"

#define ANIM_MAX_KEYS   24
#define ANIM_MAX_TRACKS 24

typedef struct RotKey { float time; Quaternion q; } RotKey;
typedef struct PosKey { float time; Vector3 v; } PosKey;

typedef struct BoneTrack {
    int bone;
    int rotCount, posCount;
    RotKey rot[ANIM_MAX_KEYS];
    PosKey pos[ANIM_MAX_KEYS];
} BoneTrack;

typedef struct AnimClip {
    char name[32];
    float duration;
    bool loop;
    int trackCount;
    BoneTrack tracks[ANIM_MAX_TRACKS];
} AnimClip;

/* Euler helper used for authoring: applies Z, then Y, then X (degrees). */
Quaternion quat_from_euler_deg(float xDeg, float yDeg, float zDeg);

void clip_init(AnimClip *c, const char *name, float duration, bool loop);
void clip_key_rot(AnimClip *c, int bone, float time, float xDeg, float yDeg, float zDeg);
void clip_key_pos(AnimClip *c, int bone, float time, Vector3 offset);
/* Samples into `out` (bones without tracks get identity). `mask` (optional, MAX_BONES)
 * is set true for every bone the clip animates. */
void clip_sample(const AnimClip *c, float time, Pose *out, bool *mask);

typedef struct Animator {
    const AnimClip *base;
    float baseTime;
    const AnimClip *prevBase;   /* clip being faded out */
    float prevTime, fadeT, fadeDur;

    const AnimClip *action;
    float actionTime;           /* negative while delayed */
    float actionFade;

    float speed;
} Animator;

void animator_init(Animator *a, const AnimClip *base);
void animator_set_base(Animator *a, const AnimClip *clip, float fadeSeconds);
void animator_play_action(Animator *a, const AnimClip *clip, float fadeSeconds, float delaySeconds);
bool animator_action_active(const Animator *a);
void animator_update(Animator *a, float dt, Pose *out);

/* Built-in clips (anim_library.c) */
const AnimClip *anim_idle(void);
const AnimClip *anim_wave(void);
const AnimClip *anim_walk(void);   /* looping stride, about 0.9 s; scale Animator.speed with ground speed */
/* Idling at a table (one-shot actions, arms and head only, so they play over sitting too) */
const AnimClip *anim_drink(void);       /* a pull at a mug in the right hand */
const AnimClip *anim_toast(void);       /* the mug raised */
const AnimClip *anim_laugh(void);
const AnimClip *anim_chat(void);        /* talking with the hands */
const AnimClip *anim_nod(void);
const AnimClip *anim_look_round(void);
const AnimClip *anim_strum(void);       /* looping: playing a lute, standing */

#endif
