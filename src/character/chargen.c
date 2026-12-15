/* chargen.c - procedural low-poly anime-style humanoid generator.
 *
 * Proportions are stylised: a large head with a V-shaped jaw and big layered eyes, a slim
 * body and long legs. The body is built from lofted parts (torso, neck, limbs), a lat/long
 * head, and small boxes for hands, feet and facial features.
 *
 * Clothing is mostly expressed as "cover layers" on those lofts: a layer recolours a span of
 * the part and inflates it a bit, and every layer boundary gets a duplicated ring so hems,
 * cuffs and boot tops become crisp steps. Skirts, coat tails, capes, scarves and hats are
 * separate skinned pieces.
 *
 * Hair is a scalp cap plus many tapered "locks". Each lock is grown segment by segment and
 * pushed out of the head, neck, torso and skirts, so long hair drapes over the shoulders and
 * back instead of cutting through them.
 */
#include "character/chargen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/rng.h"
#include "raymath.h"

#define PI_F  3.14159265358979f
#define TAU_F 6.28318530717959f
#define COUNT_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define PICK(r, arr) ((arr)[rng_int((r), 0, COUNT_OF(arr) - 1)])

/* ======================================================================= helpers */

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static float smooth01(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
static float smoothstepf(float e0, float e1, float x) { return smooth01((x - e0) / (e1 - e0)); }
static float wrap_pi(float a)
{
    while (a > PI_F) a -= TAU_F;
    while (a < -PI_F) a += TAU_F;
    return a;
}
static Vector3 v3(float x, float y, float z) { return (Vector3){ x, y, z }; }
static Vector3 vadd(Vector3 a, Vector3 b) { return Vector3Add(a, b); }
static Vector3 vsub(Vector3 a, Vector3 b) { return Vector3Subtract(a, b); }
static Vector3 vmul(Vector3 a, float k) { return Vector3Scale(a, k); }

static Color col_mix(Color a, Color b, float t)
{
    return (Color){ (unsigned char)lerpf(a.r, b.r, t), (unsigned char)lerpf(a.g, b.g, t),
                    (unsigned char)lerpf(a.b, b.b, t), 255 };
}
static Color col_scale(Color c, float k)
{
    return (Color){ (unsigned char)clampf(c.r * k, 0, 255), (unsigned char)clampf(c.g * k, 0, 255),
                    (unsigned char)clampf(c.b * k, 0, 255), c.a };
}
static Color col_vary(Rng *r, Color c, float amt) { return col_scale(c, 1.0f + rng_range(r, -amt, amt)); }
static bool col_eq(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

/* scratch buffers shared by the part builders (generation is single threaded) */
#define SCRATCH 8192
static Vector3 g_pts[SCRATCH];
static Skin g_skins[SCRATCH];
static Color g_cols[SCRATCH];

static const int CLAV[2]  = { BONE_SHOULDER_L, BONE_SHOULDER_R };
static const int UPPER[2] = { BONE_UPPERARM_L, BONE_UPPERARM_R };
static const int FORE[2]  = { BONE_FOREARM_L, BONE_FOREARM_R };
static const int HANDB[2] = { BONE_HAND_L, BONE_HAND_R };
static const int THIGH[2] = { BONE_THIGH_L, BONE_THIGH_R };
static const int SHIN[2]  = { BONE_SHIN_L, BONE_SHIN_R };
static const int FOOTB[2] = { BONE_FOOT_L, BONE_FOOT_R };
static float side_sign(int side) { return side == 0 ? 1.0f : -1.0f; }   /* left = +X */

/* ======================================================================= palettes */

typedef struct NamedColor { const char *name; Color c; float weight; } NamedColor;

static const NamedColor HAIR_COLORS[] = {
    { "Black",      {  34,  30,  40, 255 }, 0.12f },
    { "Dark brown", {  70,  46,  36, 255 }, 0.10f },
    { "Chestnut",   { 128,  72,  42, 255 }, 0.08f },
    { "Blonde",     { 240, 204, 120, 255 }, 0.10f },
    { "Platinum",   { 238, 234, 222, 255 }, 0.06f },
    { "Silver",     { 188, 196, 214, 255 }, 0.07f },
    { "Red",        { 196,  44,  48, 255 }, 0.06f },
    { "Orange",     { 236, 122,  44, 255 }, 0.05f },
    { "Pink",       { 242, 144, 184, 255 }, 0.08f },
    { "Lavender",   { 172, 140, 224, 255 }, 0.06f },
    { "Blue",       {  62, 108, 222, 255 }, 0.07f },
    { "Sky blue",   { 124, 190, 242, 255 }, 0.05f },
    { "Teal",       {  44, 168, 168, 255 }, 0.04f },
    { "Green",      {  92, 170,  84, 255 }, 0.04f },
    { "White",      { 246, 246, 250, 255 }, 0.03f },
    { "Purple",     { 122,  62, 160, 255 }, 0.0f },   /* added later: some lavender rolls come out purple (roll_extras) */
};

static const NamedColor EYE_COLORS[] = {
    { "Green",   {  56, 176,  96, 255 }, 1 }, { "Emerald", {  24, 140,  96, 255 }, 1 },
    { "Blue",    {  58, 118, 226, 255 }, 1 }, { "Sky",     { 110, 184, 244, 255 }, 1 },
    { "Red",     { 208,  40,  52, 255 }, 1 }, { "Amber",   { 236, 150,  40, 255 }, 1 },
    { "Gold",    { 226, 192,  60, 255 }, 1 }, { "Violet",  { 144,  80, 214, 255 }, 1 },
    { "Pink",    { 232, 108, 170, 255 }, 1 }, { "Brown",   { 128,  74,  40, 255 }, 1 },
    { "Teal",    {  40, 172, 172, 255 }, 1 }, { "Grey",    { 132, 142, 162, 255 }, 1 },
};

static const Color SKIN_TONES[] = {
    { 255, 234, 218, 255 }, { 252, 220, 198, 255 }, { 242, 200, 170, 255 }, { 224, 176, 140, 255 },
    { 198, 146, 108, 255 }, { 160, 110,  78, 255 }, { 122,  82,  58, 255 }, {  92,  62,  46, 255 },
};

static const Color CLOTH_LINEN[]  = { { 232, 224, 204, 255 }, { 242, 238, 228, 255 }, { 200, 186, 152, 255 }, { 176, 154, 118, 255 } };
static const Color CLOTH_DULL[]   = { {  96,  70,  48, 255 }, {  70,  52,  38, 255 }, {  88,  90,  60, 255 },
                                      {  84,  84,  96, 255 }, {  58,  58,  70, 255 }, { 110,  96,  72, 255 } };
static const Color CLOTH_BRIGHT[] = { {  52, 120,  64, 255 }, { 168,  40,  44, 255 }, {  46,  80, 160, 255 }, { 196, 146,  48, 255 },
                                      {  36, 128, 128, 255 }, { 132,  48,  92, 255 }, {  96, 140,  60, 255 } };
static const Color COAT[]         = { { 236, 236, 240, 255 }, { 232, 220, 188, 255 }, {  42,  54, 108, 255 }, { 156,  30,  44, 255 },
                                      {  38,  36,  46, 255 }, {  40, 112, 124, 255 }, {  92,  52, 146, 255 }, {  40,  94,  64, 255 } };
static const Color ACCENT[]       = { { 214,  40,  56, 255 }, { 226, 176,  60, 255 }, {  92, 164, 236, 255 }, { 236, 120, 172, 255 },
                                      { 146,  84, 210, 255 }, {  44, 166, 104, 255 }, { 244, 244, 246, 255 }, {  32,  32,  40, 255 } };
static const Color CLOTH_MAGE[]   = { {  44,  48, 122, 255 }, {  96,  50, 144, 255 }, { 132,  30,  44, 255 }, {  30, 100, 108, 255 },
                                      { 226, 224, 216, 255 }, {  34,  32,  44, 255 } };
static const Color CLOTH_DARK[]   = { {  36,  34,  44, 255 }, {  44,  52,  48, 255 }, {  56,  42,  40, 255 }, {  40,  44,  66, 255 }, { 66, 30, 40, 255 } };
static const Color LEATHER[]      = { { 116,  74,  42, 255 }, {  86,  56,  34, 255 }, {  60,  42,  32, 255 }, { 140,  98,  58, 255 } };
static const Color METAL[]        = { { 184, 192, 204, 255 }, { 130, 138, 152, 255 }, { 200, 160,  80, 255 } };
static const Color FUR[]          = { { 140, 110,  76, 255 }, { 100,  84,  68, 255 }, { 196, 180, 150, 255 }, { 74, 62, 52, 255 } };
static const Color TRIM[]         = { { 226, 182,  64, 255 }, { 210, 214, 222, 255 }, { 190,  40,  48, 255 }, { 244, 240, 228, 255 } };
static const Color STOCKING[]     = { {  30,  28,  36, 255 }, { 244, 244, 246, 255 }, {  44,  44,  60, 255 } };
static const Color JEWEL[]        = { { 226, 182,  64, 255 }, { 210, 214, 222, 255 }, { 196, 130,  76, 255 }, { 232, 168, 150, 255 } };
static const Color SILK[]         = { { 196,  52, 112, 255 }, {  52, 150, 170, 255 }, { 122,  72, 176, 255 }, { 212,  92,  56, 255 },
                                      {  44, 150, 110, 255 }, { 228, 196,  92, 255 }, { 214,  60,  70, 255 }, {  36,  36,  52, 255 } };
static const Color FOREST[]       = { {  52, 120,  64, 255 }, {  96, 140,  60, 255 }, {  88,  90,  60, 255 }, { 116,  74,  42, 255 }, {  70,  52,  38, 255 } };

/* Twin ponytails weigh nothing here: they come from roll_extras(), so adding them changed no other
 * seed's hair.                               buzz  spiky messy  bob   hime  long  pony  twin  buns  wild  2pony */
static const float HAIR_W_MASC[HAIR_COUNT] = { 0.08f, 0.24f, 0.24f, 0.03f, 0.01f, 0.08f, 0.12f, 0.00f, 0.01f, 0.14f, 0.0f, 0.0f };
static const float HAIR_W_FEM[HAIR_COUNT]  = { 0.01f, 0.04f, 0.12f, 0.12f, 0.10f, 0.20f, 0.16f, 0.10f, 0.07f, 0.04f, 0.0f, 0.0f };
static const float FACIAL_W[FACIAL_COUNT]  = { 0.0f, 0.15f, 0.35f, 0.35f, 0.15f };

static const char *HAIR_NAMES[HAIR_COUNT] = {
    "Buzz cut", "Spiky", "Messy", "Bob", "Hime cut", "Long", "Ponytail", "Twin tails", "Buns", "Wild mane", "Twin ponytails", "Half-up"
};
static const char *FACIAL_NAMES[FACIAL_COUNT] = {
    "None", "Mustache", "Goatee", "Full beard", "Long beard"
};
static const char *OUTFIT_NAMES[OUTFIT_COUNT] = {
    "Blademaster", "Mage", "Knight", "Rogue", "Adventurer", "Villager", "Barbarian", "Dancer", "Gladiator", "Ranger", "Corsair"
};

const char *chargen_hair_name(HairStyle h) { return (h >= 0 && h < HAIR_COUNT) ? HAIR_NAMES[h] : "?"; }
const char *chargen_facial_name(FacialHair f) { return (f >= 0 && f < FACIAL_COUNT) ? FACIAL_NAMES[f] : "?"; }
const char *chargen_outfit_name(OutfitKind o) { return (o >= 0 && o < OUTFIT_COUNT) ? OUTFIT_NAMES[o] : "?"; }
static const char *EXPRESSION_NAMES[EXPR_COUNT] = { "Neutral", "Smile", "Surprised" };
const char *chargen_expression_name(Expression e) { return (e >= 0 && e < EXPR_COUNT) ? EXPRESSION_NAMES[e] : "?"; }
static const char *RACE_NAMES[RACE_COUNT] = { "Human", "Elf", "Orc", "Demon", "Catfolk" };
const char *chargen_race_name(Race r) { return (r >= 0 && r < RACE_COUNT) ? RACE_NAMES[r] : "?"; }
const char *chargen_race_title(const CharacterDesc *d)
{
    if (d->race == RACE_DEMON) return d->femininity >= 0.5f ? "Succubus" : "Incubus";
    return chargen_race_name(d->race);
}

/* race palettes: skins no human has, named for the character descriptions */
static const NamedColor ORC_SKIN[] = {
    { "green", { 118, 146, 84, 255 }, 1 }, { "olive-green", { 134, 140, 80, 255 }, 1 },
    { "grey-green", { 118, 132, 110, 255 }, 1 }, { "dark green", { 84, 110, 66, 255 }, 1 },
};
static const NamedColor DEMON_SKIN[] = {
    { "crimson", { 198, 88, 94, 255 }, 1 }, { "lavender", { 182, 156, 218, 255 }, 1 }, { "pale blue", { 158, 172, 214, 255 }, 1 },
    { "ash-grey", { 158, 150, 158, 255 }, 1 }, { "deep purple", { 126, 88, 148, 255 }, 1 },
};
static const Color HORN[]       = { { 42, 36, 46, 255 }, { 226, 214, 190, 255 }, { 122, 40, 50, 255 }, { 72, 62, 92, 255 } };
static const Color WING[]       = { { 46, 32, 54, 255 }, { 92, 26, 42, 255 }, { 32, 30, 38, 255 }, { 72, 42, 98, 255 } };

/* ======================================================================= random description */

static Hem *add_hem(Outfit *o)
{
    if (o->hemCount >= MAX_HEMS) return &o->hems[MAX_HEMS - 1];
    Hem *h = &o->hems[o->hemCount++];
    memset(h, 0, sizeof *h);
    h->flare = 1.1f;
    return h;
}

/* The kinds the main stream rolls. The newer ones (dancer, gladiator...) come from outfit_style(), so
 * adding them didn't change which of the old kinds anybody rolled. */
#define BASE_OUTFITS 7

static void outfit_defaults(Rng *r, Outfit *o)
{
    o->topMul = 1.03f;
    o->sleeveMul = 1.12f;
    o->vestMul = 1.07f;
    o->pantsLen = 1.0f;
    o->bootHeight = 0.05f;
    o->stockingTop = rng_range(r, 0.55f, 0.72f);
    o->stockingCol = PICK(r, STOCKING);
    o->shoeCol = col_vary(r, PICK(r, LEATHER), 0.08f);
    o->beltCol = col_vary(r, PICK(r, LEATHER), 0.1f);
    o->buckleCol = PICK(r, METAL);
    o->pantsCol = col_vary(r, PICK(r, CLOTH_DULL), 0.1f);
    o->gloveCol = col_vary(r, PICK(r, LEATHER), 0.08f);
    o->sashCol = PICK(r, ACCENT);
    o->scarfCol = PICK(r, ACCENT);
    o->capeLen = rng_range(r, 0.75f, 1.1f);
}

static void outfit_random(Rng *r, CharacterDesc *d, int forceKind)
{
    Outfit *o = &d->outfit;
    memset(o, 0, sizeof *o);
    const float fem = d->femininity;
    const bool girly = fem > 0.5f;
    static const float W[BASE_OUTFITS] = { 1.3f, 1.0f, 1.0f, 1.0f, 1.0f, 0.7f, 0.6f };
    o->kind = (OutfitKind)rng_pick_weighted(r, W, BASE_OUTFITS);
    if (forceKind >= 0 && forceKind < BASE_OUTFITS) o->kind = (OutfitKind)forceKind;

    outfit_defaults(r, o);

    switch (o->kind) {
    case OUTFIT_BLADEMASTER: {
        o->topStyle = TOP_LONG;
        o->top = PICK(r, COAT);
        o->topMul = 1.035f;
        o->sleeve = rng_chance(r, 0.75f) ? 1.0f : 0.5f;
        o->sleeveFlare = rng_range(r, 0.0f, 0.25f);
        if (girly && rng_chance(r, 0.75f)) {
            Hem *sk = add_hem(o);
            sk->len = rng_range(r, 0.2f, 0.3f);
            sk->flare = rng_range(r, 1.2f, 1.35f);
            sk->fromWaist = true;
            sk->pleats = rng_chance(r, 0.6f);
            sk->col = PICK(r, ACCENT);
            o->stockings = rng_chance(r, 0.6f);
        } else {
            o->pants = true;
            o->pantsCol = PICK(r, CLOTH_DARK);
        }
        Hem *coat = add_hem(o);
        coat->len = rng_range(r, 0.45f, 0.8f);
        coat->flare = rng_range(r, 1.15f, 1.3f);
        coat->openFront = rng_range(r, 0.45f, 1.1f);
        coat->col = o->top;
        coat->trim = rng_chance(r, 0.6f);
        coat->trimCol = PICK(r, TRIM);
        o->bootHeight = rng_range(r, 0.42f, 0.62f);
        o->shoeCol = rng_chance(r, 0.5f) ? PICK(r, STOCKING) : col_vary(r, PICK(r, LEATHER), 0.08f);
        o->sash = true;
        o->gloves = rng_chance(r, 0.6f);
        o->gloveCol = rng_chance(r, 0.5f) ? (Color){ 34, 32, 40, 255 } : o->gloveCol;
        o->pauldrons = rng_chance(r, 0.35f);
        o->pauldronCol = PICK(r, METAL);
        o->scarf = rng_chance(r, 0.25f);
        break;
    }

    case OUTFIT_MAGE: {
        o->topStyle = TOP_LONG;
        o->top = col_vary(r, PICK(r, CLOTH_MAGE), 0.05f);
        o->topMul = 1.045f;
        o->sleeve = 1.0f;
        o->sleeveMul = 1.12f;
        o->sleeveFlare = rng_range(r, 0.4f, 0.9f);
        Hem *robe = add_hem(o);
        robe->len = rng_range(r, 0.82f, 0.97f);
        robe->flare = rng_range(r, 1.3f, 1.6f);
        robe->col = o->top;
        robe->trim = rng_chance(r, 0.7f);
        robe->trimCol = PICK(r, TRIM);
        o->pants = true;
        o->pantsCol = (Color){ 70, 70, 80, 255 };
        o->sash = rng_chance(r, 0.6f);
        o->belt = !o->sash && rng_chance(r, 0.5f);
        o->cape = rng_chance(r, 0.35f);
        o->capeCol = col_scale(o->top, 0.65f);
        if (rng_chance(r, 0.5f)) {
            o->hat = HAT_WITCH;
            o->hatCol = rng_chance(r, 0.5f) ? col_scale(o->top, 0.8f) : (Color){ 36, 34, 46, 255 };
            o->hatBand = robe->trim ? robe->trimCol : PICK(r, ACCENT);
        }
        break;
    }

    case OUTFIT_KNIGHT: {
        o->topStyle = TOP_SHIRT;
        o->top = PICK(r, CLOTH_BRIGHT);
        o->sleeve = 1.0f;
        o->sleeveMul = 1.1f;
        Color metal = PICK(r, METAL);
        o->vest = true;
        o->vestCol = metal;
        o->vestMul = 1.12f;
        o->pauldrons = true;
        o->pauldronCol = metal;
        o->gloves = true;
        o->gloveCol = metal;
        o->bracers = rng_chance(r, 0.5f);
        o->bracerCol = metal;
        o->bootHeight = rng_range(r, 0.42f, 0.55f);
        o->shoeCol = metal;
        o->belt = true;
        if (girly && rng_chance(r, 0.65f)) {
            Hem *sk = add_hem(o);
            sk->len = rng_range(r, 0.24f, 0.34f);
            sk->flare = 1.3f;
            sk->fromWaist = true;
            sk->pleats = true;
            sk->col = o->top;
            sk->trim = rng_chance(r, 0.5f);
            sk->trimCol = PICK(r, TRIM);
            o->stockings = rng_chance(r, 0.5f);
        } else {
            o->pants = true;
            o->pantsCol = PICK(r, CLOTH_DARK);
            Hem *tas = add_hem(o);
            tas->len = rng_range(r, 0.18f, 0.26f);
            tas->flare = 1.12f;
            tas->fromWaist = true;
            tas->openFront = rng_chance(r, 0.5f) ? 0.35f : 0.0f;
            tas->col = metal;
        }
        o->cape = rng_chance(r, 0.5f);
        o->capeCol = o->top;
        break;
    }

    case OUTFIT_ROGUE:
        o->topStyle = TOP_SHIRT;
        o->top = PICK(r, CLOTH_DARK);
        o->sleeve = rng_chance(r, 0.7f) ? 1.0f : 0.45f;
        o->vest = true;
        o->vestCol = col_scale(PICK(r, LEATHER), 0.7f);
        o->vestMul = 1.07f;
        o->gloves = true;
        o->gloveCol = col_scale(PICK(r, LEATHER), 0.55f);
        o->bracers = rng_chance(r, 0.6f);
        o->bracerCol = col_scale(PICK(r, LEATHER), 0.75f);
        o->pants = true;
        o->pantsCol = PICK(r, CLOTH_DARK);
        if (girly && rng_chance(r, 0.5f)) {
            o->pantsLen = rng_range(r, 0.18f, 0.28f);   /* shorts */
            o->stockings = true;
        }
        o->bootHeight = rng_range(r, 0.4f, 0.55f);
        o->shoeCol = col_scale(PICK(r, LEATHER), 0.6f);
        o->belt = true;
        o->scarf = rng_chance(r, 0.7f);
        o->cape = rng_chance(r, 0.25f);
        o->capeCol = PICK(r, CLOTH_DARK);
        o->capeLen = rng_range(r, 0.45f, 0.65f);
        break;

    case OUTFIT_ADVENTURER: {
        o->topStyle = TOP_LONG;
        o->top = PICK(r, CLOTH_BRIGHT);
        o->topMul = 1.035f;
        o->sleeve = rng_chance(r, 0.7f) ? 1.0f : 0.5f;
        Hem *tun = add_hem(o);
        tun->len = rng_range(r, 0.22f, 0.36f);
        tun->flare = rng_range(r, 1.06f, 1.2f);
        tun->openFront = rng_chance(r, 0.35f) ? 0.3f : 0.0f;
        tun->col = o->top;
        o->pants = true;
        if (girly && rng_chance(r, 0.4f)) { o->pantsLen = 0.25f; o->stockings = rng_chance(r, 0.6f); }
        o->bootHeight = rng_range(r, 0.32f, 0.45f);
        o->belt = !rng_chance(r, 0.3f);
        o->sash = !o->belt;
        o->gloves = rng_chance(r, 0.4f);
        o->cape = rng_chance(r, 0.3f);
        o->capeCol = PICK(r, CLOTH_BRIGHT);
        o->scarf = rng_chance(r, 0.2f);
        break;
    }

    case OUTFIT_VILLAGER:
        o->topStyle = TOP_SHIRT;
        o->top = PICK(r, CLOTH_LINEN);
        o->topMul = 1.025f;
        o->sleeve = rng_chance(r, 0.5f) ? 1.0f : rng_range(r, 0.35f, 0.6f);
        if (girly && rng_chance(r, 0.75f)) {
            Hem *sk = add_hem(o);
            sk->len = rng_range(r, 0.5f, 0.85f);
            sk->flare = rng_range(r, 1.15f, 1.4f);
            sk->fromWaist = true;
            sk->col = PICK(r, CLOTH_BRIGHT);
            sk->trim = rng_chance(r, 0.4f);
            sk->trimCol = PICK(r, CLOTH_LINEN);
        } else {
            o->pants = true;
            if (rng_chance(r, 0.3f)) o->pantsLen = rng_range(r, 0.6f, 0.8f);
        }
        if (rng_chance(r, 0.5f)) {
            o->vest = true;
            o->vestCol = rng_chance(r, 0.5f) ? PICK(r, LEATHER) : PICK(r, CLOTH_BRIGHT);
            o->vestMul = 1.05f;
        }
        o->belt = rng_chance(r, 0.4f);
        o->barefoot = rng_chance(r, 0.1f);
        break;

    case OUTFIT_BARBARIAN:
    default: {
        o->topStyle = (d->bust > 0.3f || rng_chance(r, 0.2f)) ? TOP_CROP : TOP_NONE;
        o->top = rng_chance(r, 0.5f) ? PICK(r, FUR) : PICK(r, LEATHER);
        o->topMul = 1.05f;
        Hem *kilt = add_hem(o);
        kilt->len = rng_range(r, 0.22f, 0.36f);
        kilt->flare = 1.15f;
        kilt->fromWaist = true;
        kilt->col = rng_chance(r, 0.5f) ? PICK(r, FUR) : PICK(r, LEATHER);
        o->pants = rng_chance(r, 0.25f);
        o->pantsCol = PICK(r, FUR);
        o->bootHeight = rng_range(r, 0.25f, 0.4f);
        o->shoeCol = PICK(r, FUR);
        o->bracers = rng_chance(r, 0.75f);
        o->bracerCol = PICK(r, LEATHER);
        o->belt = true;
        o->pauldrons = rng_chance(r, 0.4f);
        o->pauldronCol = PICK(r, FUR);
        break;
    }
    }
    if (o->pants && o->pantsLen > 0.9f) o->stockings = false;
}

/* ======================================================================= the style pass
 *
 * The outfits above all cover nearly everything. This pass runs from a stream of its own, so it
 * changes outfits without touching anyone's body, face, hair or colours: some characters get one
 * of the newer, skimpier kinds outright (outfit_ext), most of the rest have their outfit re-cut to
 * show more skin (outfit_cut: sleeveless, bare midriffs, plunging necklines, short skirts and
 * shorts, bare legs, sandals, jewellery), and a few stay as they were. */

static void shorten_skirts(Outfit *o, float factor, float minLen)
{
    for (int i = 0; i < o->hemCount; i++)
        if (o->hems[i].fromWaist) o->hems[i].len = fmaxf(minLen, o->hems[i].len * factor);
}

static void set_sleeves(Rng *r, Outfit *o, float pDetached, float pBare)
{
    float u = rng_float(r);
    if (u < pDetached) {
        o->sleeve = 1.0f;
        o->sleeveStart = rng_range(r, 0.28f, 0.42f);
        o->sleeveFlare = rng_range(r, 0.4f, 0.9f);
    } else if (u < pDetached + pBare) {
        o->sleeve = 0.0f;
        o->sleeveStart = 0.0f;
    } else {
        o->sleeve = rng_range(r, 0.3f, 0.5f);
        o->sleeveStart = 0.0f;
    }
}

static void outfit_ext(Rng *r, CharacterDesc *d, OutfitKind kind)
{
    Outfit *o = &d->outfit;
    memset(o, 0, sizeof *o);
    const bool girly = d->femininity > 0.5f;
    const bool busty = girly || d->bust > 0.3f;   /* the chest has to be covered */
    o->kind = kind;
    outfit_defaults(r, o);
    o->jewelCol = PICK(r, JEWEL);
    o->garterCol = col_vary(r, PICK(r, LEATHER), 0.08f);

    switch (kind) {
    case OUTFIT_DANCER: {
        const Color silk = col_vary(r, PICK(r, SILK), 0.06f), silk2 = col_vary(r, PICK(r, SILK), 0.06f);
        o->top = silk;
        o->lowRise = true;
        if (busty) {
            o->topStyle = rng_chance(r, 0.65f) ? TOP_BANDEAU : TOP_CROP;
            o->halter = o->topStyle == TOP_BANDEAU && rng_chance(r, 0.6f);
        } else if (rng_chance(r, 0.6f)) {
            o->vest = true;
            o->vestShort = true;
            o->vestOpen = 1.0f;
            o->vestCol = silk2;
            o->vestMul = 1.05f;
        }
        if (rng_chance(r, 0.4f)) {   /* long flowing sleeves, off the shoulder */
            o->sleeve = 1.0f;
            o->sleeveStart = rng_range(r, 0.3f, 0.42f);
            o->sleeveFlare = rng_range(r, 0.5f, 0.9f);
        }
        Hem *sk = add_hem(o);
        sk->fromWaist = true;
        sk->col = silk2;
        sk->trim = true;
        sk->trimCol = o->jewelCol;
        float v = rng_float(r);
        if (v < 0.45f) {         /* a long sarong, open at the front */
            sk->len = rng_range(r, 0.6f, 0.95f);
            sk->flare = rng_range(r, 1.2f, 1.4f);
            sk->openFront = rng_range(r, 0.45f, 0.9f);
        } else if (v < 0.75f) {  /* a short ruffled skirt */
            sk->len = rng_range(r, 0.14f, 0.24f);
            sk->flare = rng_range(r, 1.25f, 1.4f);
            sk->pleats = rng_chance(r, 0.5f);
        } else {                 /* front and back panels */
            sk->len = rng_range(r, 0.35f, 0.6f);
            sk->flare = 1.0f;
            sk->panel = rng_range(r, 0.5f, 0.7f);
        }
        o->pants = true;
        o->pantsLen = rng_range(r, 0.08f, 0.2f);
        o->pantsCol = silk;
        o->belt = true;   /* a chain of gold over the hips */
        o->beltCol = o->jewelCol;
        o->buckleCol = o->jewelCol;
        o->bracelets = rng_chance(r, 0.8f);
        o->armbands = rng_chance(r, 0.5f);
        o->anklets = rng_chance(r, 0.7f);
        o->choker = rng_chance(r, 0.45f);
        o->garters = rng_chance(r, 0.25f);
        o->barefoot = true;
        o->sandals = rng_chance(r, 0.7f);
        o->laces = o->sandals && rng_chance(r, 0.3f);
        o->shoeCol = rng_chance(r, 0.5f) ? o->jewelCol : o->shoeCol;
        break;
    }

    case OUTFIT_GLADIATOR: {
        const Color bronze = PICK(r, METAL), leather = col_vary(r, PICK(r, LEATHER), 0.08f);
        o->lowRise = true;
        if (busty) {
            o->topStyle = rng_chance(r, 0.6f) ? TOP_BANDEAU : TOP_CROP;
            o->top = rng_chance(r, 0.5f) ? bronze : leather;
            o->topMul = 1.06f;
            o->armoured = true;
            o->halter = o->topStyle == TOP_BANDEAU && rng_chance(r, 0.5f);
        } else if (rng_chance(r, 0.45f)) {   /* a leather harness */
            o->vest = true;
            o->vestCol = leather;
            o->vestMul = 1.05f;
            o->vestOpen = rng_range(r, 0.8f, 1.0f);
        }
        Hem *sk = add_hem(o);
        sk->fromWaist = true;
        float v = rng_float(r);
        if (v < 0.4f) {          /* leather straps hanging from the belt */
            sk->len = rng_range(r, 0.16f, 0.26f);
            sk->flare = rng_range(r, 1.18f, 1.3f);
            sk->col = leather;
            sk->pleats = true;
            sk->trim = rng_chance(r, 0.5f);
            sk->trimCol = bronze;
        } else if (v < 0.8f) {   /* a loincloth */
            sk->len = rng_range(r, 0.3f, 0.5f);
            sk->flare = 1.0f;
            sk->panel = rng_range(r, 0.5f, 0.65f);
            sk->col = rng_chance(r, 0.5f) ? (Color){ 168, 42, 46, 255 } : leather;
        } else {                 /* short leather shorts instead */
            o->hemCount = 0;
            o->pants = true;
            o->pantsLen = rng_range(r, 0.16f, 0.26f);
            o->pantsCol = leather;
        }
        o->belt = true;
        o->beltCol = leather;
        o->buckleCol = bronze;
        o->bracers = rng_chance(r, 0.8f);
        o->bracerCol = rng_chance(r, 0.5f) ? bronze : leather;
        o->gloves = rng_chance(r, 0.2f);
        o->gloveCol = leather;
        o->pauldrons = rng_chance(r, 0.5f);
        o->pauldronCol = bronze;
        o->armbands = rng_chance(r, 0.3f);
        o->jewelCol = bronze;
        o->barefoot = true;
        o->sandals = true;
        o->laces = rng_chance(r, 0.75f);
        o->shoeCol = leather;
        if (rng_chance(r, 0.2f)) {
            o->cape = true;
            o->capeCol = (Color){ 168, 42, 46, 255 };
            o->capeLen = rng_range(r, 0.5f, 0.85f);
        }
        break;
    }

    case OUTFIT_RANGER: {
        const Color leaf = col_vary(r, PICK(r, FOREST), 0.06f), leather = col_vary(r, PICK(r, LEATHER), 0.08f);
        o->top = leaf;
        if (busty) {
            o->topStyle = TOP_MIDRIFF;
            o->neckline = rng_chance(r, 0.5f) ? rng_range(r, 0.15f, 0.4f) : 0.0f;
            set_sleeves(r, o, 0.35f, 0.35f);
            o->lowRise = rng_chance(r, 0.7f);
        } else if (rng_chance(r, 0.5f)) {   /* an open leather vest over a bare chest */
            o->vest = true;
            o->vestCol = leather;
            o->vestOpen = rng_range(r, 0.8f, 1.0f);
        } else {
            o->topStyle = TOP_SHIRT;
            o->neckline = rng_range(r, 0.4f, 0.7f);
            set_sleeves(r, o, 0.0f, 0.6f);
        }
        float v = rng_float(r);
        if (v < 0.5f) {          /* short shorts */
            o->pants = true;
            o->pantsLen = rng_range(r, 0.15f, 0.24f);
            o->pantsCol = rng_chance(r, 0.5f) ? leather : PICK(r, CLOTH_DARK);
        } else if (v < 0.8f) {   /* a miniskirt over briefs */
            Hem *sk = add_hem(o);
            sk->fromWaist = true;
            sk->len = rng_range(r, 0.14f, 0.22f);
            sk->flare = rng_range(r, 1.2f, 1.3f);
            sk->col = rng_chance(r, 0.5f) ? leaf : leather;
        } else {
            o->pants = true;
            o->pantsLen = rng_range(r, 0.26f, 0.34f);
            o->pantsCol = PICK(r, CLOTH_DARK);
        }
        o->bootHeight = rng_range(r, 0.5f, 0.64f);   /* thigh boots, with bare thigh above them */
        o->shoeCol = leather;
        o->belt = true;
        o->gloves = rng_chance(r, 0.45f);
        o->gloveCol = leather;
        o->bracers = rng_chance(r, 0.5f);
        o->bracerCol = leather;
        o->garters = rng_chance(r, 0.3f);
        if (rng_chance(r, 0.4f)) {
            o->cape = true;
            o->capeCol = col_scale(leaf, 0.8f);
            o->capeLen = rng_range(r, 0.45f, 0.9f);
        }
        o->scarf = rng_chance(r, 0.25f);
        break;
    }

    case OUTFIT_CORSAIR:
    default: {
        o->kind = OUTFIT_CORSAIR;
        o->vest = true;
        o->vestCol = PICK(r, COAT);
        o->vestMul = 1.07f;
        o->vestOpen = rng_range(r, 0.75f, 1.0f);
        if (busty) {
            o->topStyle = TOP_BANDEAU;
            o->top = rng_chance(r, 0.6f) ? PICK(r, CLOTH_LINEN) : PICK(r, SILK);
            o->halter = rng_chance(r, 0.5f);
            o->vestShort = rng_chance(r, 0.5f);
        } else if (rng_chance(r, 0.45f)) {   /* an open-necked shirt under the vest */
            o->topStyle = TOP_SHIRT;
            o->top = PICK(r, CLOTH_LINEN);
            o->sleeve = rng_chance(r, 0.6f) ? 1.0f : rng_range(r, 0.3f, 0.5f);
            o->sleeveMul = 1.16f;
            o->neckline = rng_range(r, 0.6f, 0.9f);
        }
        float v = rng_float(r);
        o->pants = true;
        o->pantsCol = PICK(r, CLOTH_DARK);
        o->pantsLen = v < 0.55f ? rng_range(r, 0.55f, 0.75f) : (v < 0.85f ? rng_range(r, 0.24f, 0.32f) : 1.0f);
        o->bootHeight = rng_range(r, 0.4f, 0.56f);
        o->shoeCol = col_scale(PICK(r, LEATHER), 0.6f);
        o->sash = true;
        o->sashCol = PICK(r, ACCENT);
        o->lowRise = o->topStyle == TOP_BANDEAU && rng_chance(r, 0.5f);
        o->gloves = rng_chance(r, 0.25f);
        o->bracers = rng_chance(r, 0.35f);
        o->bracerCol = col_scale(PICK(r, LEATHER), 0.75f);
        o->scarf = rng_chance(r, 0.5f);
        o->scarfCol = PICK(r, ACCENT);
        o->armbands = rng_chance(r, 0.15f);
        o->bracelets = rng_chance(r, 0.3f);
        break;
    }
    }
}

/* Re-cuts one of the original outfits so it shows more of the wearer. Keeps the kind, so the
 * role and the way people dress for their work stay the same. */
static void outfit_cut(Rng *r, CharacterDesc *d)
{
    Outfit *o = &d->outfit;
    const bool girly = d->femininity > 0.5f;
    const bool busty = girly || d->bust > 0.3f;
    o->jewelCol = PICK(r, JEWEL);
    o->garterCol = col_vary(r, PICK(r, LEATHER), 0.08f);
    const float look = rng_float(r);

    switch (o->kind) {
    case OUTFIT_BLADEMASTER:
        if (look < 0.4f) {          /* a sleeveless coat */
            o->sleeve = 0.0f;
            o->neckline = rng_range(r, 0.25f, 0.55f);
        } else if (look < 0.75f) {  /* detached sleeves */
            o->sleeve = 1.0f;
            o->sleeveStart = rng_range(r, 0.28f, 0.4f);
            o->neckline = rng_range(r, 0.2f, 0.5f);
        } else {                    /* a short coat */
            for (int i = 0; i < o->hemCount; i++) if (!o->hems[i].fromWaist) o->hems[i].len = rng_range(r, 0.2f, 0.32f);
            o->neckline = rng_range(r, 0.2f, 0.4f);
        }
        if (girly) shorten_skirts(o, rng_range(r, 0.55f, 0.85f), 0.12f);
        if (rng_chance(r, 0.3f)) o->gloves = false;
        break;

    case OUTFIT_MAGE:
        if (girly ? look < 0.75f : look < 0.15f) {   /* a short robe, bare legs */
            for (int i = 0; i < o->hemCount; i++) o->hems[i].len = rng_range(r, 0.2f, 0.4f);
            o->pants = false;
            o->stockings = rng_chance(r, 0.6f);
            o->stockingTop = rng_range(r, 0.55f, 0.8f);
            o->neckline = rng_range(r, 0.15f, 0.4f);
            set_sleeves(r, o, 0.4f, 0.3f);
            if (rng_chance(r, 0.4f)) o->bootHeight = rng_range(r, 0.05f, 0.1f);
            o->barefoot = rng_chance(r, 0.2f);
            o->sandals = o->barefoot && rng_chance(r, 0.6f);
        } else {                                       /* an open robe */
            if (o->hemCount > 0) o->hems[0].openFront = rng_range(r, 0.3f, 0.55f);
            o->neckline = girly ? rng_range(r, 0.25f, 0.4f) : rng_range(r, 0.6f, 1.0f);
        }
        break;

    case OUTFIT_KNIGHT:
        if (girly ? look < 0.7f : look < 0.3f) {
            if (girly) {   /* plate bikini: the armour is the chest piece, short tassets below */
                const Color metal = o->vestCol;
                o->topStyle = TOP_BANDEAU;
                o->top = metal;
                o->topMul = 1.07f;
                o->armoured = true;
                o->halter = rng_chance(r, 0.5f);
                o->vest = false;
                o->sleeve = 0.0f;
                o->pants = false;
                o->stockings = false;
                o->hemCount = 0;
                Hem *ts = add_hem(o);
                ts->fromWaist = true;
                ts->len = rng_range(r, 0.12f, 0.2f);
                ts->flare = 1.3f;
                ts->col = metal;
                ts->trim = rng_chance(r, 0.5f);
                ts->trimCol = PICK(r, TRIM);
                o->lowRise = rng_chance(r, 0.6f);
            } else {       /* the sleeves go, the breastplate stays */
                o->sleeve = 0.0f;
            }
        } else if (look < 0.8f) {
            o->sleeve = 0.0f;   /* arms bare but for pauldrons and gauntlets */
        }
        break;

    case OUTFIT_ROGUE:
        if (girly ? look < 0.7f : look < 0.4f) {
            if (busty) {   /* crop top under a short open vest, shorts, thigh boots */
                o->topStyle = TOP_MIDRIFF;
                set_sleeves(r, o, 0.35f, 0.35f);
                o->neckline = rng_chance(r, 0.4f) ? rng_range(r, 0.1f, 0.35f) : 0.0f;
                o->vestShort = true;
                o->vestOpen = rng_range(r, 0.5f, 1.0f);
                o->pantsLen = rng_range(r, 0.15f, 0.24f);
                o->stockings = false;
                o->bootHeight = rng_range(r, 0.5f, 0.62f);
                o->lowRise = rng_chance(r, 0.65f);
                o->garters = rng_chance(r, 0.35f);
            } else {       /* an open vest over a bare chest */
                o->topStyle = TOP_NONE;
                o->sleeve = 0.0f;
                o->vestOpen = rng_range(r, 0.8f, 1.0f);
            }
        }
        break;

    case OUTFIT_ADVENTURER:
        if (girly ? look < 0.6f : look < 0.3f) {
            if (busty) {   /* crop top and short shorts instead of the tunic */
                o->topStyle = TOP_MIDRIFF;
                o->hemCount = 0;
                set_sleeves(r, o, 0.3f, 0.35f);
                o->neckline = rng_chance(r, 0.5f) ? rng_range(r, 0.15f, 0.4f) : 0.0f;
                o->pants = true;
                o->pantsLen = rng_range(r, 0.16f, 0.28f);
                o->lowRise = rng_chance(r, 0.7f);
                if (rng_chance(r, 0.5f)) o->gloves = false;
            } else {       /* the tunic stays, open at the chest, without sleeves */
                o->sleeve = 0.0f;
                o->neckline = rng_range(r, 0.5f, 0.8f);
            }
        }
        break;

    case OUTFIT_VILLAGER:
        if (look < 0.35f) {
            o->sleeve = 0.0f;
            o->neckline = rng_range(r, 0.2f, 0.5f);
        } else if (look < 0.6f) {
            o->sleeve = rng_range(r, 0.3f, 0.45f);
            o->neckline = rng_range(r, 0.15f, 0.35f);
        } else if (busty) {   /* a short top and a low skirt */
            o->topStyle = TOP_MIDRIFF;
            set_sleeves(r, o, 0.1f, 0.5f);
            o->lowRise = o->hemCount > 0 || o->pantsLen < 0.4f;
            o->vest = o->vest && rng_chance(r, 0.5f);
            o->vestShort = true;
        } else {              /* a bare-chested labourer */
            o->topStyle = TOP_NONE;
            o->vest = false;
            o->sleeve = 0.0f;
        }
        if (girly && rng_chance(r, 0.45f)) shorten_skirts(o, 0.7f, 0.22f);
        if (rng_chance(r, 0.35f)) {
            o->barefoot = true;
            o->sandals = rng_chance(r, 0.5f);
        }
        break;

    case OUTFIT_BARBARIAN:
    default:
        if (busty && o->topStyle != TOP_NONE) {
            o->topStyle = rng_chance(r, 0.6f) ? TOP_BANDEAU : TOP_CROP;
            o->halter = o->topStyle == TOP_BANDEAU && rng_chance(r, 0.5f);
        }
        if (look < 0.4f && o->hemCount > 0) {   /* a loincloth instead of the kilt */
            o->hems[0].panel = rng_range(r, 0.5f, 0.7f);
            o->hems[0].len = rng_range(r, 0.3f, 0.5f);
            o->hems[0].flare = 1.0f;
        }
        o->lowRise = rng_chance(r, 0.5f);
        o->armbands = rng_chance(r, 0.4f);
        if (rng_chance(r, 0.3f)) { o->barefoot = true; o->sandals = true; o->laces = rng_chance(r, 0.5f); }
        break;
    }
    /* a V at the chest is one look among several, not the default way to show skin */
    if (rng_chance(r, 0.5f)) o->neckline = 0.0f;
}

/* Rules every outfit has to obey, however it was rolled or cut. */
static void outfit_finish(CharacterDesc *d)
{
    Outfit *o = &d->outfit;
    const bool needCover = d->femininity >= 0.5f || d->bust > 0.3f;

    /* chests: nobody with a bust goes bare-chested (an open vest needs something under it) */
    if (needCover && o->topStyle == TOP_NONE) {
        o->topStyle = (o->vest && o->vestOpen > 0.01f) || o->vestShort ? TOP_BANDEAU : TOP_CROP;
        if (o->top.a == 0) o->top = o->vest ? o->vestCol : (Color){ 150, 112, 80, 255 };
    }
    if (o->topStyle != TOP_BANDEAU) o->halter = false;
    if (o->top.a == 0) o->top = (Color){ 150, 112, 80, 255 };

    /* a V neckline stops at the top of the bust, never lower */
    if (needCover && (o->topStyle == TOP_SHIRT || o->topStyle == TOP_LONG || o->topStyle == TOP_MIDRIFF)) {
        const float bigB = fmaxf(0.0f, d->bust - 1.0f);
        const float maxNeck = clampf(1.0f - (0.155f - 0.01f * bigB + 0.015f) / 0.29f, 0.0f, 1.0f);
        o->neckline = fminf(o->neckline, maxNeck);
    }
    if (o->topStyle == TOP_NONE || o->topStyle == TOP_CROP || o->topStyle == TOP_BANDEAU) o->neckline = 0.0f;
    if (o->vest && o->vestOpen > 0.01f) o->neckline = 0.0f;   /* the vest's own opening is the V */

    /* low-slung belts only go with a top that ends above them */
    if (o->topStyle == TOP_SHIRT || o->topStyle == TOP_LONG) o->lowRise = false;

    /* detached sleeves need room to hang */
    if (o->sleeveStart > 0.0f && o->sleeve < o->sleeveStart + 0.25f) o->sleeveStart = 0.0f;
    if (o->sandals) o->barefoot = true;
    if (!o->barefoot) o->sandals = o->laces = false;
    if (!o->sandals) o->laces = false;

    /* no trousers and nothing that closes all the way round below the waist: briefs underneath */
    if (!o->pants) {
        bool covered = false;
        for (int i = 0; i < o->hemCount; i++)
            if (o->hems[i].panel <= 0.0f && o->hems[i].openFront < 0.01f && o->hems[i].len >= 0.2f) covered = true;
        if (!covered) {
            o->pants = true;
            o->pantsLen = 0.08f;
            o->pantsCol = o->hemCount > 0 ? o->hems[o->hemCount - 1].col : col_scale(o->top, 0.9f);
        }
    }
    if (o->pants && o->pantsLen > 0.9f) o->stockings = false;
}

/* The far end of the spectrum: a few characters wear next to nothing, whatever their kind. A tiny
 * top (or a bare chest, on a masculine frame), a low-slung scrap of cloth or a loincloth, bare feet
 * and a good deal of jewellery. Only the bare minimum of coverage stays. Its own random stream. */
static void outfit_skimp(CharacterDesc *d)
{
    Rng r;
    rng_seed(&r, (uint64_t)d->seed * 0x9E3779B97F4A7C15ULL + 0x51u);
    rng_next(&r);
    if (rng_float(&r) >= 0.15f) return;

    Outfit *o = &d->outfit;
    const bool busty = d->femininity >= 0.5f || d->bust > 0.3f;
    const Color cloth = rng_chance(&r, 0.5f) ? PICK(&r, SILK) : PICK(&r, JEWEL);
    o->jewelCol = PICK(&r, JEWEL);

    if (busty) {
        o->topStyle = TOP_BANDEAU;
        o->top = cloth;
        o->topMul = 1.05f;
        o->halter = rng_chance(&r, 0.5f);
    } else {
        o->topStyle = TOP_NONE;
    }
    o->neckline = 0.0f;
    o->armoured = false;
    o->sleeve = o->sleeveStart = 0.0f;
    o->vest = !busty && rng_chance(&r, 0.4f);   /* an open vest over a bare chest */
    if (o->vest) {
        o->vestOpen = 1.0f;
        o->vestShort = false;
        o->vestMul = 1.06f;
        o->vestCol = PICK(&r, LEATHER);
    }
    o->pauldrons = false;
    o->gloves = o->bracers = o->scarf = false;
    o->cape = o->cape && rng_chance(&r, 0.3f);

    /* below the waist: a loincloth, a scrap of skirt, or just briefs */
    o->hemCount = 0;
    o->stockings = false;
    o->pants = true;
    o->pantsLen = 0.08f;
    o->pantsCol = cloth;
    const float v = rng_float(&r);
    if (v < 0.35f) {
        Hem *h = add_hem(o);
        h->panel = rng_range(&r, 0.35f, 0.55f);
        h->len = rng_range(&r, 0.3f, 0.5f);
        h->flare = 1.0f;
        h->fromWaist = false;
        h->col = cloth;
    } else if (v < 0.6f) {
        Hem *h = add_hem(o);
        h->fromWaist = true;
        h->len = rng_range(&r, 0.1f, 0.14f);
        h->flare = 1.3f;
        h->col = cloth;
    }
    o->lowRise = true;
    o->sash = false;
    o->belt = rng_chance(&r, 0.5f);

    o->bootHeight = 0.0f;
    o->barefoot = true;
    o->sandals = rng_chance(&r, 0.5f);
    o->laces = o->sandals && rng_chance(&r, 0.5f);
    o->garters = rng_chance(&r, 0.4f);
    o->armbands = rng_chance(&r, 0.5f);
    o->bracelets = rng_chance(&r, 0.7f);
    o->anklets = rng_chance(&r, 0.6f);
    o->choker = rng_chance(&r, 0.4f);
}

static void outfit_style(CharacterDesc *d, int forceKind)
{
    Rng r;
    rng_seed(&r, (uint64_t)d->seed * 0xA24BAED4963EE407ULL + 0x6Du);
    rng_next(&r);   /* neighbouring seeds start out alike: skip the first draw */
    const float u = rng_float(&r);
    static const float EXT_W[OUTFIT_COUNT - BASE_OUTFITS] = { 1.0f, 0.9f, 0.9f, 0.9f };
    const int ext = rng_pick_weighted(&r, EXT_W, OUTFIT_COUNT - BASE_OUTFITS);
    const float cutRoll = rng_float(&r);

    bool newKind = u < 0.28f;
    int kind = BASE_OUTFITS + ext;
    if (forceKind >= BASE_OUTFITS && forceKind < OUTFIT_COUNT) { newKind = true; kind = forceKind; }
    else if (forceKind >= 0) newKind = false;

    if (newKind) outfit_ext(&r, d, (OutfitKind)kind);
    else if (cutRoll < 0.75f) outfit_cut(&r, d);
    if (forceKind < 0) outfit_skimp(d);
    outfit_finish(d);
}

/* The parts added after the outfits above: a capelet, a high collar, a shirt showing under the top,
 * banded cuffs, folded boot tops, earrings, and twin ponytails. They come from a stream of their own,
 * after everything else is rolled, so adding them changed nothing else about any seed. Each goes only
 * with clothes it suits; the colours are set either way, so switching a part on in an editor gives it
 * sensible ones. */
static void roll_extras(CharacterDesc *d)
{
    Rng rr;
    rng_seed(&rr, (uint64_t)d->seed * 0xC2B2AE3D27D4EB4FULL + 0x2Du);
    rng_next(&rr);
    Rng *r = &rr;
    Outfit *o = &d->outfit;
    const bool girly = d->femininity > 0.5f;
    const bool covered = o->topStyle == TOP_SHIRT || o->topStyle == TOP_LONG || o->topStyle == TOP_MIDRIFF;
    const OutfitKind k = o->kind;

    /* every draw is made whatever the outcome, so changing one chance never moves the others */
    o->trimCol = PICK(r, TRIM);
    o->collarCol = rng_chance(r, 0.7f) ? o->top : o->trimCol;
    const Color outer = o->hemCount > 0 ? o->hems[o->hemCount - 1].col : col_scale(o->top, 0.85f);
    o->capeletCol = rng_chance(r, 0.5f) ? o->top : outer;
    o->capeletLen = rng_range(r, 0.15f, 0.24f);
    o->undershirtCol = rng_chance(r, 0.5f) ? PICK(r, CLOTH_LINEN) : PICK(r, CLOTH_DARK);
    o->stripeCol = rng_chance(r, 0.5f) ? (Color){ 34, 32, 42, 255 } : PICK(r, ACCENT);
    if (col_eq(o->stripeCol, o->undershirtCol)) o->stripeCol = (Color){ 244, 244, 246, 255 };
    const float uCape = rng_float(r), uCollar = rng_float(r), uShirt = rng_float(r), uStripes = rng_float(r);
    const float uCuffs = rng_float(r), uBoots = rng_float(r), uEar = rng_float(r), uHair = rng_float(r);

    /*                       blade  mage  knight rogue  adv   vill  barb  dancer glad  ranger corsair */
    static const float CAPE[]   = { 0.15f, 0.35f, 0.0f, 0.15f, 0.2f, 0.1f, 0.0f, 0.0f, 0.0f, 0.25f, 0.0f };
    static const float COLLAR[] = { 0.35f, 0.3f, 0.15f, 0.1f, 0.15f, 0.05f, 0.0f, 0.0f, 0.0f, 0.05f, 0.1f };
    static const float SHIRT[]  = { 0.15f, 0.2f, 0.0f, 0.1f, 0.25f, 0.3f, 0.0f, 0.0f, 0.0f, 0.1f, 0.2f };
    static const float CUFFS[]  = { 0.3f, 0.4f, 0.2f, 0.1f, 0.2f, 0.1f, 0.0f, 0.1f, 0.0f, 0.1f, 0.15f };
    o->capelet = covered && !o->cape && !o->pauldrons && uCape < CAPE[k];
    o->collar = covered && o->neckline < 0.05f && !o->scarf && !o->choker && !(o->vest && o->vestOpen > 0.01f) && uCollar < COLLAR[k];
    o->undershirt = (o->topStyle == TOP_SHIRT || o->topStyle == TOP_LONG) && !o->vest && uShirt < SHIRT[k];
    o->stripes = o->undershirt && uStripes < 0.5f;
    o->cuffs = o->sleeve > 0.9f && !o->gloves && uCuffs < CUFFS[k];
    o->bootCuffs = !o->barefoot && o->bootHeight > 0.2f && o->bootHeight < 0.65f && k != OUTFIT_KNIGHT && uBoots < 0.25f;
    o->earrings = uEar < (girly ? 0.3f : 0.08f);

    if ((d->hairStyle == HAIR_TWINTAILS || d->hairStyle == HAIR_LONG) && uHair < 0.3f) d->hairStyle = HAIR_TWIN_PONYTAILS;

    /* The second lot, drawn after all of the first so none of those moved. */
    o->hoodCol = rng_chance(r, 0.75f) ? o->top : outer;
    o->buttonCol = rng_chance(r, 0.5f) ? PICK(r, TRIM) : col_scale(o->undershirt ? o->undershirtCol : o->top, 0.7f);
    o->hairClipCol = rng_chance(r, 0.4f) ? (Color){ 226, 222, 214, 255 } : PICK(r, ACCENT);
    const float gap = rng_range(r, 0.4f, 1.0f);
    const float uHood = rng_float(r), uGap = rng_float(r), uBeltUnder = rng_float(r), uFrill = rng_float(r);
    const float uButtons = rng_float(r), uTucks = rng_float(r), uClip = rng_float(r), uHair2 = rng_float(r);
    const float uPurple = rng_float(r);
    const Color purple = col_vary(r, HAIR_COLORS[COUNT_OF(HAIR_COLORS) - 1].c, 0.05f);

    /*                       blade  mage  knight rogue  adv   vill  barb  dancer glad  ranger corsair */
    static const float HOOD[]   = { 0.15f, 0.5f, 0.0f, 0.5f, 0.25f, 0.15f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f };
    o->hood = o->topStyle == TOP_LONG && !o->capelet && !o->cape && !o->pauldrons && !o->scarf && uHood < HOOD[k];
    o->frontGap = o->undershirt && o->topStyle == TOP_LONG && uGap < 0.45f ? gap : 0.0f;
    o->beltUnder = o->belt && !o->sash && !o->lowRise && o->frontGap > 0.0f && uBeltUnder < 0.6f;
    o->collarFrill = o->collar && uFrill < (girly ? 0.35f : 0.1f);
    const bool closedTop = (o->topStyle == TOP_SHIRT || o->topStyle == TOP_LONG) && o->neckline < 0.05f && !o->vest;
    o->buttons = (o->undershirt || closedTop) && uButtons < 0.2f;
    o->pintucks = o->undershirt && !o->stripes && uTucks < 0.35f;
    o->hairClip = d->hairStyle != HAIR_BUZZ && uClip < (girly ? 0.12f : 0.02f);

    if ((d->hairStyle == HAIR_HIME && uHair2 < 0.35f) || (d->hairStyle == HAIR_LONG && uHair2 < 0.1f)) d->hairStyle = HAIR_HALF_UP;
    if (d->hairColorName && !strcmp(d->hairColorName, "Lavender") && uPurple < 0.4f) {
        d->hair = purple;
        d->hairColorName = HAIR_COLORS[COUNT_OF(HAIR_COLORS) - 1].name;
        d->brows = col_scale(d->hair, 0.7f);
    }
}

/* everything but the race */
static void roll_base(uint32_t seed, CharacterDesc *d, int forceOutfit)
{
    Rng r;
    rng_seed(&r, seed);
    memset(d, 0, sizeof *d);
    d->seed = seed;

    /* Frame: mostly masculine or feminine, occasionally anywhere in between. */
    float u = rng_float(&r);
    if (u < 0.42f)      d->femininity = rng_range(&r, 0.0f, 0.3f);
    else if (u < 0.92f) d->femininity = rng_range(&r, 0.7f, 1.0f);
    else                d->femininity = rng_float(&r);
    const float fem = d->femininity;

    d->build = powf(rng_float(&r), 2.0f);
    d->muscle = rng_float(&r) * lerpf(0.9f, 0.4f, fem);
    d->height = clampf(lerpf(1.80f, 1.66f, fem) + rng_gauss(&r) * 0.05f, 1.52f, 1.96f);
    d->bust = clampf(smoothstepf(0.35f, 0.75f, fem) * rng_range(&r, 0.2f, 1.0f) + d->build * 0.1f, 0.0f, 1.0f);
    d->waist = clampf(rng_range(&r, 0.86f, 1.04f) - fem * 0.12f + d->build * 0.35f, 0.72f, 1.4f);
    d->hips = clampf(lerpf(0.95f, 1.15f, fem) + rng_range(&r, -0.05f, 0.07f) + d->build * 0.1f, 0.85f, 1.35f);
    d->shoulders = clampf(lerpf(1.08f, 0.88f, fem) + d->muscle * 0.1f + rng_range(&r, -0.04f, 0.04f), 0.8f, 1.3f);
    d->legRatio = rng_range(&r, 0.98f, 1.06f);
    d->headScale = rng_range(&r, 0.96f, 1.05f);

    d->jaw = clampf(lerpf(0.84f, 0.80f, fem) + rng_range(&r, -0.03f, 0.03f), 0.74f, 0.9f);
    d->chin = rng_range(&r, 0.02f, 0.06f);
    d->eyeSize = clampf(lerpf(0.85f, 1.08f, fem) + rng_range(&r, -0.08f, 0.08f), 0.72f, 1.2f);
    d->eyeTilt = rng_range(&r, -0.06f, 0.12f) + (1.0f - fem) * 0.04f;
    d->lashes = fem > 0.5f || rng_chance(&r, 0.12f);
    d->blush = rng_chance(&r, fem > 0.5f ? 0.35f : 0.05f);
    d->noseSize = rng_range(&r, 0.6f, 1.1f);
    d->browTilt = rng_range(&r, -0.15f, 0.25f) + (1.0f - fem) * 0.08f;
    d->pointedEars = rng_chance(&r, 0.15f);

    float st = rng_float(&r) * rng_float(&r) * (float)(COUNT_OF(SKIN_TONES) - 1);   /* biased light */
    int si = (int)st;
    if (si > COUNT_OF(SKIN_TONES) - 2) si = COUNT_OF(SKIN_TONES) - 2;
    d->skin = col_mix(SKIN_TONES[si], SKIN_TONES[si + 1], st - (float)si);

    float hw[COUNT_OF(HAIR_COLORS)];
    for (int i = 0; i < COUNT_OF(HAIR_COLORS); i++) hw[i] = HAIR_COLORS[i].weight;
    int hc = rng_pick_weighted(&r, hw, COUNT_OF(HAIR_COLORS));
    d->hair = col_vary(&r, HAIR_COLORS[hc].c, 0.05f);
    d->hairColorName = HAIR_COLORS[hc].name;
    d->brows = col_scale(d->hair, 0.7f);
    int ec = rng_int(&r, 0, COUNT_OF(EYE_COLORS) - 1);
    d->eyes = EYE_COLORS[ec].c;
    d->eyeColorName = EYE_COLORS[ec].name;
    d->lips = col_mix(d->skin, (Color){ 120, 50, 56, 255 }, 0.6f);

    float hs[HAIR_COUNT];
    for (int i = 0; i < HAIR_COUNT; i++) hs[i] = lerpf(HAIR_W_MASC[i], HAIR_W_FEM[i], fem);
    d->hairStyle = (HairStyle)rng_pick_weighted(&r, hs, HAIR_COUNT);
    d->ahoge = d->hairStyle != HAIR_BUZZ && rng_chance(&r, 0.35f);

    d->facialHair = FACIAL_NONE;
    if (rng_chance(&r, (1.0f - fem) * 0.4f - 0.05f)) {
        d->facialHair = (FacialHair)rng_pick_weighted(&r, FACIAL_W, FACIAL_COUNT);
    }

    outfit_random(&r, d, forceOutfit);
    outfit_style(d, forceOutfit);

    /* hats sit badly on hair that sticks up */
    if (d->outfit.hat != HAT_NONE) {
        if (d->hairStyle == HAIR_SPIKY || d->hairStyle == HAIR_WILD || d->hairStyle == HAIR_BUNS) d->hairStyle = HAIR_LONG;
        d->ahoge = false;
    }
    roll_extras(d);

    /* Drawn from a separate stream, so adding them didn't reshuffle every existing seed. */
    Rng r2;
    rng_seed(&r2, (uint64_t)seed * 0xD1B54A32D192ED03ULL + 99u);
    float eu = rng_float(&r2);
    d->expression = eu < 0.6f ? EXPR_NEUTRAL : (eu < 0.88f ? EXPR_SMILE : EXPR_SURPRISED);
    /* stylised proportions: most stay near typical, with a long tail up to 3x */
    d->bust = clampf(d->bust * (1.0f + 2.0f * powf(rng_float(&r2), 2.2f)), 0.0f, 3.0f);
    d->glutes = 1.0f + 2.0f * powf(rng_float(&r2), 2.2f) * lerpf(0.3f, 1.0f, fem);
}

static void set_hair_color(Rng *r, CharacterDesc *d, const char *const *names, int n)
{
    const char *want = names[rng_int(r, 0, n - 1)];
    for (int i = 0; i < COUNT_OF(HAIR_COLORS); i++) {
        if (strcmp(HAIR_COLORS[i].name, want) != 0) continue;
        d->hair = col_vary(r, HAIR_COLORS[i].c, 0.05f);
        d->hairColorName = HAIR_COLORS[i].name;
        d->brows = col_scale(d->hair, 0.7f);
        return;
    }
}

static void set_eye_color(Rng *r, CharacterDesc *d, const char *const *names, int n)
{
    const char *want = names[rng_int(r, 0, n - 1)];
    for (int i = 0; i < COUNT_OF(EYE_COLORS); i++) {
        if (strcmp(EYE_COLORS[i].name, want) != 0) continue;
        d->eyes = EYE_COLORS[i].c;
        d->eyeColorName = EYE_COLORS[i].name;
        return;
    }
}

static void set_skin(Rng *r, CharacterDesc *d, const NamedColor *pal, int n)
{
    const NamedColor *c = &pal[rng_int(r, 0, n - 1)];
    d->skin = col_vary(r, c->c, 0.06f);
    d->skinColorName = c->name;
}
#define HAIR_FROM(r, d, ...) do { static const char *const L_[] = { __VA_ARGS__ }; set_hair_color((r), (d), L_, COUNT_OF(L_)); } while (0)
#define EYES_FROM(r, d, ...) do { static const char *const L_[] = { __VA_ARGS__ }; set_eye_color((r), (d), L_, COUNT_OF(L_)); } while (0)

/* Reshapes a rolled character into the race and gives it the race's features. Draws only from its
 * own stream, so the same seed keeps its face, outfit and colours (where the race allows) as any race. */
static void apply_race(CharacterDesc *d, Race race)
{
    Rng rr;
    rng_seed(&rr, (uint64_t)d->seed * 0x94D049BB133111EBULL + 0x3Cu);
    Rng *r = &rr;
    Outfit *o = &d->outfit;

    d->race = race;
    d->pointedEars = false;
    d->earSize = 1.0f;
    d->skinColorName = NULL;

    switch (race) {
    case RACE_HUMAN:
    case RACE_COUNT:
        d->race = RACE_HUMAN;
        break;

    case RACE_ELF:
        d->pointedEars = true;
        break;

    case RACE_ORC:
        d->height = clampf(d->height + rng_range(r, 0.08f, 0.16f), 1.72f, 2.08f);
        d->muscle = fmaxf(d->muscle, rng_range(r, 0.5f, 0.95f));
        d->build = clampf(d->build + 0.15f, 0.0f, 1.0f);
        d->shoulders = clampf(d->shoulders + 0.12f, 0.8f, 1.4f);
        d->waist = clampf(d->waist + 0.05f, 0.72f, 1.45f);
        d->jaw = clampf(d->jaw + 0.08f, 0.74f, 0.97f);
        d->chin += 0.015f;
        d->browTilt += 0.15f;   /* a permanent scowl */
        d->eyeSize *= 0.9f;
        d->noseSize = fmaxf(d->noseSize, 0.9f) * 1.15f;
        d->pointedEars = true;
        d->earSize = rng_range(r, 0.55f, 0.7f);
        set_skin(r, d, ORC_SKIN, COUNT_OF(ORC_SKIN));
        EYES_FROM(r, d, "Red", "Amber", "Gold", "Brown");
        HAIR_FROM(r, d, "Black", "Black", "Dark brown", "Silver", "Red", "White");
        break;

    case RACE_DEMON:
        d->horns = true;
        d->hornLen = rng_range(r, 0.8f, 1.3f);
        d->hornCol = col_vary(r, PICK(r, HORN), 0.06f);
        d->tail = true;
        d->wings = rng_chance(r, 0.75f);
        d->wingCol = col_vary(r, PICK(r, WING), 0.08f);
        d->pointedEars = true;
        d->earSize = 0.8f;
        d->eyeTilt += 0.05f;
        if (rng_chance(r, 0.55f)) set_skin(r, d, DEMON_SKIN, COUNT_OF(DEMON_SKIN));
        d->tailCol = rng_chance(r, 0.5f) ? col_scale(d->skin, 0.85f) : d->wingCol;
        EYES_FROM(r, d, "Red", "Violet", "Gold", "Pink", "Amber");
        HAIR_FROM(r, d, "Black", "White", "Red", "Pink", "Lavender", "Silver", "Platinum");
        if (d->wings) o->cape = o->capelet = o->hood = false;   /* the wings come out where a cape would hang */
        break;

    case RACE_CATFOLK:
        d->catEars = true;
        d->tail = true;
        d->eyeTilt += 0.06f;
        d->tailCol = d->hair;
        EYES_FROM(r, d, "Green", "Emerald", "Amber", "Gold", "Blue", "Sky");
        break;
    }

    d->lips = col_mix(d->skin, (Color){ 120, 50, 56, 255 }, 0.6f);
    if (d->catEars || d->horns) o->hat = HAT_NONE;   /* nowhere for a hat to sit */
}

static Race roll_race(const CharacterDesc *d)
{
    /* elves are the characters who always rolled pointed ears, so they're still elves */
    if (d->pointedEars) return RACE_ELF;
    Rng r;
    rng_seed(&r, (uint64_t)d->seed * 0xBF58476D1CE4E5B9ULL + 0x5Au);
    /*                                  human  elf   orc   demon cat */
    static const float W[RACE_COUNT] = { 0.58f, 0.0f, 0.14f, 0.14f, 0.14f };
    return (Race)rng_pick_weighted(&r, W, RACE_COUNT);
}

void chargen_random_outfit(uint32_t seed, int race, int outfit, CharacterDesc *d)
{
    roll_base(seed, d, outfit);
    Race rolled = roll_race(d);
    apply_race(d, race >= 0 && race < RACE_COUNT ? (Race)race : rolled);
}

void chargen_random_race(uint32_t seed, int race, CharacterDesc *d) { chargen_random_outfit(seed, race, -1, d); }

void chargen_random(uint32_t seed, CharacterDesc *d) { chargen_random_race(seed, -1, d); }

/* ======================================================================= body measurements */

typedef struct HeadShape {
    Vector3 c;
    float hw, hh, hd;    /* half width / height / depth */
    float jaw, chin, chinTaper;
} HeadShape;

typedef struct TorsoKey { float y, w, d, bust, belly, butt; } TorsoKey;
#define TORSO_KEYS 9
#define TORSO_SEGS 40   /* fine enough to shape a round bust and glutes */

typedef struct HemGeo { float topY, botY, topW, botW, topD, botD; } HemGeo;

#define CAP_ROWS 12
#define CAP_ANGLES 48

typedef struct Body {
    float s;             /* height scale relative to 1.75 m */
    float ankleY, kneeY, hipY, pelvisY, waistY, spineY, chestY, shoulderY, neckBaseY, headJointY;
    float shoulderHalf, chestHalf, chestDepth, waistHalf, waistDepth, hipHalf, hipDepth;
    float bustAmt, belly, butt, neckR;
    float bustY, bustUp, bustDown;    /* bust centre height and vertical radii above / below */
    float bustSpread, buttSpread;     /* footprint scale: bigger shapes also get wider */
    float bustRound;                  /* 0..1: how sphere-like the bust underside is */
    float buttY, buttUp, buttDown;
    float uR, elbowR, foreR, wristR, upperLen, foreLen, handLen, armAngle;
    float thighR, kneeR, calfR, ankleR, legX;
    float thighBack;                  /* back radius of the thigh just below the gluteal fold */
    float thighPeak, foldDrop;
    float pantsT, bootT;              /* leg params (0 hip .. 1 ankle) the trousers reach down to /
                                       * the boots reach up to; < 0 / > 1 when there are none */        /* back radius under the glute's fullest point, and how far
                                       * below that the underside curves in to the fold */
    bool bootCuffs;                   /* the boot tops are folded down: wider there */
    Vector3 clavJ[2], shoulderJ[2], elbowJ[2], wristJ[2], hipJ[2], kneeJ[2], ankleJ[2];
    /* the capelet (capN rows, top down): each row's radius at CAP_ANGLES angles round (from +X) */
    int capN;
    float capY[CAP_ROWS], capR[CAP_ROWS][CAP_ANGLES];
    /* a hood lying down is drawn on the same shape: down to capSideY at the front and the sides,
     * all the way (the last row) at the back, where it bulges out */
    bool capHood;
    float capSideY;
    float clothMul;      /* how much the torso is inflated by clothing */
    float beltMul;       /* ... and a belt, which has to stay clear of the top of a skirt */
    int hemCount;
    HemGeo hem[MAX_HEMS];
    TorsoKey tk[TORSO_KEYS];
    HeadShape head;
} Body;

static float outfit_body_mul(const Outfit *o)
{
    float m = 1.0f;
    if (o->topStyle != TOP_NONE && o->topStyle != TOP_BANDEAU) m = fmaxf(m, o->topMul);
    if (o->vest) m = fmaxf(m, o->vestMul);
    if (o->pants) m = fmaxf(m, 1.03f);
    return m;
}

/* Height of the belt: at the waist, or down on the hips for low-slung clothes (which leaves the midriff bare). */
static float belt_y(const Body *b, const Outfit *o) { return o->lowRise ? b->hipY + 0.085f * b->s : b->waistY; }

static void torso_keys(const Body *b, TorsoKey *k)
{
    const float s = b->s;
    k[0] = (TorsoKey){ b->hipY - 0.08f * s, b->hipHalf * 0.55f, b->hipDepth * 0.62f, 0.0f, 0.0f, 0.3f };
    k[1] = (TorsoKey){ b->hipY - 0.03f * s, b->hipHalf * 0.93f, b->hipDepth * 0.95f, 0.0f, 0.0f, 0.8f };
    k[2] = (TorsoKey){ b->hipY + 0.045f * s, b->hipHalf, b->hipDepth, 0.0f, 0.2f, 1.0f };
    k[3] = (TorsoKey){ b->waistY, b->waistHalf, b->waistDepth, 0.0f, 1.0f, 0.2f };
    k[4] = (TorsoKey){ b->waistY + 0.09f * s, lerpf(b->waistHalf, b->chestHalf, 0.6f),
                       lerpf(b->waistDepth, b->chestDepth, 0.6f), 0.35f, 0.45f, 0.0f };
    k[5] = (TorsoKey){ b->waistY + 0.17f * s, b->chestHalf, b->chestDepth, 1.0f, 0.0f, 0.0f };
    k[6] = (TorsoKey){ b->shoulderY - 0.055f * s, b->chestHalf * 1.02f + (b->shoulderHalf - b->chestHalf) * 0.5f,
                       b->chestDepth * 0.95f, 0.25f, 0.0f, 0.0f };
    k[7] = (TorsoKey){ b->shoulderY, b->shoulderHalf * 0.96f, b->chestDepth * 0.72f, 0.0f, 0.0f, 0.0f };
    k[8] = (TorsoKey){ b->neckBaseY + 0.01f * s, b->neckR * 1.25f, b->neckR * 1.15f, 0.0f, 0.0f, 0.0f };
}

static TorsoKey torso_eval(const TorsoKey *k, float y)
{
    if (y <= k[0].y) { TorsoKey r = k[0]; r.y = y; return r; }
    if (y >= k[TORSO_KEYS - 1].y) { TorsoKey r = k[TORSO_KEYS - 1]; r.y = y; return r; }
    int i = 0;
    while (i < TORSO_KEYS - 2 && y > k[i + 1].y) i++;
    float t = (y - k[i].y) / (k[i + 1].y - k[i].y);
    TorsoKey r;
    r.y = y;
    r.w = lerpf(k[i].w, k[i + 1].w, t);
    r.d = lerpf(k[i].d, k[i + 1].d, t);
    r.bust = lerpf(k[i].bust, k[i + 1].bust, t);
    r.belly = lerpf(k[i].belly, k[i + 1].belly, t);
    r.butt = lerpf(k[i].butt, k[i + 1].butt, t);
    return r;
}

/* A soft dome over (angle, height): 1 at the centre, easing to 0 with zero slope at its edge.
 * Separate radii above and below make a teardrop: a long gentle slope on top, a rounder
 * fuller underside. */
static float dome(float th, float y, float thC, float aR, float yC, float rUp, float rDown, float roundLow)
{
    float u = wrap_pi(th - thC) / aR;
    float v = (y - yC) / (y > yC ? rUp : rDown);
    float r2 = u * u + v * v;
    if (r2 >= 1.0f) return 0.0f;
    /* 1 - smoothstep(r^2): round, sphere-like top (no apex) that eases out to zero slope at
     * the edge, so the shape blends into the surrounding surface */
    float f = 1.0f - r2 * r2 * (3.0f - 2.0f * r2);
    /* big shapes: the lower half turns towards a sphere's profile, so it curves under into
     * a crease rather than ending in a flat-bottomed slab */
    if (y < yC && roundLow > 0.0f) f = lerpf(f, sqrtf(1.0f - r2), roundLow * smooth01(-v * 1.5f));
    return f;
}

/* max() with a rounded corner, so overlapping domes merge without a crease */
static float smax(float a, float b, float k)
{
    float h = fmaxf(k - fabsf(a - b), 0.0f) / k;
    return fmaxf(a, b) + h * h * k * 0.25f;
}

/* Two domes either side of a centre line, plus a shallower bridge so they read as one mass
 * under clothing with only a slight dip between them. */
static float dome_pair(float th, float y, float centre, float offset, float aR, float yC, float rUp, float rDown, float roundLow)
{
    float l = dome(th, y, centre - offset, aR, yC, rUp, rDown, roundLow);
    float r = dome(th, y, centre + offset, aR, yC, rUp, rDown, roundLow);
    float m = dome(th, y, centre, aR * 1.3f, yC, rUp, rDown, roundLow) * 0.8f;
    return smax(smax(l, r, 0.2f), m, 0.3f);
}

/* th: 0 = +X (left side), PI/2 = front */
static Vector3 torso_point_angle(const Body *b, const TorsoKey *p, float th, float mul)
{
    float cx = cosf(th), sz = sinf(th);
    float x = p->w * cx, z = p->d * sz;
    float front = fmaxf(0.0f, sz);
    z += b->belly * p->belly * front * front;
    /* bust and glutes: pairs of soft domes pushed out along the body's normal */
    float push = 0.0f;
    if (b->bustAmt > 0.0f)
        push += b->bustAmt * dome_pair(th, p->y, PI_F * 0.5f, 0.47f * (0.5f + 0.5f * b->bustSpread), 0.50f * b->bustSpread,
                                       b->bustY, b->bustUp, b->bustDown, b->bustRound);
    if (b->butt > 0.0f)
        push += b->butt * dome_pair(th, p->y, -PI_F * 0.5f, 0.45f * (0.5f + 0.5f * b->buttSpread), 0.74f * b->buttSpread,
                                    b->buttY, b->buttUp, b->buttDown, 0.0f);
    if (push > 0.0f) {
        float nx = cx * p->d, nz = sz * p->w;
        float nl = sqrtf(nx * nx + nz * nz);
        x += push * nx / nl * 0.6f;   /* mostly forward/back, a little to the side */
        z += push * nz / nl;
    }
    return v3(x * mul, p->y, z * mul);
}

static Vector3 torso_point(const Body *b, const TorsoKey *p, int i, int n, float mul)
{
    return torso_point_angle(b, p, TAU_F * (float)i / (float)n, mul);
}

static float hem_radius(const HemGeo *g, float y, float th)
{
    if (y > g->topY || y < g->botY) return 0.0f;
    float t = (g->topY - y) / fmaxf(g->topY - g->botY, 1e-4f);
    float tf = smooth01(t * 1.1f);
    float w = lerpf(g->topW, g->botW, tf), d = lerpf(g->topD, g->botD, tf);
    float c = cosf(th) / w, s = sinf(th) / d;
    return 1.0f / sqrtf(c * c + s * s);
}

static float torso_polar_radius(const Body *b, const TorsoKey *tk, float th, float mul);

/* How far along (dx, dz) from the body axis a ray at height y leaves the upper arms (each a circle of
 * radius r round the line from the shoulder to the elbow; above the shoulder joint, a ball). */
static float arms_exit(const Body *b, float y, float dx, float dz, float r)
{
    float best = 0.0f;
    for (int side = 0; side < 2; side++) {
        const Vector3 S = b->shoulderJ[side], E = b->elbowJ[side];
        float cx, rr = r;
        if (y >= S.y) {
            cx = S.x;
            rr = sqrtf(fmaxf(0.0f, r * r - (y - S.y) * (y - S.y)));
            if (rr <= 0.0f) continue;
        } else {
            cx = S.x + (E.x - S.x) * fminf((S.y - y) / (S.y - E.y), 1.3f);
        }
        const float a = dx * dx + dz * dz, bq = dx * cx, disc = bq * bq - a * (cx * cx - rr * rr);
        if (disc >= 0.0f) best = fmaxf(best, (bq + sqrtf(disc)) / a);
    }
    return best;
}

/* The capelet's rows: from a little up the neck down to its hem. Each row is pulled taut round what
 * it has to clear (the clothed torso, bust included, and the upper arms): the convex outline of all
 * of it, so it bridges from the chest to the arms instead of dipping between them. It flares a
 * little towards the hem and is never narrower than the row above (cloth hangs). */
static void capelet_shape(Body *b, const Outfit *o, float len, bool hood)
{
    const float s = b->s;
    static const float T[CAP_ROWS] = { 0.0f, 0.04f, 0.09f, 0.15f, 0.22f, 0.3f, 0.38f, 0.47f, 0.57f, 0.68f, 0.82f, 1.0f };
    const float yTop = b->neckBaseY + 0.006f * s, yBot = b->shoulderY - fmaxf(len, 0.06f) * s;
    const float sleeve = o->sleeve > 0.02f && o->sleeveStart <= 0.0f ? o->sleeveMul : 1.0f;
    const float armR = b->uR * 1.15f * sleeve + 0.008f * s, pad = 0.01f * s;
    enum { A = CAP_ANGLES };
    b->capN = CAP_ROWS;
    for (int r = 0; r < CAP_ROWS; r++) {
        const float y = lerpf(yTop, yBot, T[r]);
        const TorsoKey tk = torso_eval(b->tk, y);
        float px[A], pz[A];
        for (int a = 0; a < A; a++) {
            const float th = TAU_F * (float)a / (float)A;
            float need = y < b->tk[TORSO_KEYS - 1].y ? torso_polar_radius(b, &tk, th, b->clothMul + 0.05f) + pad : 0.0f;
            /* a hood lying down covers the shoulders, and lower down only the back */
            if (!hood || y > b->shoulderY - 0.07f * s) need = fmaxf(need, arms_exit(b, y, cosf(th), sinf(th), armR) + pad);
            need = fmaxf(need, b->neckR * 1.45f);
            px[a] = need * cosf(th);
            pz[a] = need * sinf(th);
        }
        /* convex hull of the points (Andrew's monotone chain, on indices sorted by x) */
        int idx[A], hull[2 * A], h = 0;
        for (int a = 0; a < A; a++) idx[a] = a;
        for (int i = 1; i < A; i++)
            for (int j = i; j > 0 && (px[idx[j]] < px[idx[j - 1]] || (px[idx[j]] == px[idx[j - 1]] && pz[idx[j]] < pz[idx[j - 1]])); j--) {
                int t = idx[j]; idx[j] = idx[j - 1]; idx[j - 1] = t;
            }
#define CROSS(o_, a_, b_) ((px[a_] - px[o_]) * (pz[b_] - pz[o_]) - (pz[a_] - pz[o_]) * (px[b_] - px[o_]))
        for (int i = 0; i < A; i++) {
            while (h >= 2 && CROSS(hull[h - 2], hull[h - 1], idx[i]) <= 0.0f) h--;
            hull[h++] = idx[i];
        }
        for (int i = A - 2, lo = h + 1; i >= 0; i--) {
            while (h >= lo && CROSS(hull[h - 2], hull[h - 1], idx[i]) <= 0.0f) h--;
            hull[h++] = idx[i];
        }
#undef CROSS
        h--;   /* the last point is the first again */
        const float fl = hood ? 1.0f : 1.0f + 0.1f * smooth01((T[r] - 0.25f) / 0.75f);
        for (int a = 0; a < A; a++) {
            /* where the ray at this angle leaves the hull */
            const float th = TAU_F * (float)a / (float)A, dx = cosf(th), dz = sinf(th);
            float best = 0.0f;
            for (int e = 0; e < h; e++) {
                const float ax = px[hull[e]], az = pz[hull[e]], ex = px[hull[e + 1]] - ax, ez = pz[hull[e + 1]] - az;
                const float den = dx * ez - dz * ex;
                if (fabsf(den) < 1e-9f) continue;
                const float t = (ax * ez - az * ex) / den, u = (ax * dz - az * dx) / den;
                if (t > 0.0f && u >= -1e-4f && u <= 1.0f + 1e-4f) best = fmaxf(best, t);
            }
            float rr = fmaxf(best, sqrtf(px[a] * px[a] + pz[a] * pz[a])) * fl;
            if (r > 0 && !hood) rr = fmaxf(rr, b->capR[r - 1][a]);   /* cloth hangs; a hood lies on the back */
            b->capR[r][a] = rr;
        }
        b->capY[r] = y;
    }
}

/* how far the side of a hood (lying down) is at the back: 0 at the front and sides, 1 at the back */
static float hood_back(float th) { return smooth01((-sinf(th) - 0.15f) / 0.75f); }

/* where the hood ends at angle th: a rounded U down the back, over the shoulders at the sides,
 * rising a little at the front ends */
static float hood_bottom(const Body *b, float th)
{
    const float u = sinf(PI_F * 0.5f * fminf(1.0f, hood_back(th) * 1.5f));
    const float front = smooth01((sinf(th) - 0.3f) / 0.7f);
    return lerpf(b->capSideY, b->capY[b->capN - 1], sqrtf(u)) + 0.03f * b->s * front;
}

/* the shape's radius at height y (within its rows) in direction th */
static float cap_shape_radius(const Body *b, float y, float th)
{
    y = clampf(y, b->capY[b->capN - 1], b->capY[0]);
    int i = 0;
    while (i < b->capN - 2 && y < b->capY[i + 1]) i++;
    const float t = (b->capY[i] - y) / fmaxf(b->capY[i] - b->capY[i + 1], 1e-5f);
    float u = th / TAU_F * (float)CAP_ANGLES;
    u -= floorf(u / (float)CAP_ANGLES) * (float)CAP_ANGLES;
    const int a0 = (int)u % CAP_ANGLES, a1 = (a0 + 1) % CAP_ANGLES;
    const float f = u - floorf(u);
    return lerpf(lerpf(b->capR[i][a0], b->capR[i][a1], f), lerpf(b->capR[i + 1][a0], b->capR[i + 1][a1], f), t);
}

/* the capelet's (or the hood's) radius at height y in direction th, or 0 above or below it */
static float capelet_radius(const Body *b, float y, float th)
{
    if (b->capN < 2 || y > b->capY[0] || y < b->capY[b->capN - 1]) return 0.0f;
    float r = cap_shape_radius(b, y, th);
    if (b->capHood) {
        const float bot = hood_bottom(b, th);
        if (y < bot - 1e-5f) return 0.0f;
        const float v = clampf((b->capY[0] - y) / fmaxf(b->capY[0] - bot, 1e-4f), 0.0f, 1.0f);
        /* folded thick round the neck; at the back, the hood itself bulging out */
        r += 0.012f * b->s * (1.0f - v) + 0.06f * b->s * hood_back(th) * powf(sinf(PI_F * fminf(v * 1.1f, 1.0f)), 0.7f);
    }
    return r;
}

static void compute_body(const CharacterDesc *d, Body *b)
{
    memset(b, 0, sizeof *b);
    const float s = d->height / 1.75f;
    const float fem = d->femininity, bu = d->build, mu = d->muscle;
    const Outfit *o = &d->outfit;
    b->s = s;

    /* long legs, short torso, big head */
    b->ankleY = 0.07f * s;
    b->hipY = 0.95f * s * d->legRatio;
    b->kneeY = b->ankleY + (b->hipY - b->ankleY) * 0.48f;
    b->pelvisY = b->hipY + 0.035f * s;
    b->waistY = b->hipY + 0.17f * s;
    b->spineY = b->waistY - 0.025f * s;
    b->chestY = b->waistY + 0.13f * s;
    b->shoulderY = b->hipY + 0.44f * s;
    b->neckBaseY = b->shoulderY + 0.03f * s;
    b->headJointY = b->shoulderY + 0.10f * s;

    b->shoulderHalf = 0.17f * s * d->shoulders;
    b->chestHalf = 0.135f * s * (0.5f + 0.5f * d->shoulders) * (1.0f + bu * 0.15f);
    b->chestDepth = 0.085f * s * (1.0f + bu * 0.22f + mu * 0.10f);
    b->waistHalf = 0.108f * s * d->waist;
    b->waistDepth = 0.078f * s * (0.6f + 0.4f * d->waist);
    b->hipHalf = 0.145f * s * d->hips * (1.0f + 0.08f * (fmaxf(d->glutes, 1.0f) - 1.0f));
    b->hipDepth = 0.088f * s * (0.6f + 0.4f * d->hips);
    {
        /* past the usual range the shape grows in every direction and sits a little lower, so
         * it stays round instead of turning into a cone or a slab */
        const float bk = fminf(d->bust, 1.0f), big = fmaxf(0.0f, d->bust - 1.0f);
        b->bustAmt = (bk * 0.072f + big * 0.055f + d->muscle * (1.0f - fem) * 0.012f) * s;   /* bust, or pecs */
        b->bustSpread = 1.0f + 0.25f * big;
        b->bustRound = fminf(big * 0.5f, 1.0f) * 0.85f;
        b->bustY = b->waistY + (0.155f - 0.01f * big) * s;
        b->bustUp = (0.10f + bk * 0.02f + 0.03f * big) * s;
        b->bustDown = (0.04f + bk * 0.025f + 0.035f * big) * s;
    }
    b->belly = bu * bu * 0.045f * s;
    /* glutes: a tall, wide, gentle swell from the small of the back down to the crease */
    {
        const float g = fmaxf(d->glutes, 1.0f), big = g - 1.0f;
        b->butt = (0.014f + fem * 0.024f + bu * 0.012f) * s * g;
        b->buttSpread = 1.0f + 0.15f * big;
        b->buttY = b->hipY - 0.015f * s;
        b->buttUp = (0.17f + 0.015f * big) * s;
        /* the torso loft ends at hipY - 0.08: stay above it so the underside curves into the
         * crease instead of being cut off flat (bigger glutes grow up and out instead) */
        b->buttDown = 0.062f * s;
    }
    b->neckR = 0.036f * s * (1.0f + mu * 0.3f + bu * 0.12f);

    b->uR = 0.033f * s * (1.0f + bu * 0.35f + mu * 0.4f);
    b->elbowR = 0.025f * s * (1.0f + bu * 0.20f + mu * 0.10f);
    b->foreR = 0.029f * s * (1.0f + bu * 0.25f + mu * 0.35f);
    b->wristR = 0.019f * s * (1.0f + bu * 0.10f);
    /* bigger glutes come with a fuller frame: thicker thighs, knees and calves */
    const float gBig = fmaxf(d->glutes, 1.0f) - 1.0f;
    b->thighR = 0.072f * s * (1.0f + bu * 0.30f + mu * 0.10f) * (0.75f + 0.25f * d->hips) * (1.0f + 0.15f * gBig);
    b->kneeR = 0.042f * s * (1.0f + bu * 0.15f) * (1.0f + 0.05f * gBig);
    b->calfR = 0.048f * s * (1.0f + bu * 0.20f + mu * 0.15f) * (1.0f + 0.09f * gBig);
    /* Under the glutes the thigh is about two thirds as deep (front to back) as the hips
     * plus glutes, so the glutes flow into it instead of sitting on a thin leg. The front of
     * the thigh stays put; the extra depth goes to the back. */
    b->thighBack = fmaxf(b->thighR * 0.98f, 0.66f * (2.0f * b->hipDepth + b->butt) - b->thighR);
    b->ankleR = 0.025f * s;
    b->legX = fmaxf(b->hipHalf - b->thighR * 0.95f, b->thighR * 0.85f);

    float hs = s * d->headScale;
    b->head.hw = 0.108f * hs;
    b->head.hh = 0.148f * hs;
    b->head.hd = 0.122f * hs;
    b->head.jaw = d->jaw;
    b->head.chin = d->chin;
    b->head.chinTaper = lerpf(0.84f, 0.70f, d->femininity);
    b->head.c = v3(0.0f, b->headJointY + b->head.hh * 0.72f, 0.012f * s);

    b->clothMul = outfit_body_mul(o);
    b->pantsT = o->pants ? o->pantsLen : -1.0f;
    b->bootT = o->barefoot ? 2.0f : 1.0f - o->bootHeight;
    b->bootCuffs = o->bootCuffs && !o->barefoot;
    torso_keys(b, b->tk);
    {
        /* how deep the glute sits behind the thigh's centre line at its fullest; the top of the
         * thigh's back follows the glute's underside from there down to the fold */
        TorsoKey gk = torso_eval(b->tk, b->buttY);
        float best = 1e9f, depth = 0.0f;
        for (int i = 0; i <= 96; i++) {
            Vector3 q = torso_point_angle(b, &gk, -PI_F * (float)i / 96.0f, 1.0f);
            float dx = fabsf(q.x - b->legX);
            if (dx < best) { best = dx; depth = -q.z; }
        }
        b->thighPeak = fmaxf(b->thighBack, depth * 1.01f);   /* just outside it: below the peak the thigh is the visible surface */
        b->foldDrop = (0.10f + 0.025f * gBig) * s;
    }

    /* skirts / coat tails / robes: each successive hem sits outside the previous one */
    b->hemCount = o->hemCount;
    float growW = 1.0f;
    for (int i = 0; i < o->hemCount; i++) {
        const Hem *h = &o->hems[i];
        HemGeo *g = &b->hem[i];
        g->topY = h->fromWaist ? belt_y(b, o) - 0.01f * s : b->hipY + 0.05f * s;
        g->botY = b->hipY - h->len * (b->hipY - b->ankleY);
        /* an outer layer starts no lower than the one beneath it (just under the belt), so a
         * skirt never shows between the waist and the top of a coat's tails */
        if (i > 0 && b->hem[i - 1].topY > g->topY) g->topY = b->hem[i - 1].topY - 0.025f * s;
        float needW = fmaxf(b->hipHalf * 1.06f, b->legX + b->thighR * 1.12f);
        float needD = fmaxf(b->hipDepth * 1.05f + b->butt, b->thighR * 1.15f);
        TorsoKey tk = torso_eval(b->tk, g->topY);
        g->topW = tk.w * (b->clothMul + 0.03f) * growW;
        g->topD = (tk.d + b->butt * tk.butt * 0.6f) * (b->clothMul + 0.03f) * growW;
        g->botW = needW * h->flare * growW;
        g->botD = needD * h->flare * growW;
        if (i > 0) {   /* make sure an outer hem contains the inner one at the same height */
            const HemGeo *in = &b->hem[i - 1];
            float probe = fmaxf(g->botY, in->botY);
            float rin = hem_radius(in, probe, 0.0f), rinD = hem_radius(in, probe, PI_F * 0.5f);
            g->botW = fmaxf(g->botW, rin * 1.12f);
            g->botD = fmaxf(g->botD, rinD * 1.12f);
            g->topW = fmaxf(g->topW, hem_radius(in, g->topY, 0.0f) * 1.06f);
            g->topD = fmaxf(g->topD, hem_radius(in, g->topY, PI_F * 0.5f) * 1.06f);
        }
        growW = 1.04f;
    }

    b->beltMul = b->clothMul + 0.035f;
    for (int i = 0; i < o->hemCount; i++) if (o->hems[i].fromWaist) b->beltMul += 0.02f;

    /* arms hang slightly out to the side, just enough to clear the hips (and skirts) */
    b->upperLen = 0.28f * s;
    b->foreLen = 0.245f * s;
    b->handLen = 0.15f * s;
    float sx = b->shoulderHalf - b->uR * 0.6f;
    float sy = b->shoulderY - b->uR * 0.9f;
    float armL = b->upperLen + b->foreLen;
    float elbowNeed = b->waistHalf * 1.05f + b->elbowR + 0.012f * s;
    float wristNeed = b->hipHalf * 1.05f + b->wristR + 0.018f * s;
    for (int i = 0; i < b->hemCount; i++) {
        float r = hem_radius(&b->hem[i], sy - armL, 0.0f);
        if (r > 0.0f) wristNeed = fmaxf(wristNeed, r + b->wristR + 0.015f * s);
    }
    float sa = fmaxf((elbowNeed - sx) / b->upperLen, (wristNeed - sx) / armL);
    sa = clampf(sa, 0.07f, 0.42f);
    b->armAngle = asinf(sa);

    for (int side = 0; side < 2; side++) {
        float sg = side_sign(side);
        Vector3 dir = v3(sg * sa, -cosf(b->armAngle), 0.0f);
        b->clavJ[side] = v3(sg * 0.03f * s, b->shoulderY - 0.02f * s, 0.0f);
        b->shoulderJ[side] = v3(sg * sx, sy, 0.0f);
        b->elbowJ[side] = vadd(b->shoulderJ[side], vmul(dir, b->upperLen));
        b->wristJ[side] = vadd(b->shoulderJ[side], vmul(dir, armL));
        b->hipJ[side] = v3(sg * b->legX, b->hipY, 0.0f);
        b->kneeJ[side] = v3(sg * b->legX, b->kneeY, 0.0f);
        b->ankleJ[side] = v3(sg * b->legX, b->ankleY, 0.0f);
    }
    if (o->capelet) {
        capelet_shape(b, o, o->capeletLen, false);
    } else if (o->hood) {
        capelet_shape(b, o, 0.27f, true);
        b->capHood = true;
        b->capSideY = b->shoulderY - 0.05f * s;
    }
}

static void build_skeleton(const Body *b, Skeleton *sk)
{
    skeleton_init_humanoid(sk);
    skeleton_set_joint(sk, BONE_ROOT, v3(0, 0, 0));
    skeleton_set_joint(sk, BONE_PELVIS, v3(0, b->pelvisY, 0));
    skeleton_set_joint(sk, BONE_SPINE, v3(0, b->spineY, 0));
    skeleton_set_joint(sk, BONE_CHEST, v3(0, b->chestY, 0));
    skeleton_set_joint(sk, BONE_NECK, v3(0, b->neckBaseY, 0));
    skeleton_set_joint(sk, BONE_HEAD, v3(0, b->headJointY, 0.005f * b->s));
    for (int side = 0; side < 2; side++) {
        skeleton_set_joint(sk, CLAV[side], b->clavJ[side]);
        skeleton_set_joint(sk, UPPER[side], b->shoulderJ[side]);
        skeleton_set_joint(sk, FORE[side], b->elbowJ[side]);
        skeleton_set_joint(sk, HANDB[side], b->wristJ[side]);
        skeleton_set_joint(sk, THIGH[side], b->hipJ[side]);
        skeleton_set_joint(sk, SHIN[side], b->kneeJ[side]);
        skeleton_set_joint(sk, FOOTB[side], b->ankleJ[side]);
    }
    skeleton_finalize(sk);
}

/* ======================================================================= cover layers */

#define MAX_LAYERS 14
/* A layer can be open at the front of the torso: a V (a neckline, an open vest) with its point at
 * notchY, widening to notchW either side of the centre line at notchTop (see build_torso); or, with
 * notchBase 1, a straight band that wide all the way down (a top open over a shirt). */
typedef struct Layer { float t0, t1, mul, flare; Color col; float notchY, notchTop, notchW, notchBase; int partOf; } Layer;
typedef struct Cover { Color base; int n; Layer l[MAX_LAYERS]; } Cover;
/* side: which side of t the ring belongs to when a layer boundary doubles it into a step (-1: below, 1: above) */
typedef struct Sample { float t, mul; Color col; int side; } Sample;

static void cover_add(Cover *c, float t0, float t1, Color col, float mul, float flare)
{
    if (c->n < MAX_LAYERS) c->l[c->n++] = (Layer){ t0, t1, mul, flare, col, .partOf = -1 };
}

/* the last layer added is open at the front: a V (base 0) or a straight band (base 1) */
static void cover_notch(Cover *c, float apexY, float topY, float halfW, float base)
{
    if (c->n == 0) return;
    Layer *L = &c->l[c->n - 1];
    L->notchY = apexY;
    L->notchTop = topY;
    L->notchW = halfW;
    L->notchBase = base;
}

/* later layers are drawn on top; thickness is the max of all layers present. */
static void cover_eval(const Cover *c, float t, Color *col, float *mul)
{
    *col = c->base;
    *mul = 1.0f;
    for (int i = 0; i < c->n; i++) {
        const Layer *L = &c->l[i];
        if (t < L->t0 || t > L->t1) continue;
        *col = L->col;
        float f = (L->t1 > L->t0) ? (t - L->t0) / (L->t1 - L->t0) : 0.0f;
        float m = L->mul + L->flare * f;
        if (m > *mul) *mul = m;
    }
}

/* Ring parameters along a part: shape keys + every layer boundary (doubled into a step). */
static int cover_samples(const Cover *c, const float *keys, int nk, float tMin, float tMax, Sample *out, int maxOut)
{
    float ts[192];
    int n = 0;
    ts[n++] = tMin;
    ts[n++] = tMax;
    for (int i = 0; i < nk && n < 160; i++) if (keys[i] > tMin && keys[i] < tMax) ts[n++] = keys[i];
    for (int i = 0; i < c->n && n < 190; i++) {
        if (c->l[i].t0 > tMin && c->l[i].t0 < tMax) ts[n++] = c->l[i].t0;
        if (c->l[i].t1 > tMin && c->l[i].t1 < tMax) ts[n++] = c->l[i].t1;
    }
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0 && ts[j] < ts[j - 1]; j--) { float t = ts[j]; ts[j] = ts[j - 1]; ts[j - 1] = t; }
    }
    int u = 0;
    for (int i = 0; i < n; i++) if (u == 0 || ts[i] - ts[u - 1] > 2e-4f) ts[u++] = ts[i];
    n = u;

    const float eps = 1e-4f;
    int m = 0;
    for (int i = 0; i < n && m < maxOut - 1; i++) {
        Color ca, cb;
        float ma, mb;
        cover_eval(c, ts[i] - eps, &ca, &ma);
        cover_eval(c, ts[i] + eps, &cb, &mb);
        if (i == 0) {
            out[m++] = (Sample){ ts[i], mb, cb, 1 };
        } else if (i == n - 1) {
            out[m++] = (Sample){ ts[i], ma, ca, -1 };
        } else if (!col_eq(ca, cb) || fabsf(ma - mb) > 1e-4f) {
            out[m++] = (Sample){ ts[i], ma, ca, -1 };
            out[m++] = (Sample){ ts[i], mb, cb, 1 };
        } else {
            out[m++] = (Sample){ ts[i], mb, cb, 1 };
        }
    }
    return m;
}

