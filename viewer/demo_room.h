/* demo_room.h - the viewer's room (the web demo's stage): its walls, its furniture and where
 * everyone starts. viewer.c draws it; tests/stage_test.c plays scenes in it ("# In the room: the
 * demo room"), so what the demo's examples do can be checked without a browser.
 *
 * A back wall (with a door) and a wall on the left; the other two sides are open to the camera.
 */
#ifndef BONNETEER_DEMO_ROOM_H
#define BONNETEER_DEMO_ROOM_H

#include <stdbool.h>

#include "raylib.h"
#include "raymath.h"
#include "world/props.h"

#define WALL_BACK  (-2.5f)
#define WALL_LEFT  (-3.6f)
#define ROOM_RIGHT 4.1f
#define ROOM_FRONT 4.1f
#define DOOR_X0    1.2f
#define DOOR_X1    2.2f

#define DEMO_MAX_PEOPLE 6

/* y: what it stands on (the mug and the bottle are on the table) */
typedef struct DemoProp { PropKind kind; float x, y, z, yawDeg; } DemoProp;

static const DemoProp DEMO_PROPS[] = {
    { PROP_CRATE, -2.2f, 0.0f, -1.4f, 17.0f },
    { PROP_BOX, -1.7f, 0.0f, 1.25f, -23.0f },
    { PROP_BARREL, -3.0f, 0.0f, 0.55f, 0.0f },
    { PROP_BENCH, -0.6f, 0.0f, -2.0f, 0.0f },
    { PROP_STOOL, 2.7f, 0.0f, 2.3f, 0.0f },
    { PROP_TABLE, 2.1f, 0.0f, -1.45f, 0.0f },
    { PROP_MUG, 1.85f, 0.78f, -1.3f, 0.0f },
    { PROP_BOTTLE, 2.32f, 0.78f, -1.55f, 0.0f },
    { PROP_CHEST, 3.35f, 0.0f, 0.15f, -90.0f },
    { PROP_PILLAR, -3.05f, 0.0f, -1.0f, 0.0f },
    { PROP_SKULL, -0.35f, 0.0f, 1.75f, 30.0f },
};
#define DEMO_PROP_COUNT ((int)(sizeof DEMO_PROPS / sizeof DEMO_PROPS[0]))

/* where people stand at the start: the player by the stool, facing the room; the others in a loose
 * group in front of them */
static const Vector3 DEMO_PLAYER_SPOT = { 1.9f, 0, 1.9f };
static const Vector3 DEMO_SPOTS[DEMO_MAX_PEOPLE] = {
    { 0.45f, 0, -0.2f }, { -0.85f, 0, 0.1f }, { -0.3f, 0, 0.95f }, { 1.2f, 0, 0.55f }, { -1.5f, 0, -0.6f }, { 0.9f, 0, -0.9f },
};

/* the n-th person's starting place and the way they face (player: whether they're the player;
 * anyPlayer: whether there is one, for the others to face) */
static inline void demo_start(int n, bool player, bool anyPlayer, Vector3 *pos, float *yaw)
{
    *pos = player ? DEMO_PLAYER_SPOT : DEMO_SPOTS[n % DEMO_MAX_PEOPLE];
    Vector3 look = player ? (Vector3){ -0.1f, 0, -0.2f } : anyPlayer ? DEMO_PLAYER_SPOT : (Vector3){ 0.3f, 0, 0.3f };
    *yaw = atan2f(look.x - pos->x, look.z - pos->z);
}

/* the stage's world callbacks (EmoteStageWorld) */
static inline bool demo_room_wall(void *user, Vector3 p, float maxDist, Vector3 *pt, Vector3 *n, bool *door)
{
    (void)user;
    float db = p.z - WALL_BACK, dl = p.x - WALL_LEFT;
    if (db <= dl) {
        if (db > maxDist) return false;
        *pt = (Vector3){ Clamp(p.x, WALL_LEFT + 0.3f, ROOM_RIGHT), p.y, WALL_BACK };
        *n = (Vector3){ 0, 0, 1 };
        if (door) *door = pt->x > DOOR_X0 && pt->x < DOOR_X1;
    } else {
        if (dl > maxDist) return false;
        *pt = (Vector3){ WALL_LEFT, p.y, Clamp(p.z, WALL_BACK + 0.3f, ROOM_FRONT) };
        *n = (Vector3){ 1, 0, 0 };
        if (door) *door = false;
    }
    return true;
}

static inline bool demo_room_blocked(void *user, Vector3 p, float r)
{
    (void)user;
    return p.z - r < WALL_BACK || p.x - r < WALL_LEFT || p.x + r > ROOM_RIGHT || p.z + r > ROOM_FRONT;
}

static inline bool demo_room_door(void *user, Vector3 from, Vector3 *pt, Vector3 *n)
{
    (void)user;
    *pt = (Vector3){ (DOOR_X0 + DOOR_X1) * 0.5f, from.y, WALL_BACK };
    *n = (Vector3){ 0, 0, 1 };
    return true;
}

#endif
