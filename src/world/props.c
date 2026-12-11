#include "world/props.h"

#include <math.h>
#include <string.h>
#include "character/meshbuilder.h"
#include "core/rng.h"
#include "raymath.h"

static const PropInfo INFO[PROP_KIND_COUNT] = {
    [PROP_CRATE]  = { "crate",  "crates,wooden crate,supply crate,box,boxes,case",          { 0.30f, 0.30f, 0.30f }, 0.60f, 0.60f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_SOLID },
    [PROP_BOX]    = { "box",    "small box,small crate,boxes,package,parcel",               { 0.21f, 0.18f, 0.21f }, 0.36f, 0.36f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_CARRY | PROPF_SOLID },
    [PROP_BARREL] = { "barrel", "barrels,cask,keg,water barrel",                            { 0.28f, 0.38f, 0.28f }, 0.76f, 0.76f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_SOLID | PROPF_ROUND },
    [PROP_BENCH]  = { "bench",  "benches,pew,seat",                                         { 0.65f, 0.23f, 0.20f }, 0.46f, 0.46f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_LIE | PROPF_SOLID },
    [PROP_STOOL]  = { "stool",  "stools,chair,seat",                                        { 0.17f, 0.24f, 0.17f }, 0.48f, 0.48f,
                      PROPF_SEAT | PROPF_SOLID | PROPF_ROUND },
    [PROP_TABLE]  = { "table",  "tables,desk,tabletop",                             { 0.55f, 0.39f, 0.36f }, 0.78f, 0.78f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_LIE | PROPF_SOLID },
    [PROP_CHEST]  = { "chest",  "treasure chest,treasure,coffer,trunk,strongbox,lid",       { 0.40f, 0.28f, 0.25f }, 0.55f, 0.55f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_SOLID | PROPF_LID },
    [PROP_PILLAR] = { "pillar", "column,post,pillars",                                      { 0.24f, 1.20f, 0.24f }, 2.40f, 0.0f,
                      PROPF_LEAN | PROPF_SOLID },
    [PROP_MUG]    = { "mug",    "tankard,cup,goblet,ale,beer,flagon,drink,mead,glass",                 { 0.05f, 0.06f, 0.05f }, 0.12f, 0.0f,
                      PROPF_HOLD | PROPF_ROUND },
    [PROP_BOTTLE] = { "bottle", "flask,wine,vial,potion,wine bottle",                       { 0.045f, 0.14f, 0.045f }, 0.28f, 0.0f,
                      PROPF_HOLD | PROPF_ROUND },
    [PROP_SKULL]  = { "skull",  "skulls,bone,bones",                                        { 0.08f, 0.08f, 0.10f }, 0.16f, 0.0f,
                      PROPF_HOLD },
    [PROP_SHELF]  = { "shelf",  "shelves,bookshelf,bookshelves,bookcase,shelving,cupboard", { 0.55f, 0.90f, 0.18f }, 1.80f, 0.0f,
                      PROPF_LEAN | PROPF_SOLID },
    [PROP_SACK]   = { "sack",   "sacks,grain sack,flour sack,sack of grain",                { 0.22f, 0.20f, 0.22f }, 0.40f, 0.38f,
                      PROPF_SEAT | PROPF_CARRY | PROPF_SOLID | PROPF_ROUND },
    [PROP_BED]    = { "bed",    "beds,cot,cots,bunk,bedroll,mattress,pallet",               { 0.45f, 0.22f, 0.95f }, 0.44f, 0.42f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_LIE | PROPF_SOLID },
    [PROP_RACK]   = { "weapon rack", "rack,racks,weapon racks,spear rack,spears,weapons",   { 0.60f, 0.80f, 0.16f }, 1.60f, 0.0f,
                      PROPF_LEAN | PROPF_SOLID },
    [PROP_BRAZIER] = { "brazier", "braziers,fire bowl,coals,embers",                        { 0.26f, 0.45f, 0.26f }, 0.90f, 0.0f,
                      PROPF_SOLID | PROPF_ROUND },
    [PROP_STATUE] = { "statue", "statues,idol,sculpture,effigy",                            { 0.36f, 1.05f, 0.36f }, 2.10f, 0.0f,
                      PROPF_LEAN | PROPF_SOLID },
    [PROP_CANDLE] = { "candle", "candles,candlestick,taper",                                { 0.035f, 0.09f, 0.035f }, 0.18f, 0.0f,
                      PROPF_HOLD | PROPF_ROUND },
    [PROP_BOOK]   = { "book",   "books,tome,journal,ledger,spellbook",                      { 0.11f, 0.03f, 0.15f }, 0.06f, 0.0f,
                      PROPF_HOLD },
    [PROP_RUG]    = { "rug",    "rugs,carpet,mat",                                          { 0.80f, 0.01f, 0.55f }, 0.02f, 0.0f, 0 },
    [PROP_RUBBLE] = { "rubble", "debris,rocks,fallen stones",                               { 0.35f, 0.06f, 0.30f }, 0.12f, 0.0f, 0 },
    [PROP_CAULDRON] = { "cauldron", "cauldrons,pot,cookpot,kettle,stew",                    { 0.32f, 0.30f, 0.32f }, 0.60f, 0.0f,
                      PROPF_SOLID | PROPF_ROUND },
    [PROP_COFFIN] = { "coffin", "coffins,sarcophagus,casket",                               { 0.34f, 0.27f, 0.95f }, 0.54f, 0.54f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_LIE | PROPF_SOLID },
    [PROP_COUNTER] = { "counter", "counters,shop counter,bar counter,countertop",           { 0.95f, 0.52f, 0.30f }, 1.04f, 0.0f,
                      PROPF_SURFACE | PROPF_LEAN | PROPF_SOLID },
    [PROP_STALL]  = { "market stall", "stall,stalls,market stalls,booth",                   { 1.00f, 1.15f, 0.48f }, 0.86f, 0.0f,
                      PROPF_SURFACE | PROPF_LEAN | PROPF_SOLID },
    [PROP_FOUNTAIN] = { "fountain", "fountains,stone basin,basin",                          { 1.15f, 0.70f, 1.15f }, 0.55f, 0.55f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_SOLID | PROPF_ROUND },
    [PROP_ANVIL]  = { "anvil", "anvils",                                                    { 0.32f, 0.40f, 0.16f }, 0.78f, 0.0f,
                      PROPF_SURFACE | PROPF_SOLID },
    [PROP_TREE]   = { "tree",  "trees,oak,oak tree,big tree,tree trunk",           { 0.26f, 1.90f, 0.26f }, 3.80f, 0.0f,
                      PROPF_LEAN | PROPF_SOLID | PROPF_ROUND },
    [PROP_LOG]    = { "log",   "logs,fallen log,fallen tree,tree log",                      { 0.85f, 0.20f, 0.21f }, 0.40f, 0.40f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_LIE | PROPF_SOLID },
    [PROP_ROCK]   = { "rock",  "boulder,boulders,big rock,large rock,flat rock",             { 0.40f, 0.24f, 0.34f }, 0.48f, 0.46f,
                      PROPF_SEAT | PROPF_SURFACE | PROPF_SOLID },
};

const PropInfo *prop_info(PropKind k)
{
    return (k >= 0 && k < PROP_KIND_COUNT) ? &INFO[k] : &INFO[PROP_CRATE];
}

/* ------------------------------------------------------------------ mesh helpers */

static Color shade(Color c, float k)
{
    return (Color){ (unsigned char)fminf(c.r * k, 255.0f), (unsigned char)fminf(c.g * k, 255.0f), (unsigned char)fminf(c.b * k, 255.0f), 255 };
}