static Color strip_color(const Cover *c, const Sample *a, const Sample *b)
{
    if (b->t - a->t < 1e-5f) return (a->mul >= b->mul) ? a->col : b->col;   /* step face */
    Color col;
    float m;
    cover_eval(c, 0.5f * (a->t + b->t), &col, &m);
    return col;
}

/* ======================================================================= torso */

static Skin torso_skin(const Body *b, Vector3 p)
{
    const float s = b->s;
    Skin sk;
    if (p.y <= b->pelvisY)      sk = skin_one(BONE_PELVIS);
    else if (p.y <= b->spineY)  sk = skin_two(BONE_PELVIS, BONE_SPINE, smooth01((p.y - b->pelvisY) / (b->spineY - b->pelvisY)));
    else if (p.y <= b->chestY)  sk = skin_two(BONE_SPINE, BONE_CHEST, smooth01((p.y - b->spineY) / (b->chestY - b->spineY)));
    else                        sk = skin_one(BONE_CHEST);

    /* outer shoulder area follows the clavicles so shrugs and raised arms pull it along */
    if (p.y > b->shoulderY - 0.06f * s) {
        float f = smoothstepf(0.45f, 1.0f, fabsf(p.x) / b->shoulderHalf) * 0.7f *
                  smoothstepf(b->shoulderY - 0.06f * s, b->shoulderY, p.y);
        if (f > 0.0f) sk = skin_mix(sk, skin_one(p.x > 0.0f ? BONE_SHOULDER_L : BONE_SHOULDER_R), f);
    }
    if (p.y > b->neckBaseY - 0.005f * s) sk = skin_mix(sk, skin_one(BONE_NECK), 0.4f);
    return sk;
}

