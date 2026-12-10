/* character.h - a rigged, animated character instance, made from CharacterParts (parts.h).
 *
 * Skinning is done on the CPU (linear blend skinning, up to 4 bones per vertex), then normals
 * are recomputed (auto-smoothed, or flat per face) and uploaded to a dynamic GPU mesh. At low-poly vertex
 * counts this is cheap and keeps everything simple; it can move to a GPU skinning shader later.
 */
#ifndef CHARACTER_CHARACTER_H
#define CHARACTER_CHARACTER_H

#include <stdbool.h>
#include <stdint.h>
#include "raylib.h"
#include "character/animation.h"
#include "character/face.h"
#include "character/jiggle.h"
#include "character/meshbuilder.h"
#include "character/parts.h"
#include "character/skeleton.h"

/* A game can carry its own data in every Character: build with BONNETEER_CHARACTER_USER_H set to
 * a header (CMake: -DBONNETEER_CHARACTER_USER_H=path/to/header.h) that defines
 * CHARACTER_USER_FIELDS, e.g.  #define CHARACTER_USER_FIELDS  MyCharacterInfo info;  */
#ifdef BONNETEER_CHARACTER_USER_H
#include BONNETEER_CHARACTER_USER_H
#endif

typedef struct Character {
    uint32_t seed;        /* varies the idle and the blinking */
    FaceLook look;
    Skeleton skel;

    int vertexCount;
    Vector3 *bindPos;
    Skin *skin;
    Mesh mesh;
    NormalSmoother smoother;
    bool flatShading;     /* true = one normal per face (faceted), false = auto-smoothed */

    Animator anim;
    Pose pose;
    Matrix world[MAX_BONES];
    Matrix skinMat[MAX_BONES];

    Vector3 position;
    float yaw;            /* radians about +Y */
    bool alive;

    /* The face (eyes, brows, mouth, blush) is a small mesh of its own, rebuilt when `face`
     * changes. faceRest is the character's resting face (CharacterParts.rest); character_animate
     * resets `face` to it every frame, so whatever animates the face sets it after that. */
    FaceRig faceRig;
    FaceParams faceRest, face, faceShown;
    bool faceBuilt;
    Mesh faceMesh;
    int faceCap;
    float blinkWait, blinkT;   /* seconds to the next blink; time into the current one (< 0 = none) */
    bool noBlink;
    bool noSkin;
    bool keepNormals;     /* skinning leaves the normals as they were (they're the costly part; far off nobody sees) */          /* posing only (a pose being worked out off screen): character_finish leaves the mesh alone */
    BodyMeasure measure;
    JiggleState jiggle;   /* bust and glutes lagging behind as it moves (character/jiggle.h) */
#ifdef CHARACTER_USER_FIELDS
    CHARACTER_USER_FIELDS
#endif
} Character;

/* The character keeps its own copies: the parts can be freed afterwards. */
void character_init_parts(Character *c, const CharacterParts *p, Vector3 position, float yaw);
void character_free(Character *c);
/* Advances animation by dt (0 = frozen). bindPose shows the raw rig rest pose.
 * character_update = character_animate + character_finish. Anything that layers its own motion
 * on top (the emote stage: IK, gaze, faces) calls the two halves itself and edits c->pose and
 * c->face in between. */
void character_update(Character *c, float dt, bool bindPose);
void character_animate(Character *c, float dt, bool bindPose);   /* animator -> pose, face = resting face */
void character_finish(Character *c, float dt);                    /* blinks, then skins the body and face */
/* Model-space bone matrices for the current pose (c->world is filled by character_finish; this
 * recomputes them for a pose that's being edited). */
void character_pose_world(const Character *c, const Pose *p, Matrix *world);
Matrix character_transform(const Character *c);
/* Draws with backface culling as it is: turn it off around the call (rlDisableBackfaceCulling).
 * Skirts, capes and the mirrored right eye are single-sided sheets and vanish from behind
 * otherwise; render_load_lit_shader() lights the back faces the right way round. */
void character_draw(const Character *c, Material material);
void character_draw_skeleton(const Character *c);

#endif