static void aabb(MeshBuilder *mb, Vector3 lo, Vector3 hi, Color c)
{
    Vector3 ctr = { (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f };
    Vector3 half = { (hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f };
    if (half.x <= 0.0f || half.y <= 0.0f || half.z <= 0.0f) return;
    mb_box(mb, ctr, half, (Vector3){ 1, 0, 0 }, (Vector3){ 0, 1, 0 }, (Vector3){ 0, 0, 1 }, c, skin_one(0));
}

/* A lathed shape: rings of radius r[i] at height y[i], closed at both ends. */
static void lathe(MeshBuilder *mb, const float *y, const float *r, const Color *cols, int rings, int segs, Vector3 at)
{
    Vector3 pts[16 * 24];
    Skin skins[16 * 24];
    Color cellCols[15 * 24];
    if (rings > 16) rings = 16;
    if (segs > 24) segs = 24;
    for (int i = 0; i < rings; i++) {
        for (int k = 0; k < segs; k++) {
            float a = 2.0f * PI * (float)k / (float)segs;
            pts[i * segs + k] = (Vector3){ at.x + cosf(a) * r[i], at.y + y[i], at.z + sinf(a) * r[i] };
            skins[i * segs + k] = skin_one(0);
            if (i < rings - 1) cellCols[i * segs + k] = cols[i];
        }
    }
    mb_grid(mb, pts, skins, segs, rings, true, cellCols, cols[0]);
    mb_cap(mb, &pts[0], skins, segs, cols[0]);
    mb_cap(mb, &pts[(rings - 1) * segs], skins, segs, cols[rings - 2]);
}

static const Color WOOD = { 132, 88, 52, 255 }, WOOD_DARK = { 96, 62, 36, 255 }, WOOD_LIGHT = { 160, 116, 70, 255 },
                   IRON = { 70, 70, 80, 255 };

static void build_crate(MeshBuilder *mb, float hx, float hy, float hz, Color wood)
{
    const float t = 0.035f;
    Color dark = shade(wood, 0.72f), light = shade(wood, 1.12f);
    aabb(mb, (Vector3){ -hx + t, 0.01f, -hz + t }, (Vector3){ hx - t, 2 * hy - 0.01f, hz - t }, dark);   /* core */
    /* planks on each side, with gaps */
    int planks = 3;
    float ph = (2 * hy) / planks;
    for (int p = 0; p < planks; p++) {
        float y0 = p * ph + 0.006f, y1 = (p + 1) * ph - 0.006f;
        Color c = (p & 1) ? wood : light;
        aabb(mb, (Vector3){ -hx + t, y0, hz - t }, (Vector3){ hx - t, y1, hz }, c);
        aabb(mb, (Vector3){ -hx + t, y0, -hz }, (Vector3){ hx - t, y1, -hz + t }, c);
        aabb(mb, (Vector3){ hx - t, y0, -hz + t }, (Vector3){ hx, y1, hz - t }, shade(c, 0.94f));
        aabb(mb, (Vector3){ -hx, y0, -hz + t }, (Vector3){ -hx + t, y1, hz - t }, shade(c, 0.94f));
    }
    /* top planks */
    for (int p = 0; p < 3; p++) {
        float z0 = -hz + t + p * (2 * (hz - t)) / 3 + 0.005f, z1 = -hz + t + (p + 1) * (2 * (hz - t)) / 3 - 0.005f;
        aabb(mb, (Vector3){ -hx + t, 2 * hy - 0.03f, z0 }, (Vector3){ hx - t, 2 * hy, z1 }, (p & 1) ? light : wood);
    }
    /* corner posts */
    for (int i = 0; i < 4; i++) {
        float sx = (i & 1) ? 1.0f : -1.0f, sz = (i & 2) ? 1.0f : -1.0f;
        aabb(mb, (Vector3){ sx > 0 ? hx - t - 0.01f : -hx - 0.004f, 0.0f, sz > 0 ? hz - t - 0.01f : -hz - 0.004f },
             (Vector3){ sx > 0 ? hx + 0.004f : -hx + t + 0.01f, 2 * hy + 0.004f, sz > 0 ? hz + 0.004f : -hz + t + 0.01f }, dark);
    }
}

static void build_barrel(MeshBuilder *mb)
{
    const float y[] = { 0.0f, 0.02f, 0.18f, 0.20f, 0.38f, 0.56f, 0.58f, 0.74f, 0.76f };
    const float r[] = { 0.22f, 0.235f, 0.27f, 0.272f, 0.285f, 0.272f, 0.27f, 0.235f, 0.22f };
    const Color c[] = { IRON, WOOD, IRON, WOOD, WOOD_LIGHT, IRON, WOOD, IRON };
    lathe(mb, y, r, c, 9, 14, (Vector3){ 0 });
    const float y2[] = { 0.74f, 0.765f };
    const float r2[] = { 0.205f, 0.205f };
    const Color c2[] = { WOOD_DARK };
    lathe(mb, y2, r2, c2, 2, 14, (Vector3){ 0 });
}

static void build_bench(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_BENCH];
    float hx = in->half.x, hz = in->half.z, top = in->top;
    aabb(mb, (Vector3){ -hx, top - 0.06f, -hz }, (Vector3){ hx, top, -0.004f }, WOOD_LIGHT);
    aabb(mb, (Vector3){ -hx, top - 0.06f, 0.004f }, (Vector3){ hx, top, hz }, WOOD);
    for (int s = -1; s <= 1; s += 2) {
        float x = s * (hx - 0.12f);
        aabb(mb, (Vector3){ x - 0.04f, 0.0f, -hz + 0.03f }, (Vector3){ x + 0.04f, top - 0.06f, hz - 0.03f }, WOOD_DARK);
    }
    aabb(mb, (Vector3){ -hx + 0.14f, 0.12f, -0.03f }, (Vector3){ hx - 0.14f, 0.18f, 0.03f }, WOOD_DARK);
}

static void build_stool(MeshBuilder *mb)
{
    const float y[] = { 0.42f, 0.48f };
    const float r[] = { 0.17f, 0.17f };
    const Color c[] = { WOOD_LIGHT };
    lathe(mb, y, r, c, 2, 10, (Vector3){ 0 });
    for (int i = 0; i < 3; i++) {
        float a = 2.0f * PI * i / 3.0f + 0.3f;
        Vector3 top = { cosf(a) * 0.09f, 0.42f, sinf(a) * 0.09f }, bot = { cosf(a) * 0.15f, 0.0f, sinf(a) * 0.15f };
        Vector3 mid = Vector3Lerp(top, bot, 0.5f);
        Vector3 ay = Vector3Normalize(Vector3Subtract(top, bot));
        Vector3 ax = Vector3Normalize(Vector3CrossProduct(ay, (Vector3){ 0, 0, 1 }));
        Vector3 az = Vector3CrossProduct(ax, ay);
        mb_box(mb, mid, (Vector3){ 0.022f, Vector3Distance(top, bot) * 0.5f, 0.022f }, ax, ay, az, WOOD_DARK, skin_one(0));
    }
}

static void build_table(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_TABLE];
    float hx = in->half.x, hz = in->half.z, top = in->top;
    for (int p = 0; p < 4; p++) {
        float z0 = -hz + p * (2 * hz) / 4 + 0.004f, z1 = -hz + (p + 1) * (2 * hz) / 4 - 0.004f;
        aabb(mb, (Vector3){ -hx, top - 0.05f, z0 }, (Vector3){ hx, top, z1 }, (p & 1) ? WOOD : WOOD_LIGHT);
    }
    for (int i = 0; i < 4; i++) {
        float x = (i & 1) ? hx - 0.09f : -hx + 0.09f, z = (i & 2) ? hz - 0.08f : -hz + 0.08f;
        aabb(mb, (Vector3){ x - 0.04f, 0.0f, z - 0.04f }, (Vector3){ x + 0.04f, top - 0.05f, z + 0.04f }, WOOD_DARK);
    }
    aabb(mb, (Vector3){ -hx + 0.1f, top - 0.14f, -hz + 0.06f }, (Vector3){ hx - 0.1f, top - 0.05f, -hz + 0.1f }, WOOD_DARK);
    aabb(mb, (Vector3){ -hx + 0.1f, top - 0.14f, hz - 0.1f }, (Vector3){ hx - 0.1f, top - 0.05f, hz - 0.06f }, WOOD_DARK);
}

static void build_pillar(MeshBuilder *mb)
{
    const Color stone = { 104, 100, 110, 255 }, stone2 = { 90, 86, 96, 255 };
    aabb(mb, (Vector3){ -0.3f, 0.0f, -0.3f }, (Vector3){ 0.3f, 0.18f, 0.3f }, stone2);
    aabb(mb, (Vector3){ -0.3f, 2.24f, -0.3f }, (Vector3){ 0.3f, 2.4f, 0.3f }, stone2);
    for (int k = 0; k < 6; k++) {
        float y0 = 0.18f + k * 0.343f + 0.006f, y1 = 0.18f + (k + 1) * 0.343f - 0.006f;
        aabb(mb, (Vector3){ -0.23f, y0, -0.23f }, (Vector3){ 0.23f, y1, 0.23f }, (k & 1) ? stone : shade(stone, 1.08f));
    }
}