static float belt_mul(const Body *b) { return b->beltMul; }

/* Where the torso garments start and end. A bikini top covers the bust and no more, a crop top
 * stops under it, a vest goes down to the waist (or to the belt, when it's slung low). */
static float crop_bottom(const Body *b) { return fminf(b->waistY + 0.075f * b->s, b->bustY - b->bustDown * 0.85f); }
static float neck_top(const Body *b) { return b->shoulderY + 0.02f * b->s; }

static void build_torso(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    const float s = b->s;
    const TorsoKey *k = b->tk;
    float yMin = k[0].y, yMax = k[TORSO_KEYS - 1].y;
    const float beltY = belt_y(b, o);
    const float topY = neck_top(b);
    const float crop0 = crop_bottom(b);

    Cover cv = { .base = d->skin };
    if (o->stockings && o->stockingTop >= 0.98f) cover_add(&cv, yMin - 1.0f, b->hipY - 0.02f * s, o->stockingCol, 1.015f, 0.0f);   /* tights */
    if (o->pants) cover_add(&cv, yMin - 1.0f, beltY + 0.02f * s, o->pantsCol, 1.03f, 0.0f);
    const bool fullTop = o->topStyle == TOP_SHIRT || o->topStyle == TOP_LONG || o->topStyle == TOP_MIDRIFF;
    if (o->undershirt) cover_add(&cv, fullTop ? b->waistY - 0.03f * s : crop0, yMax + 1.0f, o->undershirtCol, fmaxf(1.01f, o->topMul - 0.01f), 0.0f);
    const bool beltUnder = o->belt && !o->sash && o->beltUnder && o->undershirt;
    if (beltUnder) cover_add(&cv, beltY - 0.022f * s, beltY + 0.022f * s, o->beltCol, fmaxf(1.01f, o->topMul - 0.005f), 0.0f);
    switch (o->topStyle) {
    case TOP_SHIRT:   cover_add(&cv, b->waistY - 0.03f * s, yMax + 1.0f, o->top, o->topMul, 0.0f); break;
    case TOP_LONG:    cover_add(&cv, yMin - 1.0f, yMax + 1.0f, o->top, o->topMul, 0.0f); break;
    case TOP_MIDRIFF: cover_add(&cv, crop0, yMax + 1.0f, o->top, o->topMul, 0.0f); break;
    case TOP_CROP:    cover_add(&cv, crop0, b->shoulderY - 0.03f * s, o->top, o->topMul, 0.0f); break;
    case TOP_BANDEAU: cover_add(&cv, b->bustY - b->bustDown * 0.95f, b->bustY + b->bustUp * 0.6f, o->top, o->topMul, 0.0f); break;
    default: break;
    }
    if (o->neckline > 0.01f && fullTop) {
        cover_notch(&cv, topY - o->neckline * (topY - b->waistY), topY, 0.065f * s, 0.0f);
    } else if (o->undershirt && fullTop && !o->vest) {   /* open down the front over the shirt, to the belt (or past one under it) */
        const float y0 = o->topStyle == TOP_MIDRIFF ? crop0 + 0.01f * s
                       : beltUnder ? beltY - 0.03f * s : beltY + (o->sash || o->belt ? 0.02f : 0.0f) * s;
        cover_notch(&cv, y0, topY, lerpf(0.034f, 0.11f, o->frontGap) * s, 1.0f);
    }
    if (o->vest) {
        const float v0 = o->vestShort ? crop0 : beltY - 0.045f * s, v1 = b->shoulderY + 0.012f * s;
        cover_add(&cv, v0, v1, o->vestCol, o->vestMul, 0.0f);
        if (o->vestOpen > 0.01f) {
            cover_notch(&cv, v1 - o->vestOpen * (v1 - (v0 + 0.02f * s)), v1, 0.09f * s, 0.0f);
        }
    }
    if (o->sash) cover_add(&cv, beltY - 0.03f * s, beltY + 0.028f * s, o->sashCol, belt_mul(b) + 0.01f, 0.0f);
    else if (o->belt && !beltUnder) cover_add(&cv, beltY - 0.022f * s, beltY + 0.022f * s, o->beltCol, belt_mul(b), 0.0f);
    if (beltUnder) {   /* the top itself thick at the waist, over the skirts' waistbands where a belt would be */
        int top = -1;
        for (int i = 0; i < cv.n; i++) if (col_eq(cv.l[i].col, o->top) && cv.l[i].notchW > 0.0f) top = i;
        cover_add(&cv, beltY - 0.022f * s, beltY + 0.022f * s, o->top, belt_mul(b), 0.0f);
        cv.l[cv.n - 1].partOf = top;
    }

    /* shape keys plus dense rows through the bust and glutes so they stay round */
    float keyY[TORSO_KEYS + 124];
    int nk = 0;
    for (int i = 0; i < TORSO_KEYS; i++) keyY[nk++] = k[i].y;
    if (b->bustAmt > 0.004f * s) {
        const float y0 = b->bustY - b->bustDown - 0.01f * s, y1 = b->bustY + b->bustUp;
        const float step = fmaxf(0.013f * s, (y1 - y0) / 24.0f);
        for (float y = y0; y < y1 && nk < TORSO_KEYS + 26; y += step) keyY[nk++] = y;
    }
    {
        const float y0 = b->buttY - b->buttDown - 0.01f * s, y1 = b->buttY + b->buttUp;
        const float step = fmaxf(0.016f * s, (y1 - y0) / 24.0f);
        for (float y = y0; y < y1 && nk < TORSO_KEYS + 54; y += step) keyY[nk++] = y;
    }
    Sample smp[160];
    int ns = cover_samples(&cv, keyY, nk, yMin, yMax, smp, 160);

    const int N = TORSO_SEGS;
    for (int r = 0; r < ns; r++) {
        TorsoKey p = torso_eval(k, smp[r].t);
        for (int i = 0; i < N; i++) {
            Vector3 v = torso_point(b, &p, i, N, smp[r].mul);
            g_pts[r * N + i] = v;
            g_skins[r * N + i] = torso_skin(b, v);
        }
    }
    for (int r = 0; r < ns - 1; r++) {
        const Color c = strip_color(&cv, &smp[r], &smp[r + 1]);
        for (int i = 0; i < N; i++) g_cols[r * N + i] = c;
    }
    const int first = mb->count;
    mb_grid(mb, g_pts, g_skins, N, ns, true, g_cols, d->skin);
    /* belts and sashes are meant to sit on top of skirts' waistbands: not "body" for clip tests */
    if (o->sash || (o->belt && !beltUnder)) {
        float lo = beltY - (o->sash ? 0.03f : 0.022f) * s - 1e-4f, hi = beltY + (o->sash ? 0.028f : 0.022f) * s + 1e-4f;
        for (int i = first; i < mb->count; i++) if (mb->pos[i].y >= lo && mb->pos[i].y <= hi) mb->tag[i] = MB_TAG_OTHER;
    }
    mb_cap(mb, &g_pts[0], &g_skins[0], N, smp[0].col);
    mb_cap(mb, &g_pts[(ns - 1) * N], &g_skins[(ns - 1) * N], N, smp[ns - 1].col);

    if (o->belt && !o->sash) {
        TorsoKey p = torso_eval(k, beltY);
        Vector3 f = torso_point(b, &p, N / 4, N, belt_mul(b));
        Vector3 c = v3(0.0f, beltY, f.z + 0.004f * s);
        unsigned char tag = mb->curTag;
        mb->curTag = MB_TAG_OTHER;   /* sits over skirt waistbands by design */
        mb_box(mb, c, v3(0.018f * s, 0.015f * s, 0.006f * s), v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1),
               o->buckleCol, torso_skin(b, c));
        mb->curTag = tag;
    }

    /* A V opening in a garment: a patch in whatever is underneath (skin, or the layer below),
     * laid just over the garment. Its edges are straight lines between exact points, so they
     * stay clean however coarse the torso's columns are. */
    for (int li = 0; li < cv.n; li++) {
        const Layer *L = &cv.l[li];
        if (L->notchW <= 0.0f) continue;
        /* a row wherever the garment has a ring, so the patch follows the same chords; colours
         * row by row, from what's under this layer (a shirt, a belt on it, skin) */
        Color col;
        float um;
        Cover under = cv;
        for (int i = 0; i < under.n; i++) if (i == li || under.l[i].partOf == li) under.l[i].t0 = 1e9f;   /* this layer taken away */
        cover_eval(&under, L->notchTop - 0.03f * s, &col, &um);
        /* a striped shirt underneath: a row at every stripe's edge, counted down from the neck */
        const bool shirt = o->undershirt && col_eq(col, o->undershirtCol);
        const bool striped = shirt && o->stripes;
        const float stripeH = 0.016f * s;
        float ys[240];
        int ROWS = 0;
        ys[ROWS++] = L->notchY;
        for (int i = 0; i < ns && ROWS < 168; i++)
            if (smp[i].t > ys[ROWS - 1] + 2e-4f && smp[i].t < L->notchTop - 2e-4f) ys[ROWS++] = smp[i].t;
        for (int i = 0; i < under.n && ROWS < 176; i++)
            for (int e = 0; e < 2; e++) {
                const float t = e ? under.l[i].t1 : under.l[i].t0;
                if (t > L->notchY + 2e-4f && t < L->notchTop - 2e-4f) ys[ROWS++] = t;
            }
        /* columns across: fractions of the half-width, from +1 to -1; pintucks add a thin line
         * either side of each pleat */
        float xs[32];
        bool line[32];
        int PTS = 0;
        const int TUCKS = shirt && o->pintucks ? 6 : 0;
        /* a wide band reaches round the chest: its columns are spread evenly in angle, not across,
         * so they stay close together where it curves away at the edges */
        const int across = L->notchW > 0.05f * s ? 13 : 5;
        const float A = L->notchW > 0.05f * s ? 1.15f : 0.6f;
        for (int c = 0; c < across; c++) xs[PTS++] = sinf(A * (1.0f - 2.0f * (float)c / (float)(across - 1))) / sinf(A);
        for (int t = 0; t < TUCKS; t++) {
            const float x = 0.75f - 1.5f * (float)t / (float)(TUCKS - 1), hw = 0.0016f * s / fmaxf(L->notchW, 1e-4f);
            xs[PTS++] = x + hw;
            xs[PTS++] = x - hw;
        }
        for (int i = 1; i < PTS; i++)
            for (int j = i; j > 0 && xs[j] > xs[j - 1]; j--) { float t = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = t; }
        for (int c = 0; c < PTS - 1; c++) {
            const float mid = 0.5f * (xs[c] + xs[c + 1]);
            line[c] = false;
            for (int t = 0; t < TUCKS; t++)
                if (fabsf(mid - (0.75f - 1.5f * (float)t / (float)(TUCKS - 1))) < 0.0016f * s / fmaxf(L->notchW, 1e-4f)) line[c] = true;
        }
        /* a wide band narrows to the neck at its top, as an open coat closes round it */
        const bool taper = L->notchBase > 0.5f && L->notchW > 0.04f * s;
        const float taperY = L->notchTop - 0.07f * s;
        if (taper)
            for (int i = 1; i < 8 && ROWS < 184; i++) ys[ROWS++] = lerpf(taperY, L->notchTop, (float)i / 8.0f);
        if (striped)
            for (float y = L->notchTop - stripeH; y > L->notchY + 2e-4f && ROWS < 236; y -= stripeH) ys[ROWS++] = y;
        ys[ROWS++] = L->notchTop;
        for (int i = 1; i < ROWS; i++)
            for (int j = i; j > 0 && ys[j] < ys[j - 1]; j--) { float t = ys[j]; ys[j] = ys[j - 1]; ys[j - 1] = t; }
        {
            int u = 1;
            for (int i = 1; i < ROWS; i++) if (ys[i] - ys[u - 1] > 2e-4f) ys[u++] = ys[i];
            ROWS = u;
        }
        unsigned char tag = mb->curTag;
        mb->curTag = MB_TAG_OTHER;
        for (int r = 0; r < ROWS; r++) {
            const float y = ys[r];
            const float f = (y - L->notchY) / fmaxf(L->notchTop - L->notchY, 1e-4f);
            const TorsoKey p = torso_eval(k, y);
            Color cc;
            float m, m2;
            cover_eval(&cv, y + 1e-4f, &cc, &m);
            cover_eval(&cv, y - 1e-4f, &cc, &m2);   /* at a step, the thicker side */
            m = fmaxf(m, m2);
            float hw = fminf(L->notchW * lerpf(f, 1.0f, L->notchBase), p.w * 0.95f);
            if (taper) hw = lerpf(hw, fminf(0.034f * s, hw), smoothstepf(taperY, L->notchTop, y));
            for (int c = 0; c < PTS; c++) {
                const float x = hw * xs[c];
                const Vector3 v = torso_point_angle(b, &p, acosf(clampf(x / p.w, -1.0f, 1.0f)), m + 0.02f);
                g_pts[r * PTS + c] = v;
                g_skins[r * PTS + c] = torso_skin(b, v);
            }
        }
        for (int r = 0; r < ROWS - 1; r++) {
            const float ym = 0.5f * (ys[r] + ys[r + 1]);
            const int band = (int)floorf((L->notchTop - ym) / stripeH);
            Color rc;
            cover_eval(&under, ym, &rc, &um);
            const bool onShirt = o->undershirt && col_eq(rc, o->undershirtCol);
            for (int c = 0; c < PTS - 1; c++)
                g_cols[r * (PTS - 1) + c] = onShirt && striped && (band & 1) ? o->stripeCol
                                          : onShirt && line[c] ? col_scale(rc, 0.84f) : rc;
        }
        mb_grid(mb, g_pts, g_skins, PTS, ROWS, false, g_cols, col);
        mb->curTag = tag;
    }

    /* Buttons down the front: on the shirt where the top is open over it, else on the top. */
    if (o->buttons && fullTop) {
        const bool band = o->undershirt && o->neckline <= 0.01f && !o->vest;
        if (band || (o->neckline < 0.05f && !o->vest)) {
            float y1 = topY - (o->collar ? 0.035f : 0.03f) * s;
            float y0 = o->topStyle == TOP_MIDRIFF ? crop0 + 0.015f * s : beltY + 0.035f * s;
            if (o->belt || o->sash) y0 = fmaxf(y0, beltY + 0.04f * s);
            const int n = (int)floorf((y1 - y0) / (0.042f * s)) + 1;
            unsigned char tag = mb->curTag;
            mb->curTag = MB_TAG_OTHER;
            for (int i = 0; i < n; i++) {
                const float y = y1 - (y1 - y0) * (float)i / (float)(n > 1 ? n - 1 : 1);
                const TorsoKey p = torso_eval(k, y);
                Color cc;
                float m;
                cover_eval(&cv, y, &cc, &m);
                const Vector3 v = torso_point_angle(b, &p, PI_F * 0.5f, m + (band ? 0.022f : 0.004f));
                mb_ellipsoid(mb, vadd(v, v3(0.0f, 0.0f, 0.0015f * s)), v3(0.0055f * s, 0.0055f * s, 0.0028f * s), 6, 4, -PI_F * 0.5f,
                             o->buttonCol, torso_skin(b, v));
            }
            mb->curTag = tag;
        }
    }
}

