/* emote_stage_rig.h - body mechanics for the emote stage (internal to emote_stage*.c).
 *
 * Everything here works in a character's model space (Y up, facing +Z, +X = its left) on a
 * Pose that's being built for this frame, with `w` the matching bone matrices (kept current by
 * the functions that change bones).
 */
#ifndef EMOTE_EMOTE_STAGE_RIG_H
#define EMOTE_EMOTE_STAGE_RIG_H

#include "emote/emote_stage.h"

extern const int RIG_CLAV[2], RIG_UPPER[2], RIG_FORE[2], RIG_HAND[2], RIG_THIGH[2], RIG_SHIN[2], RIG_FOOT[2];

static inline float rig_sg(int side) { return side == 0 ? 1.0f : -1.0f; }   /* left = +X */
static inline float rig_clamp(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static inline float rig_smooth(float t) { t = rig_clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
static inline float rig_lerp(float a, float b, float t) { return a + (b - a) * t; }
/* 0 -> 1 over [a, b], held, then 1 -> 0 over [c, d] */
float rig_env(float t, float a, float b, float c, float d);

Vector3 rig_jpos(const Matrix *w, int bone);
Quaternion rig_jrot(const Matrix *w, int bone);
Vector3 rig_bind(const Character *c, int bone);
void rig_compute(const Character *c, const Pose *p, Matrix *world, Matrix *skin);

Quaternion rig_euler(float xDeg, float yDeg, float zDeg);
/* local += euler (authored for the bone as is) */
void rig_add(Pose *p, int bone, float xDeg, float yDeg, float zDeg, float w);
/* the same for one side, authored for the right side and mirrored for the left */
void rig_add_side(Pose *p, const int bones[2], int side, float xDeg, float yDeg, float zDeg, float w);
/* sets a bone's model-space rotation (slerped by weight) and recomputes the matrices */
void rig_set_world(const Character *c, Pose *p, Matrix *w, int bone, Quaternion qModel, float weight);
/* the rotation taking a0 to a1, and the plane of (a0, b0) to the plane of (a1, b1) */
Quaternion rig_basis(Vector3 a0, Vector3 b0, Vector3 a1, Vector3 b1);
Quaternion rig_mirror(Quaternion q);

/* two-bone IK: wrist / ankle to g->p, elbow / knee toward g->pole, then the hand / foot turned
 * to g->palm and g->fwd when they're set. Blended by g->w. */
void rig_arm_ik(const Character *c, Pose *p, Matrix *w, int side, const StageLimbGoal *g);
void rig_leg_ik(const Character *c, Pose *p, Matrix *w, int side, const StageLimbGoal *g);
/* A height kept above `floor`, coming down onto it gently over the last bit (`soft`) instead of
 * stopping dead there. */
float rig_rest_on(float y, float floor, float soft);

/* An arm or a leg (its three joints) that a pose, or going from one to another, puts through the
 * floor: turned as little as keeps its middle and its end at `floor` or above, the hand or foot
 * at the angle it was. `side` keeps which way the joint in the middle went for it (0 to begin
 * with); NULL leaves that one where it goes, and only the end is kept off the floor.
 * False when it was clear of it. */
bool rig_off_floor(const Character *c, Pose *p, Matrix *w, int b0, int b1, int b2, float floor, float *side);
/* where the arm reaches (shoulder to the middle of the palm) and the leg (hip to ankle) */
float rig_arm_reach(const Character *c);
float rig_leg_len(const Character *c);

/* Turns chest, neck and head toward a model-space point, weight 0..1 (limits included). */
void rig_gaze(const Character *c, Pose *p, Matrix *w, Vector3 target, float weight);
/* Where the eyes have to look (FaceParams lookX / lookY) to see target from the head as posed. */
void rig_eyes(const Character *c, const Matrix *w, Vector3 target, float *lookX, float *lookY);
Vector3 rig_eye_point(const Character *c, const Matrix *w);
Vector3 rig_head_fwd(const Matrix *w);

/* A point on the body (model space, as posed) and the surface normal there. side 0 left,
 * 1 right. Returns the bone it rides on. */
int rig_part(const Character *c, const Matrix *skin, EmotePart part, int side, Vector3 *point, Vector3 *normal);
/* A point given in the bind pose that rides on a bone. */
Vector3 rig_on_bone(const Matrix *skin, int bone, Vector3 bindPoint);
Vector3 rig_dir_on_bone(const Matrix *w, int bone, Vector3 bindDir);

/* Postures. amount 0 = standing (the pose untouched) .. 1 = fully in it; postures that pass
 * through others (lying goes through sitting) do so along the way. Writes foot goals (and rest
 * goals for the hands, weight < 1, that actions override). */
void rig_posture(const Character *c, const StagePostureState *ps, float amount, Pose *p,
                 StageLimbGoal foot[2], StageLimbGoal hand[2], const Matrix *actorXf);
/* a transition between two postures, t 0 = a .. 1 = b */
void rig_posture_blend(const Character *c, const StagePostureState *a, const StagePostureState *b, float t,
                       Pose *p, StageLimbGoal foot[2], StageLimbGoal hand[2], const Matrix *actorXf);

/* Feet on the floor (emote_stage_feet.c): this frame's steps, after the body has moved and before
 * the clip is sampled; then the legs, on the pose the clip gave. */
void stage_feet_reset(StageActor *a);
void stage_feet_step(StageActor *a, float dt);
bool stage_feet_pose(StageActor *a, Pose *p, StageLimbGoal hold[2]);

/* The way round the furniture (emote_stage_path.c): the corners between actor ai and the goal, in
 * order, not counting the goal itself; 0 if they can go straight there (or can't get there at
 * all). `to` is the stage actor they're going to, or -1. */
int stage_find_way(const EmoteStage *s, int ai, int to, Vector3 goal, Vector3 *way, int max);
/* how far w is from a prop's footprint (0: over it) */
float stage_prop_dist(const EmoteStageProp *p, Vector3 w);

/* Faces: the absolute face an expression aims for (from the resting face), and mixing. */
void rig_face_target(int expr, const FaceParams *rest, FaceParams *out);
void rig_face_mix(FaceParams *f, const FaceParams *target, float w);
void rig_face_clamp(FaceParams *f);

/* A piece from the data files as a clip, played once or looping, built the first time it's asked
 * for (emote_stage.c). */
const AnimClip *emote_stage_piece_clip(int piece, bool loop);

#endif