static void build_mug(MeshBuilder *mb)
{
    const float y[] = { 0.0f, 0.012f, 0.1f, 0.112f };
    const float r[] = { 0.042f, 0.046f, 0.05f, 0.05f };
    const Color c[] = { WOOD_DARK, WOOD, IRON };
    lathe(mb, y, r, c, 4, 10, (Vector3){ 0 });
    const float yf[] = { 0.09f, 0.104f };
    const float rf[] = { 0.044f, 0.044f };
    const Color cf[] = { { 236, 220, 170, 255 } };   /* foam */
    lathe(mb, yf, rf, cf, 2, 10, (Vector3){ 0 });
    aabb(mb, (Vector3){ 0.048f, 0.03f, -0.008f }, (Vector3){ 0.078f, 0.085f, 0.008f }, WOOD_DARK);
}

static void build_bottle(MeshBuilder *mb)
{
    const float y[] = { 0.0f, 0.15f, 0.19f, 0.25f, 0.28f };
    const float r[] = { 0.042f, 0.042f, 0.018f, 0.014f, 0.016f };
    const Color glass = { 64, 120, 84, 255 };
    const Color c[] = { glass, shade(glass, 1.15f), glass, { 150, 110, 70, 255 } };
    lathe(mb, y, r, c, 5, 10, (Vector3){ 0 });
}

static void build_skull(MeshBuilder *mb)
{
    const Color bone = { 226, 218, 196, 255 }, dark = { 40, 32, 30, 255 };
    mb_ellipsoid(mb, (Vector3){ 0.0f, 0.085f, -0.01f }, (Vector3){ 0.07f, 0.075f, 0.085f }, 10, 7, -0.6f, bone, skin_one(0));
    aabb(mb, (Vector3){ -0.045f, 0.0f, 0.0f }, (Vector3){ 0.045f, 0.045f, 0.075f }, shade(bone, 0.92f));   /* jaw */
    for (int s = -1; s <= 1; s += 2)
        aabb(mb, (Vector3){ s * 0.03f - 0.018f, 0.07f, 0.062f }, (Vector3){ s * 0.03f + 0.018f, 0.098f, 0.08f }, dark);
    aabb(mb, (Vector3){ -0.008f, 0.05f, 0.07f }, (Vector3){ 0.008f, 0.065f, 0.082f }, dark);
}

/* A box turned by `yaw` about Y. */
static void ybox(MeshBuilder *mb, Vector3 c, Vector3 half, float yaw, Color col)
{
    float cs = cosf(yaw), sn = sinf(yaw);
    mb_box(mb, c, half, (Vector3){ cs, 0, -sn }, (Vector3){ 0, 1, 0 }, (Vector3){ sn, 0, cs }, col, skin_one(0));
}

/* A thin box from a to b (a pole, a leg, a spear shaft). */
static void rod(MeshBuilder *mb, Vector3 a, Vector3 b, float r, Color col)
{
    Vector3 ay = Vector3Normalize(Vector3Subtract(b, a));
    Vector3 ref = fabsf(ay.y) > 0.9f ? (Vector3){ 1, 0, 0 } : (Vector3){ 0, 1, 0 };
    Vector3 ax = Vector3Normalize(Vector3CrossProduct(ay, ref));
    Vector3 az = Vector3CrossProduct(ax, ay);
    mb_box(mb, Vector3Lerp(a, b, 0.5f), (Vector3){ r, Vector3Distance(a, b) * 0.5f, r }, ax, ay, az, col, skin_one(0));
}

static const Color FLAME = { 255, 150, 50, 200 }, FLAME_CORE = { 255, 236, 160, 200 };   /* alpha < 255 = glows */

/* A little flame of height 2s standing on `at`. */
static void flame(MeshBuilder *mb, Vector3 at, float s)
{
    const float k = 0.70710678f;
    mb_box(mb, (Vector3){ at.x, at.y + s, at.z }, (Vector3){ 0.5f * s, s, 0.5f * s }, (Vector3){ k, 0, k }, (Vector3){ 0, 1, 0 },
           (Vector3){ -k, 0, k }, FLAME, skin_one(0));
    mb_box(mb, (Vector3){ at.x, at.y + 0.75f * s, at.z }, (Vector3){ 0.28f * s, 0.65f * s, 0.28f * s }, (Vector3){ k, 0, k },
           (Vector3){ 0, 1, 0 }, (Vector3){ -k, 0, k }, FLAME_CORE, skin_one(0));
}

static const Color BOOK_COLS[] = { { 120, 40, 36, 255 }, { 44, 72, 110, 255 }, { 52, 96, 58, 255 }, { 132, 100, 48, 255 },
                                   { 86, 50, 96, 255 }, { 150, 132, 104, 255 }, { 70, 44, 30, 255 } };

static void build_shelf(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_SHELF];
    float hx = in->half.x, hz = in->half.z, top = in->top;
    aabb(mb, (Vector3){ -hx + 0.05f, 0.0f, -hz }, (Vector3){ hx - 0.05f, top - 0.05f, -hz + 0.04f }, WOOD_DARK);   /* back, between the sides */
    for (int sd = -1; sd <= 1; sd += 2)
        aabb(mb, (Vector3){ sd > 0 ? hx - 0.05f : -hx, 0.0f, -hz }, (Vector3){ sd > 0 ? hx : -hx + 0.05f, top, hz }, WOOD);
    aabb(mb, (Vector3){ -hx - 0.02f, top - 0.05f, -hz - 0.01f }, (Vector3){ hx + 0.02f, top + 0.02f, hz + 0.02f }, WOOD_LIGHT);
    Rng r;
    rng_seed(&r, 4242u);
    const float levels[] = { 0.04f, 0.46f, 0.88f, 1.30f };
    for (int l = 0; l < 4; l++) {
        float y = levels[l];
        aabb(mb, (Vector3){ -hx + 0.05f, y, -hz + 0.04f }, (Vector3){ hx - 0.05f, y + 0.035f, hz }, WOOD_LIGHT);
        /* books, the odd jar, a gap now and then */
        float x = -hx + 0.07f;
        while (x < hx - 0.12f) {
            if (rng_chance(&r, 0.12f)) { x += rng_range(&r, 0.06f, 0.14f); continue; }
            if (rng_chance(&r, 0.1f)) {
                const float yj[] = { 0.0f, 0.1f, 0.12f, 0.14f };
                const float rj[] = { 0.045f, 0.05f, 0.03f, 0.032f };
                const Color cj[] = { { 150, 160, 130, 255 }, { 120, 130, 104, 255 }, { 110, 80, 50, 255 } };
                if (x + 0.1f > hx - 0.06f) break;
                lathe(mb, yj, rj, cj, 4, 8, (Vector3){ x + 0.05f, y + 0.035f, -0.02f });
                x += 0.11f;
                continue;
            }
            float w = rng_range(&r, 0.035f, 0.075f), h = rng_range(&r, 0.22f, 0.34f), d = rng_range(&r, 0.2f, 0.27f);
            if (x + w > hx - 0.06f) break;
            Color c = shade(BOOK_COLS[rng_int(&r, 0, 6)], rng_range(&r, 0.85f, 1.1f));
            aabb(mb, (Vector3){ x, y + 0.035f, -hz + 0.05f }, (Vector3){ x + w, y + 0.035f + h, -hz + 0.05f + d }, c);
            aabb(mb, (Vector3){ x + 0.004f, y + 0.035f + h * 0.7f, -hz + 0.05f + d }, (Vector3){ x + w - 0.004f, y + 0.035f + h * 0.76f, -hz + 0.056f + d },
                 shade(c, 1.5f));
            x += w + 0.004f;
        }
    }
}