/* Thin straps from the top of a bikini top up round the neck. */
static void build_halter(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (o->topStyle != TOP_BANDEAU || !o->halter) return;
    const float s = b->s;
    const float y0 = b->bustY + b->bustUp * 0.6f - 0.012f * s, y1 = b->neckBaseY + 0.006f * s;
    for (int side = 0; side < 2; side++) {
        const float sg = side_sign(side);
        Vector3 pt[4];
        for (int j = 0; j < 4; j++) {
            const float f = (float)j / 3.0f, y = lerpf(y0, y1, f);
            TorsoKey tk = torso_eval(b->tk, y);
            const float th = PI_F * 0.5f - sg * lerpf(0.55f, 0.95f, f);
            pt[j] = torso_point_angle(b, &tk, th, lerpf(o->topMul + 0.012f, 1.014f, smoothstepf(0.0f, 0.5f, f)));
        }
        for (int j = 0; j < 3; j++) {
            Vector3 mid = vmul(vadd(pt[j], pt[j + 1]), 0.5f), dv = vsub(pt[j + 1], pt[j]);
            const float len = Vector3Length(dv);
            Vector3 ay = vmul(dv, 1.0f / len);
            Vector3 ax = Vector3Normalize(Vector3CrossProduct(ay, v3(0, 0, 1)));
            Vector3 az = Vector3Normalize(Vector3CrossProduct(ax, ay));
            mb_box(mb, mid, v3(0.0075f * s, len * 0.5f + 0.002f * s, 0.0032f * s), ax, ay, az, o->top, torso_skin(b, mid));
        }
    }
}

/* A band round the neck. */
static void build_choker(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (!o->choker) return;
    const float s = b->s;
    const int N = 10;
    const float ys[2] = { b->neckBaseY + 0.008f * s, b->neckBaseY + 0.03f * s };
    for (int r = 0; r < 2; r++) {
        for (int i = 0; i < N; i++) {
            float ph = TAU_F * ((float)i + 0.5f) / (float)N;
            float rad = b->neckR * 1.13f;
            g_pts[r * N + i] = v3(rad * cosf(ph), ys[r], 0.003f * s + rad * 1.05f * sinf(ph));
            g_skins[r * N + i] = skin_one(BONE_NECK);
        }
    }
    mb_grid(mb, g_pts, g_skins, N, 2, true, NULL, o->kind == OUTFIT_DANCER ? o->jewelCol : o->garterCol);
}

/* ======================================================================= neck & limbs */

static void build_neck(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const float s = b->s;
    const int N = 8;
    struct { float y, r, z; Skin sk; } nk[4] = {
        { b->shoulderY - 0.01f * s,     b->neckR * 1.05f, 0.0f,         skin_two(BONE_CHEST, BONE_NECK, 0.5f) },
        { b->neckBaseY + 0.02f * s,     b->neckR,         0.003f * s,   skin_one(BONE_NECK) },
        { b->headJointY,                b->neckR * 0.95f, 0.008f * s,   skin_two(BONE_NECK, BONE_HEAD, 0.5f) },
        { b->headJointY + 0.035f * s,   b->neckR * 0.9f,  0.012f * s,   skin_one(BONE_HEAD) },
    };
    for (int r = 0; r < 4; r++) {
        for (int i = 0; i < N; i++) {
            float ph = TAU_F * ((float)i + 0.5f) / (float)N;
            g_pts[r * N + i] = v3(nk[r].r * cosf(ph), nk[r].y, nk[r].z + nk[r].r * 1.05f * sinf(ph));
            g_skins[r * N + i] = nk[r].sk;
        }
    }
    mb_grid(mb, g_pts, g_skins, N, 4, true, NULL, d->skin);
}

/* rx: side radius, rz: front radius, rb: back radius (0 = same as rz) */
typedef struct LimbKey { float t, rx, rz, rb; } LimbKey;

static void limb_eval(const LimbKey *k, int n, float t, float *rx, float *rz, float *rb)
{
    int i = 0;
    float f = 0.0f;
    if (t <= k[0].t) { i = 0; f = 0.0f; }
    else if (t >= k[n - 1].t) { i = n - 2; f = 1.0f; }
    else {
        while (i < n - 2 && t > k[i + 1].t) i++;
        f = (t - k[i].t) / (k[i + 1].t - k[i].t);
    }
    *rx = lerpf(k[i].rx, k[i + 1].rx, f);
    *rz = lerpf(k[i].rz, k[i + 1].rz, f);
    *rb = lerpf(k[i].rb > 0.0f ? k[i].rb : k[i].rz, k[i + 1].rb > 0.0f ? k[i + 1].rb : k[i + 1].rz, f);
}

/* Tube from a to bEnd (param t: 0 at a, 1 at bEnd), blended between two bones around tJoint. */
/* rootBone (or -1): the top of the limb, up to rootT, also follows this parent bone, like the
 * hip area following the pelvis in a hand-weighted rig. */
