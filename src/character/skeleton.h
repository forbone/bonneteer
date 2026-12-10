/* skeleton.h - humanoid bone hierarchy, poses and skinning matrices.
 *
 * Conventions
 *   - Y is up, characters face +Z. The character's left is +X.
 *   - In the bind pose every bone frame is axis-aligned with the world, so a bone is fully
 *     described by its joint position. Animation rotations are therefore authored in
 *     intuitive world-aligned axes (X = pitch forward/back, Y = twist, Z = roll sideways).
 *   - Bones are stored parent-before-child so a single forward pass computes world matrices.
 */
#ifndef CHARACTER_SKELETON_H
#define CHARACTER_SKELETON_H

#include "raylib.h"
#include "raymath.h"

#define MAX_BONES 32

typedef enum BoneId {
    BONE_ROOT = 0,
    BONE_PELVIS,
    BONE_SPINE,
    BONE_CHEST,
    BONE_NECK,
    BONE_HEAD,
    BONE_SHOULDER_L,   /* clavicle */
    BONE_UPPERARM_L,
    BONE_FOREARM_L,
    BONE_HAND_L,
    BONE_SHOULDER_R,
    BONE_UPPERARM_R,
    BONE_FOREARM_R,
    BONE_HAND_R,
    BONE_THIGH_L,
    BONE_SHIN_L,
    BONE_FOOT_L,
    BONE_THIGH_R,
    BONE_SHIN_R,
    BONE_FOOT_R,
    BONE_COUNT
} BoneId;

typedef struct Bone {
    const char *name;
    int parent;           /* -1 for the root */
    Vector3 bindPos;      /* joint position in model space, bind pose */
    Vector3 bindOffset;   /* bindPos relative to the parent's joint */
} Bone;

typedef struct Skeleton {
    int count;
    Bone bones[MAX_BONES];
} Skeleton;

/* Local transform of a bone *relative to its bind pose*. Identity == bind pose. */
typedef struct BoneXform {
    Vector3 t;
    Quaternion r;
} BoneXform;

typedef struct Pose {
    BoneXform local[MAX_BONES];
} Pose;

void skeleton_init_humanoid(Skeleton *s);
void skeleton_set_joint(Skeleton *s, int bone, Vector3 modelPos);
void skeleton_finalize(Skeleton *s);

/* Computes model-space bone matrices and (optionally) skinning matrices
 * (skin = inverse(bind) * world), both arrays sized s->count. */
void skeleton_compute(const Skeleton *s, const Pose *p, Matrix *world, Matrix *skin);

void pose_identity(Pose *p);
void pose_blend(const Pose *a, const Pose *b, float w, Pose *out);

#endif