static void build_sack(MeshBuilder *mb)
{
    const Color burlap = { 172, 150, 108, 255 }, cord = { 110, 84, 52, 255 };
    mb_ellipsoid(mb, (Vector3){ 0.0f, 0.17f, 0.0f }, (Vector3){ 0.21f, 0.18f, 0.2f }, 10, 6, -1.2f, burlap, skin_one(0));
    aabb(mb, (Vector3){ -0.14f, 0.0f, -0.14f }, (Vector3){ 0.14f, 0.05f, 0.14f }, shade(burlap, 0.85f));
    const float y[] = { 0.3f, 0.33f, 0.36f, 0.4f };
    const float r[] = { 0.09f, 0.05f, 0.06f, 0.08f };
    const Color c[] = { burlap, cord, shade(burlap, 0.92f) };
    lathe(mb, y, r, c, 4, 8, (Vector3){ 0 });
}

static void build_bed(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_BED];
    float hx = in->half.x, hz = in->half.z;
    const Color straw = { 196, 176, 120, 255 }, wool = { 120, 60, 52, 255 }, linen = { 222, 214, 196, 255 };
    for (int i = 0; i < 4; i++) {
        float x = (i & 1) ? hx - 0.05f : -hx + 0.05f, z = (i & 2) ? hz - 0.05f : -hz + 0.05f;
        aabb(mb, (Vector3){ x - 0.05f, 0.0f, z - 0.05f }, (Vector3){ x + 0.05f, (i & 2) ? 0.36f : 0.62f, z + 0.05f }, WOOD_DARK);
    }
    /* (every face a little in from the legs' and the blanket's, or they'd flicker through each other) */
    aabb(mb, (Vector3){ -hx + 0.015f, 0.18f, -hz + 0.015f }, (Vector3){ hx - 0.015f, 0.28f, hz - 0.015f }, WOOD);   /* frame */
    aabb(mb, (Vector3){ -hx + 0.05f, 0.5f, -hz + 0.012f }, (Vector3){ hx - 0.05f, 0.58f, -hz + 0.07f }, WOOD_LIGHT); /* headboard */
    aabb(mb, (Vector3){ -hx + 0.03f, 0.28f, -hz + 0.04f }, (Vector3){ hx - 0.03f, 0.4f, hz - 0.04f }, straw);
    aabb(mb, (Vector3){ -hx + 0.01f, 0.32f, -hz + 0.6f }, (Vector3){ hx - 0.01f, 0.43f, hz - 0.02f }, wool);    /* blanket */
    aabb(mb, (Vector3){ -hx + 0.03f, 0.425f, -hz + 0.6f }, (Vector3){ hx - 0.03f, 0.44f, -hz + 0.72f }, shade(wool, 1.25f));
    ybox(mb, (Vector3){ 0.0f, 0.44f, -hz + 0.25f }, (Vector3){ 0.26f, 0.05f, 0.13f }, 0.05f, linen);            /* pillow */
}

static void build_rack(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_RACK];
    float hx = in->half.x;
    const Color steel = { 170, 174, 186, 255 }, blade = { 200, 204, 214, 255 }, grip = { 80, 52, 40, 255 };
    for (int sd = -1; sd <= 1; sd += 2) {
        aabb(mb, (Vector3){ sd * hx - 0.04f, 0.0f, -0.08f }, (Vector3){ sd * hx + 0.04f, 1.5f, 0.0f }, WOOD_DARK);
        aabb(mb, (Vector3){ sd * hx - 0.06f, 0.0f, -0.16f }, (Vector3){ sd * hx + 0.06f, 0.06f, 0.16f }, WOOD_DARK);
    }
    aabb(mb, (Vector3){ -hx, 1.2f, -0.08f }, (Vector3){ hx, 1.26f, 0.0f }, WOOD);
    aabb(mb, (Vector3){ -hx, 0.1f, -0.02f }, (Vector3){ hx, 0.16f, 0.12f }, WOOD);
    /* spears and swords standing in it */
    for (int i = 0; i < 5; i++) {
        float x = -hx + 0.18f + i * (2.0f * hx - 0.36f) / 4.0f;
        if (i % 2 == 0) {
            rod(mb, (Vector3){ x, 0.16f, 0.06f }, (Vector3){ x + 0.02f, 1.55f, -0.04f }, 0.014f, WOOD_LIGHT);
            mb_box(mb, (Vector3){ x + 0.022f, 1.64f, -0.046f }, (Vector3){ 0.03f, 0.09f, 0.006f }, (Vector3){ 1, 0, 0 },
                   (Vector3){ 0, 1, 0 }, (Vector3){ 0, 0, 1 }, steel, skin_one(0));
        } else {
            aabb(mb, (Vector3){ x - 0.022f, 0.16f, 0.03f }, (Vector3){ x + 0.022f, 0.95f, 0.04f }, blade);
            aabb(mb, (Vector3){ x - 0.08f, 0.95f, 0.015f }, (Vector3){ x + 0.08f, 0.99f, 0.055f }, steel);
            aabb(mb, (Vector3){ x - 0.018f, 0.99f, 0.02f }, (Vector3){ x + 0.018f, 1.15f, 0.05f }, grip);
            aabb(mb, (Vector3){ x - 0.03f, 1.15f, 0.015f }, (Vector3){ x + 0.03f, 1.19f, 0.055f }, steel);
        }
    }
}

static void build_brazier(MeshBuilder *mb)
{
    const Color coal = { 40, 30, 28, 255 }, ember = { 255, 90, 40, 210 };
    for (int i = 0; i < 3; i++) {
        float a = 2.0f * PI * i / 3.0f;
        rod(mb, (Vector3){ cosf(a) * 0.24f, 0.0f, sinf(a) * 0.24f }, (Vector3){ cosf(a) * 0.12f, 0.62f, sinf(a) * 0.12f }, 0.025f, IRON);
    }
    rod(mb, (Vector3){ 0, 0.0f, 0 }, (Vector3){ 0, 0.62f, 0 }, 0.03f, shade(IRON, 0.8f));
    const float y[] = { 0.6f, 0.64f, 0.76f, 0.8f, 0.82f };
    const float r[] = { 0.1f, 0.2f, 0.26f, 0.27f, 0.25f };
    const Color c[] = { IRON, IRON, shade(IRON, 1.2f), IRON };
    lathe(mb, y, r, c, 5, 12, (Vector3){ 0 });
    const float yc[] = { 0.78f, 0.82f };
    const float rc[] = { 0.23f, 0.21f };
    const Color cc[] = { coal };
    lathe(mb, yc, rc, cc, 2, 12, (Vector3){ 0 });
    for (int i = 0; i < 7; i++) {
        float a = i * 2.4f, d = i ? 0.13f : 0.0f;
        ybox(mb, (Vector3){ cosf(a) * d, 0.83f, sinf(a) * d }, (Vector3){ 0.035f, 0.02f, 0.03f }, a, ember);
    }
    flame(mb, (Vector3){ 0.0f, 0.8f, 0.0f }, 0.13f);
    flame(mb, (Vector3){ 0.08f, 0.8f, 0.05f }, 0.08f);
    flame(mb, (Vector3){ -0.07f, 0.8f, -0.06f }, 0.09f);
}

static void build_statue(MeshBuilder *mb)
{
    const Color stone = { 140, 136, 130, 255 }, dark = { 108, 104, 100, 255 }, moss = { 84, 106, 70, 255 };
    aabb(mb, (Vector3){ -0.36f, 0.0f, -0.36f }, (Vector3){ 0.36f, 0.12f, 0.36f }, dark);
    aabb(mb, (Vector3){ -0.3f, 0.12f, -0.3f }, (Vector3){ 0.3f, 0.5f, 0.3f }, stone);
    aabb(mb, (Vector3){ -0.34f, 0.5f, -0.34f }, (Vector3){ 0.34f, 0.58f, 0.34f }, dark);
    aabb(mb, (Vector3){ -0.3f, 0.12f, 0.29f }, (Vector3){ -0.1f, 0.2f, 0.31f }, moss);
    /* a robed figure, hands together */
    const float y[] = { 0.58f, 0.9f, 1.25f, 1.5f, 1.62f, 1.66f };
    const float r[] = { 0.24f, 0.2f, 0.16f, 0.17f, 0.12f, 0.06f };
    const Color c[] = { stone, shade(stone, 1.05f), stone, shade(stone, 1.08f), dark };
    lathe(mb, y, r, c, 6, 10, (Vector3){ 0 });
    mb_ellipsoid(mb, (Vector3){ 0.0f, 1.8f, 0.0f }, (Vector3){ 0.1f, 0.13f, 0.11f }, 10, 6, -1.3f, shade(stone, 1.1f), skin_one(0));
    mb_ellipsoid(mb, (Vector3){ 0.0f, 1.83f, -0.02f }, (Vector3){ 0.125f, 0.14f, 0.13f }, 10, 5, 0.3f, dark, skin_one(0));   /* hood */
    for (int sd = -1; sd <= 1; sd += 2) {
        rod(mb, (Vector3){ sd * 0.17f, 1.55f, 0.0f }, (Vector3){ sd * 0.12f, 1.25f, 0.12f }, 0.05f, stone);
        rod(mb, (Vector3){ sd * 0.12f, 1.25f, 0.12f }, (Vector3){ sd * 0.03f, 1.33f, 0.2f }, 0.045f, stone);
    }
    aabb(mb, (Vector3){ -0.04f, 1.26f, 0.17f }, (Vector3){ 0.04f, 1.42f, 0.24f }, shade(stone, 1.12f));
}