static void build_limb(MeshBuilder *mb, Vector3 a, Vector3 bEnd, const LimbKey *keys, int nk,
                       float tMin, float tMax, float tJoint, int boneA, int boneB, int rootBone, float rootT,
                       const Cover *cv, int sides)
{
    Vector3 axis = vsub(bEnd, a);
    float L = Vector3Length(axis);
    Vector3 dir = vmul(axis, 1.0f / L);
    Vector3 u = Vector3Normalize(Vector3CrossProduct(dir, v3(0, 0, 1)));
    Vector3 v = Vector3CrossProduct(u, dir);

    float kt[20];
    int nkt = 0;
    for (int i = 0; i < nk && nkt < 18; i++) kt[nkt++] = keys[i].t;
    kt[nkt++] = tJoint - 0.06f;
    kt[nkt++] = tJoint + 0.06f;

    Sample smp[128];
    int ns = cover_samples(cv, kt, nkt, tMin, tMax, smp, 128);
    for (int r = 0; r < ns; r++) {
        float t = smp[r].t, rx, rz, rb;
        limb_eval(keys, nk, t, &rx, &rz, &rb);
        rx *= smp[r].mul;
        rz *= smp[r].mul;
        rb *= smp[r].mul;
        Vector3 c = vadd(a, vmul(dir, t * L));
        Skin sk = skin_two(boneA, boneB, smoothstepf(tJoint - 0.06f, tJoint + 0.06f, t));
        if (rootBone >= 0 && t < rootT) sk = skin_mix(sk, skin_one(rootBone), 0.6f * (1.0f - smooth01((t - tMin) / (rootT - tMin))));
        for (int i = 0; i < sides; i++) {
            float ph = TAU_F * ((float)i + 0.5f) / (float)sides;
            float sn = sinf(ph);
            g_pts[r * sides + i] = vadd(c, vadd(vmul(u, rx * cosf(ph)), vmul(v, (sn >= 0.0f ? rz : rb) * sn)));
            g_skins[r * sides + i] = sk;
        }
        if (r < ns - 1) {
            Color col = strip_color(cv, &smp[r], &smp[r + 1]);
            for (int i = 0; i < sides; i++) g_cols[r * sides + i] = col;
        }
    }
    mb_grid(mb, g_pts, g_skins, sides, ns, true, g_cols, cv->base);
    mb_cap(mb, &g_pts[0], &g_skins[0], sides, smp[0].col);
    mb_cap(mb, &g_pts[(ns - 1) * sides], &g_skins[(ns - 1) * sides], sides, smp[ns - 1].col);
}

static bool has_sleeves(const Outfit *o)
{
    if (o->sleeve <= 0.02f) return false;
    return o->sleeveStart > 0.0f || o->topStyle == TOP_SHIRT || o->topStyle == TOP_LONG || o->topStyle == TOP_MIDRIFF;
}

static void build_arm(MeshBuilder *mb, const Body *b, const CharacterDesc *d, int side)
{
    const Outfit *o = &d->outfit;
    const float te = b->upperLen / (b->upperLen + b->foreLen);
    LimbKey k[] = {
        { -0.04f,                 b->uR * 0.95f,     b->uR * 0.95f },
        { 0.30f * te,             b->uR * 1.05f,     b->uR * 1.08f },
        { 0.85f * te,             b->elbowR * 1.05f, b->elbowR },
        { te,                     b->elbowR,         b->elbowR },
        { te + 0.28f * (1 - te),  b->foreR * 1.12f,  b->foreR },
        { 1.0f,                   b->wristR * 1.2f,  b->wristR * 0.85f },
    };
    Cover cv = { .base = d->skin };
    if (has_sleeves(o)) {
        const float t0 = o->sleeveStart > 0.0f ? o->sleeveStart : -0.05f, t1 = o->sleeve;
        cover_add(&cv, t0, t1, o->top, o->sleeveMul, o->sleeveFlare);
        if (o->cuffs && t1 - t0 > 0.2f) {   /* two bands of trim near the end, on the sleeve's flare */
            static const float BAND[2][2] = { { 0.032f, 0.0f }, { 0.1f, 0.075f } };
            for (int i = 0; i < 2; i++) {
                const float a = t1 - BAND[i][0], e = t1 - BAND[i][1];
                const float m = o->sleeveMul + o->sleeveFlare * (a - t0) / (t1 - t0) + 0.03f;
                cover_add(&cv, a, e, o->trimCol, m, o->sleeveFlare * (e - a) / (t1 - t0));
            }
        }
    }
    if (o->armbands && !(has_sleeves(o) && o->sleeveStart <= 0.2f)) cover_add(&cv, 0.17f, 0.235f, o->jewelCol, 1.15f, 0.0f);
    if (o->bracers) cover_add(&cv, 0.66f, 0.90f, o->bracerCol, 1.25f, 0.0f);
    if (o->bracelets && !o->gloves) cover_add(&cv, 0.83f, 0.885f, o->jewelCol, 1.22f, 0.0f);
    if (o->gloves) cover_add(&cv, 0.90f, 1.05f, o->gloveCol, 1.16f, 0.08f);
    build_limb(mb, b->shoulderJ[side], b->wristJ[side], k, COUNT_OF(k), -0.04f, 1.0f, te,
               UPPER[side], FORE[side], -1, 0.0f, &cv, 8);

    /* deltoid: a ball centred on the shoulder joint hides the seam with the torso at any angle */
    float sg = side_sign(side);
    bool sl = has_sleeves(o) && o->sleeveStart <= 0.0f;   /* detached sleeves leave the shoulder bare */
    float m = sl ? o->sleeveMul : 1.0f;
    mb_ellipsoid(mb, vadd(b->shoulderJ[side], v3(sg * 0.004f * b->s, 0.004f * b->s, 0.0f)),
                 v3(b->uR * 1.14f * m, b->uR * 1.1f * m, b->uR * 1.12f * m), 8, 5, -PI_F * 0.5f,
                 sl ? o->top : d->skin, skin_one(UPPER[side]));
}

static void build_hand(MeshBuilder *mb, const Body *b, const CharacterDesc *d, int side)
{
    const Outfit *o = &d->outfit;
    const float s = b->s * 0.9f;
    Vector3 W = b->wristJ[side];
    Vector3 dir = Vector3Normalize(vsub(W, b->shoulderJ[side]));
    Vector3 u = Vector3Normalize(Vector3CrossProduct(dir, v3(0, 0, 1)));   /* across the palm (thin) */
    Vector3 v = Vector3CrossProduct(u, dir);                                 /* forward (wide) */
    Color col = o->gloves ? o->gloveCol : d->skin;
    float m = o->gloves ? 1.1f : 1.0f;
    Skin sk = skin_one(HANDB[side]);

    struct { float t, thin, wide; } hk[4] = {
        { -0.02f, 0.016f, 0.022f }, { 0.38f, 0.018f, 0.037f }, { 0.70f, 0.015f, 0.035f }, { 1.0f, 0.010f, 0.026f },
    };
    for (int r = 0; r < 4; r++) {
        Vector3 c = vadd(W, vmul(dir, hk[r].t * b->handLen));
        float th = hk[r].thin * s * m, wd = hk[r].wide * s * m;
        g_pts[r * 4 + 0] = vadd(c, vadd(vmul(u, -th), vmul(v, -wd)));
        g_pts[r * 4 + 1] = vadd(c, vadd(vmul(u, th), vmul(v, -wd)));
        g_pts[r * 4 + 2] = vadd(c, vadd(vmul(u, th), vmul(v, wd)));
        g_pts[r * 4 + 3] = vadd(c, vadd(vmul(u, -th), vmul(v, wd)));
        for (int i = 0; i < 4; i++) g_skins[r * 4 + i] = sk;
    }
    mb_grid(mb, g_pts, g_skins, 4, 4, true, NULL, col);
    mb_cap(mb, &g_pts[0], g_skins, 4, col);
    mb_cap(mb, &g_pts[12], g_skins, 4, col);

    /* thumb */
    Vector3 ta = Vector3Normalize(vadd(vmul(dir, 0.75f), vmul(v, 0.65f)));
    Vector3 tz = Vector3Normalize(Vector3CrossProduct(u, ta));
    Vector3 tc = vadd(W, vadd(vmul(dir, 0.28f * b->handLen), vadd(vmul(v, 0.032f * s * m), vmul(ta, 0.018f * s))));
    mb_box(mb, tc, v3(0.0095f * s * m, 0.021f * s, 0.0085f * s * m), u, ta, tz, col, sk);
}

/* Back radius of the thigh at height y: from under the glute's fullest point it follows the
 * glute's rounded underside down to the gluteal fold, so the glutes flow into the legs. */
static float thigh_back_at(const Body *b, float y)
{
    float dy = b->buttY - y;
    /* above the glute's fullest point the leg is inside the hips: back to a plain thigh */
    if (dy <= 0.0f) return lerpf(b->thighPeak, b->thighR * 0.92f, smooth01(-dy / (0.06f * b->s)));
    float f = dy / b->foldDrop;
    if (f >= 1.0f) return b->thighBack;
    float f2 = f * f;
    /* half a quarter-ellipse (a soft fold), half an eased curve (blends into the thigh) */
    float shape = 0.5f * sqrtf(1.0f - f2) + 0.5f * (1.0f - f2 * f2 * (3.0f - 2.0f * f2));
    return b->thighBack + (b->thighPeak - b->thighBack) * shape;
}

static void build_leg(MeshBuilder *mb, const Body *b, const CharacterDesc *d, int side)
{
    const Outfit *o = &d->outfit;
    const float tk = (b->hipY - b->kneeY) / (b->hipY - b->ankleY);
    const float legLen = b->hipY - b->ankleY;
    const float tR = b->thighR, tb = b->thighBack;
    LimbKey k[20];
    int nk = 0;
    k[nk++] = (LimbKey){ -0.07f, tR * 0.92f, tR * 0.90f, thigh_back_at(b, b->hipY + 0.07f * legLen) * 0.95f };
    /* the glute's underside, from below its fullest point down to the fold */
    const float tPeak = fmaxf((b->hipY - b->buttY) / legLen, -0.05f);
    const float tFold = (b->hipY - (b->buttY - b->foldDrop)) / legLen;
    for (int i = 0; i <= 7; i++) {
        float t = lerpf(tPeak, tFold, (float)i / 7.0f);
        float w = smooth01((t + 0.07f) / 0.19f);   /* side / front reach full size by t = 0.12 */
        k[nk++] = (LimbKey){ t, tR * lerpf(0.92f, 1.0f, w), tR * lerpf(0.90f, 0.98f, w), thigh_back_at(b, b->hipY - t * legLen) };
    }
    if (0.30f * tk > tFold + 0.03f) k[nk++] = (LimbKey){ 0.30f * tk, tR * 0.94f, tR * 0.92f, lerpf(tR * 0.92f, tb, 0.55f) };
    k[nk++] = (LimbKey){ 0.60f * tk,            tR * 0.78f,        tR * 0.78f,        tR * 0.80f };
    k[nk++] = (LimbKey){ 0.94f * tk,            b->kneeR * 1.05f,  b->kneeR * 1.08f,  0.0f };
    k[nk++] = (LimbKey){ tk + 0.25f * (1 - tk), b->calfR,          b->calfR * 1.12f,  0.0f };
    k[nk++] = (LimbKey){ 0.92f,                 b->ankleR * 1.1f,  b->ankleR * 1.05f, 0.0f };
    k[nk++] = (LimbKey){ 1.0f,                  b->ankleR,         b->ankleR,         0.0f };
    Cover cv = { .base = d->skin };
    if (o->pants) cover_add(&cv, -0.1f, o->pantsLen, o->pantsCol, 1.04f, 0.0f);
    if (o->stockings) cover_add(&cv, o->stockingTop >= 0.98f ? -0.1f : 1.0f - o->stockingTop, 1.1f, o->stockingCol, 1.015f, 0.0f);
    if (!o->barefoot) cover_add(&cv, 1.0f - o->bootHeight, 1.1f, o->shoeCol, 1.17f, -0.07f);
    if (!o->barefoot && o->bootCuffs) {   /* the top folded down over the boot: wider, a shade lighter */
        const float t0 = 1.0f - o->bootHeight;
        cover_add(&cv, t0 - 0.004f, t0 + fminf(0.07f, o->bootHeight * 0.35f), col_scale(o->shoeCol, 1.12f), 1.29f, -0.05f);
    }
    if (o->garters) {   /* a strap round the bare thigh, below the shorts and above the boots */
        const float g0 = (o->pants ? o->pantsLen : 0.2f) + 0.07f;
        if (o->barefoot || g0 + 0.05f < 1.0f - o->bootHeight - 0.04f) cover_add(&cv, g0, g0 + 0.045f, o->garterCol, 1.1f, 0.0f);
    }
    if (o->anklets && (o->barefoot || o->bootHeight < 0.1f)) cover_add(&cv, 0.895f, 0.93f, o->jewelCol, 1.14f, 0.0f);
    if (o->sandals) {   /* an ankle strap, and laces up the calf */
        cover_add(&cv, 0.95f, 0.99f, o->shoeCol, 1.14f, 0.0f);
        if (o->laces) for (int i = 0; i < 4; i++) cover_add(&cv, 0.64f + 0.075f * (float)i, 0.655f + 0.075f * (float)i, o->shoeCol, 1.1f, 0.0f);
    }
    /* The top of the leg sits up inside the hips: keep it inside the torso there (thick
     * thighs would otherwise poke out of the sides of the hips and the belly). Below the hips
     * the legs are the visible surface and keep their full size. */
    for (int i = 0; i < nk; i++) {
        float y = b->hipY - k[i].t * legLen;
        float w = smooth01((y - (b->hipY - 0.03f * b->s)) / (0.04f * b->s));
        if (w <= 0.0f) continue;
        TorsoKey tq = torso_eval(b->tk, y);
        const float W = torso_point_angle(b, &tq, 0.0f, 1.0f).x * 0.96f;
        const float Df = torso_point_angle(b, &tq, PI_F * 0.5f, 1.0f).z * 0.96f;
        const float Db = -torso_point_angle(b, &tq, -PI_F * 0.5f, 1.0f).z * 0.96f;
        const float rb = k[i].rb > 0.0f ? k[i].rb : k[i].rz;
        /* shrink the ring until points all the way round it are inside the torso's outline */
        float f = 1.0f;
        for (int it = 0; it < 30; it++) {
            bool inside = true;
            for (int a = 0; a < 16 && inside; a++) {
                float ph = TAU_F * (float)a / 16.0f, sn = sinf(ph);
                float x = b->legX + k[i].rx * f * cosf(ph);
                float z = (sn >= 0.0f ? k[i].rz : rb) * f * sn;
                float D = sn >= 0.0f ? Df : Db;
                if ((x / W) * (x / W) + (z / D) * (z / D) > 1.0f) inside = false;
            }
            if (inside || f <= 0.45f) break;
            f -= 0.025f;
        }
        f = lerpf(1.0f, f, w);
        k[i].rx *= f;
        k[i].rz *= f;
        if (k[i].rb > 0.0f) k[i].rb *= f;
    }
    build_limb(mb, b->hipJ[side], b->ankleJ[side], k, nk, -0.07f, 1.0f, tk,
               THIGH[side], SHIN[side], BONE_PELVIS, 0.22f, &cv, 8);
}

static void build_foot(MeshBuilder *mb, const Body *b, const CharacterDesc *d, int side)
{
    const Outfit *o = &d->outfit;
    const float s = b->s * 0.92f;
    Vector3 A = b->ankleJ[side];
    bool shod = !o->barefoot;
    Color col = shod ? o->shoeCol : d->skin;
    Color sole = shod ? col_scale(o->shoeCol, 0.5f) : (o->sandals ? col_scale(o->shoeCol, 0.8f) : col_scale(d->skin, 0.85f));
    float m = shod ? 1.1f : 1.0f;
    /* slim, slightly pointed */
    struct { float z, w, h; } fk[5] = {
        { -0.045f, 0.030f, 0.066f }, { 0.000f, 0.036f, 0.086f }, { 0.070f, 0.040f, 0.046f },
        { 0.120f, 0.032f, 0.030f }, { 0.150f, 0.016f, 0.020f },
    };
    Skin sk = skin_one(FOOTB[side]);
    for (int r = 0; r < 5; r++) {
        float z = A.z + fk[r].z * s * (shod ? 1.05f : 1.0f);
        float w = fk[r].w * s * m, h = fk[r].h * s * (shod ? 1.05f : 1.0f);
        g_pts[r * 4 + 0] = v3(A.x - w, 0.0f, z);
        g_pts[r * 4 + 1] = v3(A.x + w, 0.0f, z);
        g_pts[r * 4 + 2] = v3(A.x + w, h, z);
        g_pts[r * 4 + 3] = v3(A.x - w, h, z);
        for (int i = 0; i < 4; i++) g_skins[r * 4 + i] = sk;
        if (r < 4) {
            g_cols[r * 4 + 0] = sole;
            g_cols[r * 4 + 1] = col;
            g_cols[r * 4 + 2] = col;
            g_cols[r * 4 + 3] = col;
        }
    }
    mb_grid(mb, g_pts, g_skins, 4, 5, true, g_cols, col);
    mb_cap(mb, &g_pts[0], g_skins, 4, col);
    mb_cap(mb, &g_pts[16], g_skins, 4, col);
    if (o->sandals) {   /* straps across the instep and the ball of the foot */
        static const struct { float z, h, w; } st[2] = { { 0.030f, 0.0689f, 0.0377f }, { 0.095f, 0.038f, 0.036f } };
        for (int i = 0; i < 2; i++)
            mb_box(mb, v3(A.x, st[i].h * s + 0.0015f * s, A.z + st[i].z * s), v3(st[i].w * s * 1.04f, 0.0032f * s, 0.0075f * s),
                   v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1), o->shoeCol, sk);
    }
}

/* ======================================================================= head & face */

static Vector3 head_from_unit(const HeadShape *h, float ux, float uy, float uz, float inflate)
{
    /* round, full anime face: wide cheeks that only start to narrow below the mouth line,
     * into a small soft chin */
    float jm = 1.0f;
    if (uy < 0.0f) jm = lerpf(1.0f, h->jaw, smooth01(-uy));
    if (uy < -0.55f) jm *= lerpf(1.0f, h->chinTaper, smooth01((-uy - 0.55f) / 0.45f));
    jm *= 1.0f + 0.05f * expf(-((uy + 0.28f) * (uy + 0.28f)) / 0.06f);   /* cheek fullness */
    float x = ux * h->hw * jm, y = uy * h->hh, z = uz * h->hd;
    if (uy < 0.0f) y *= 0.92f;                                         /* short lower face */
    if (uz < 0.0f) z *= 1.06f;                                         /* back of the skull */
    if (uy < 0.0f && uz > 0.0f) z += h->chin * h->hd * uz * smooth01(-uy / 0.9f);
    return v3(h->c.x + x * inflate, h->c.y + y * inflate, h->c.z + z * inflate);
}

/* lat: -PI/2..PI/2 (up), lon: 0 = facing forward (+Z), +PI/2 = character's left (+X) */
static Vector3 head_point(const HeadShape *h, float lat, float lon, float inflate)
{
    return head_from_unit(h, cosf(lat) * sinf(lon), sinf(lat), cosf(lat) * cosf(lon), inflate);
}

static Vector3 face_point(const HeadShape *h, float ux, float uy, float inflate)
{
    float uz = sqrtf(fmaxf(0.0f, 1.0f - ux * ux - uy * uy));
    return head_from_unit(h, ux, uy, uz, inflate);
}

/* A little tangent frame on the face surface for placing flat features. */
typedef struct FaceFrame { Vector3 p, ax, ay, n; } FaceFrame;

static FaceFrame face_frame(const HeadShape *h, float ux, float uy, float roll)
{
    const float e = 0.01f;
    FaceFrame f;
    f.p = face_point(h, ux, uy, 1.0f);
    Vector3 dx = vsub(face_point(h, ux + e, uy, 1.0f), face_point(h, ux - e, uy, 1.0f));
    Vector3 dy = vsub(face_point(h, ux, uy + e, 1.0f), face_point(h, ux, uy - e, 1.0f));
    f.n = Vector3Normalize(Vector3CrossProduct(dx, dy));
    Vector3 ax = Vector3Normalize(Vector3CrossProduct(v3(0, 1, 0), f.n));
    Vector3 ay = Vector3CrossProduct(f.n, ax);
    f.ax = vadd(vmul(ax, cosf(roll)), vmul(ay, sinf(roll)));
    f.ay = vadd(vmul(ax, -sinf(roll)), vmul(ay, cosf(roll)));
    return f;
}

static void ff_box(MeshBuilder *mb, const FaceFrame *f, float dx, float dy, float hx, float hy,
                   float protrude, float roll, Color col)
{
    const float hz = 0.006f;
    Vector3 ax = vadd(vmul(f->ax, cosf(roll)), vmul(f->ay, sinf(roll)));
    Vector3 ay = vadd(vmul(f->ax, -sinf(roll)), vmul(f->ay, cosf(roll)));
    Vector3 c = vadd(f->p, vadd(vadd(vmul(f->ax, dx), vmul(f->ay, dy)), vmul(f->n, protrude - hz)));
    mb_box(mb, c, v3(hx, hy, hz), ax, ay, f->n, col, skin_one(BONE_HEAD));
}

static bool hair_covers_ears(HairStyle h)
{
    return h == HAIR_BOB || h == HAIR_LONG || h == HAIR_HIME || h == HAIR_WILD || h == HAIR_TWIN_PONYTAILS || h == HAIR_HALF_UP;
}

/* ======================================================================= the animated face
 *
 * The eyes, brows, mouth and blush are not part of the body mesh: they're a small mesh of their
 * own, rebuilt from FaceParams whenever the face changes (blinks, smiles, frowns...). The
 * Expression a character is generated with only picks their resting FaceParams. */

void chargen_face_preset(Expression e, const CharacterDesc *d, FaceParams *f)
{
    memset(f, 0, sizeof *f);
    f->pupil = 1.0f;
    f->mouthWidth = 1.0f;
    f->mouthCurve = 0.08f;
    f->blush = d && d->blush ? 1.0f : 0.0f;
    switch (e) {
    case EXPR_SMILE:       /* cheeks push the lower lids up */
        f->lidTop[0] = f->lidTop[1] = 0.70f;
        f->lidBot[0] = f->lidBot[1] = 0.42f;
        f->brow[0] = f->brow[1] = 0.015f;
        f->mouthCurve = 0.34f;
        f->mouthWidth = 1.44f;
        break;
    case EXPR_SURPRISED:   /* wide open, small pupils, a small round mouth */
        f->lidTop[0] = f->lidTop[1] = 1.0f;
        f->lidBot[0] = f->lidBot[1] = 1.0f;
        f->brow[0] = f->brow[1] = 0.07f;
        f->pupil = 0.72f;
        f->mouthCurve = 0.0f;
        f->mouthWidth = 0.56f;
        f->mouthOpen = 1.0f;
        break;
    default:
        f->lidTop[0] = f->lidTop[1] = 0.76f;
        f->lidBot[0] = f->lidBot[1] = 0.72f;
        break;
    }
}

/* Mouth: a closed line (a gentle curve, turned up for a smile, down for a frown, tipped to one
 * side for a smirk), or an open mouth: a round O, or a D when it smiles (laughing). */
/* A curved, tapering ear blade: wide where it joins the head, sweeping out, up and back to
 * a sharp tip, with a darker inner hollow on its front face. */
static void build_elf_ear(MeshBuilder *mb, const HeadShape *h, const CharacterDesc *d, float sg)
{
    const float fs = h->hh / 0.135f;
    const Skin sk = skin_one(BONE_HEAD);
    const Color outer = col_scale(d->skin, 0.98f), inner = col_mix(d->skin, (Color){ 200, 110, 110, 255 }, 0.25f);
    enum { K = 6 };
    Vector3 root = head_point(h, -0.06f, sg * PI_F * 0.5f, 0.96f);
    const float size = d->earSize > 0.0f ? d->earSize : 1.0f;
    float len = 0.085f * fs * size;
    /* big (goblin) ears stick out sideways more than they rise */
    const float rise = lerpf(1.0f, 0.4f, smoothstepf(1.0f, 1.6f, size));
    Vector3 ctr[K], up[K];
    float wid[K];
    for (int k = 0; k < K; k++) {
        float t = (float)k / (float)(K - 1);
        /* spine curve: out to the side first, then rising and sweeping back */
        Vector3 dir = Vector3Normalize(v3(sg * lerpf(1.0f, 0.75f, t), lerpf(0.25f, 0.62f, t) * rise, lerpf(-0.15f, -0.45f, t) * rise));
        ctr[k] = k == 0 ? root : vadd(ctr[k - 1], vmul(dir, len / (float)(K - 1)));
        up[k] = Vector3Normalize(v3(-sg * 0.35f * rise, 1.0f, 0.1f));
        wid[k] = 0.026f * fs * sqrtf(size) * powf(1.0f - t, 0.8f) * (1.0f + 0.25f * sinf(PI_F * t));
    }
    const float thick = 0.0045f * fs;
    /* cross-section: top edge, front face, bottom edge, back face (a thin lens) */
    for (int k = 0; k < K; k++) {
        Vector3 fwd = v3(0, 0, 1);
        float w = wid[k];
        g_pts[k * 4 + 0] = vadd(ctr[k], vmul(up[k], w * 0.55f));
        g_pts[k * 4 + 1] = vadd(ctr[k], vmul(fwd, thick));
        g_pts[k * 4 + 2] = vadd(ctr[k], vmul(up[k], -w * 0.45f));
        g_pts[k * 4 + 3] = vadd(ctr[k], vmul(fwd, -thick));
        for (int i = 0; i < 4; i++) g_skins[k * 4 + i] = sk;
        if (k < K - 1) {
            g_cols[k * 4 + 0] = (k >= 1 && k <= 3) ? inner : outer;
            g_cols[k * 4 + 1] = (k >= 1 && k <= 3) ? inner : outer;
            g_cols[k * 4 + 2] = outer;
            g_cols[k * 4 + 3] = outer;
        }
    }
    mb_grid(mb, g_pts, g_skins, 4, K, true, g_cols, outer);
    mb_cap(mb, &g_pts[0], g_skins, 4, outer);
}

/* A triangle wound so that it faces away from `inside` (for small closed solids). */
static void tri_out(MeshBuilder *mb, Vector3 a, Vector3 b, Vector3 c, Vector3 inside, Color col, Skin sk)
{
    Vector3 n = Vector3CrossProduct(vsub(b, a), vsub(c, a));
    Vector3 m = vmul(vadd(vadd(a, b), c), 1.0f / 3.0f);
    if (Vector3DotProduct(n, vsub(m, inside)) < 0.0f) { Vector3 t = b; b = c; c = t; }
    mb_tri(mb, a, b, c, col, sk, sk, sk);
}

/* A tube along a curve of n centre points with a radius at each (0 closes it to a point) and `sides`
 * around. `flat` squashes the cross-section across sideHint, the wide axis. segCols: n - 1 colours
 * along it, or NULL. */
static void build_tube(MeshBuilder *mb, const Vector3 *p, const float *rad, int n, int sides, float flat, Vector3 sideHint,
                       const Color *segCols, Color col, Skin sk)
{
    Vector3 S = sideHint;
    for (int k = 0; k < n; k++) {
        Vector3 T = Vector3Normalize(vsub(p[k + 1 < n ? k + 1 : n - 1], p[k > 0 ? k - 1 : 0]));
        S = vsub(S, vmul(T, Vector3DotProduct(S, T)));   /* carried along, so the tube doesn't twist */
        if (Vector3Length(S) < 1e-4f) S = Vector3CrossProduct(T, fabsf(T.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0));
        S = Vector3Normalize(S);
        Vector3 N = Vector3Normalize(Vector3CrossProduct(S, T));
        for (int i = 0; i < sides; i++) {
            float a = TAU_F * (float)i / (float)sides;
            g_pts[k * sides + i] = vadd(p[k], vadd(vmul(S, cosf(a) * rad[k]), vmul(N, sinf(a) * rad[k] * flat)));
            g_skins[k * sides + i] = sk;
            if (k < n - 1) g_cols[k * sides + i] = segCols ? segCols[k] : col;
        }
    }
    mb_grid(mb, g_pts, g_skins, sides, n, true, g_cols, col);
    mb_cap(mb, &g_pts[0], g_skins, sides, col);
    if (rad[n - 1] > 0.0f) mb_cap(mb, &g_pts[(n - 1) * sides], &g_skins[(n - 1) * sides], sides, col);
}

/* A demon's horn: out of the hair above the temple, up and then swept back (long ones curl down). */
static void build_horn(MeshBuilder *mb, const HeadShape *h, const CharacterDesc *d, float sg)
{
    const float fs = h->hh / 0.135f;
    enum { K = 9 };
    Vector3 p[K];
    float rad[K];
    Color cols[K];
    const float hl = d->hornLen > 0.0f ? d->hornLen : 1.0f;
    const float len = 0.18f * fs * hl;
    const Vector3 d0 = v3(sg * 0.5f, 1.0f, 0.35f);
    const Vector3 d1 = v3(sg * 0.40f, lerpf(0.3f, -0.45f, smoothstepf(0.8f, 1.3f, hl)), -1.0f);
    p[0] = head_point(h, 0.74f, sg * 0.48f, 0.95f);
    for (int k = 0; k < K; k++) {
        float t = (float)k / (float)(K - 1);
        if (k > 0) p[k] = vadd(p[k - 1], vmul(Vector3Normalize(Vector3Lerp(d0, d1, t)), len / (float)(K - 1)));
        rad[k] = 0.022f * fs * powf(1.0f - t, 0.9f);
        cols[k] = col_scale(d->hornCol, (k & 1) ? 0.88f : 1.0f);   /* ridged */
    }
    build_tube(mb, p, rad, K, 7, 1.0f, v3(1, 0, 0), cols, d->hornCol, skin_one(BONE_HEAD));
}

/* A cat ear: a thin pyramid on top of the head, hair-coloured, with a pale inner face. */
static void build_cat_ear(MeshBuilder *mb, const HeadShape *h, const CharacterDesc *d, float sg)
{
    const float fs = h->hh / 0.135f;
    const Skin sk = skin_one(BONE_HEAD);
    Vector3 P = head_point(h, 0.92f, sg * 0.62f, 1.0f);
    Vector3 n = Vector3Normalize(vsub(P, h->c));
    Vector3 U = Vector3Normalize(vadd(n, v3(0.0f, 0.9f, 0.0f)));
    Vector3 F = Vector3Normalize(vsub(v3(0, 0, 1), vmul(U, U.z)));
    Vector3 W = vmul(Vector3CrossProduct(U, F), sg);   /* towards the outside of the head */
    const float w = 0.036f * fs, dp = 0.014f * fs, H = 0.078f * fs;
    Vector3 base = vsub(P, vmul(U, 0.012f * fs));
    Vector3 of = vadd(base, vadd(vmul(W, w), vmul(F, dp))), inf = vadd(base, vadd(vmul(W, -w), vmul(F, dp)));
    Vector3 ob = vadd(base, vadd(vmul(W, w), vmul(F, -dp))), ib = vadd(base, vadd(vmul(W, -w), vmul(F, -dp)));
    Vector3 apex = vadd(base, vadd(vmul(U, H), vadd(vmul(W, w * 0.3f), vmul(F, -dp * 0.6f))));
    Vector3 ctr = vadd(base, vmul(U, H * 0.3f));
    Color col = col_scale(d->hair, 0.97f);
    tri_out(mb, inf, of, apex, ctr, col, sk);
    tri_out(mb, ob, ib, apex, ctr, col_scale(col, 0.92f), sk);
    tri_out(mb, of, ob, apex, ctr, col, sk);
    tri_out(mb, ib, inf, apex, ctr, col, sk);
    /* the inner face, just in front of the front face */
    Vector3 fc = vmul(vadd(vadd(inf, of), apex), 1.0f / 3.0f);
    Vector3 fn = Vector3Normalize(Vector3CrossProduct(vsub(of, inf), vsub(apex, inf)));
    if (Vector3DotProduct(fn, vsub(fc, ctr)) < 0.0f) fn = vmul(fn, -1.0f);
    Vector3 off = vmul(fn, 0.0015f * fs);
    Vector3 a = vadd(Vector3Lerp(inf, fc, 0.3f), off), b = vadd(Vector3Lerp(of, fc, 0.3f), off), c = vadd(Vector3Lerp(apex, fc, 0.25f), off);
    tri_out(mb, a, b, c, ctr, col_mix(d->hair, (Color){ 244, 176, 186, 255 }, 0.6f), sk);
}

