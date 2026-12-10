/* parts.h - everything a Character is made from, and a file format for it.
 *
 * A character generator (a game's own) fills a CharacterParts: the skeleton, the skinned body
 * mesh (body, clothes and hair), how the face looks and where it sits, the resting face, a few
 * body measurements the stage needs (where a hand goes on a hip, how high a lap is) and how much
 * of the body jiggles. character_init_parts (character.h) makes a live character from it.
 *
 * character_parts_save / _load keep one in a file, so a program can show characters without the
 * generator that made them: the viewer's three people are the .chr files in data/characters.
 */
#ifndef CHARACTER_PARTS_H
#define CHARACTER_PARTS_H

#include <stdbool.h>
#include <stdint.h>
#include "raylib.h"
#include "character/face.h"
#include "character/meshbuilder.h"
#include "character/skeleton.h"

/* A few body measurements (metres, bind pose, model space) for things that need to touch or fit
 * the body: hands on hips, a hand on someone's shoulder, sitting on a crate... */
typedef struct BodyMeasure {
    float s;                                  /* height scale (1 = 1.75 m) */
    Vector3 headCenter;
    float headHalfW, headHalfH, headHalfD;
    float shoulderHalf, chestHalf, chestDepth, backDepth, waistHalf, waistDepth, hipHalf, hipDepth, buttDepth;
    float upperLen, foreLen, handLen, thighLen, shinLen, ankleY;
    float armR, foreR, thighR, calfR, neckR;
    float chestY, waistY, hipY, shoulderY, bustY;
} BodyMeasure;

typedef struct CharacterParts {
    uint32_t seed;               /* varies the idle and the blinking from one character to the next */
    Skeleton skel;
    MeshBuilder body;            /* bind pose; tags are optional */
    FaceLook look;
    FaceRig rig;
    FaceParams rest;             /* the resting face */
    BodyMeasure measure;
    /* jiggle (character/jiggle.h): per vertex of `body`, how much it belongs to the bust and the
     * glutes (0..1) and which side (1 = left); the four masses' bind-pose centres (bust left,
     * right, glute left, right); how far each part swings. NULL weights: nothing jiggles. */
    float *bust, *glute, *side;
    Vector3 anchor[4];
    float amp[2];
} CharacterParts;

void character_parts_free(CharacterParts *p);
bool character_parts_save(const CharacterParts *p, const char *path);
/* false if the file is missing or not a character file of this version */
bool character_parts_load(CharacterParts *p, const char *path);
/* data/characters/<name>.chr, found like the rest of data/ (core/mods.h) */
bool character_parts_load_named(CharacterParts *p, const char *name);

#endif
