/* props.h - furniture and small things lying around: crates, barrels, benches, stools, tables,
 * chests, mugs, bottles and skulls, and the things that give a room its use: shelves of books,
 * sacks, beds, weapon racks, braziers, statues, candles, books, rugs, rubble, cauldrons and coffins,
 * a town's shop counters, market stalls, fountain and anvil, and outdoors trees, fallen logs and
 * rocks.
 *
 * Every prop kind has a footprint, the height of its top, whether you can sit on it, lean on it,
 * pick it up and so on (PropInfo), and a low-poly mesh built around its base: the origin is in the
 * middle of the bottom, +Z is its front and +Y is up. A game scatters them through its rooms
 * and the viewer sets a few out; characters use them when an LLM says "sits on the crate" or
 * "picks up the mug".
 */
#ifndef WORLD_PROPS_H
#define WORLD_PROPS_H

#include <stdbool.h>
#include "raylib.h"

typedef enum PropKind {
    PROP_CRATE,
    PROP_BOX,       /* a small crate, light enough to carry */
    PROP_BARREL,
    PROP_BENCH,
    PROP_STOOL,
    PROP_TABLE,
    PROP_CHEST,     /* the treasure chest (closed) */
    PROP_PILLAR,
    PROP_MUG,
    PROP_BOTTLE,
    PROP_SKULL,
    PROP_SHELF,     /* a tall bookcase against a wall */
    PROP_SACK,
    PROP_BED,       /* a cot, its head against a wall (its length runs along Z) */
    PROP_RACK,      /* a weapon rack against a wall */
    PROP_BRAZIER,   /* a fire bowl on legs: it glows and lights the room */
    PROP_STATUE,
    PROP_CANDLE,
    PROP_BOOK,
    PROP_RUG,       /* flat on the floor: drawn under everything, doesn't block */
    PROP_RUBBLE,    /* a few fallen stones: you step over them */
    PROP_CAULDRON,
    PROP_COFFIN,
    PROP_COUNTER,   /* a shop or tavern counter: whoever serves stands behind it (-Z) */
    PROP_STALL,     /* a market stall with an awning: the trader stands behind it (-Z) */
    PROP_FOUNTAIN,  /* a town square's fountain, a round stone basin */
    PROP_ANVIL,
    PROP_TREE,      /* a broad leafy tree: its footprint is the trunk (you lean against it) */
    PROP_LOG,       /* a fallen log, lying along X: a seat outdoors */
    PROP_ROCK,      /* a boulder, low enough to sit on */
    PROP_KIND_COUNT
} PropKind;

enum {
    PROPF_SEAT    = 1 << 0,   /* you can sit on it (at `seat` height) */
    PROPF_SURFACE = 1 << 1,   /* a top you can put a hand or a thing on, or lean on */
    PROPF_LEAN    = 1 << 2,   /* tall enough to lean your back against */
    PROPF_HOLD    = 1 << 3,   /* small: picked up in one hand */
    PROPF_CARRY   = 1 << 4,   /* carried in both hands */
    PROPF_LIE     = 1 << 5,   /* long enough to lie on */
    PROPF_SOLID   = 1 << 6,   /* blocks walking */
    PROPF_ROUND   = 1 << 7,   /* a round footprint (half.x is the radius): barrels, stools */
    PROPF_LID     = 1 << 8,   /* has a lid that opens (chests): drawn as base + lid */
};

typedef struct PropInfo {
    const char *name;         /* "crate" */
    const char *aliases;      /* other words for it, comma separated: "box,wooden crate" */
    Vector3 half;             /* half extents: x across, y half height, z front to back */
    float top;                /* height of its top surface */
    float seat;               /* height you sit at (0 = not a seat) */
    unsigned flags;
} PropInfo;

const PropInfo *prop_info(PropKind k);
/* Builds the mesh for a kind (UnloadMesh it when done). */
Mesh prop_build_mesh(PropKind k);

/* The treasure chest in two parts, for a lid that opens: the base (footprint x [-0.4, 0.4],
 * z [-0.25, 0.25], 0.38 high) and the lid, hinged at the origin and reaching toward +Z (draw it
 * at (0, 0.38, -0.25) in the chest's space). */
Mesh prop_build_chest_base(void);
Mesh prop_build_chest_lid(void);

/* Every kind's mesh, built once. */
typedef struct PropMeshes { Mesh m[PROP_KIND_COUNT]; Mesh chestBase, chestLid; bool loaded; } PropMeshes;
/* where a chest's lid hangs from (prop space) and how far it swings open (radians) */
#define PROP_LID_HINGE_Y 0.38f
#define PROP_LID_HINGE_Z (-0.25f)
#define PROP_LID_SWING   1.9f
void prop_meshes_load(PropMeshes *pm);
void prop_meshes_unload(PropMeshes *pm);

/* Distance from (x, z) to a prop's footprint (0 inside), with the prop at pos turned by yaw. */
float prop_footprint_distance(PropKind k, Vector3 pos, float yaw, float x, float z, float pad);

#endif