static void build_head(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const HeadShape *h = &b->head;
    const float fs = h->hh / 0.135f;
    static const float LATS[] = { PI_F * 0.5f, 1.2f, 0.85f, 0.5f, 0.18f, -0.12f, -0.38f, -0.62f, -0.86f, -1.1f, -1.32f, -PI_F * 0.5f };
    const int R = COUNT_OF(LATS), C = 16;
    Skin sk = skin_one(BONE_HEAD);

    for (int r = 0; r < R; r++) {
        for (int c = 0; c < C; c++) {
            g_pts[r * C + c] = head_point(h, LATS[r], TAU_F * (float)c / (float)C, 1.0f);
            g_skins[r * C + c] = sk;
        }
    }
    mb_grid(mb, g_pts, g_skins, C, R, true, NULL, d->skin);

    /* nose: a tiny wedge */
    {
        Vector3 top = face_point(h, 0.0f, -0.14f, 0.99f);
        Vector3 bl = face_point(h, -0.07f, -0.33f, 0.99f);
        Vector3 br = face_point(h, 0.07f, -0.33f, 0.99f);
        Vector3 tip = face_point(h, 0.0f, -0.31f, 1.0f);
        tip.z += 0.012f * fs * d->noseSize;
        Color nc = col_scale(d->skin, 0.98f);
        mb_tri(mb, top, bl, tip, nc, sk, sk, sk);
        mb_tri(mb, top, tip, br, nc, sk, sk, sk);
        mb_tri(mb, bl, br, tip, col_scale(d->skin, 0.8f), sk, sk, sk);
    }

    /* ears: elf ears are long tapered blades that poke out through any hair; catfolk have theirs on top */
    for (int side = 0; side < 2; side++) {
        float sg = side_sign(side);
        Color ec = col_scale(d->skin, 0.97f);
        if (d->catEars) {
            build_cat_ear(mb, h, d, sg);
        } else if (d->pointedEars) {
            build_elf_ear(mb, h, d, sg);
        } else if (!hair_covers_ears(d->hairStyle)) {
            Vector3 p = head_point(h, -0.05f, sg * PI_F * 0.5f, 0.97f);
            Vector3 c = vadd(p, v3(sg * 0.004f * fs, 0.0f, -0.008f * fs));
            mb_box(mb, c, v3(0.008f * fs, 0.022f * fs, 0.013f * fs), v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1), ec, sk);
        }
        if (d->horns) build_horn(mb, h, d, sg);
    }
}

/* ======================================================================= collision for drapes */

/* Pushes a point out of the head, neck, torso, shoulders and skirts. Used to drape hair locks,
 * scarf tails and sash ribbons over the body. */
static Vector3 drape_collide(const Body *b, Vector3 p, float pad)
{
    const float s = b->s;
    const HeadShape *h = &b->head;

    /* head */
    {
        Vector3 d = vsub(p, h->c);
        float rz = (d.z < 0.0f ? h->hd * 1.06f : h->hd) * (1.05f + pad);
        float rx = h->hw * (1.05f + pad), ry = h->hh * (1.05f + pad);
        float e = (d.x / rx) * (d.x / rx) + (d.y / ry) * (d.y / ry) + (d.z / rz) * (d.z / rz);
        if (e < 1.0f && e > 1e-6f) p = vadd(h->c, vmul(d, 1.0f / sqrtf(e)));
    }
    /* neck */
    if (p.y < b->headJointY + 0.02f * s && p.y > b->shoulderY - 0.03f * s) {
        float need = b->neckR * 1.3f + 0.01f * s;
        float r = sqrtf(p.x * p.x + p.z * p.z);
        if (r < need && r > 1e-5f) { p.x *= need / r; p.z *= need / r; }
    }
    /* shoulders */
    for (int side = 0; side < 2; side++) {
        Vector3 d = vsub(p, b->shoulderJ[side]);
        float need = b->uR * 1.5f + 0.012f * s;
        float l = Vector3Length(d);
        if (l < need && l > 1e-5f) p = vadd(b->shoulderJ[side], vmul(d, need / l));
    }
    /* torso */
    if (p.y > b->tk[0].y && p.y < b->tk[TORSO_KEYS - 1].y) {
        TorsoKey tk = torso_eval(b->tk, p.y);
        float th = atan2f(p.z, p.x);
        Vector3 q = torso_point_angle(b, &tk, th, b->clothMul + 0.04f);
        float need = sqrtf(q.x * q.x + q.z * q.z) + 0.008f * s;
        float r = sqrtf(p.x * p.x + p.z * p.z);
        if (r < need && r > 1e-5f) { p.x *= need / r; p.z *= need / r; }
    }
    /* the capelet */
    if (b->capN) {
        float cr = capelet_radius(b, p.y, atan2f(p.z, p.x));
        if (cr > 0.0f) {
            float need = cr * (1.02f + pad * 0.3f) + 0.008f * s;
            float r = sqrtf(p.x * p.x + p.z * p.z);
            if (r < need && r > 1e-5f) { p.x *= need / r; p.z *= need / r; }
        }
    }
    /* skirts / coats */
    for (int i = 0; i < b->hemCount; i++) {
        float th = atan2f(p.z, p.x);
        float hr = hem_radius(&b->hem[i], p.y, th);
        if (hr <= 0.0f) continue;
        float need = hr * 1.05f + 0.01f * s;
        float r = sqrtf(p.x * p.x + p.z * p.z);
        if (r < need && r > 1e-5f) { p.x *= need / r; p.z *= need / r; }
    }
    return p;
}

static Skin drape_skin(const Body *b, float y)
{
    if (y >= b->headJointY) return skin_one(BONE_HEAD);
    float f = smoothstepf(b->headJointY, b->shoulderY - 0.08f * b->s, y);
    if (y < b->spineY) return skin_two(BONE_CHEST, BONE_SPINE, smoothstepf(b->spineY, b->pelvisY, y) * 0.8f);
    return skin_two(BONE_HEAD, BONE_CHEST, f * 0.9f);
}

typedef struct Ribbon {
    float len, width, thick;
    float bend;      /* how quickly it turns from its root direction to the flow direction */
    float tipFrac;   /* 0 = tapers to a point (hair), ~0.8 = nearly constant width (cloth) */
    float bulge;
    float pad;       /* extra clearance from the body */
    float start;     /* how far toward the flow direction the very first segment already points */
    float taper;     /* profile exponent: 1 = straight taper, >1 = stays full longer, then points */
} Ribbon;

/* A tapered strip with a diamond cross-section that is grown in segments and draped. */
static void build_ribbon(MeshBuilder *mb, const Body *b, Vector3 root, Vector3 outN, Vector3 flow,
                         Ribbon rb, Color col, bool fixedSkinHead)
{
    enum { K = 10, M = 6 };
    Vector3 p[K];
    p[0] = root;
    float seg = rb.len / (float)(K - 1);
    for (int k = 1; k < K; k++) {
        float t = (float)k / (float)(K - 1);
        Vector3 dir = Vector3Normalize(Vector3Lerp(outN, flow, clampf(rb.start + t * rb.bend, 0.0f, 1.0f)));
        p[k] = drape_collide(b, vadd(p[k - 1], vmul(dir, seg)), rb.pad);
    }
    /* a couple of smoothing passes takes the kinks out where the body collision nudged points */
    for (int pass = 0; pass < 2; pass++) {
        for (int k = 1; k < K - 1; k++) {
            Vector3 q = vmul(vadd(vadd(p[k - 1], p[k + 1]), vmul(p[k], 2.0f)), 0.25f);
            p[k] = drape_collide(b, q, rb.pad);
        }
    }
    Vector3 side0 = Vector3CrossProduct(outN, flow);
    if (Vector3Length(side0) < 1e-3f) side0 = Vector3CrossProduct(outN, fabsf(outN.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0));
    side0 = Vector3Normalize(side0);

    /* lens cross-section: flat underneath, domed on top; reads as one smooth chunk of hair */
    static const float SX[M] = { 1.0f, 0.55f, -0.55f, -1.0f, -0.55f, 0.55f };
    static const float SY[M] = { 0.0f, 1.0f, 1.0f, 0.0f, -0.45f, -0.45f };
    const float taper = rb.taper > 0.0f ? rb.taper : 1.0f;
    Vector3 prevN = outN;
    for (int k = 0; k < K; k++) {
        float t = (float)k / (float)(K - 1);
        Vector3 T = Vector3Normalize(vsub(p[k + 1 < K ? k + 1 : K - 1], p[k > 0 ? k - 1 : 0]));
        Vector3 S = Vector3Normalize(vsub(side0, vmul(T, Vector3DotProduct(side0, T))));
        Vector3 N = Vector3Normalize(Vector3CrossProduct(S, T));
        if (Vector3DotProduct(N, prevN) < 0.0f) N = vmul(N, -1.0f);
        prevN = N;
        /* stays full most of the way, then sweeps to a point (or to tipFrac for cloth) */
        float prof = rb.tipFrac + (1.0f - rb.tipFrac) * powf(fmaxf(0.0f, 1.0f - powf(t, taper)), 0.85f);
        float w = rb.width * prof * (1.0f + rb.bulge * sinf(PI_F * t));
        float th = rb.thick * prof;
        for (int i = 0; i < M; i++) g_pts[k * M + i] = vadd(p[k], vadd(vmul(S, w * SX[i]), vmul(N, th * SY[i])));
        Skin sk = fixedSkinHead ? skin_one(BONE_HEAD) : drape_skin(b, p[k].y);
        for (int i = 0; i < M; i++) g_skins[k * M + i] = sk;
        if (k < K - 1) {
            float shade = lerpf(0.9f, 1.0f, smooth01(t * 4.0f));   /* darker at the root */
            for (int i = 0; i < M; i++) g_cols[k * M + i] = col_scale(col, shade);
        }
    }
    mb_grid(mb, g_pts, g_skins, M, K, true, g_cols, col);
    mb_cap(mb, &g_pts[0], g_skins, M, col_scale(col, 0.9f));
    if (rb.tipFrac > 0.0f) mb_cap(mb, &g_pts[(K - 1) * M], &g_skins[(K - 1) * M], M, col);
}

/* ======================================================================= hair */

typedef struct CapParams {
    float inflate;
    float frontLat, sideLat, backLat;   /* hairline latitude at the front / sides / back */
    float faceHalf;                     /* half-angle of the face opening */
} CapParams;

static void hair_cap(MeshBuilder *mb, const HeadShape *h, Color col, CapParams cp, bool sheen)
{
    enum { C = 20, R = 7 };
    const int rows = R + 2;
    Skin sk = skin_one(BONE_HEAD);
    for (int j = 0; j < C; j++) {
        float lon = TAU_F * (float)j / (float)C;
        float a = fabsf(wrap_pi(lon));
        float s1 = smoothstepf(cp.faceHalf, cp.faceHalf + 0.55f, a);
        float s2 = smoothstepf(1.7f, PI_F, a);
        float bottom = lerpf(lerpf(cp.frontLat, cp.sideLat, s1), cp.backLat, s2);
        for (int k = 0; k <= R; k++) {
            float lat = lerpf(PI_F * 0.5f, bottom, (float)k / (float)R);
            g_pts[k * C + j] = head_point(h, lat, lon, cp.inflate);
            g_skins[k * C + j] = sk;
        }
        g_pts[(R + 1) * C + j] = head_point(h, bottom, lon, 0.985f);   /* tuck the hem into the scalp */
        g_skins[(R + 1) * C + j] = sk;
    }
    /* the anime "angel ring": a band of sheen around the crown */
    for (int k = 0; k < rows - 1; k++) {
        for (int j = 0; j < C; j++) {
            float lon = wrap_pi(TAU_F * ((float)j + 0.5f) / (float)C);
            bool ring = sheen && k == 2 && fabsf(lon) < 2.4f;
            g_cols[k * C + j] = ring ? col_mix(col_scale(col, 1.18f), WHITE, 0.12f) : col;
        }
    }
    mb_grid(mb, g_pts, g_skins, C, rows, true, g_cols, col);
}

typedef struct HairCtx {
    MeshBuilder *mb;
    Rng *rng;
    const Body *b;
    const HeadShape *h;
    Color col;
    float s;
    bool hat;
} HairCtx;

static Color lock_col(HairCtx *hc) { return col_scale(hc->col, rng_range(hc->rng, 0.96f, 1.03f)); }

/* A chunky, curved lock growing from the scalp: wide for most of its length, pointed tip. */
static void lock_at(HairCtx *hc, float lat, float lon, Vector3 flow, float len, float width, float bend)
{
    Vector3 root = head_point(hc->h, lat, lon, 1.03f);
    Vector3 n = Vector3Normalize(vsub(root, hc->h->c));
    Ribbon rb = { .len = len, .width = width, .thick = width * 0.32f, .bend = bend, .tipFrac = 0.0f,
                  .bulge = 0.18f, .pad = 0.06f, .start = 0.6f, .taper = 2.2f };
    build_ribbon(hc->mb, hc->b, root, n, Vector3Normalize(flow), rb, lock_col(hc), false);
}

static void hair_bangs(HairCtx *hc, int count, float spread, float len, bool blunt)
{
    float rootLat = hc->hat ? 0.42f : 0.92f;
    if (hc->hat) len *= 0.65f;
    for (int i = 0; i < count; i++) {
        float f = ((float)i + 0.5f) / (float)count;
        float lon = lerpf(-spread, spread, f) + rng_range(hc->rng, -0.05f, 0.05f);
        float lat = rootLat + rng_range(hc->rng, -0.05f, 0.05f);
        float l = blunt ? len : len * rng_range(hc->rng, 0.8f, 1.12f);
        Vector3 flow = v3(sinf(lon) * 0.45f, -1.0f, 0.35f);   /* fan out from the parting */
        /* half-width ~0.85x the spacing, so neighbouring bangs overlap into one fringe */
        float w = 0.85f * (2.0f * spread / (float)count) * hc->h->hw * rng_range(hc->rng, 0.92f, 1.08f);
        lock_at(hc, lat, lon, flow, l * hc->s, w, 1.6f);
    }
}

static void hair_side_locks(HairCtx *hc, float len, float width)
{
    for (int side = 0; side < 2; side++) {
        float sg = side_sign(side);
        lock_at(hc, 0.45f, sg * 1.12f, v3(sg * 0.08f, -1.0f, 0.18f), len * hc->s, width * hc->s, 1.3f);
    }
}

static void hair_back_locks(HairCtx *hc, int count, float lenMin, float lenMax, float spread, float width, float bend)
{
    for (int i = 0; i < count; i++) {
        float f = count > 1 ? (float)i / (float)(count - 1) : 0.5f;
        float lon = PI_F + lerpf(-spread, spread, f) + rng_range(hc->rng, -0.06f, 0.06f);
        float lat = rng_range(hc->rng, 0.15f, 0.5f);
        Vector3 flow = v3(sinf(lon) * 0.3f, -1.0f, -0.2f);
        lock_at(hc, lat, lon, flow, rng_range(hc->rng, lenMin, lenMax) * hc->s,
                width * hc->s * rng_range(hc->rng, 0.9f, 1.1f), bend);
    }
}

static void hair_spikes(HairCtx *hc, int count, float lenMin, float lenMax, float up, float width)
{
    for (int i = 0; i < count; i++) {
        /* spread evenly around the crown and back, with a little jitter */
        float lon = PI_F + lerpf(-2.5f, 2.5f, ((float)i + 0.5f) / (float)count) + rng_range(hc->rng, -0.15f, 0.15f);
        float lat = rng_range(hc->rng, 0.45f, 1.25f);
        if (fabsf(wrap_pi(lon)) < 0.8f) lat = rng_range(hc->rng, 0.95f, 1.3f);   /* keep the face clear */
        Vector3 root = head_point(hc->h, lat, lon, 1.03f);
        Vector3 n = Vector3Normalize(vsub(root, hc->h->c));
        Vector3 flow = Vector3Normalize(vadd(n, v3(0.0f, up, -0.5f)));
        Ribbon rb = { .len = rng_range(hc->rng, lenMin, lenMax) * hc->s, .width = width * hc->s, .thick = width * hc->s * 0.45f,
                      .bend = 0.7f, .tipFrac = 0.0f, .bulge = 0.12f, .pad = 0.06f, .start = 0.0f, .taper = 1.3f };
        build_ribbon(hc->mb, hc->b, root, n, flow, rb, lock_col(hc), false);
    }
}

/* A bunch of locks from a tie. tieCol: the tie's colour (NULL: a random accent). */
static void hair_tail_cluster(HairCtx *hc, Vector3 tie, Vector3 out, int count, float lenMin, float lenMax, float width,
                              const Color *tieCol)
{
    Color tc = tieCol ? *tieCol : PICK(hc->rng, ACCENT);
    mb_ellipsoid(hc->mb, tie, v3(0.024f * hc->s, 0.024f * hc->s, 0.024f * hc->s), 8, 5, -PI_F * 0.5f, tc, skin_one(BONE_HEAD));
    for (int i = 0; i < count; i++) {
        float a = TAU_F * (float)i / (float)count;
        Vector3 jitter = v3(cosf(a) * 0.014f * hc->s, sinf(a) * 0.014f * hc->s, 0.0f);
        Vector3 root = vadd(tie, jitter);
        Vector3 flow = Vector3Normalize(vadd(v3(out.x * 0.25f, -1.0f, out.z * 0.2f), v3(jitter.x * 5.0f, 0, 0)));
        Ribbon rb = { .len = rng_range(hc->rng, lenMin, lenMax) * hc->s, .width = width * hc->s, .thick = width * hc->s * 0.4f,
                      .bend = 0.9f, .tipFrac = 0.0f, .bulge = 0.35f, .pad = 0.05f, .start = 0.35f, .taper = 2.0f };
        build_ribbon(hc->mb, hc->b, root, out, flow, rb, lock_col(hc), false);
    }
}

/* A fringe parted in the middle: on each side, locks that start near the parting and sweep out and
 * down towards the temples, leaving the middle of the forehead showing. */
static void hair_parted_bangs(HairCtx *hc, int perSide, float len)
{
    float rootLat = hc->hat ? 0.42f : 0.95f;
    if (hc->hat) len *= 0.65f;
    for (int side = 0; side < 2; side++) {
        const float sg = side_sign(side);
        for (int i = 0; i < perSide; i++) {
            const float f = ((float)i + 0.5f) / (float)perSide;
            const float lon = sg * lerpf(0.1f, 0.85f, f) + rng_range(hc->rng, -0.03f, 0.03f);
            const float lat = rootLat - 0.1f * f + rng_range(hc->rng, -0.03f, 0.03f);
            const Vector3 flow = v3(sg * lerpf(0.75f, 0.35f, f), -1.0f, 0.3f);
            const float w = 0.9f * (0.75f / (float)perSide) * hc->h->hw * rng_range(hc->rng, 0.95f, 1.08f) * 2.0f;
            lock_at(hc, lat, lon, flow, len * lerpf(0.8f, 1.15f, f) * hc->s * rng_range(hc->rng, 0.92f, 1.05f), w, 1.5f);
        }
    }
}

static void build_hair(MeshBuilder *mb, Rng *rng, const Body *b, const CharacterDesc *d)
{
    const HeadShape *h = &b->head;
    const float s = b->s;
    HairCtx hc = { mb, rng, b, h, d->hair, s, d->outfit.hat != HAT_NONE };
    const bool sheen = !hc.hat;

    switch (d->hairStyle) {
    case HAIR_BUZZ:
        hair_cap(mb, h, col_mix(d->skin, d->hair, 0.8f), (CapParams){ 1.035f, 0.6f, 0.1f, -0.35f, 0.75f }, false);
        break;
    case HAIR_SPIKY:
        hair_cap(mb, h, d->hair, (CapParams){ 1.07f, 0.55f, 0.0f, -0.3f, 0.75f }, sheen);
        hair_spikes(&hc, 11, 0.10f, 0.15f, 0.5f, 0.055f);
        hair_bangs(&hc, 4, 0.8f, 0.12f, false);
        hair_side_locks(&hc, 0.10f, 0.045f);
        break;
    case HAIR_MESSY:
        hair_cap(mb, h, d->hair, (CapParams){ 1.08f, 0.5f, -0.1f, -0.65f, 0.75f }, sheen);
        hair_bangs(&hc, 5, 0.95f, 0.13f, false);
        hair_side_locks(&hc, 0.15f, 0.05f);
        hair_back_locks(&hc, 5, 0.11f, 0.16f, 1.3f, 0.075f, 1.2f);
        if (!hc.hat) hair_spikes(&hc, 4, 0.05f, 0.08f, 0.2f, 0.06f);
        break;
    case HAIR_BOB:
        hair_cap(mb, h, d->hair, (CapParams){ 1.10f, 0.4f, -0.5f, -0.6f, 0.72f }, sheen);
        hair_bangs(&hc, 5, 1.0f, 0.12f, true);
        hair_side_locks(&hc, 0.16f, 0.055f);
        hair_back_locks(&hc, 7, 0.12f, 0.14f, 1.9f, 0.08f, 1.4f);
        break;
    case HAIR_HIME:
        hair_cap(mb, h, d->hair, (CapParams){ 1.08f, 0.45f, -0.3f, -0.5f, 0.75f }, sheen);
        hair_bangs(&hc, 6, 1.0f, 0.115f, true);
        hair_side_locks(&hc, 0.18f, 0.06f);
        hair_back_locks(&hc, 7, 0.45f, 0.55f, 1.5f, 0.085f, 1.3f);
        break;
    case HAIR_LONG:
        hair_cap(mb, h, d->hair, (CapParams){ 1.08f, 0.48f, -0.3f, -0.5f, 0.75f }, sheen);
        hair_bangs(&hc, 5, 0.9f, 0.13f, false);
        hair_side_locks(&hc, 0.32f, 0.055f);
        hair_back_locks(&hc, 7, 0.38f, 0.55f, 1.6f, 0.09f, 1.1f);
        break;
    case HAIR_PONYTAIL: {
        hair_cap(mb, h, d->hair, (CapParams){ 1.06f, 0.5f, -0.05f, -0.3f, 0.75f }, sheen);
        hair_bangs(&hc, 5, 0.9f, 0.125f, false);
        hair_side_locks(&hc, 0.14f, 0.045f);
        Vector3 tie = head_point(h, hc.hat ? 0.2f : 0.55f, PI_F, 1.08f);
        hair_tail_cluster(&hc, tie, Vector3Normalize(v3(0, 0.4f, -1.0f)), 3, 0.32f, 0.44f, 0.065f, NULL);
        break;
    }
    case HAIR_TWINTAILS:
        hair_cap(mb, h, d->hair, (CapParams){ 1.07f, 0.48f, -0.1f, -0.35f, 0.75f }, sheen);
        hair_bangs(&hc, 5, 0.9f, 0.125f, false);
        hair_side_locks(&hc, 0.13f, 0.045f);
        for (int side = 0; side < 2; side++) {
            float sg = side_sign(side);
            Vector3 tie = head_point(h, 0.5f, sg * 2.1f, 1.08f);
            hair_tail_cluster(&hc, tie, Vector3Normalize(v3(sg * 1.0f, 0.3f, -0.3f)), 3, 0.34f, 0.46f, 0.06f, NULL);
        }
        break;
    case HAIR_BUNS:
        hair_cap(mb, h, d->hair, (CapParams){ 1.07f, 0.48f, -0.1f, -0.35f, 0.75f }, sheen);
        hair_bangs(&hc, 5, 0.9f, 0.12f, false);
        hair_side_locks(&hc, 0.15f, 0.045f);
        for (int side = 0; side < 2; side++) {
            float sg = side_sign(side);
            Vector3 c = head_point(h, 0.95f, sg * 1.9f, 1.18f);
            float r = 0.05f * s;
            mb_ellipsoid(mb, c, v3(r, r * 0.95f, r), 10, 6, -PI_F * 0.5f, col_scale(d->hair, 0.97f), skin_one(BONE_HEAD));
        }
        break;
    case HAIR_TWIN_PONYTAILS: {
        hair_cap(mb, h, d->hair, (CapParams){ 1.07f, 0.5f, -0.15f, -0.45f, 0.75f }, sheen);
        hair_parted_bangs(&hc, 3, 0.12f);
        hair_side_locks(&hc, 0.27f, 0.05f);
        hair_back_locks(&hc, 4, 0.10f, 0.14f, 0.9f, 0.07f, 1.3f);
        const Color tieCol = col_scale(d->hair, 0.86f);
        for (int side = 0; side < 2; side++) {
            const float sg = side_sign(side);
            Vector3 tie = head_point(h, hc.hat ? 0.15f : 0.34f, sg * 1.95f, 1.07f);
            hair_tail_cluster(&hc, tie, Vector3Normalize(v3(sg * 0.4f, -0.25f, -0.55f)), 4, 0.74f, 0.86f, 0.058f, &tieCol);
        }
        break;
    }
    case HAIR_HALF_UP: {
        hair_cap(mb, h, d->hair, (CapParams){ 1.08f, 0.45f, -0.3f, -0.55f, 0.75f }, sheen);
        hair_bangs(&hc, 6, 1.0f, 0.115f, true);
        for (int side = 0; side < 2; side++) {   /* long side locks, falling in front of the shoulders */
            const float sg = side_sign(side);
            lock_at(&hc, 0.42f, sg * 1.18f, v3(sg * 0.02f, -1.0f, 0.42f), 0.34f * s, 0.06f * s, 1.3f);
        }
        /* the rest hangs straight down the back, from low on the head */
        for (int i = 0; i < 10; i++) {
            const float f = (float)i / 9.0f, lon = PI_F + lerpf(-1.15f, 1.15f, f) + rng_range(rng, -0.04f, 0.04f);
            lock_at(&hc, rng_range(rng, -0.05f, 0.12f), lon, v3(sinf(lon) * 0.08f, -1.0f, -0.3f), rng_range(rng, 0.8f, 0.88f) * s,
                    0.08f * s * rng_range(rng, 0.92f, 1.08f), 1.1f);
        }
        /* the top gathered at the back of the head: a twist of hair lying over the rest, its ends
         * falling with it */
        Vector3 tie = head_point(h, hc.hat ? 0.25f : 0.42f, PI_F, 1.15f);
        mb_ellipsoid(mb, tie, v3(0.05f * s, 0.022f * s, 0.02f * s), 10, 6, -PI_F * 0.5f, col_scale(d->hair, 0.93f), skin_one(BONE_HEAD));
        break;
    }
    case HAIR_WILD:
        hair_cap(mb, h, d->hair, (CapParams){ 1.1f, 0.5f, -0.2f, -0.4f, 0.75f }, sheen);
        hair_spikes(&hc, 10, 0.13f, 0.19f, 0.3f, 0.06f);
        hair_back_locks(&hc, 6, 0.25f, 0.40f, 1.5f, 0.09f, 0.6f);
        hair_bangs(&hc, 4, 0.8f, 0.14f, false);
        hair_side_locks(&hc, 0.19f, 0.05f);
        break;
    default:
        break;
    }

    /* an ornament: where the hair is gathered at the back, else above an ear. A flower:
     * petals round a middle. */
    if (d->outfit.hairClip && d->hairStyle != HAIR_BUZZ) {
        const bool back = d->hairStyle == HAIR_HALF_UP || d->hairStyle == HAIR_PONYTAIL;
        const float lat = d->hairStyle == HAIR_HALF_UP ? 0.42f : d->hairStyle == HAIR_PONYTAIL ? 0.55f : 0.75f;
        const float lon = back ? PI_F : 1.45f;
        const Vector3 c = head_point(h, hc.hat && back ? 0.25f : lat, lon, back ? 1.29f : 1.11f);
        const Vector3 n = Vector3Normalize(vsub(c, h->c));
        const Vector3 ax = Vector3Normalize(Vector3CrossProduct(v3(0, 1, 0), n)), ay = Vector3CrossProduct(n, ax);
        const Color pc = d->outfit.hairClipCol;
        for (int i = 0; i < 5; i++) {
            const float a = TAU_F * (float)i / 5.0f + 0.3f;
            const Vector3 dir = vadd(vmul(ax, cosf(a)), vmul(ay, sinf(a)));
            mb_ellipsoid(mb, vadd(c, vmul(dir, 0.016f * s)), v3(0.013f * s, 0.013f * s, 0.009f * s), 6, 4, -PI_F * 0.5f,
                         i & 1 ? col_scale(pc, 0.92f) : pc, skin_one(BONE_HEAD));
        }
        mb_ellipsoid(mb, vadd(c, vmul(n, 0.006f * s)), v3(0.007f * s, 0.007f * s, 0.007f * s), 6, 4, -PI_F * 0.5f,
                     col_scale(pc, 0.75f), skin_one(BONE_HEAD));
    }

    if (d->ahoge) {
        Vector3 root = head_point(h, 1.3f, rng_range(rng, -0.5f, 0.5f), 1.05f);
        Ribbon rb = { .len = 0.09f * s, .width = 0.02f * s, .thick = 0.007f * s, .bend = 2.2f, .tipFrac = 0.0f,
                      .bulge = 0.25f, .pad = 0.0f, .start = 0.0f, .taper = 1.6f };
        build_ribbon(mb, b, root, v3(0, 1, 0.15f), Vector3Normalize(v3(0.1f, -0.2f, 1.0f)), rb, d->hair, true);
    }
}

/* ======================================================================= facial hair */