static void build_candle(MeshBuilder *mb, Vector3 at, float h)
{
    const Color wax = { 232, 222, 190, 255 }, brass = { 176, 140, 70, 255 };
    const float y[] = { 0.0f, 0.015f, 0.025f };
    const float r[] = { 0.04f, 0.04f, 0.02f };
    const Color c[] = { brass, brass };
    lathe(mb, y, r, c, 3, 8, at);
    const float yw[] = { 0.02f, h, h + 0.008f };
    const float rw[] = { 0.018f, 0.017f, 0.012f };
    const Color cw[] = { wax, shade(wax, 1.05f) };
    lathe(mb, yw, rw, cw, 3, 6, at);
    flame(mb, (Vector3){ at.x, at.y + h + 0.005f, at.z }, 0.018f);
}

static void build_book(MeshBuilder *mb)
{
    const Color cover = { 110, 40, 40, 255 }, pages = { 226, 214, 184, 255 }, gold = { 220, 180, 80, 255 };
    aabb(mb, (Vector3){ -0.11f, 0.0f, -0.15f }, (Vector3){ 0.11f, 0.01f, 0.15f }, cover);
    aabb(mb, (Vector3){ -0.1f, 0.01f, -0.14f }, (Vector3){ 0.105f, 0.05f, 0.14f }, pages);
    aabb(mb, (Vector3){ -0.11f, 0.05f, -0.15f }, (Vector3){ 0.11f, 0.06f, 0.15f }, cover);
    aabb(mb, (Vector3){ -0.115f, 0.0f, -0.15f }, (Vector3){ -0.1f, 0.06f, 0.15f }, shade(cover, 0.85f));
    aabb(mb, (Vector3){ -0.04f, 0.06f, -0.04f }, (Vector3){ 0.04f, 0.064f, 0.04f }, gold);
}

static void build_rug(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_RUG];
    float hx = in->half.x, hz = in->half.z;
    const Color red = { 120, 42, 40, 255 }, border = { 168, 120, 58, 255 }, inner = { 70, 40, 60, 255 };
    aabb(mb, (Vector3){ -hx, 0.0f, -hz }, (Vector3){ hx, 0.012f, hz }, border);
    aabb(mb, (Vector3){ -hx + 0.08f, 0.012f, -hz + 0.08f }, (Vector3){ hx - 0.08f, 0.016f, hz - 0.08f }, red);
    aabb(mb, (Vector3){ -hx + 0.25f, 0.016f, -hz + 0.18f }, (Vector3){ hx - 0.25f, 0.019f, hz - 0.18f }, inner);
    /* a diamond in the middle and fringes along the ends */
    Skin s = skin_one(0);
    float y = 0.021f, dx = 0.26f, dz = 0.2f;
    mb_quad(mb, (Vector3){ -dx, y, 0 }, (Vector3){ 0, y, dz }, (Vector3){ dx, y, 0 }, (Vector3){ 0, y, -dz }, border, s);
    for (int i = 0; i < 9; i++) {
        float z = -hz + 0.06f + i * (2.0f * hz - 0.12f) / 8.0f;
        for (int sd = -1; sd <= 1; sd += 2)
            aabb(mb, (Vector3){ sd > 0 ? hx : -hx - 0.06f, 0.0f, z - 0.012f }, (Vector3){ sd > 0 ? hx + 0.06f : -hx, 0.008f, z + 0.012f }, border);
    }
}

static void build_rubble(MeshBuilder *mb)
{
    const Color stone = { 104, 100, 106, 255 };
    Rng r;
    rng_seed(&r, 1717u);
    for (int i = 0; i < 9; i++) {
        float a = rng_range(&r, -PI, PI), d = i == 0 ? 0.0f : rng_range(&r, 0.08f, 0.28f);
        float s = i == 0 ? 0.1f : rng_range(&r, 0.03f, 0.075f);
        Vector3 c = { cosf(a) * d, s * 0.5f, sinf(a) * d * 0.85f };
        Vector3 ax = Vector3Normalize((Vector3){ cosf(a * 3.0f), rng_range(&r, -0.3f, 0.3f), sinf(a * 3.0f) });
        Vector3 az = Vector3Normalize(Vector3CrossProduct(ax, (Vector3){ 0, 1, 0 }));
        Vector3 ay = Vector3CrossProduct(az, ax);
        mb_box(mb, c, (Vector3){ s * rng_range(&r, 0.9f, 1.4f), s * 0.6f, s }, ax, ay, az, shade(stone, rng_range(&r, 0.75f, 1.15f)), skin_one(0));
    }
}

static void build_cauldron(MeshBuilder *mb)
{
    const Color pot = { 48, 46, 52, 255 }, stew = { 96, 132, 60, 255 }, ember = { 255, 100, 40, 210 }, stone = { 96, 92, 98, 255 };
    for (int i = 0; i < 6; i++) {   /* a ring of stones round the fire */
        float a = i * PI / 3.0f + 0.3f;
        ybox(mb, (Vector3){ cosf(a) * 0.27f, 0.04f, sinf(a) * 0.27f }, (Vector3){ 0.07f, 0.04f, 0.05f }, a, shade(stone, 0.9f + 0.1f * (i & 1)));
    }
    for (int i = 0; i < 4; i++) ybox(mb, (Vector3){ 0.0f, 0.025f, 0.0f }, (Vector3){ 0.14f, 0.02f, 0.025f }, i * 0.8f, (i & 1) ? ember : WOOD_DARK);
    for (int i = 0; i < 3; i++) {
        float a = 2.0f * PI * i / 3.0f;
        rod(mb, (Vector3){ cosf(a) * 0.2f, 0.0f, sinf(a) * 0.2f }, (Vector3){ cosf(a) * 0.17f, 0.16f, sinf(a) * 0.17f }, 0.02f, pot);
    }
    const float y[] = { 0.1f, 0.16f, 0.3f, 0.46f, 0.52f, 0.56f, 0.58f };
    const float r[] = { 0.1f, 0.22f, 0.3f, 0.28f, 0.24f, 0.25f, 0.24f };
    const Color c[] = { pot, pot, shade(pot, 1.15f), pot, pot, shade(pot, 1.2f) };
    lathe(mb, y, r, c, 7, 12, (Vector3){ 0 });
    const float ys[] = { 0.5f, 0.555f };
    const float rs[] = { 0.22f, 0.22f };
    const Color cs[] = { stew };
    lathe(mb, ys, rs, cs, 2, 12, (Vector3){ 0 });
    for (int sd = -1; sd <= 1; sd += 2) aabb(mb, (Vector3){ sd * 0.3f - 0.03f, 0.48f, -0.02f }, (Vector3){ sd * 0.3f + 0.03f, 0.53f, 0.02f }, pot);
    rod(mb, (Vector3){ 0.05f, 0.5f, 0.06f }, (Vector3){ 0.18f, 0.78f, 0.12f }, 0.015f, WOOD_LIGHT);   /* a ladle */
}

