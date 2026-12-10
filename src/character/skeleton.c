#include "character/skeleton.h"

#include <string.h>

static const struct {
    const char *name;
    int parent;
} HUMANOID[BONE_COUNT] = {
    [BONE_ROOT]       = { "root",       -1 },
    [BONE_PELVIS]     = { "pelvis",     BONE_ROOT },
    [BONE_SPINE]      = { "spine",      BONE_PELVIS },
    [BONE_CHEST]      = { "chest",      BONE_SPINE },
    [BONE_NECK]       = { "neck",       BONE_CHEST },
    [BONE_HEAD]       = { "head",       BONE_NECK },
    [BONE_SHOULDER_L] = { "shoulder.L", BONE_CHEST },
    [BONE_UPPERARM_L] = { "upperarm.L", BONE_SHOULDER_L },
    [BONE_FOREARM_L]  = { "forearm.L",  BONE_UPPERARM_L },
    [BONE_HAND_L]     = { "hand.L",     BONE_FOREARM_L },
    [BONE_SHOULDER_R] = { "shoulder.R", BONE_CHEST },
    [BONE_UPPERARM_R] = { "upperarm.R", BONE_SHOULDER_R },
    [BONE_FOREARM_R]  = { "forearm.R",  BONE_UPPERARM_R },
    [BONE_HAND_R]     = { "hand.R",     BONE_FOREARM_R },
    [BONE_THIGH_L]    = { "thigh.L",    BONE_PELVIS },
    [BONE_SHIN_L]     = { "shin.L",     BONE_THIGH_L },
    [BONE_FOOT_L]     = { "foot.L",     BONE_SHIN_L },
    [BONE_THIGH_R]    = { "thigh.R",    BONE_PELVIS },
    [BONE_SHIN_R]     = { "shin.R",     BONE_THIGH_R },
    [BONE_FOOT_R]     = { "foot.R",     BONE_SHIN_R },
};

void skeleton_init_humanoid(Skeleton *s)
{
    memset(s, 0, sizeof *s);
    s->count = BONE_COUNT;
    for (int i = 0; i < BONE_COUNT; i++) {
        s->bones[i].name = HUMANOID[i].name;
        s->bones[i].parent = HUMANOID[i].parent;
    }
}

void skeleton_set_joint(Skeleton *s, int bone, Vector3 p)
{
    s->bones[bone].bindPos = p;
}

void skeleton_finalize(Skeleton *s)
{
    for (int i = 0; i < s->count; i++) {
        Bone *b = &s->bones[i];
        b->bindOffset = (b->parent < 0) ? b->bindPos
                                        : Vector3Subtract(b->bindPos, s->bones[b->parent].bindPos);
    }
}

void skeleton_compute(const Skeleton *s, const Pose *p, Matrix *world, Matrix *skin)
{
    for (int i = 0; i < s->count; i++) {
        const Bone *b = &s->bones[i];
        const BoneXform *x = &p->local[i];
        /* rotate about the joint, then move to the joint (in the parent's space) */
        Matrix local = MatrixMultiply(QuaternionToMatrix(x->r),
                                      MatrixTranslate(b->bindOffset.x + x->t.x,
                                                      b->bindOffset.y + x->t.y,
                                                      b->bindOffset.z + x->t.z));
        world[i] = (b->parent < 0) ? local : MatrixMultiply(local, world[b->parent]);
        if (skin) {
            skin[i] = MatrixMultiply(MatrixTranslate(-b->bindPos.x, -b->bindPos.y, -b->bindPos.z), world[i]);
        }
    }
}

void pose_identity(Pose *p)
{
    for (int i = 0; i < MAX_BONES; i++) {
        p->local[i].t = (Vector3){ 0.0f, 0.0f, 0.0f };
        p->local[i].r = QuaternionIdentity();
    }
}

void pose_blend(const Pose *a, const Pose *b, float w, Pose *out)
{
    for (int i = 0; i < MAX_BONES; i++) {
        Vector3 t = Vector3Lerp(a->local[i].t, b->local[i].t, w);
        Quaternion r = QuaternionSlerp(a->local[i].r, b->local[i].r, w);
        out->local[i].t = t;
        out->local[i].r = r;
    }
}