static void face_patch(MeshBuilder *mb, Rng *rng, const HeadShape *h, Color col, float lon0, float lon1,
                       float topFront, float topSide, float bottomLat, float inflate, float length)
{
    enum { C = 9, R = 5 };
    const int rows = R + 1;
    Skin sk = skin_one(BONE_HEAD);
    for (int j = 0; j < C; j++) {
        float lon = lerpf(lon0, lon1, (float)j / (float)(C - 1));
        float a = fabsf(lon);
        float top = lerpf(topFront, topSide, smoothstepf(0.3f, 1.2f, a));
        float edge = (j == 0 || j == C - 1) ? 0.0f : 1.0f;     /* blend the side edges into the skin */
        float front = fmaxf(0.0f, 1.0f - a / 0.9f);
        for (int k = 0; k < R; k++) {
            float f = (float)k / (float)(R - 1);
            float lat = lerpf(top, bottomLat, f);
            float inf = (k == 0) ? 1.0f : lerpf(1.0f, inflate, edge);
            Vector3 p = head_point(h, lat, lon, inf);
            p.y -= length * front * powf(f, 1.5f);
            p.z += length * 0.3f * front * f;
            g_pts[k * C + j] = p;
            g_skins[k * C + j] = sk;
        }
        g_pts[R * C + j] = head_point(h, bottomLat - 0.15f, lon, 0.88f);   /* tuck under toward the neck */
        g_skins[R * C + j] = sk;
    }
    for (int i = 0; i < (rows - 1) * (C - 1); i++) g_cols[i] = col_scale(col, rng_range(rng, 0.92f, 1.05f));
    mb_grid(mb, g_pts, g_skins, C, rows, false, g_cols, col);
}

static void mustache(MeshBuilder *mb, const HeadShape *h, Color col)
{
    const float fs = h->hh / 0.135f;
    for (int side = 0; side < 2; side++) {
        float sg = side_sign(side);
        FaceFrame f = face_frame(h, sg * 0.1f, -0.44f, 0.0f);
        ff_box(mb, &f, 0.0f, 0.0f, 0.022f * fs, 0.0055f * fs, 0.006f, -sg * 0.35f, col);
    }
}

static void build_facial_hair(MeshBuilder *mb, Rng *rng, const Body *b, const CharacterDesc *d)
{
    const HeadShape *h = &b->head;
    const float s = b->s;
    Color col = col_scale(d->hair, 0.9f);
    switch (d->facialHair) {
    case FACIAL_MUSTACHE:
        mustache(mb, h, col);
        break;
    case FACIAL_GOATEE:
        face_patch(mb, rng, h, col, -0.35f, 0.35f, -0.66f, -0.66f, -1.3f, 1.07f, 0.03f * s);
        if (rng_chance(rng, 0.6f)) mustache(mb, h, col);
        break;
    case FACIAL_FULL_BEARD:
        face_patch(mb, rng, h, col, -1.5f, 1.5f, -0.66f, 0.0f, -1.38f, 1.07f, 0.0f);
        mustache(mb, h, col);
        break;
    case FACIAL_LONG_BEARD:
        face_patch(mb, rng, h, col, -1.5f, 1.5f, -0.66f, 0.0f, -1.38f, 1.08f, rng_range(rng, 0.08f, 0.14f) * s);
        mustache(mb, h, col);
        break;
    default:
        break;
    }
}

/* ======================================================================= extra garments */

/* Distance along (dx, dz) from the body axis to where the ray leaves the legs at height y.
 * Each leg is a circle of radius legR, except that going backwards its back is filled out under
 * the glutes (thigh_back_at, scaled by backMul). */
static float legs_exit(const Body *b, float y, float dx, float dz, float legR, float backMul)
{
    float rb = legR;
    if (dz < 0.0f && y > b->kneeY) rb = fmaxf(legR, thigh_back_at(b, y) * backMul);
    const float ez = dz * legR / rb;   /* squash z so each ellipse becomes a circle */
    const float a = dx * dx + ez * ez;
    float best = 0.0f;
    for (int side = -1; side <= 1; side += 2) {
        float cx = (float)side * b->legX;
        float bq = dx * cx;
        float disc = bq * bq - a * (cx * cx - legR * legR);
        if (disc >= 0.0f) best = fmaxf(best, (bq + sqrtf(disc)) / a);
    }
    return best;
}

/* Distance from the body axis to the torso surface in the polar direction th. The loft is
 * parameterised by an ellipse angle, and the bust / glute push moves points sideways too, so
 * the point at parameter th usually lies in a slightly different direction: solve for the
 * parameter that lands on th. */
static float torso_polar_radius(const Body *b, const TorsoKey *tk, float th, float mul)
{
    float phi = th;
    Vector3 q = torso_point_angle(b, tk, phi, mul);
    for (int it = 0; it < 6; it++) {
        float err = wrap_pi(th - atan2f(q.z, q.x));
        if (fabsf(err) < 1e-4f) break;
        phi += err;
        q = torso_point_angle(b, tk, phi, mul);
    }
    return sqrtf(q.x * q.x + q.z * q.z);
}

/* Radius of hem layer `layer` at height y in direction th: its own profile, but never inside
 * the torso, the legs (incl. trousers and boots) or any hem layer beneath it. */
static float hem_point_radius(const Body *b, int layer, float y, float th, bool topRow)
{
    const float s = b->s;
    const HemGeo *g = &b->hem[layer];
    float rr = hem_radius(g, fminf(y, g->topY), th);
    if (y > b->tk[0].y) {
        TorsoKey tk = torso_eval(b->tk, y);
        float mul = b->clothMul + 0.025f + 0.03f * (float)layer + (topRow ? 0.0f : 0.02f);
        rr = fmaxf(rr, torso_polar_radius(b, &tk, th, mul));
    }
    if (!topRow) {
        /* the leg's own radius, its clothing at this height (trousers, stockings, boots) and a
         * small margin */
        const float lt = (b->hipY - y) / (b->hipY - b->ankleY);
        float wear = 1.015f;
        if (lt < b->pantsT + 0.02f) wear = fmaxf(wear, 1.04f);
        if (lt > b->bootT - 0.03f) wear = fmaxf(wear, b->bootCuffs ? 1.28f : 1.17f);
        float legR = (y > b->kneeY ? b->thighR : b->calfR * 1.12f * 1.2f) * wear * 1.05f;
        /* above the hips the legs are inside the torso, which already keeps the hem out; fading
         * them out there stops the hem from jumping straight out to full width under the waist */
        legR *= 1.0f - smooth01((y - (b->hipY - 0.03f * s)) / (0.08f * s));
        if (legR > 1e-4f) rr = fmaxf(rr, legs_exit(b, y, cosf(th), sinf(th), legR, 1.07f));
    }
    for (int k = 0; k < layer; k++) {
        const HemGeo *in = &b->hem[k];
        if (y < in->botY - 0.01f * s || y > in->topY) continue;
        rr = fmaxf(rr, hem_point_radius(b, k, fmaxf(y, in->botY), th, y >= in->topY - 1e-4f) * 1.04f + 0.006f * s);
    }
    return rr;
}

/* 0..1: how much the legs (rather than the hips / glutes) are what a hem wraps around at
 * this height and direction. Hem vertices follow whichever bone moves that part. */
static float hem_leg_share(const Body *b, float y, float th)
{
    const float s = b->s;
    float torsoR = 0.0f;
    if (y > b->tk[0].y) {
        TorsoKey tk = torso_eval(b->tk, y);
        torsoR = torso_polar_radius(b, &tk, th, b->clothMul);
    }
    float legR = y > b->kneeY ? b->thighR : b->calfR;
    float dx = cosf(th), dz = sinf(th);
    float legExit = legs_exit(b, y, dx, dz, legR, 1.0f);
    if (legExit <= 0.0f) return 0.0f;
    return smoothstepf(-0.01f * s, 0.01f * s, legExit - torsoR);
}

/* One run of columns of a hem, N segments from angle th0 round by thSpan: a whole skirt, an open
 * one, or a single loincloth panel. */
static void build_hem_arc(MeshBuilder *mb, const Body *b, const Hem *hm, const HemGeo *g, int layer,
                          bool open, int N, float th0, float thSpan)
{
    const float s = b->s;
    const int cols = open ? N + 1 : N;
    const float yT = g->topY, yB = g->botY;

    /* rows: a base spread down the hem, plus dense rows through the hips and glutes, where the
     * body curves the most and a coarse row spacing would let it cut through between rows */
    float ts[48];
    int nr = 0;
    static const float BASE_TS[] = { 0.0f, 0.05f, 0.12f, 0.2f, 0.3f, 0.42f, 0.56f, 0.7f };
    const float span = fmaxf(yT - yB, 0.01f);
    const float trimF = hm->trim ? fminf(0.25f, 0.035f * s / span) : 0.0f;
    const float bandTop = fmaxf(b->hipY + 0.06f * s, b->buttY + b->buttUp), step = 0.02f * s;
    const float bandBot = fminf(b->hipY - 0.16f * s, b->buttY - b->buttDown - 0.04f * s);
    for (int k = 0; k < (int)COUNT_OF(BASE_TS); k++) {
        float y = lerpf(yT, yB, BASE_TS[k]);
        if (k > 0 && y < bandTop && y > bandBot) continue;
        ts[nr++] = BASE_TS[k];
    }
    for (float y = fminf(bandTop, yT - step); y > fmaxf(bandBot, yB + 0.03f * s) && nr < 40; y -= step)
        ts[nr++] = (yT - y) / span;
    /* insertion sort, then drop rows bunched closer than half a step */
    for (int i = 1; i < nr; i++)
        for (int j = i; j > 0 && ts[j] < ts[j - 1]; j--) { float tmp = ts[j]; ts[j] = ts[j - 1]; ts[j - 1] = tmp; }
    int w = 1;
    for (int i = 1; i < nr; i++)
        if ((ts[i] - ts[w - 1]) * span > step * 0.5f && ts[i] < 1.0f - trimF - 0.01f) ts[w++] = ts[i];
    nr = w;
    if (hm->trim) ts[nr++] = 1.0f - trimF;
    ts[nr++] = 1.0f;
    const int lipRow = nr;   /* extra inner ring gives the hem some visible thickness */

    /* cloth hangs: below its widest point a column never tucks back in (under big glutes it
     * falls straight down instead of following the body back in, then flaring out again) */
    float hang[32] = { 0 };
    for (int r = 0; r <= lipRow; r++) {
        bool lip = (r == lipRow);
        float t = lip ? 1.0f : ts[r];
        float y = lip ? yB + 0.025f * s : lerpf(yT, yB, t);
        for (int i = 0; i < cols; i++) {
            float th = th0 + thSpan * (float)i / (float)N;
            float rr;
            if (lip) {
                rr = hang[i] * 0.95f;
            } else {
                rr = hem_point_radius(b, layer, y, th, r == 0);
                if (r > 0) rr = fmaxf(rr, hang[i]);
                hang[i] = rr;
                if (hm->pleats) rr *= 1.0f + 0.05f * smooth01(t * 2.0f) * (float)(1 - (i & 1));   /* ridges stand out, valleys stay clear of the body */
            }
            rr /= cosf(0.5f * thSpan / (float)N);   /* circumscribed: the flat faces between columns stay outside the body */
            Vector3 p = v3(rr * cosf(th), y, rr * sinf(th));
            /* skirts are pulled along by the thighs further down */
            float side = cosf(th);
            /* below the hips the hem is shaped around the thighs, so it has to follow them
             * there too, or the bulge slides off the leg when the hips sway */
            /* Seated, the thighs swing up level: cloth that only followed the hips would hang
             * straight down through them. So from the hips down the hem follows the thighs more
             * and more (front and back alike: the front drapes over the lap, the back is sat on),
             * each column shared between the legs by how far round to each side it is, and below
             * the knees it hangs from the shins. */
            float legW = fmaxf(smooth01((b->hipY - 0.03f * s - y) / ((b->hipY - b->kneeY) * 0.55f)) * 0.92f, hem_leg_share(b, y, th) * 0.85f);
            /* the front goes with the thighs almost from the waist: seated, it's the lap */
            float front = smoothstepf(0.1f, 0.75f, sinf(th));
            legW = fmaxf(legW, front * smooth01((b->hipY + 0.05f * s - y) / (0.14f * s)) * 0.9f);
            /* above the hips follow the torso underneath (spine blend), like the cape */
            Skin sk = torso_skin(b, v3(p.x, fmaxf(y, b->pelvisY - 0.01f * s), p.z));
            if (legW > 0.0f) {
                float left = smoothstepf(-0.55f, 0.55f, side);
                float shin = smooth01((b->kneeY - 0.03f * s - y) / (0.16f * s));
                Skin legs = skin_mix(skin_two(BONE_THIGH_R, BONE_SHIN_R, shin), skin_two(BONE_THIGH_L, BONE_SHIN_L, shin), left);
                sk = skin_mix(sk, legs, legW);
            }
            g_pts[r * cols + i] = p;
            g_skins[r * cols + i] = sk;
        }
    }
    const int cc = open ? cols - 1 : cols;
    for (int r = 0; r < lipRow; r++) {
        for (int i = 0; i < cc; i++) {
            Color c = hm->col;
            if (hm->trim && r >= lipRow - 2) c = hm->trimCol;
            else if (r == lipRow - 1) c = col_scale(hm->col, 0.8f);
            if (hm->pleats && (i & 1)) c = col_scale(c, 0.86f);
            g_cols[r * cc + i] = c;
        }
    }
    mb_grid(mb, g_pts, g_skins, cols, lipRow + 1, !open, g_cols, hm->col);
}

static void build_hem(MeshBuilder *mb, const Body *b, const Hem *hm, const HemGeo *g, int layer)
{
    if (hm->panel > 0.0f) {   /* a loincloth: a panel at the front and one at the back */
        for (int k = 0; k < 2; k++) {
            const float c = k == 0 ? PI_F * 0.5f : -PI_F * 0.5f;
            build_hem_arc(mb, b, hm, g, layer, true, 6, c - hm->panel, 2.0f * hm->panel);
        }
    } else if (hm->openFront > 0.01f) {
        build_hem_arc(mb, b, hm, g, layer, true, 24, PI_F * 0.5f + hm->openFront, TAU_F - 2.0f * hm->openFront);
    } else {
        build_hem_arc(mb, b, hm, g, layer, false, 24, 0.0f, TAU_F);
    }
}

static bool long_back_hair(HairStyle h)
{
    return h == HAIR_LONG || h == HAIR_HIME || h == HAIR_WILD || h == HAIR_PONYTAIL || h == HAIR_TWINTAILS || h == HAIR_TWIN_PONYTAILS ||
           h == HAIR_HALF_UP;
}

static void build_cape(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (!o->cape) return;
    const float s = b->s;
    const float bottomY = b->shoulderY - o->capeLen * s;
    float back = fmaxf(b->chestDepth * b->clothMul, b->hipDepth + b->butt) + 0.02f * s;
    for (int i = 0; i < b->hemCount; i++) {
        float y = fmaxf(bottomY, b->hem[i].botY);
        back = fmaxf(back, hem_radius(&b->hem[i], y, -PI_F * 0.5f) + 0.02f * s);
    }
    float hairPad = long_back_hair(d->hairStyle) ? 0.06f * s : 0.0f;

    enum { N = 10, R = 5 };
    struct { float y, z, w, t; } rk[R] = {
        { b->shoulderY + 0.03f * s,           -(b->neckR * 1.45f + 0.014f * s),                     b->neckR * 2.2f,          0.010f * s },
        { b->shoulderY - 0.015f * s,          -(b->chestDepth * 0.82f * b->clothMul + 0.022f * s + hairPad),       b->shoulderHalf * 0.88f,  0.010f * s },
        { b->shoulderY - 0.25f * s,           -(b->chestDepth * b->clothMul + 0.031f * s + hairPad),               b->shoulderHalf * 0.98f,  0.010f * s },
        { lerpf(b->shoulderY, bottomY, 0.6f), -(fmaxf(back, b->chestDepth + hairPad) + 0.03f * s),   b->shoulderHalf * 1.05f,  0.010f * s },
        { bottomY,                            -(fmaxf(back, b->chestDepth + hairPad) + 0.05f * s),   b->shoulderHalf * 1.12f,  0.010f * s },
    };
    /* The key rows give the cape's shape; it is sampled into denser rows, each pushed back far
     * enough to clear the actual (clothed) torso behind it, bust, glutes and armour included. */
    enum { RR = 2 + 12 };
    const float dy = (rk[1].y - rk[R - 1].y) / (float)(RR - 2);
    for (int r = 0; r < RR; r++) {
        float y = r == 0 ? rk[0].y : rk[1].y - dy * (float)(r - 1);
        int k = 0;
        while (k < R - 2 && y < rk[k + 1].y) k++;
        float t = r == 0 ? 0.0f : clampf((rk[k].y - y) / (rk[k].y - rk[k + 1].y), 0.0f, 1.0f);
        float z = lerpf(rk[k].z, rk[k + 1].z, t), w = lerpf(rk[k].w, rk[k + 1].w, t), th = lerpf(rk[k].t, rk[k + 1].t, t);
        if (r > 0) {
            float bodyBack = 0.0f;
            for (int j = -1; j <= 1; j++) {
                float yy = y + 0.5f * dy * (float)j;
                if (yy <= b->tk[0].y || yy >= b->shoulderY) continue;
                TorsoKey tk = torso_eval(b->tk, yy);
                for (int a = 0; a <= 8; a++) {
                    Vector3 q = torso_point_angle(b, &tk, -PI_F * 0.5f + 0.9f * ((float)a / 4.0f - 1.0f), b->clothMul + 0.02f);
                    bodyBack = fmaxf(bodyBack, -q.z);
                }
            }
            if (b->capN) bodyBack = fmaxf(bodyBack, capelet_radius(b, y, -PI_F * 0.5f) + 0.01f * s);
            z = fminf(z, -(bodyBack + 0.02f * s + (y > b->waistY ? hairPad : 0.0f)));
        }
        for (int i = 0; i < N; i++) {
            float ph = TAU_F * (float)i / (float)N;
            Vector3 p = v3(w * cosf(ph), y, z + th * sinf(ph));
            g_pts[r * N + i] = p;
            /* follow the torso underneath (incl. the shoulders), so the body can't slide through it */
            g_skins[r * N + i] = torso_skin(b, v3(p.x, fmaxf(y, b->pelvisY - 0.01f * s), p.z));
        }
    }
    mb_grid(mb, g_pts, g_skins, N, RR, true, NULL, o->capeCol);
    mb_cap(mb, &g_pts[(RR - 1) * N], &g_skins[(RR - 1) * N], N, col_scale(o->capeCol, 0.9f));
    /* clasp on the collarbone, placed on the (clothed) torso surface */
    const float clY = b->shoulderY + 0.005f * s;
    TorsoKey ck = torso_eval(b->tk, clY);
    Vector3 cf = torso_point_angle(b, &ck, PI_F * 0.5f, b->clothMul + 0.02f);
    Vector3 clasp = v3(0.0f, clY, cf.z + 0.004f * s);
    unsigned char tag = mb->curTag;
    mb->curTag = MB_TAG_OTHER;
    mb_box(mb, clasp, v3(0.013f * s, 0.013f * s, 0.006f * s), v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1),
           o->buckleCol, torso_skin(b, clasp));
    mb->curTag = tag;
}

static void build_scarf(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (!o->scarf) return;
    const float s = b->s;
    enum { N = 12, R = 5 };
    float ys[R] = { b->neckBaseY - 0.012f * s, b->neckBaseY + 0.008f * s, b->neckBaseY + 0.03f * s,
                    b->neckBaseY + 0.05f * s, b->neckBaseY + 0.062f * s };
    float rs[R] = { 1.0f, 1.9f, 1.95f, 1.8f, 1.15f };
    for (int r = 0; r < R; r++) {
        TorsoKey tk = torso_eval(b->tk, ys[r]);
        for (int i = 0; i < N; i++) {
            float th = TAU_F * (float)i / (float)N;
            Vector3 p = v3(b->neckR * rs[r] * cosf(th), ys[r], 0.006f * s + b->neckR * rs[r] * 1.05f * sinf(th));
            if (r == 0) {   /* bottom ring hugs the shoulders */
                Vector3 q = torso_point_angle(b, &tk, th, b->clothMul + 0.06f);
                p.x = q.x; p.z = q.z;
            }
            g_pts[r * N + i] = p;
            g_skins[r * N + i] = r < 2 ? skin_two(BONE_CHEST, BONE_NECK, 0.4f) : skin_one(BONE_NECK);
        }
    }
    for (int i = 0; i < (R - 1) * N; i++) g_cols[i] = (i / N) % 2 ? col_scale(o->scarfCol, 0.9f) : o->scarfCol;
    mb_grid(mb, g_pts, g_skins, N, R, true, g_cols, o->scarfCol);

    /* two tails flowing down the back */
    for (int k = 0; k < 2; k++) {
        float x = (k == 0 ? 0.03f : -0.01f) * s;
        Vector3 root = v3(x, b->neckBaseY + 0.02f * s, -b->neckR * 1.8f);
        Ribbon rb = { (k == 0 ? 0.42f : 0.34f) * s, 0.034f * s, 0.008f * s, 1.0f, 0.85f, 0.0f, 0.03f };
        build_ribbon(mb, b, root, v3(0, -0.2f, -1.0f), Vector3Normalize(v3(k == 0 ? 0.15f : -0.1f, -1.0f, -0.3f)),
                     rb, col_scale(o->scarfCol, k == 0 ? 1.0f : 0.92f), false);
    }
}

static void build_sash_tails(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (!o->sash) return;
    const float s = b->s;
    TorsoKey tk = torso_eval(b->tk, belt_y(b, o));
    const float th = -PI_F * 0.5f - 0.6f;   /* back, toward the right hip */
    Vector3 q = torso_point_angle(b, &tk, th, belt_mul(b) + 0.03f);
    mb_box(mb, q, v3(0.022f * s, 0.02f * s, 0.016f * s), v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1),
           col_scale(o->sashCol, 0.9f), torso_skin(b, q));
    Vector3 out = Vector3Normalize(v3(cosf(th), 0.0f, sinf(th)));
    for (int k = 0; k < 2; k++) {
        Ribbon rb = { (k == 0 ? 0.30f : 0.24f) * s, 0.024f * s, 0.006f * s, 1.3f, 0.75f, 0.0f, 0.02f };
        Vector3 flow = Vector3Normalize(vadd(v3(0, -1.0f, 0), vmul(out, 0.2f + 0.15f * (float)k)));
        build_ribbon(mb, b, vadd(q, vmul(out, 0.01f * s)), out, flow, rb, o->sashCol, false);
    }
}

static void build_pauldrons(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (!o->pauldrons) return;
    for (int side = 0; side < 2; side++) {
        float sg = side_sign(side);
        Vector3 c = vadd(b->shoulderJ[side], v3(sg * 0.012f * b->s, 0.016f * b->s, 0.0f));
        mb_ellipsoid(mb, c, v3(b->uR * 2.0f, b->uR * 1.35f, b->uR * 1.9f), 8, 4, -0.25f,
                     o->pauldronCol, skin_one(UPPER[side]));
    }
}

/* A tail from the small of the back: a cat's curls up at the end, a demon's is thin, hangs in a lazy
 * S and ends in a spade. */
static void build_tail(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    if (!d->tail) return;
    const float s = b->s;
    const bool demon = d->race == RACE_DEMON;
    const float sx = (d->seed & 1u) ? 1.0f : -1.0f;   /* which way it leans */
    const Skin sk = skin_one(BONE_PELVIS);
    const float y = b->hipY + 0.03f * s;
    TorsoKey tk = torso_eval(b->tk, y);
    Vector3 back = torso_point_angle(b, &tk, -PI_F * 0.5f, b->clothMul);
    enum { K = 14 };
    Vector3 p[K];
    float rad[K];
    Color cols[K];
    static const Vector3 CAT[4] = { { 0.0f, 0.1f, -1.0f }, { 0.05f, -0.9f, -0.55f }, { 0.25f, -0.35f, -0.9f }, { 0.35f, 0.9f, -0.35f } };
    static const Vector3 DEM[4] = { { 0.0f, -0.1f, -1.0f }, { 0.1f, -1.0f, -0.4f }, { 0.35f, -0.6f, -0.7f }, { 0.1f, 0.35f, -0.9f } };
    const Vector3 *key = demon ? DEM : CAT;
    const float len = (demon ? 0.70f : 0.62f) * s;
    p[0] = v3(0.0f, y, back.z * 0.85f);
    for (int k = 0; k < K; k++) {
        float t = (float)k / (float)(K - 1);
        if (k > 0) {
            float u = ((float)k - 0.5f) / (float)(K - 1) * 3.0f;
            int i = u >= 2.0f ? 2 : (int)u;
            Vector3 dir = Vector3Lerp(key[i], key[i + 1], smooth01(u - (float)i));
            dir.x *= sx;
            p[k] = vadd(p[k - 1], vmul(Vector3Normalize(dir), len / (float)(K - 1)));
        }
        if (demon) rad[k] = lerpf(0.012f, 0.006f, t) * s;
        else rad[k] = 0.021f * s * (1.0f - 0.2f * t) * (k == K - 1 ? 0.45f : 1.0f);   /* rounded tip */
        cols[k] = col_scale(d->tailCol, (k & 1) ? 0.95f : 1.0f);
    }
    build_tube(mb, p, rad, K, demon ? 6 : 8, 1.0f, v3(1, 0, 0), cols, d->tailCol, sk);
    if (!demon) return;

    /* the spade: a flat arrowhead with barbs swept back, lying in the tail's plane of curl */
    Vector3 tip = p[K - 1];
    Vector3 T = Vector3Normalize(vsub(p[K - 1], p[K - 2]));
    Vector3 S = Vector3CrossProduct(T, v3(1, 0, 0));
    if (Vector3Length(S) < 1e-3f) S = v3(0, 1, 0);
    S = Vector3Normalize(S);
    Vector3 N = Vector3Normalize(Vector3CrossProduct(S, T));
    Vector3 ring[4] = {
        tip,
        vadd(tip, vadd(vmul(S, 0.032f * s), vmul(T, -0.018f * s))),
        vadd(tip, vmul(T, 0.058f * s)),
        vadd(tip, vadd(vmul(S, -0.032f * s), vmul(T, -0.018f * s))),
    };
    Vector3 m = vadd(tip, vmul(T, 0.02f * s));
    Vector3 top = vadd(m, vmul(N, 0.006f * s)), bot = vadd(m, vmul(N, -0.006f * s));
    Color sc = col_scale(d->tailCol, 0.92f);
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) % 4;
        tri_out(mb, top, ring[i], ring[j], m, sc, sk);
        tri_out(mb, bot, ring[j], ring[i], m, sc, sk);
    }
}

/* a membrane panel, double-sided: each side faces its own way, a hair apart */
static void wing_panel(MeshBuilder *mb, Vector3 a, Vector3 b, Vector3 c, Color col, Skin sk, float off)
{
    Vector3 n = Vector3CrossProduct(vsub(b, a), vsub(c, a));
    if (Vector3Length(n) < 1e-9f) return;
    Vector3 o = vmul(Vector3Normalize(n), off);
    mb_tri(mb, vadd(a, o), vadd(b, o), vadd(c, o), col, sk, sk, sk);
    mb_tri(mb, vsub(a, o), vsub(c, o), vsub(b, o), col, sk, sk, sk);
}

/* Bat wings from the shoulder blades, half spread: an arm up and out to the wrist, three fingers
 * fanning from it, and the membrane between them scalloped at the edge. */
static void build_wings(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    if (!d->wings) return;
    const float s = b->s;
    const Skin sk = skin_one(BONE_CHEST);
    const float y = b->chestY + 0.06f * s;
    TorsoKey tk = torso_eval(b->tk, y);
    const Color mem = d->wingCol, bone = col_scale(d->wingCol, 0.6f);
    for (int side = 0; side < 2; side++) {
        float sg = side_sign(side);
        Vector3 surf = torso_point_angle(b, &tk, -PI_F * 0.5f + sg * 0.35f, b->clothMul);
        Vector3 R = v3(surf.x * 0.9f, y, surf.z * 0.9f);
        Vector3 W = vadd(R, vmul(v3(sg * 0.20f, 0.20f, -0.17f), s));
        Vector3 F[3] = {
            vadd(W, vmul(v3(sg * 0.22f, 0.12f, -0.05f), s)),
            vadd(W, vmul(v3(sg * 0.27f, -0.08f, -0.06f), s)),
            vadd(W, vmul(v3(sg * 0.18f, -0.28f, -0.04f), s)),
        };
        Vector3 B = vadd(R, vmul(v3(sg * 0.04f, -0.20f, -0.05f), s));
        /* the trailing edge between two tips sags in towards the wrist */
#define SCALLOP(a, c, k) Vector3Lerp(Vector3Lerp((a), (c), 0.5f), W, (k))
        Vector3 edge[8] = { F[0], SCALLOP(F[0], F[1], 0.28f), F[1], SCALLOP(F[1], F[2], 0.28f), F[2], SCALLOP(F[2], B, 0.35f), B, R };
#undef SCALLOP
        for (int i = 0; i < 7; i++) wing_panel(mb, W, edge[i], edge[i + 1], col_scale(mem, ((i / 2) & 1) ? 0.88f : 1.0f), sk, 0.0015f * s);
        /* the bones: the arm, then a finger to each tip */
        Vector3 arm[2] = { R, W };
        float armR[2] = { 0.010f * s, 0.008f * s };
        build_tube(mb, arm, armR, 2, 6, 1.0f, v3(0, 0, 1), NULL, bone, sk);
        for (int f = 0; f < 3; f++) {
            Vector3 fp[2] = { W, F[f] };
            float fr[2] = { 0.006f * s, 0.0015f * s };
            build_tube(mb, fp, fr, 2, 5, 1.0f, v3(0, 0, 1), NULL, bone, sk);
        }
        mb_ellipsoid(mb, W, v3(0.011f * s, 0.011f * s, 0.011f * s), 6, 4, -PI_F * 0.5f, bone, sk);
    }
}

static void build_hat(MeshBuilder *mb, Rng *rng, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (o->hat != HAT_WITCH) return;
    const HeadShape *h = &b->head;
    const float s = b->s;
    const Skin sk = skin_one(BONE_HEAD);
    const float yb = h->c.y + h->hh * 0.5f;
    const Vector3 base = v3(h->c.x, yb, h->c.z - 0.006f * s);
    enum { N = 16 };

    /* brim: a closed band (inner top -> outer top -> outer bottom -> inner bottom -> back) */
    struct { float r, dy; } br[5] = {
        { 1.02f, 0.004f }, { 2.05f, -0.014f }, { 2.05f, -0.022f }, { 1.02f, -0.006f }, { 1.02f, 0.004f },
    };
    for (int r = 0; r < 5; r++) {
        for (int i = 0; i < N; i++) {
            float th = TAU_F * (float)i / (float)N;
            float droop = (r == 1 || r == 2) ? 0.012f * s * (0.5f + 0.5f * sinf(th)) : 0.0f;
            g_pts[r * N + i] = v3(base.x + h->hw * 1.12f * br[r].r * cosf(th), base.y + br[r].dy * s - droop,
                                  base.z + h->hd * 1.08f * br[r].r * sinf(th));
            g_skins[r * N + i] = sk;
        }
    }
    mb_grid(mb, g_pts, g_skins, N, 5, true, NULL, o->hatCol);

    /* cone, bent back at the tip */
    enum { K = 8 };
    const float H = 0.30f * s * rng_range(rng, 0.9f, 1.15f), bend = 0.11f * s;
    for (int k = 0; k < K; k++) {
        float t = (float)k / (float)(K - 1);
        float rad = powf(1.0f - t, 1.15f);
        Vector3 c = v3(base.x, base.y + H * t - 0.06f * s * powf(t, 4.0f), base.z - bend * t * t);
        for (int i = 0; i < N; i++) {
            float th = TAU_F * (float)i / (float)N;
            g_pts[k * N + i] = v3(c.x + h->hw * 1.12f * rad * cosf(th), c.y, c.z + h->hd * 1.08f * rad * sinf(th));
            g_skins[k * N + i] = sk;
        }
        if (k < K - 1) for (int i = 0; i < N; i++) g_cols[k * N + i] = k == 0 ? o->hatBand : o->hatCol;
    }
    mb_grid(mb, g_pts, g_skins, N, K, true, g_cols, o->hatCol);
}