static void build_coffin(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_COFFIN];
    float hx = in->half.x, hz = in->half.z;
    const Color stone = { 126, 120, 114, 255 }, dark = { 96, 90, 86, 255 }, carve = { 150, 144, 136, 255 };
    aabb(mb, (Vector3){ -hx, 0.0f, -hz }, (Vector3){ hx, 0.08f, hz }, dark);
    aabb(mb, (Vector3){ -hx + 0.03f, 0.08f, -hz + 0.03f }, (Vector3){ hx - 0.03f, 0.44f, hz - 0.03f }, stone);
    aabb(mb, (Vector3){ -hx, 0.44f, -hz }, (Vector3){ hx, 0.5f, hz }, dark);
    aabb(mb, (Vector3){ -hx + 0.05f, 0.5f, -hz + 0.05f }, (Vector3){ hx - 0.05f, 0.54f, hz - 0.05f }, carve);
    /* a sword carved down the lid */
    aabb(mb, (Vector3){ -0.025f, 0.54f, -hz + 0.25f }, (Vector3){ 0.025f, 0.555f, hz - 0.15f }, shade(carve, 1.12f));
    aabb(mb, (Vector3){ -0.12f, 0.54f, -hz + 0.42f }, (Vector3){ 0.12f, 0.555f, -hz + 0.47f }, shade(carve, 1.12f));
    for (int sd = -1; sd <= 1; sd += 2)
        aabb(mb, (Vector3){ -hx + 0.08f, 0.16f, sd > 0 ? hz - 0.035f : -hz + 0.025f }, (Vector3){ hx - 0.08f, 0.36f, sd > 0 ? hz - 0.025f : -hz + 0.035f }, dark);
}

/* A long plank counter on a panelled front, a shelf behind it at the server's side (-Z). */
static void build_counter(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_COUNTER];
    float hx = in->half.x, hz = in->half.z, top = in->top;
    aabb(mb, (Vector3){ -hx + 0.04f, 0.0f, -hz + 0.1f }, (Vector3){ hx - 0.04f, top - 0.06f, hz - 0.04f }, WOOD_DARK);
    /* the panelled front */
    for (int i = 0; i < 4; i++) {
        float x0 = -hx + 0.08f + i * (2 * hx - 0.16f) / 4 + 0.03f, x1 = -hx + 0.08f + (i + 1) * (2 * hx - 0.16f) / 4 - 0.03f;
        aabb(mb, (Vector3){ x0, 0.12f, hz - 0.04f }, (Vector3){ x1, top - 0.16f, hz - 0.01f }, (i & 1) ? WOOD : WOOD_LIGHT);
    }
    aabb(mb, (Vector3){ -hx + 0.02f, 0.0f, hz - 0.06f }, (Vector3){ hx - 0.02f, 0.1f, hz }, shade(WOOD_DARK, 0.85f));
    /* the top, overhanging the front */
    aabb(mb, (Vector3){ -hx, top - 0.06f, -hz }, (Vector3){ hx, top, hz + 0.04f }, WOOD_LIGHT);
    aabb(mb, (Vector3){ -hx + 0.08f, 0.45f, -hz }, (Vector3){ hx - 0.08f, 0.49f, -hz + 0.14f }, WOOD);
}

/* A trestle stall: a board of goods, four posts and a striped awning. */
static void build_stall(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_STALL];
    float hx = in->half.x, hz = in->half.z, top = in->top;
    const Color cloth[2] = { { 196, 64, 58, 255 }, { 232, 214, 176, 255 } };
    for (int i = 0; i < 4; i++) {
        float x = (i & 1) ? hx - 0.05f : -hx + 0.05f, z = (i & 2) ? hz - 0.05f : -hz + 0.05f;
        float h = (i & 2) ? 2.05f : 2.35f;   /* the awning slopes down toward the customers (+Z) */
        aabb(mb, (Vector3){ x - 0.04f, 0.0f, z - 0.04f }, (Vector3){ x + 0.04f, h, z + 0.04f }, WOOD_DARK);
    }
    aabb(mb, (Vector3){ -hx + 0.05f, top - 0.05f, -hz + 0.12f }, (Vector3){ hx - 0.05f, top, hz }, WOOD_LIGHT);
    aabb(mb, (Vector3){ -hx + 0.1f, 0.2f, hz - 0.1f }, (Vector3){ hx - 0.1f, top - 0.05f, hz - 0.06f }, WOOD);
    /* the awning: stripes running front to back, sloping from 2.35 m at the back to 2.05 m */
    int stripes = 6;
    for (int k = 0; k < stripes; k++) {
        float x0 = -hx - 0.1f + k * (2 * hx + 0.2f) / stripes, x1 = x0 + (2 * hx + 0.2f) / stripes;
        Vector3 a = { x0, 2.37f, -hz - 0.15f }, b = { x1, 2.37f, -hz - 0.15f }, c = { x1, 2.02f, hz + 0.3f }, d = { x0, 2.02f, hz + 0.3f };
        mb_quad(mb, a, d, c, b, cloth[k & 1], skin_one(0));
        /* a scalloped flap hanging off the front */
        mb_quad(mb, d, (Vector3){ x0, 1.84f, hz + 0.3f }, (Vector3){ x1, 1.84f, hz + 0.3f }, c, cloth[(k + 1) & 1], skin_one(0));
    }
    /* goods: little crates of produce and a few jars */
    const Color goods[] = { { 196, 72, 52, 255 }, { 226, 178, 64, 255 }, { 104, 150, 70, 255 }, { 150, 96, 160, 255 } };
    for (int i = 0; i < 3; i++) {
        float x = -hx + 0.35f + i * (2 * hx - 0.7f) / 2.0f;
        aabb(mb, (Vector3){ x - 0.2f, top, -0.05f }, (Vector3){ x + 0.2f, top + 0.12f, 0.3f }, WOOD);
        for (int j = 0; j < 5; j++) {
            float gx = x - 0.13f + (j % 3) * 0.13f, gz = 0.03f + (j / 3) * 0.13f;
            aabb(mb, (Vector3){ gx - 0.05f, top + 0.1f, gz - 0.05f }, (Vector3){ gx + 0.05f, top + 0.18f, gz + 0.05f }, goods[(i + j) % 4]);
        }
    }
}

static void build_fountain(MeshBuilder *mb)
{
    const Color stone = { 150, 146, 150, 255 }, stone2 = { 122, 118, 126, 255 }, water = { 70, 130, 170, 255 };
    /* the basin's foot, the water in it and a rim of stone blocks round it */
    const float y[] = { 0.0f, 0.08f, 0.10f, 0.38f };
    const float r[] = { 1.15f, 1.15f, 1.10f, 1.10f };
    const Color c[] = { stone2, stone2, stone };
    lathe(mb, y, r, c, 4, 12, (Vector3){ 0 });
    const float yw[] = { 0.38f, 0.44f };
    const float rw[] = { 1.0f, 1.0f };
    const Color cw[] = { water };
    lathe(mb, yw, rw, cw, 2, 12, (Vector3){ 0 });
    for (int i = 0; i < 12; i++) {
        float a = 2.0f * PI * (i + 0.5f) / 12.0f;
        ybox(mb, (Vector3){ cosf(a) * 1.06f, 0.465f, sinf(a) * 1.06f }, (Vector3){ 0.29f, 0.085f, 0.08f }, -(a + PI * 0.5f), (i & 1) ? stone : stone2);
    }
    /* the column and its little bowl, with water spilling from it */
    const float yc[] = { 0.40f, 1.20f, 1.25f, 1.38f, 1.42f, 1.6f, 1.66f };
    const float rc[] = { 0.16f, 0.12f, 0.34f, 0.36f, 0.10f, 0.08f, 0.0f };
    const Color cc[] = { stone, stone2, stone, stone2, stone, stone };
    lathe(mb, yc, rc, cc, 7, 10, (Vector3){ 0 });
    const Color spill = { 130, 190, 220, 255 };
    for (int i = 0; i < 6; i++) {
        float a = 2.0f * PI * i / 6.0f;
        rod(mb, (Vector3){ cosf(a) * 0.35f, 1.3f, sinf(a) * 0.35f }, (Vector3){ cosf(a) * 0.55f, 0.44f, sinf(a) * 0.55f }, 0.012f, spill);
    }
}

