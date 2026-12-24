/* demo_room.h - the viewer's places (the web demo's stage): the stone room, a bedroom and outside
 * by a lake; their walls, their furniture and where everyone starts. viewer.c draws them;
 * tests/stage_test.c plays logs in them ("# In the room: the demo room", "# Scene: bedroom"), so
 * what the demo and the SillyTavern plug-in do can be checked without a browser.
 *
 * The room and the bedroom: a back wall (with a door) and a wall on the left; the other two sides
 * are open to the camera. Outside: a meadow with a lake at the back, and no walls.
 */
#ifndef BONNETEER_DEMO_ROOM_H
#define BONNETEER_DEMO_ROOM_H

#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "raylib.h"
#include "raymath.h"
#include "emote/emote_stage.h"
#include "world/props.h"

#define WALL_BACK  (-2.5f)
#define WALL_LEFT  (-3.6f)
#define ROOM_RIGHT 4.1f
#define ROOM_FRONT 4.1f
#define DOOR_X0    1.2f
#define DOOR_X1    2.2f
#define WIN_Z0     (-1.05f)   /* the bedroom's window, in the left wall */
#define WIN_Z1     (-0.05f)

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

static inline bool demo_bedroom_window(void *user, Vector3 from, Vector3 *pt, Vector3 *n)
{
    (void)user;
    *pt = (Vector3){ WALL_LEFT, from.y, (WIN_Z0 + WIN_Z1) * 0.5f };
    *n = (Vector3){ 1, 0, 0 };
    return true;
}

/* ------------------------------------------------------------------ the other places */

/* a bedroom: the bed's head against the back wall, a chest at its foot, a wardrobe on the left
 * wall, a little table by the window with a candle on it */
static const DemoProp DEMO_BEDROOM_PROPS[] = {
    { PROP_BED, -1.6f, 0.0f, -1.52f, 0.0f },
    { PROP_CHEST, -1.6f, 0.0f, 0.02f, 0.0f },
    { PROP_RUG, 0.35f, 0.0f, -0.45f, 0.0f },
    { PROP_SHELF, -3.4f, 0.0f, 1.9f, 90.0f },
    { PROP_TABLE, 3.1f, 0.0f, -1.0f, -90.0f },
    { PROP_STOOL, 2.45f, 0.0f, -0.95f, 0.0f },
    { PROP_CANDLE, 3.2f, 0.78f, -1.3f, 0.0f },
    { PROP_BOOK, 3.05f, 0.78f, -0.7f, 20.0f },
    { PROP_BOTTLE, 3.3f, 0.78f, -0.85f, 0.0f },
    { PROP_MUG, 3.0f, 0.78f, -1.05f, 0.0f },
    { PROP_SACK, -3.1f, 0.0f, 3.2f, 0.0f },
};
static const Vector3 DEMO_BEDROOM_SPOTS[DEMO_MAX_PEOPLE] = {
    { 0.45f, 0, -0.2f }, { -0.7f, 0, 0.55f }, { -0.2f, 0, 1.1f }, { 1.2f, 0, 0.55f }, { -0.55f, 0, -1.1f }, { 0.9f, 0, -1.0f },
};

/* outside: a meadow by a lake (the lake and the trees round it are scenery, drawn by viewer.c) */
static const DemoProp DEMO_OUTSIDE_PROPS[] = {
    { PROP_TREE, -2.3f, 0.0f, -1.8f, 0.0f },
    { PROP_LOG, -0.55f, 0.0f, -2.75f, 8.0f },
    { PROP_ROCK, -3.1f, 0.0f, 0.9f, 25.0f },
    { PROP_ROCK, 3.7f, 0.0f, 1.3f, -40.0f },
    { PROP_MUG, -0.9f, 0.4f, -2.7f, 0.0f },
    { PROP_BOTTLE, -0.05f, 0.0f, -2.3f, 0.0f },
};
static const Vector3 DEMO_OUTSIDE_SPOTS[DEMO_MAX_PEOPLE] = {
    { 0.3f, 0, 0.0f }, { -0.9f, 0, 0.3f }, { -0.3f, 0, 1.1f }, { 1.2f, 0, 0.7f }, { -1.4f, 0, -0.6f }, { 0.4f, 0, -0.9f },
};

