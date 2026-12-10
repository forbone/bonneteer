/* jiggle.h - soft parts that lag behind and bounce as a character moves.
 *
 * Each character has four masses: the left and right of the bust and of the glutes. Each one is a
 * point on a damped spring pulled toward where its bone carries it (the chest, the pelvis); when
 * the body speeds up, stops, bobs on a step or turns, the point trails behind, overshoots and
 * settles. Skinning (character.c) moves every vertex by its mass's lag, scaled by how much the
 * vertex belongs to it (CharacterParts in parts.h: full in the middle of the shape, fading to
 * nothing at its edges), so the shape moves as a whole and blends into the body around it.
 *
 * How strong, stiff and damped it is comes from data/jiggle.cfg (found like the rest of data/,
 * read again with F5); strength 0 turns a part off. Bigger shapes swing further.
 */
#ifndef CHARACTER_JIGGLE_H
#define CHARACTER_JIGGLE_H

#include <stdbool.h>
#include "raylib.h"
#include "character/parts.h"
#include "character/meshbuilder.h"

enum { JIGGLE_BUST, JIGGLE_GLUTES, JIGGLE_PARTS };

typedef struct JiggleConfig {
    float strength[JIGGLE_PARTS];    /* 0 = off, 1 = normal */
    float stiffness[JIGGLE_PARTS];   /* spring stiffness per unit mass (1/s^2): higher = quicker, tighter */
    float damping[JIGGLE_PARTS];     /* 1/s: higher = settles sooner, fewer bounces */
    float maxOffset;                 /* metres: how far a part may lag at most (at strength 1) */
    float gravity;                   /* 0..1: how much a part sags and swings with gravity when the body tips */
} JiggleConfig;

/* Reads data/jiggle.cfg (the defaults when it's missing). Called on first use and by F5. */
void jiggle_config_reload(void);
const JiggleConfig *jiggle_config(void);

typedef struct JiggleState {
    int count;
    float *bust, *glute, *side;      /* per vertex */
    Vector3 anchor[4];               /* the masses' bind-pose centres (model space) */
    float amp[JIGGLE_PARTS];         /* bigger shapes swing further */
    bool live;                       /* the springs have a position (false: start at rest) */
    Vector3 pos[4], vel[4], at[4];   /* world space: the mass, its velocity, where its bone has it */
    Vector3 lag[4];                  /* model space: what skinning adds (scaled by the weights) */
    bool any;                        /* something to move this frame */
} JiggleState;

/* Copies the weights, anchors and amplitudes out of the parts (no weights: nothing jiggles). */
void jiggle_init(JiggleState *j, const CharacterParts *p);
void jiggle_free(JiggleState *j);
/* Moves the springs on by dt. skinMat: this frame's skinning matrices; model: the character's
 * model-to-world transform, yaw its rotation. */
void jiggle_step(JiggleState *j, const Matrix *skinMat, Matrix model, float yaw, float dt);
/* What to add to vertex i after skinning (model space). */
static inline Vector3 jiggle_offset(const JiggleState *j, int i)
{
    float b = j->bust[i], g = j->glute[i], s = j->side[i];
    Vector3 o = { 0.0f, 0.0f, 0.0f };
    if (b > 0.0f) {
        o.x += b * (s * j->lag[0].x + (1.0f - s) * j->lag[1].x);
        o.y += b * (s * j->lag[0].y + (1.0f - s) * j->lag[1].y);
        o.z += b * (s * j->lag[0].z + (1.0f - s) * j->lag[1].z);
    }
    if (g > 0.0f) {
        o.x += g * (s * j->lag[2].x + (1.0f - s) * j->lag[3].x);
        o.y += g * (s * j->lag[2].y + (1.0f - s) * j->lag[3].y);
        o.z += g * (s * j->lag[2].z + (1.0f - s) * j->lag[3].z);
    }
    return o;
}

#endif