static void build_anvil(MeshBuilder *mb)
{
    const Color iron = { 66, 66, 74, 255 }, steel = { 112, 114, 124, 255 };
    /* a stump, then the anvil on it */
    const float y[] = { 0.0f, 0.5f };
    const float r[] = { 0.24f, 0.22f };
    const Color c[] = { WOOD_DARK };
    lathe(mb, y, r, c, 2, 9, (Vector3){ 0 });
    aabb(mb, (Vector3){ -0.12f, 0.5f, -0.1f }, (Vector3){ 0.12f, 0.64f, 0.1f }, iron);
    aabb(mb, (Vector3){ -0.24f, 0.64f, -0.13f }, (Vector3){ 0.24f, 0.78f, 0.13f }, steel);
    mb_tri(mb, (Vector3){ 0.24f, 0.78f, -0.1f }, (Vector3){ 0.24f, 0.78f, 0.1f }, (Vector3){ 0.42f, 0.75f, 0.0f }, steel, skin_one(0), skin_one(0), skin_one(0));
    mb_tri(mb, (Vector3){ 0.24f, 0.68f, -0.1f }, (Vector3){ 0.42f, 0.75f, 0.0f }, (Vector3){ 0.24f, 0.68f, 0.1f }, iron, skin_one(0), skin_one(0), skin_one(0));
    mb_tri(mb, (Vector3){ 0.24f, 0.78f, 0.1f }, (Vector3){ 0.24f, 0.68f, 0.1f }, (Vector3){ 0.42f, 0.75f, 0.0f }, iron, skin_one(0), skin_one(0), skin_one(0));
    mb_tri(mb, (Vector3){ 0.24f, 0.78f, -0.1f }, (Vector3){ 0.42f, 0.75f, 0.0f }, (Vector3){ 0.24f, 0.68f, -0.1f }, iron, skin_one(0), skin_one(0), skin_one(0));
}

/* A broad leafy tree: a flared trunk, a few boughs and a crown of overlapping blobs. */
static void build_tree(MeshBuilder *mb)
{
    const Color bark = { 104, 76, 54, 255 }, bark2 = { 86, 62, 44, 255 };
    const Color leaf[] = { { 74, 128, 62, 255 }, { 92, 146, 70, 255 }, { 62, 112, 56, 255 }, { 104, 156, 78, 255 } };
    const float y[] = { 0.0f, 0.12f, 0.35f, 1.2f, 2.1f, 2.6f };
    const float r[] = { 0.36f, 0.28f, 0.24f, 0.21f, 0.18f, 0.12f };
    const Color c[] = { bark2, bark, bark2, bark, bark2 };
    lathe(mb, y, r, c, 6, 8, (Vector3){ 0 });
    for (int i = 0; i < 4; i++) {   /* roots */
        float a = i * PI * 0.5f + 0.4f;
        rod(mb, (Vector3){ cosf(a) * 0.12f, 0.18f, sinf(a) * 0.12f }, (Vector3){ cosf(a) * 0.46f, 0.0f, sinf(a) * 0.46f }, 0.06f, bark2);
    }
    for (int i = 0; i < 3; i++) {   /* boughs */
        float a = i * 2.1f + 0.5f;
        rod(mb, (Vector3){ 0.0f, 1.9f + i * 0.2f, 0.0f }, (Vector3){ cosf(a) * 0.9f, 2.7f + i * 0.15f, sinf(a) * 0.9f }, 0.07f, bark);
    }
    static const struct { float x, y, z, r; } BLOBS[] = {
        { 0.0f, 3.3f, 0.0f, 1.25f }, { 0.85f, 2.95f, 0.2f, 0.85f }, { -0.8f, 3.0f, -0.25f, 0.9f },
        { 0.1f, 3.0f, 0.85f, 0.85f }, { -0.15f, 3.05f, -0.9f, 0.85f }, { 0.35f, 3.95f, -0.2f, 0.8f },
    };
    for (int i = 0; i < (int)(sizeof BLOBS / sizeof BLOBS[0]); i++)
        mb_ellipsoid(mb, (Vector3){ BLOBS[i].x, BLOBS[i].y, BLOBS[i].z }, (Vector3){ BLOBS[i].r, BLOBS[i].r * 0.8f, BLOBS[i].r },
                     8, 5, -1.2f, leaf[i % 4], skin_one(0));
}

/* A log lying along X: bark all round, pale cut ends with a ring, a stub of a branch. */
static void build_log(MeshBuilder *mb)
{
    const PropInfo *in = &INFO[PROP_LOG];
    const Color bark = { 100, 74, 52, 255 }, bark2 = { 84, 62, 44, 255 }, cut = { 196, 160, 112, 255 }, ring = { 150, 112, 72, 255 };
    const Color moss = { 96, 132, 66, 255 };
    enum { SEGS = 9, RINGS = 6 };
    float hx = in->half.x, rad = in->half.y;
    Vector3 pts[SEGS * RINGS];
    Skin sk[SEGS * RINGS];
    Color cols[SEGS * (RINGS - 1)];
    for (int i = 0; i < RINGS; i++) {
        float x = -hx + 2.0f * hx * (float)i / (float)(RINGS - 1);
        float rr = rad * (1.0f - 0.06f * fabsf((float)i - 2.0f) / 3.0f);
        for (int k = 0; k < SEGS; k++) {
            float a = 2.0f * PI * (float)k / (float)SEGS;
            pts[i * SEGS + k] = (Vector3){ x, rad + sinf(a) * rr, cosf(a) * rr };
            sk[i * SEGS + k] = skin_one(0);
            if (i < RINGS - 1) cols[i * SEGS + k] = (k == 2 && i > 0 && i < 4) ? moss : ((i + k) & 1) ? bark : bark2;
        }
    }
    mb_grid(mb, pts, sk, SEGS, RINGS, true, cols, bark);
    /* the cut ends, each facing out */
    Vector3 endA[SEGS], endB[SEGS];
    for (int k = 0; k < SEGS; k++) {
        endA[k] = pts[(SEGS - k) % SEGS];
        endB[k] = pts[(RINGS - 1) * SEGS + k];
    }
    mb_cap(mb, endA, sk, SEGS, cut);
    mb_cap(mb, endB, sk, SEGS, cut);
    for (int s = -1; s <= 1; s += 2)
        aabb(mb, (Vector3){ s > 0 ? hx : -hx - 0.006f, rad - 0.05f, -0.05f }, (Vector3){ s > 0 ? hx + 0.006f : -hx, rad + 0.05f, 0.05f }, ring);
    rod(mb, (Vector3){ 0.25f, rad + 0.1f, 0.05f }, (Vector3){ 0.42f, rad + 0.32f, 0.16f }, 0.04f, bark2);
}

/* A boulder with a flattish top, a smaller stone leaning on it and a patch of moss. */
static void build_rock(MeshBuilder *mb)
{
    const Color stone = { 128, 126, 122, 255 }, stone2 = { 108, 106, 104, 255 }, moss = { 100, 136, 70, 255 };
    mb_ellipsoid(mb, (Vector3){ 0.0f, 0.12f, 0.0f }, (Vector3){ 0.4f, 0.36f, 0.33f }, 7, 4, -0.35f, stone, skin_one(0));
    ybox(mb, (Vector3){ 0.02f, 0.44f, 0.0f }, (Vector3){ 0.26f, 0.04f, 0.2f }, 0.3f, shade(stone, 1.08f));
    mb_ellipsoid(mb, (Vector3){ 0.3f, 0.06f, 0.2f }, (Vector3){ 0.17f, 0.14f, 0.15f }, 6, 3, -0.3f, stone2, skin_one(0));
    ybox(mb, (Vector3){ -0.12f, 0.485f, -0.06f }, (Vector3){ 0.13f, 0.008f, 0.1f }, -0.4f, moss);
}