/* A high standing collar round the neck, a little flared at the top, with trim round both edges (and,
 * over a shirt, the shirt's own collar just showing above it). A closed band: out and up the outside,
 * back down the inside. */
static void build_collar(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (!o->collar) return;
    const float s = b->s;
    enum { N = 14, R = 8 };
    const float y0 = b->neckBaseY - 0.016f * s, y1 = b->neckBaseY + 0.036f * s;
    struct { float y, r; } rk[R] = {
        { y0 - 0.004f * s, 1.16f }, { y0, 1.42f }, { y0 + 0.008f * s, 1.43f }, { y1 - 0.009f * s, 1.47f },
        { y1, 1.5f }, { y1, 1.34f }, { y1 - 0.02f * s, 1.25f }, { y0 + 0.004f * s, 1.15f },
    };
    for (int r = 0; r < R; r++) {
        for (int i = 0; i < N; i++) {
            const float th = TAU_F * (float)i / (float)N;
            const float rad = b->neckR * (rk[r].r + (o->capelet ? 0.1f : o->hood ? 0.22f : 0.0f));   /* outside a capelet's or hood's neck */
            g_pts[r * N + i] = v3(rad * cosf(th), rk[r].y, 0.006f * s + rad * 1.05f * sinf(th));
            g_skins[r * N + i] = rk[r].y < b->neckBaseY ? skin_two(BONE_CHEST, BONE_NECK, 0.45f) : skin_one(BONE_NECK);
        }
    }
    const Color inner = col_scale(o->collarCol, 0.82f);
    const Color strip[R - 1] = { o->trimCol, o->trimCol, o->collarCol, o->trimCol, o->undershirt ? o->undershirtCol : o->trimCol, inner, inner };
    for (int r = 0; r < R - 1; r++)
        for (int i = 0; i < N; i++) g_cols[r * N + i] = strip[r];
    mb_grid(mb, g_pts, g_skins, N, R, true, g_cols, o->collarCol);

    /* a ruffle round the top: a scalloped band flaring up and out, a shade lighter, with its
     * underside turned back in */
    if (o->collarFrill) {
        enum { F = 40, FR = 3 };
        const float base = b->neckR * (1.5f + (o->capelet ? 0.1f : o->hood ? 0.22f : 0.0f));
        const Color fc = col_mix(o->collarCol, WHITE, 0.25f);
        for (int r = 0; r < FR; r++) {
            for (int i = 0; i < F; i++) {
                const float th = TAU_F * (float)i / (float)F;
                const float wave = (i & 1) ? 1.0f : 0.9f;
                float rad, y;
                if (r == 0)      { rad = base * 0.97f; y = y1 - 0.003f * s; }
                else if (r == 1) { rad = base * lerpf(1.0f, 1.12f, wave); y = y1 + 0.015f * s * wave; }
                else             { rad = base * 0.95f; y = y1 + 0.004f * s; }
                g_pts[r * F + i] = v3(rad * cosf(th), y, 0.006f * s + rad * 1.05f * sinf(th));
                g_skins[r * F + i] = skin_one(BONE_NECK);
            }
        }
        for (int r = 0; r < FR - 1; r++)
            for (int i = 0; i < F; i++) g_cols[r * F + i] = r == 0 ? fc : col_scale(fc, 0.85f);
        mb_grid(mb, g_pts, g_skins, F, FR, true, g_cols, fc);
    }
}

/* A short cape round the shoulders and upper arms, open down the front, with trim along its hem and
 * both front edges, and a stone at each shoulder (jewelCol). It follows the chest and the shoulders,
 * and a little of the upper arms at its sides, so it moves with them. */
static void build_capelet(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (!o->capelet || b->capN < 2) return;
    const float s = b->s;
    /* columns round from the left front edge, the back, to the right front edge: a narrow one at
     * each edge for the trim */
    enum { NC = 24, COLS = NC + 3 };
    float u[COLS];
    const float edge = 0.016f;
    u[0] = 0.0f;
    for (int i = 0; i <= NC; i++) u[1 + i] = edge + (1.0f - 2.0f * edge) * (float)i / (float)NC;
    u[COLS - 1] = 1.0f;
    /* rows: the shape's rows, then the hem trim, then a lip turned in under it for some thickness */
    const int R = b->capN;
    const float trimH = 0.016f * s;
    float ys[CAP_ROWS + 2];
    int nr = 0;
    for (int r = 0; r < R; r++) ys[nr++] = b->capY[r];
    ys[nr - 1] = b->capY[R - 1] + trimH;
    ys[nr++] = b->capY[R - 1];
    const int rows = nr + 1;
    for (int r = 0; r < rows; r++) {
        const bool lip = r == rows - 1;
        const float y = lip ? ys[nr - 1] + 0.01f * s : ys[r];
        const float f = (b->capY[0] - y) / (b->capY[0] - b->capY[R - 1]);
        const float open = lerpf(0.1f, 0.3f, smooth01(f));   /* half the gap at the front, in radians */
        for (int c = 0; c < COLS; c++) {
            const float th = PI_F * 0.5f + open + (TAU_F - 2.0f * open) * u[c];
            float rr = capelet_radius(b, fmaxf(fminf(y, b->capY[0]), b->capY[R - 1]), th);
            if (lip) rr *= 0.95f;
            const Vector3 p = v3(rr * cosf(th), y, rr * sinf(th));
            /* the skin of the body right under it, so it moves as the shoulders do */
            const TorsoKey tk = torso_eval(b->tk, fminf(y, b->tk[TORSO_KEYS - 1].y));
            const float under = fminf(torso_polar_radius(b, &tk, th, 1.0f), rr) / fmaxf(rr, 1e-4f);
            Skin sk = torso_skin(b, v3(p.x * under, y, p.z * under));
            const float side = fabsf(cosf(th));
            const float arm = 0.3f * smoothstepf(0.55f, 0.95f, side) * smoothstepf(b->shoulderY + 0.01f * s, b->shoulderY - 0.08f * s, y);
            if (arm > 0.0f) sk = skin_mix(sk, skin_one(cosf(th) > 0.0f ? BONE_UPPERARM_L : BONE_UPPERARM_R), arm);
            g_pts[r * COLS + c] = p;
            g_skins[r * COLS + c] = sk;
        }
    }
    for (int r = 0; r < rows - 1; r++)
        for (int c = 0; c < COLS - 1; c++) {
            const bool trim = r >= nr - 2 || c == 0 || c == COLS - 2;
            g_cols[r * (COLS - 1) + c] = trim ? o->trimCol : o->capeletCol;
        }
    mb_grid(mb, g_pts, g_skins, COLS, rows, false, g_cols, o->capeletCol);

    /* a stone on each shoulder, at the front (on it, not part of the shell) */
    const unsigned char tag = mb->curTag;
    mb->curTag = MB_TAG_OTHER;
    for (int side = 0; side < 2; side++) {
        const float sg = side_sign(side), th = PI_F * 0.5f - sg * 1.05f;
        const float y = lerpf(b->capY[0], b->capY[R - 1], 0.42f);
        const float rr = capelet_radius(b, y, th);
        const Vector3 n = v3(cosf(th), 0.0f, sinf(th));
        const Vector3 c = v3(rr * cosf(th), y, rr * sinf(th));
        mb_ellipsoid(mb, vadd(c, vmul(n, 0.002f * s)), v3(0.008f * s, 0.008f * s, 0.008f * s), 6, 4, -PI_F * 0.5f, o->jewelCol,
                     torso_skin(b, v3(c.x * 0.7f, y, c.z * 0.7f)));
    }
    mb->curTag = tag;
}

/* The skin of a point on a shoulder cover (capelet or hood) at height y, angle th, radius rr: the
 * body's right under it, so it moves as the shoulders do, and a little of the upper arms at its sides. */
static Skin shoulder_cover_skin(const Body *b, float y, float th, float rr)
{
    const float s = b->s;
    const TorsoKey tk = torso_eval(b->tk, fminf(y, b->tk[TORSO_KEYS - 1].y));
    const float under = fminf(torso_polar_radius(b, &tk, th, 1.0f), rr) / fmaxf(rr, 1e-4f);
    Skin sk = torso_skin(b, v3(rr * cosf(th) * under, y, rr * sinf(th) * under));
    const float side = fabsf(cosf(th));
    const float arm = 0.3f * smoothstepf(0.55f, 0.95f, side) * smoothstepf(b->shoulderY + 0.01f * s, b->shoulderY - 0.08f * s, y);
    if (arm > 0.0f) sk = skin_mix(sk, skin_one(cosf(th) > 0.0f ? BONE_UPPERARM_L : BONE_UPPERARM_R), arm);
    return sk;
}

/* A hood lying down: folded round the neck and over the shoulders like a wide collar, open at the
 * front, and at the back the hood itself, hanging down between the shoulder blades. Columns run
 * round from the left front edge to the right; each runs from the neck down to the hood's edge at
 * that angle, then turns in under itself for some thickness. */
static void build_hood(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (!o->hood || !b->capHood || b->capN < 2) return;
    const float s = b->s;
    enum { COLS = 33, ROWS = 12 };
    const int rows = ROWS + 1;
    for (int r = 0; r < rows; r++) {
        const bool lip = r == rows - 1;
        const float v = lip ? 1.0f : (float)r / (float)(ROWS - 1);
        const float open = lerpf(0.32f, 0.85f, smooth01(v));   /* half the gap at the front, in radians */
        for (int c = 0; c < COLS; c++) {
            const float th = PI_F * 0.5f + open + (TAU_F - 2.0f * open) * (float)c / (float)(COLS - 1);
            const float bot = hood_bottom(b, th);
            float y = lerpf(b->capY[0], bot, v);
            float rr = capelet_radius(b, fmaxf(y, bot), th);
            if (lip) { rr *= 0.94f; y += 0.012f * s; }
            g_pts[r * COLS + c] = v3(rr * cosf(th), y, rr * sinf(th));
            g_skins[r * COLS + c] = shoulder_cover_skin(b, y, th, rr);
        }
    }
    /* the hood's opening at the back, along the top, in shadow */
    for (int r = 0; r < rows - 1; r++)
        for (int c = 0; c < COLS - 1; c++) {
            const Vector3 m = vadd(g_pts[r * COLS + c], g_pts[r * COLS + c + 1]);
            const float th = atan2f(m.z, m.x);
            const bool shade = r == 0 && hood_back(th) > 0.5f;
            g_cols[r * (COLS - 1) + c] = shade ? col_scale(o->hoodCol, 0.55f) : r == rows - 2 ? col_scale(o->hoodCol, 0.8f) : o->hoodCol;
        }
    mb_grid(mb, g_pts, g_skins, COLS, rows, false, g_cols, o->hoodCol);
}

/* A drop hanging from each ear: a small ring at the lobe and a long bead under it. */
static void build_earrings(MeshBuilder *mb, const Body *b, const CharacterDesc *d)
{
    const Outfit *o = &d->outfit;
    if (!o->earrings || d->catEars) return;
    const HeadShape *h = &b->head;
    const float fs = h->hh / 0.135f;
    const Skin sk = skin_one(BONE_HEAD);
    for (int side = 0; side < 2; side++) {
        const float sg = side_sign(side);
        const Vector3 lobe = vadd(head_point(h, -0.2f, sg * PI_F * 0.5f, 1.0f), v3(sg * 0.006f * fs, 0.0f, -0.004f * fs));
        mb_ellipsoid(mb, lobe, v3(0.0035f * fs, 0.0035f * fs, 0.0035f * fs), 6, 4, -PI_F * 0.5f, col_scale(o->jewelCol, 0.8f), sk);
        mb_ellipsoid(mb, vadd(lobe, v3(0.0f, -0.016f * fs, 0.0f)), v3(0.0042f * fs, 0.011f * fs, 0.0042f * fs), 6, 5, -PI_F * 0.5f,
                     o->jewelCol, sk);
    }
}

/* ======================================================================= entry point */

void chargen_build(const CharacterDesc *d, Skeleton *sk, MeshBuilder *mb)
{
    Body b;
    compute_body(d, &b);
    build_skeleton(&b, sk);

    Rng rng;
    rng_seed(&rng, (uint64_t)d->seed * 0x9E3779B97F4A7C15ULL + 17u);

    mb->curTag = MB_TAG_BODY;
    build_torso(mb, &b, d);
    build_neck(mb, &b, d);
    mb->curTag = MB_TAG_HEAD;
    build_head(mb, &b, d);
    for (int side = 0; side < 2; side++) {
        mb->curTag = MB_TAG_LIMB;
        build_arm(mb, &b, d, side);
        build_hand(mb, &b, d, side);
        mb->curTag = MB_TAG_BODY;
        build_leg(mb, &b, d, side);
        mb->curTag = MB_TAG_OTHER;   /* feet poke out under skirts by design */
        build_foot(mb, &b, d, side);
    }
    for (int i = 0; i < d->outfit.hemCount; i++) {
        mb->curTag = (unsigned char)(MB_TAG_SHELL0 + i);
        build_hem(mb, &b, &d->outfit.hems[i], &b.hem[i], i);
    }
    mb->curTag = MB_TAG_HAIR;
    build_hair(mb, &rng, &b, d);
    mb->curTag = MB_TAG_HEAD;
    build_facial_hair(mb, &rng, &b, d);
    build_earrings(mb, &b, d);
    mb->curTag = MB_TAG_CAPE;
    build_cape(mb, &b, d);
    mb->curTag = MB_TAG_CAPELET;
    build_capelet(mb, &b, d);
    build_hood(mb, &b, d);
    mb->curTag = MB_TAG_OTHER;
    build_collar(mb, &b, d);
    build_scarf(mb, &b, d);
    build_halter(mb, &b, d);
    build_choker(mb, &b, d);
    build_sash_tails(mb, &b, d);
    build_pauldrons(mb, &b, d);
    build_hat(mb, &rng, &b, d);
    build_tail(mb, &b, d);
    build_wings(mb, &b, d);
    mb->curTag = MB_TAG_OTHER;
}

/* a skirt that's the rest of a long top: the same colour, open down the front */
static bool coat_skirt(const Outfit *o, const Hem *h)
{
    return o->topStyle == TOP_LONG && h->fromWaist && h->openFront > 0.01f && h->panel <= 0.0f && col_eq(h->col, o->top);
}

void chargen_outfit_summary(const Outfit *o, char *buf, int n)
{
    buf[0] = '\0';
    int len = 0;
#define ADD(str) do { len += snprintf(buf + len, (size_t)(n - len > 0 ? n - len : 0), "%s%s", len ? ", " : "", (str)); } while (0)
#define ADDF(...) do { char t_[64]; snprintf(t_, sizeof t_, __VA_ARGS__); ADD(t_); } while (0)
    bool longCoat = false, robe = false;
    for (int i = 0; i < o->hemCount; i++) {
        if (o->hems[i].fromWaist && !coat_skirt(o, &o->hems[i])) continue;
        if (o->hems[i].len > 0.8f) robe = true;
        else if (o->hems[i].openFront > 0.01f && o->hems[i].len > 0.4f) longCoat = true;
    }
    const bool plunge = o->neckline > 0.3f;
    const bool sleeveless = o->sleeve <= 0.02f;
    switch (o->topStyle) {
    case TOP_SHIRT:
        ADDF("%s%s", plunge ? "plunging " : "", sleeveless ? "sleeveless shirt" : (o->sleeve > 0.9f ? "long-sleeved shirt" : "short-sleeved shirt"));
        break;
    case TOP_LONG:
        ADDF("%s%s%s", plunge ? "open-fronted " : "", sleeveless ? "sleeveless " : "", robe ? "robe" : (longCoat ? "long coat" : "tunic"));
        break;
    case TOP_MIDRIFF: ADDF("%scrop top, bare midriff", plunge ? "plunging " : ""); break;
    case TOP_CROP:    ADD(o->armoured ? "armoured chest band" : "chest wrap"); break;
    case TOP_BANDEAU: ADD(o->armoured ? (o->halter ? "armoured halter bikini top" : "armoured bikini top") : (o->halter ? "halter bikini top" : "bandeau top")); break;
    default:          ADD(o->vest && o->vestOpen > 0.3f ? "bare chest" : "bare-chested"); break;
    }
    if (o->sleeveStart > 0.0f && !sleeveless) ADD("detached sleeves");
    if (o->cuffs && !sleeveless) ADD("banded cuffs");
    if (o->undershirt) ADD(o->stripes ? "striped shirt underneath" : o->pintucks ? "pintucked shirt underneath" : "shirt underneath");
    if (o->buttons) ADD("row of buttons down the front");
    if (o->collar) ADD(o->collarFrill ? "frilled high collar" : "high collar");
    if (o->capelet) ADD("capelet");
    if (o->hood) ADD("hood");
    if (o->vest) {
        const char *v = o->vestMul >= 1.1f ? "breastplate" : "vest";
        if (o->vestOpen > 0.3f) ADDF("open %s", v);
        else if (o->vestShort) ADD(o->vestMul >= 1.1f ? "short breastplate" : "bolero");
        else ADD(v);
    }
    for (int i = 0; i < o->hemCount; i++) {
        const Hem *h = &o->hems[i];
        if (!h->fromWaist || coat_skirt(o, h)) continue;
        const char *low = o->lowRise ? "low-slung " : "";
        if (h->panel > 0.0f) ADDF("%sloincloth", low);
        else if (o->kind == OUTFIT_BARBARIAN) ADDF("%skilt", low);
        else if (h->openFront > 0.01f) ADDF("%sopen-fronted %s", low, h->len > 0.5f ? "sarong skirt" : "skirt");
        else if (h->pleats) ADDF("%s%s", low, h->len < 0.22f ? "pleated miniskirt" : "pleated skirt");
        else if (h->len < 0.3f && o->kind != OUTFIT_DANCER && o->kind != OUTFIT_RANGER) ADDF("%stassets", low);
        else ADDF("%s%s", low, h->len < 0.22f ? "miniskirt" : "skirt");
    }
    if (o->pants) {
        if (o->pantsLen < 0.15f) { if (o->hemCount == 0) ADD("bikini bottoms"); }
        else ADDF("%s%s", o->lowRise ? "low-slung " : "", o->pantsLen < 0.22f ? "short shorts" : (o->pantsLen < 0.35f ? "shorts" : (o->pantsLen < 0.9f ? "breeches" : "trousers")));
    }
    if (o->stockings) ADD(o->stockingTop >= 0.98f ? "tights" : "stockings");
    if (o->garters) ADD("thigh garters");
    if (o->sandals) ADD(o->laces ? "lace-up sandals" : "sandals");
    else if (o->barefoot) ADD("barefoot");
    else if (o->bootCuffs && o->bootHeight > 0.2f) ADD(o->bootHeight > 0.5f ? "cuffed thigh boots" : "cuffed boots");
    else ADD(o->bootHeight > 0.5f ? "thigh boots" : (o->bootHeight > 0.2f ? "boots" : "shoes"));
    if (o->sash) ADD("sash");
    else if (o->belt) ADD(o->lowRise ? "low-slung belt" : (o->beltUnder && o->undershirt) ? "belt under the top" : "belt");
    if (o->gloves) ADD("gloves");
    if (o->bracers) ADD("bracers");
    if (o->pauldrons) ADD("pauldrons");
    if (o->armbands) ADD("armbands");
    if (o->bracelets) ADD("bracelets");
    if (o->anklets) ADD("anklets");
    if (o->choker) ADD("choker");
    if (o->earrings) ADD("earrings");
    if (o->hairClip) ADD("hair ornament");
    if (o->scarf) ADD("scarf");
    if (o->cape) ADD("cape");
    if (o->hat == HAT_WITCH) ADD("witch hat");
#undef ADDF
#undef ADD
}

/* ======================================================================= face mesh + measurements */

void chargen_face_rig(const CharacterDesc *d, FaceRig *out)
{
    Body b;
    compute_body(d, &b);
    out->c[0] = b.head.c.x; out->c[1] = b.head.c.y; out->c[2] = b.head.c.z;
    out->hw = b.head.hw; out->hh = b.head.hh; out->hd = b.head.hd;
    out->jaw = b.head.jaw; out->chin = b.head.chin; out->chinTaper = b.head.chinTaper;
}

/* How much each vertex belongs to the bust and to the glutes: the same domes that push them out
 * of the torso, read back at the vertex's angle round the body and its height. Only vertices on
 * the torso count (skinned to the chest and spine, or the pelvis, spine and thighs), so hair, arms
 * and anything hanging in front stay out of it; clothes over the torso go along. side: 1 on the
 * left (+X), 0 on the right, blended across the middle. */
void chargen_jiggle_weights(const CharacterDesc *d, const Vector3 *pos, const Skin *skin, int n, float *bust, float *glute,
                            float *side, Vector3 anchors[4])
{
    Body b;
    compute_body(d, &b);
    const float s = b.s;
    for (int i = 0; i < n; i++) {
        float chest = 0.0f, hips = 0.0f;
        for (int j = 0; j < 4; j++) {
            int bone = skin[i].bone[j];
            float w = skin[i].w[j];
            if (bone == BONE_CHEST || bone == BONE_SPINE) chest += w;
            if (bone == BONE_PELVIS || bone == BONE_SPINE || bone == BONE_THIGH_L || bone == BONE_THIGH_R) hips += w;
        }
        Vector3 p = pos[i];
        bust[i] = glute[i] = 0.0f;
        side[i] = clampf(0.5f + p.x / (0.06f * s), 0.0f, 1.0f);
        if (b.bustAmt > 0.004f * s && chest > 0.25f && p.z > 0.0f) {
            float th = atan2f(p.z / fmaxf(b.chestDepth, 1e-3f), p.x / fmaxf(b.chestHalf, 1e-3f));
            bust[i] = dome_pair(th, p.y, PI_F * 0.5f, 0.47f * (0.5f + 0.5f * b.bustSpread), 0.50f * b.bustSpread, b.bustY, b.bustUp,
                                b.bustDown, b.bustRound) * smooth01((chest - 0.25f) / 0.5f);
        }
        if (b.butt > 0.0f && hips > 0.25f && p.z < 0.0f) {
            float th = atan2f(p.z / fmaxf(b.hipDepth, 1e-3f), p.x / fmaxf(b.hipHalf, 1e-3f));
            glute[i] = dome_pair(th, p.y, -PI_F * 0.5f, 0.45f * (0.5f + 0.5f * b.buttSpread), 0.74f * b.buttSpread, b.buttY, b.buttUp,
                                 b.buttDown, 0.0f) * smooth01((hips - 0.25f) / 0.5f);
            /* a tail is rooted there: it goes along at its root, but not further out */
            if (d->tail) {
                float backD = b.hipDepth + b.butt;
                glute[i] *= 1.0f - smoothstepf(backD * 1.3f, backD * 1.8f, -p.z);
            }
        }
    }
    /* where each side's mass sits, in the bind pose: left and right bust, left and right glute */
    float bx = b.chestHalf * 0.45f, gx = b.hipHalf * 0.45f;
    anchors[0] = v3(bx, b.bustY, b.chestDepth + b.bustAmt * 0.5f);
    anchors[1] = v3(-bx, b.bustY, b.chestDepth + b.bustAmt * 0.5f);
    anchors[2] = v3(gx, b.buttY, -(b.hipDepth + b.butt * 0.5f));
    anchors[3] = v3(-gx, b.buttY, -(b.hipDepth + b.butt * 0.5f));
}

void chargen_measure(const CharacterDesc *d, BodyMeasure *m)
{
    Body b;
    compute_body(d, &b);
    memset(m, 0, sizeof *m);
    m->s = b.s;
    m->headCenter = b.head.c;
    m->headHalfW = b.head.hw; m->headHalfH = b.head.hh; m->headHalfD = b.head.hd;
    m->shoulderHalf = b.shoulderHalf;
    m->chestHalf = b.chestHalf * b.clothMul; m->chestDepth = b.chestDepth * b.clothMul + b.bustAmt * 0.6f;
    m->waistHalf = b.waistHalf * b.clothMul; m->waistDepth = b.waistDepth * b.clothMul + b.belly;
    m->hipHalf = b.hipHalf * b.clothMul; m->hipDepth = b.hipDepth * b.clothMul;
    m->backDepth = b.chestDepth * b.clothMul;
    m->buttDepth = b.hipDepth * b.clothMul + b.butt;
    m->upperLen = b.upperLen; m->foreLen = b.foreLen; m->handLen = b.handLen;
    m->thighLen = b.hipY - b.kneeY; m->shinLen = b.kneeY - b.ankleY; m->ankleY = b.ankleY;
    m->armR = b.uR; m->foreR = b.foreR; m->thighR = b.thighR; m->calfR = b.calfR; m->neckR = b.neckR;
    m->chestY = b.chestY; m->waistY = b.waistY; m->hipY = b.hipY; m->shoulderY = b.shoulderY;
    m->bustY = b.bustY;
}

/* ------------------------------------------------------------------ bonneteer's CharacterParts */

void chargen_jiggle_amp(const CharacterDesc *d, float amp[2])
{
    /* a bigger mass swings further (a flat chest, or pecs, hardly at all) */
    amp[0] = Clamp((d->bust - 0.15f) / 0.85f, 0.0f, 1.0f) * (1.0f + 0.35f * fmaxf(0.0f, d->bust - 1.0f));
    amp[1] = (0.35f + 0.65f * Clamp(d->femininity, 0.0f, 1.0f)) * (1.0f + 0.3f * fmaxf(0.0f, d->glutes - 1.0f));
}

void chargen_face_look(const CharacterDesc *d, FaceLook *out)
{
    memset(out, 0, sizeof *out);
    out->skin = d->skin;
    out->brows = d->brows;
    out->eyes = d->eyes;
    out->lips = d->lips;
    out->eyeSize = d->eyeSize;
    out->eyeTilt = d->eyeTilt;
    out->browTilt = d->browTilt;
    out->femininity = d->femininity;
    out->lashes = d->lashes;
}

void chargen_parts(const CharacterDesc *d, CharacterParts *out)
{
    memset(out, 0, sizeof *out);
    out->seed = d->seed;
    mb_init(&out->body);
    chargen_build(d, &out->skel, &out->body);
    chargen_face_look(d, &out->look);
    chargen_face_rig(d, &out->rig);
    chargen_face_preset(d->expression, d, &out->rest);
    chargen_measure(d, &out->measure);
    const int n = out->body.count;
    out->bust = calloc((size_t)n, sizeof(float));
    out->glute = calloc((size_t)n, sizeof(float));
    out->side = calloc((size_t)n, sizeof(float));
    chargen_jiggle_weights(d, out->body.pos, out->body.skin, n, out->bust, out->glute, out->side, out->anchor);
    chargen_jiggle_amp(d, out->amp);
}

/* ======================================================================= colour names and palettes */

static int nearest(const NamedColor *pal, int n, Color c)
{
    int best = 0;
    float bd = 1e30f;
    for (int i = 0; i < n; i++) {
        float dr = (float)(pal[i].c.r - c.r), dg = (float)(pal[i].c.g - c.g), db = (float)(pal[i].c.b - c.b);
        float d = dr * dr + dg * dg + db * db;
        if (d < bd) bd = d, best = i;
    }
    return best;
}

void chargen_name_colours(CharacterDesc *d)
{
    d->hairColorName = HAIR_COLORS[nearest(HAIR_COLORS, COUNT_OF(HAIR_COLORS), d->hair)].name;
    d->eyeColorName = EYE_COLORS[nearest(EYE_COLORS, COUNT_OF(EYE_COLORS), d->eyes)].name;
    d->skinColorName = NULL;
    if (d->race == RACE_ORC) d->skinColorName = ORC_SKIN[nearest(ORC_SKIN, COUNT_OF(ORC_SKIN), d->skin)].name;
    else if (d->race == RACE_DEMON) d->skinColorName = DEMON_SKIN[nearest(DEMON_SKIN, COUNT_OF(DEMON_SKIN), d->skin)].name;
}

int chargen_palette(const char *which, Color *out, int max)
{
    int n = 0;
#define PUT(c) do { if (n < max) out[n] = (c); n++; } while (0)
    if (!strcmp(which, "hair")) for (int i = 0; i < COUNT_OF(HAIR_COLORS); i++) PUT(HAIR_COLORS[i].c);
    else if (!strcmp(which, "eyes")) for (int i = 0; i < COUNT_OF(EYE_COLORS); i++) PUT(EYE_COLORS[i].c);
    else if (!strcmp(which, "skin")) {
        for (int i = 0; i < COUNT_OF(SKIN_TONES); i++) PUT(SKIN_TONES[i]);
        for (int i = 0; i < COUNT_OF(ORC_SKIN); i++) PUT(ORC_SKIN[i].c);
        for (int i = 0; i < COUNT_OF(DEMON_SKIN); i++) PUT(DEMON_SKIN[i].c);
    } else if (!strcmp(which, "cloth")) {
        const Color *sets[] = { CLOTH_LINEN, CLOTH_DULL, CLOTH_BRIGHT, COAT, CLOTH_DARK, SILK };
        const int counts[] = { COUNT_OF(CLOTH_LINEN), COUNT_OF(CLOTH_DULL), COUNT_OF(CLOTH_BRIGHT), COUNT_OF(COAT), COUNT_OF(CLOTH_DARK), COUNT_OF(SILK) };
        for (int s = 0; s < 6; s++) for (int i = 0; i < counts[s]; i++) PUT(sets[s][i]);
    } else if (!strcmp(which, "leather")) {
        for (int i = 0; i < COUNT_OF(LEATHER); i++) PUT(LEATHER[i]);
        for (int i = 0; i < COUNT_OF(METAL); i++) PUT(METAL[i]);
        for (int i = 0; i < COUNT_OF(FUR); i++) PUT(FUR[i]);
    } else if (!strcmp(which, "trim")) {
        for (int i = 0; i < COUNT_OF(TRIM); i++) PUT(TRIM[i]);
        for (int i = 0; i < COUNT_OF(JEWEL); i++) PUT(JEWEL[i]);
        for (int i = 0; i < COUNT_OF(ACCENT); i++) PUT(ACCENT[i]);
    } else if (!strcmp(which, "horn")) {
        for (int i = 0; i < COUNT_OF(HORN); i++) PUT(HORN[i]);
        for (int i = 0; i < COUNT_OF(WING); i++) PUT(WING[i]);
    }
#undef PUT
    return n < max ? n : max;
}
