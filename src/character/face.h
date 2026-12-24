/* face.h - the animated face: eyes, brows, mouth and blush.
 *
 * They're not part of the body mesh but a small mesh of their own, rebuilt from FaceParams
 * whenever the face changes (blinks, smiles, frowns, talking). A character's FaceRig (the head's
 * shape) and FaceLook (colours and proportions) stay the same; FaceParams is what animates.
 */
#ifndef CHARACTER_FACE_H
#define CHARACTER_FACE_H

#include <stdbool.h>
#include "raylib.h"
#include "character/meshbuilder.h"

/* What the face shows. Per-eye values: 0 = left, 1 = right. */
typedef struct FaceParams {
    float lidTop[2], lidBot[2];   /* how open each eye is: 0 = closed .. ~0.75 resting .. 1 = wide */
    float brow[2];                /* brow lift (face units, ~0.07 = raised high; negative lowers) */
    float browAngle;              /* radians: + tips the inner ends down (angry), - up (sad, worried) */
    float pupil;                  /* pupil size, 1 = normal */
    float lookX, lookY;           /* where the eyes look, -1..1 (+X = the character's left, +Y = up) */
    float mouthCurve;             /* bend of the mouth line: ~0.08 resting, 0.34 smile, < 0 frown */
    float mouthOpen;              /* 0 = closed .. 1 = wide open */
    float mouthWidth;             /* 1 = resting width */
    float mouthSkew;              /* -1..1 lifts one corner (a smirk) */
    float blush;                  /* 0..1 */
    float happyEyes;              /* 0..1: closed eyes arch up (laughing) instead of sagging */
    /* From here on it's never part of a resting face, so character files don't have it (parts.c):
     * new fields go below. */
    float bite;                   /* 0..1: the upper teeth on the lower lip */
    float tongue, tongueX;        /* 0..1: how far out the tongue is; -1..1 to a corner of the mouth */
} FaceParams;

/* The head's shape (bind pose, model space), for placing the features on it. */
typedef struct FaceRig { float c[3]; float hw, hh, hd, jaw, chin, chinTaper; } FaceRig;

/* How a face looks: its colours and proportions. */
typedef struct FaceLook {
    Color skin, brows, eyes, lips;
    float eyeSize;
    float eyeTilt;                /* radians, positive = outer corners up */
    float browTilt;
    float femininity;             /* 0 = masculine .. 1 = feminine (lashes, lips) */
    bool lashes;
} FaceLook;

/* Eyes, brows, mouth and blush, skinned to the head, in the body mesh's bind space. */
void face_build(const FaceLook *look, const FaceRig *rig, const FaceParams *f, MeshBuilder *mb);
void face_blend(const FaceParams *a, const FaceParams *b, float t, FaceParams *out);

#endif