Mesh prop_build_chest_base(void)
{
    MeshBuilder mb;
    mb_init(&mb);
    const Color wood = { 124, 78, 44, 255 }, dark = { 92, 56, 32, 255 }, band = { 62, 60, 70, 255 };
    const Color gold = { 236, 188, 66, 255 }, gold2 = { 255, 220, 110, 255 };
    aabb(&mb, (Vector3){ -0.395f, 0.0f, -0.245f }, (Vector3){ 0.395f, 0.05f, 0.245f }, dark);   /* the bottom, inside the walls */
    aabb(&mb, (Vector3){ -0.4f, 0.0f, 0.2f }, (Vector3){ 0.4f, 0.38f, 0.25f }, wood);
    aabb(&mb, (Vector3){ -0.4f, 0.0f, -0.25f }, (Vector3){ 0.4f, 0.38f, -0.2f }, wood);
    aabb(&mb, (Vector3){ -0.4f, 0.0f, -0.2f }, (Vector3){ -0.35f, 0.38f, 0.2f }, dark);
    aabb(&mb, (Vector3){ 0.35f, 0.0f, -0.2f }, (Vector3){ 0.4f, 0.38f, 0.2f }, dark);
    for (int k = 0; k < 2; k++) {
        float x = k ? 0.26f : -0.31f;
        aabb(&mb, (Vector3){ x, -0.005f, -0.262f }, (Vector3){ x + 0.05f, 0.385f, 0.262f }, band);
    }
    aabb(&mb, (Vector3){ -0.06f, 0.24f, 0.25f }, (Vector3){ 0.06f, 0.36f, 0.275f }, gold);
    aabb(&mb, (Vector3){ -0.35f, 0.05f, -0.2f }, (Vector3){ 0.35f, 0.3f, 0.2f }, gold);
    Rng r;
    rng_seed(&r, 77u);
    for (int i = 0; i < 9; i++) {
        float x = rng_range(&r, -0.28f, 0.22f), z = rng_range(&r, -0.15f, 0.1f), h = rng_range(&r, 0.03f, 0.07f);
        aabb(&mb, (Vector3){ x, 0.3f, z }, (Vector3){ x + 0.07f, 0.3f + h, z + 0.06f }, i & 1 ? gold : gold2);
    }
    Mesh m = mb_to_mesh(&mb, false);
    mb_free(&mb);
    return m;
}

static void chest_lid(MeshBuilder *mb, Vector3 at)
{
    const Color wood = { 134, 86, 48, 255 }, band = { 62, 60, 70, 255 }, gold = { 236, 188, 66, 255 };
    Skin s = skin_one(0);
#define P(px, py, pz) (Vector3){ at.x + (px), at.y + (py), at.z + (pz) }
    aabb(mb, P(-0.4f, 0.0f, 0.0f), P(0.4f, 0.08f, 0.5f), wood);
    Vector3 a = P(-0.4f, 0.08f, 0.0f), b = P(0.4f, 0.08f, 0.0f), c = P(0.4f, 0.17f, 0.25f), d = P(-0.4f, 0.17f, 0.25f);
    Vector3 e = P(0.4f, 0.08f, 0.5f), f = P(-0.4f, 0.08f, 0.5f);
    mb_quad(mb, a, d, c, b, wood, s);
    mb_quad(mb, d, f, e, c, wood, s);
    mb_tri(mb, a, f, d, wood, s, s, s);
    mb_tri(mb, b, c, e, wood, s, s, s);
    for (int k = 0; k < 2; k++) {
        float x = k ? 0.26f : -0.31f;
        aabb(mb, P(x, -0.005f, -0.012f), P(x + 0.05f, 0.1f, 0.512f), band);
        aabb(mb, P(x, 0.1f, 0.12f), P(x + 0.05f, 0.18f, 0.38f), band);
    }
    aabb(mb, P(-0.05f, -0.04f, 0.5f), P(0.05f, 0.06f, 0.525f), gold);
#undef P
}

Mesh prop_build_chest_lid(void)
{
    MeshBuilder mb;
    mb_init(&mb);
    chest_lid(&mb, (Vector3){ 0 });
    Mesh m = mb_to_mesh(&mb, false);
    mb_free(&mb);
    return m;
}

Mesh prop_build_mesh(PropKind k)
{
    MeshBuilder mb;
    mb_init(&mb);
    switch (k) {
    case PROP_CRATE:  build_crate(&mb, 0.30f, 0.30f, 0.30f, WOOD); break;
    case PROP_BOX:    build_crate(&mb, 0.21f, 0.18f, 0.21f, WOOD_LIGHT); break;
    case PROP_BARREL: build_barrel(&mb); break;
    case PROP_BENCH:  build_bench(&mb); break;
    case PROP_STOOL:  build_stool(&mb); break;
    case PROP_TABLE:  build_table(&mb); break;
    case PROP_PILLAR: build_pillar(&mb); break;
    case PROP_MUG:    build_mug(&mb); break;
    case PROP_BOTTLE: build_bottle(&mb); break;
    case PROP_SKULL:  build_skull(&mb); break;
    case PROP_SHELF:  build_shelf(&mb); break;
    case PROP_SACK:   build_sack(&mb); break;
    case PROP_BED:    build_bed(&mb); break;
    case PROP_RACK:   build_rack(&mb); break;
    case PROP_BRAZIER: build_brazier(&mb); break;
    case PROP_STATUE: build_statue(&mb); break;
    case PROP_CANDLE: build_candle(&mb, (Vector3){ 0 }, 0.15f); break;
    case PROP_BOOK:   build_book(&mb); break;
    case PROP_RUG:    build_rug(&mb); break;
    case PROP_RUBBLE: build_rubble(&mb); break;
    case PROP_CAULDRON: build_cauldron(&mb); break;
    case PROP_COFFIN: build_coffin(&mb); break;
    case PROP_COUNTER: build_counter(&mb); break;
    case PROP_STALL:  build_stall(&mb); break;
    case PROP_FOUNTAIN: build_fountain(&mb); break;
    case PROP_ANVIL:  build_anvil(&mb); break;
    case PROP_TREE:   build_tree(&mb); break;
    case PROP_LOG:    build_log(&mb); break;
    case PROP_ROCK:   build_rock(&mb); break;
    case PROP_CHEST: {
        mb_free(&mb);
        /* closed: the base and the lid in one mesh */
        Mesh base = prop_build_chest_base();
        MeshBuilder lid;
        mb_init(&lid);
        chest_lid(&lid, (Vector3){ 0.0f, 0.38f, -0.25f });
        MeshBuilder all;
        mb_init(&all);
        for (int i = 0; i < base.vertexCount; i += 3) {
            Vector3 p[3];
            for (int j = 0; j < 3; j++) p[j] = (Vector3){ base.vertices[(i + j) * 3], base.vertices[(i + j) * 3 + 1], base.vertices[(i + j) * 3 + 2] };
            Color c = { base.colors[i * 4], base.colors[i * 4 + 1], base.colors[i * 4 + 2], 255 };
            mb_tri(&all, p[0], p[1], p[2], c, skin_one(0), skin_one(0), skin_one(0));
        }
        for (int i = 0; i < lid.count; i += 3) mb_tri(&all, lid.pos[i], lid.pos[i + 1], lid.pos[i + 2], lid.col[i], skin_one(0), skin_one(0), skin_one(0));
        UnloadMesh(base);
        mb_free(&lid);
        Mesh m = mb_to_mesh(&all, false);
        mb_free(&all);
        return m;
    }
    default: build_crate(&mb, 0.3f, 0.3f, 0.3f, WOOD); break;
    }
    Mesh m = mb_to_mesh(&mb, false);
    mb_free(&mb);
    return m;
}

void prop_meshes_load(PropMeshes *pm)
{
    if (pm->loaded) return;
    for (int k = 0; k < PROP_KIND_COUNT; k++) pm->m[k] = prop_build_mesh((PropKind)k);
    pm->chestBase = prop_build_chest_base();
    pm->chestLid = prop_build_chest_lid();
    pm->loaded = true;
}

void prop_meshes_unload(PropMeshes *pm)
{
    if (!pm->loaded) return;
    for (int k = 0; k < PROP_KIND_COUNT; k++) UnloadMesh(pm->m[k]);
    UnloadMesh(pm->chestBase);
    UnloadMesh(pm->chestLid);
    pm->loaded = false;
}

float prop_footprint_distance(PropKind k, Vector3 pos, float yaw, float x, float z, float pad)
{
    const PropInfo *in = prop_info(k);
    /* into the prop's own frame */
    float dx = x - pos.x, dz = z - pos.z;
    float c = cosf(yaw), s = sinf(yaw);
    float lx = c * dx - s * dz, lz = s * dx + c * dz;
    float hx = in->half.x + pad, hz = in->half.z + pad;
    if (in->flags & PROPF_ROUND) {
        return fmaxf(0.0f, sqrtf(lx * lx + lz * lz) - hx);
    }
    float ox = fmaxf(fabsf(lx) - hx, 0.0f), oz = fmaxf(fabsf(lz) - hz, 0.0f);
    return sqrtf(ox * ox + oz * oz);
}