/* the lake, outside: round-ish about LAKE_X, LAKE_Z, its shore lake_radius() from the middle */
#define LAKE_X 2.5f
#define LAKE_Z (-2.75f)
/* where people can walk outside */
#define FIELD_X0 (-5.5f)
#define FIELD_X1 5.5f
#define FIELD_Z0 (-5.0f)
#define FIELD_Z1 4.5f

static inline float lake_radius(float angle)
{
    return 1.9f + 0.25f * sinf(2.0f * angle + 0.7f) + 0.15f * sinf(3.0f * angle + 1.9f);
}

/* how far inside the lake's shore (x, z) is (negative: out on the grass) */
static inline float lake_depth(float x, float z)
{
    float dx = x - LAKE_X, dz = z - LAKE_Z;
    return lake_radius(atan2f(dz, dx)) - sqrtf(dx * dx + dz * dz);
}

/* outside: the edge of the meadow and the lake (EmoteStageWorld.blocked) */
static inline bool demo_field_blocked(void *user, Vector3 p, float r)
{
    (void)user;
    return p.z - r < FIELD_Z0 || p.x - r < FIELD_X0 || p.x + r > FIELD_X1 || p.z + r > FIELD_Z1 || lake_depth(p.x, p.z) > -r - 0.1f;
}

/* ------------------------------------------------------------------ the places, by name */

typedef enum DemoSceneId { DEMO_SCENE_ROOM, DEMO_SCENE_BEDROOM, DEMO_SCENE_OUTSIDE, DEMO_SCENE_COUNT } DemoSceneId;

typedef struct DemoScene {
    const char *name;           /* as viewer_scene(), --scene and "# Scene:" call it */
    const DemoProp *props;
    int propCount;
    bool walls;                 /* the back wall (with the door) and the left one; else open ground */
    const Vector3 *spots;       /* where the others start (DEMO_MAX_PEOPLE); the player at DEMO_PLAYER_SPOT */
} DemoScene;

static const DemoScene DEMO_SCENES[DEMO_SCENE_COUNT] = {
    [DEMO_SCENE_ROOM] = { "room", DEMO_PROPS, DEMO_PROP_COUNT, true, DEMO_SPOTS },
    [DEMO_SCENE_BEDROOM] = { "bedroom", DEMO_BEDROOM_PROPS, (int)(sizeof DEMO_BEDROOM_PROPS / sizeof DEMO_BEDROOM_PROPS[0]),
                             true, DEMO_BEDROOM_SPOTS },
    [DEMO_SCENE_OUTSIDE] = { "outside", DEMO_OUTSIDE_PROPS, (int)(sizeof DEMO_OUTSIDE_PROPS / sizeof DEMO_OUTSIDE_PROPS[0]),
                             false, DEMO_OUTSIDE_SPOTS },
};

/* a place by its name, -1 for one it doesn't know */
static inline int demo_scene_id(const char *name)
{
    for (int k = 0; name && k < DEMO_SCENE_COUNT; k++)
        if (!strcmp(name, DEMO_SCENES[k].name)) return k;
    return -1;
}

/* the n-th person's starting place in a scene and the way they face (as demo_start) */
static inline void demo_scene_start(const DemoScene *sc, int n, bool player, bool anyPlayer, Vector3 *pos, float *yaw)
{
    *pos = player ? DEMO_PLAYER_SPOT : sc->spots[n % DEMO_MAX_PEOPLE];
    Vector3 look = player ? (Vector3){ -0.1f, 0, -0.2f } : anyPlayer ? DEMO_PLAYER_SPOT : (Vector3){ 0.3f, 0, 0.3f };
    *yaw = atan2f(look.x - pos->x, look.z - pos->z);
}

/* the stage's world for a scene: the walls and the door, or the meadow's edge */
static inline EmoteStageWorld demo_scene_world(const DemoScene *sc)
{
    return sc->walls ? (EmoteStageWorld){ NULL, demo_room_wall, demo_room_blocked, demo_room_door,
                                          sc == &DEMO_SCENES[DEMO_SCENE_BEDROOM] ? demo_bedroom_window : NULL }
                     : (EmoteStageWorld){ NULL, NULL, demo_field_blocked, NULL, NULL };
}

#endif
