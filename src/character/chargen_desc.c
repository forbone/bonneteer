/* chargen_desc.c - a CharacterDesc as text, and what each of its fields is, for editors.
 *
 * One table lists every field an editor can change: its key in the text, a label, a group, its
 * type and range. Writing, reading, restyling and the JSON schema all walk that table, so a new
 * field in CharacterDesc is one line here.
 */
#include "character/chargen.h"

#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum FieldType { FT_FLOAT, FT_BOOL, FT_COLOR, FT_ENUM, FT_INT } FieldType;

/* F_NEW: a part added after descriptions were first saved. A description that names every older
 * field (one chargen_desc_write wrote before the part existed) reads without it, instead of taking
 * it from the seed, so a saved look stays the look it was: a new part is off, and a new number is
 * at the low end of its range, which is how things were before it. */
enum { F_ADV = 1, F_CLOTHES = 2, F_NEW = 4 };

typedef struct Field {
    const char *key, *label, *group;
    FieldType type;
    size_t off;
    float min, max;
    const char *const *names;    /* FT_ENUM: the values' names, NULL-terminated */
    const char *const *labels;   /* FT_ENUM: how to show them */
    const char *palette;         /* FT_COLOR: chargen_palette() set to offer */
    unsigned flags;
} Field;

static const char *const RACE_K[] = { "human", "elf", "orc", "demon", "catfolk", NULL };
static const char *const RACE_L[] = { "Human", "Elf", "Orc", "Succubus / incubus", "Catfolk" };
static const char *const HAIR_K[] = { "buzz", "spiky", "messy", "bob", "hime", "long", "ponytail", "twintails", "buns", "wild",
                                      "twin_ponytails", "half_up", NULL };
static const char *const HAIR_L[] = { "Buzz cut", "Spiky", "Messy", "Bob", "Hime cut", "Long", "Ponytail", "Twin tails", "Buns", "Wild mane",
                                      "Twin ponytails (long, low)", "Half-up (very long, gathered at the back)" };
static const char *const FACIAL_K[] = { "none", "mustache", "goatee", "full_beard", "long_beard", NULL };
static const char *const FACIAL_L[] = { "None", "Mustache", "Goatee", "Full beard", "Long beard" };
static const char *const EXPR_K[] = { "neutral", "smile", "surprised", NULL };
static const char *const EXPR_L[] = { "Neutral", "Smile", "Surprised" };
static const char *const OUTFIT_K[] = { "blademaster", "mage", "knight", "rogue", "adventurer", "villager", "barbarian",
                                        "dancer", "gladiator", "ranger", "corsair", NULL };
static const char *const OUTFIT_L[] = { "Blademaster", "Mage", "Knight", "Rogue", "Adventurer", "Villager", "Barbarian",
                                        "Dancer", "Gladiator", "Ranger", "Corsair" };
static const char *const TOP_K[] = { "none", "shirt", "long", "crop", "bandeau", "midriff", NULL };
static const char *const TOP_L[] = { "None (bare)", "Shirt", "Long (coat, robe)", "Tube top", "Bikini top", "Cropped shirt" };
static const char *const HAT_K[] = { "none", "witch", NULL };
static const char *const HAT_L[] = { "None", "Witch's hat" };

#define D(m) offsetof(CharacterDesc, m)
#define O(m) offsetof(CharacterDesc, outfit.m)
#define FL(k, l, g, m, lo, hi) { k, l, g, FT_FLOAT, D(m), lo, hi, NULL, NULL, NULL, 0 }
#define BO(k, l, g, m) { k, l, g, FT_BOOL, D(m), 0, 1, NULL, NULL, NULL, 0 }
#define CO(k, l, g, m, pal) { k, l, g, FT_COLOR, D(m), 0, 0, NULL, NULL, pal, 0 }
#define EN(k, l, g, m, K, L) { k, l, g, FT_ENUM, D(m), 0, 0, K, L, NULL, 0 }
/* clothes: kept only while the outfit stays (chargen_desc_restyle) */
#define OFL(k, l, g, m, lo, hi, fl) { k, l, g, FT_FLOAT, O(m), lo, hi, NULL, NULL, NULL, F_CLOTHES | (fl) }
#define OBO(k, l, g, m) { k, l, g, FT_BOOL, O(m), 0, 1, NULL, NULL, NULL, F_CLOTHES }
#define OCO(k, l, g, m, pal) { k, l, g, FT_COLOR, O(m), 0, 0, NULL, NULL, pal, F_CLOTHES }
#define OEN(k, l, g, m, K, L) { k, l, g, FT_ENUM, O(m), 0, 0, K, L, NULL, F_CLOTHES }
/* clothes added later (F_NEW) */
#define NBO(k, l, g, m) { k, l, g, FT_BOOL, O(m), 0, 1, NULL, NULL, NULL, F_CLOTHES | F_NEW }
#define NCO(k, l, g, m, pal) { k, l, g, FT_COLOR, O(m), 0, 0, NULL, NULL, pal, F_CLOTHES | F_NEW }
#define NFL(k, l, g, m, lo, hi) { k, l, g, FT_FLOAT, O(m), lo, hi, NULL, NULL, NULL, F_CLOTHES | F_NEW }
#define HEM(n, i)                                                                                    \
    OFL("hem" #n ".len", "Length", "Skirt " #n, hems[i].len, 0.05f, 1.0f, 0),                       \
    OFL("hem" #n ".flare", "Flare", "Skirt " #n, hems[i].flare, 1.0f, 1.7f, 0),                     \
    OBO("hem" #n ".fromWaist", "From the waist (not the hips)", "Skirt " #n, hems[i].fromWaist),    \
    OFL("hem" #n ".openFront", "Open at the front", "Skirt " #n, hems[i].openFront, 0.0f, 1.6f, 0), \
    OFL("hem" #n ".panel", "Loincloth panels (0 = a skirt)", "Skirt " #n, hems[i].panel, 0.0f, 1.0f, 0), \
    OBO("hem" #n ".pleats", "Pleats", "Skirt " #n, hems[i].pleats),                                 \
    OCO("hem" #n ".col", "Colour", "Skirt " #n, hems[i].col, "cloth"),                              \
    OBO("hem" #n ".trim", "Trim", "Skirt " #n, hems[i].trim),                                       \
    OCO("hem" #n ".trimCol", "Trim colour", "Skirt " #n, hems[i].trimCol, "trim")

static const Field FIELDS[] = {
    EN("race", "Race", "Character", race, RACE_K, RACE_L),
    OEN("outfit", "Outfit", "Character", kind, OUTFIT_K, OUTFIT_L),
    EN("expression", "Resting face", "Character", expression, EXPR_K, EXPR_L),

    FL("height", "Height (m)", "Body", height, 1.40f, 2.10f),
    FL("femininity", "Frame (masculine to feminine)", "Body", femininity, 0.0f, 1.0f),
    FL("build", "Build (slim to heavy)", "Body", build, 0.0f, 1.0f),
    FL("muscle", "Muscle", "Body", muscle, 0.0f, 1.0f),
    FL("bust", "Bust", "Body", bust, 0.0f, 3.0f),
    FL("glutes", "Glutes", "Body", glutes, 0.5f, 3.0f),
    FL("waist", "Waist", "Body", waist, 0.70f, 1.45f),
    FL("hips", "Hips", "Body", hips, 0.80f, 1.40f),
    FL("shoulders", "Shoulders", "Body", shoulders, 0.80f, 1.40f),
    FL("legRatio", "Leg length", "Body", legRatio, 0.90f, 1.12f),
    FL("headScale", "Head size", "Body", headScale, 0.90f, 1.12f),

    FL("jaw", "Jaw width", "Face", jaw, 0.72f, 0.98f),
    FL("chin", "Chin", "Face", chin, 0.0f, 0.10f),
    FL("eyeSize", "Eye size", "Face", eyeSize, 0.70f, 1.25f),
    FL("eyeTilt", "Eye tilt", "Face", eyeTilt, -0.20f, 0.30f),
    FL("browTilt", "Brow tilt", "Face", browTilt, -0.30f, 0.40f),
    FL("noseSize", "Nose size", "Face", noseSize, 0.50f, 1.40f),
    BO("lashes", "Lashes", "Face", lashes),
    BO("blush", "Blush", "Face", blush),

    CO("skin", "Skin", "Colours", skin, "skin"),
    CO("hair", "Hair", "Colours", hair, "hair"),
    CO("brows", "Brows", "Colours", brows, "hair"),
    CO("eyes", "Eyes", "Colours", eyes, "eyes"),
    CO("lips", "Lips", "Colours", lips, "skin"),

    EN("hairStyle", "Hairstyle", "Hair", hairStyle, HAIR_K, HAIR_L),
    BO("ahoge", "A stray strand on top", "Hair", ahoge),
    EN("facialHair", "Facial hair", "Hair", facialHair, FACIAL_K, FACIAL_L),

    BO("pointedEars", "Pointed ears", "Ears, horns, tail", pointedEars),
    FL("earSize", "Ear size", "Ears, horns, tail", earSize, 0.40f, 1.40f),
    BO("catEars", "Cat ears", "Ears, horns, tail", catEars),
    BO("horns", "Horns", "Ears, horns, tail", horns),
    FL("hornLen", "Horn length", "Ears, horns, tail", hornLen, 0.50f, 1.60f),
    CO("hornCol", "Horn colour", "Ears, horns, tail", hornCol, "horn"),
    BO("tail", "Tail", "Ears, horns, tail", tail),
    CO("tailCol", "Tail colour", "Ears, horns, tail", tailCol, "horn"),
    BO("wings", "Wings", "Ears, horns, tail", wings),
    CO("wingCol", "Wing colour", "Ears, horns, tail", wingCol, "horn"),

    OEN("topStyle", "Top", "Top", topStyle, TOP_K, TOP_L),
    OCO("top", "Colour", "Top", top, "cloth"),
    OFL("sleeve", "Sleeves (none to the wrist)", "Top", sleeve, 0.0f, 1.0f, 0),
    OFL("sleeveStart", "Detached sleeves from", "Top", sleeveStart, 0.0f, 0.8f, 0),
    OFL("sleeveFlare", "Sleeve flare", "Top", sleeveFlare, 0.0f, 1.0f, 0),
    OFL("neckline", "Neckline (closed to a deep V)", "Top", neckline, 0.0f, 1.0f, 0),
    OBO("halter", "Halter straps", "Top", halter),
    OBO("armoured", "Armour", "Top", armoured),
    OBO("lowRise", "Low on the hips (bare midriff)", "Top", lowRise),
    OFL("topMul", "Thickness", "Top", topMul, 1.0f, 1.15f, F_ADV),
    OFL("sleeveMul", "Sleeve thickness", "Top", sleeveMul, 1.0f, 1.3f, F_ADV),
    NBO("cuffs", "Banded cuffs (trim colour)", "Top", cuffs),
    NBO("undershirt", "Shirt underneath, showing down the front", "Top", undershirt),
    NCO("undershirtCol", "Shirt underneath: colour", "Top", undershirtCol, "cloth"),
    NBO("stripes", "Shirt underneath: striped", "Top", stripes),
    NCO("stripeCol", "Stripe colour", "Top", stripeCol, "cloth"),
    NFL("frontGap", "Shirt underneath: how far the top is open over it", "Top", frontGap, 0.0f, 1.0f),
    NBO("pintucks", "Shirt underneath: pintucked", "Top", pintucks),
    NBO("buttons", "Buttons down the front", "Top", buttons),
    NCO("buttonCol", "Button colour", "Top", buttonCol, "trim"),

    OBO("vest", "Vest or chest armour", "Vest", vest),
    OCO("vestCol", "Colour", "Vest", vestCol, "leather"),
    OFL("vestOpen", "Open (closed to a V to the waist)", "Vest", vestOpen, 0.0f, 1.0f, 0),
    OBO("vestShort", "Short (a bolero)", "Vest", vestShort),
    OFL("vestMul", "Thickness", "Vest", vestMul, 1.0f, 1.2f, F_ADV),

    { "hems", "Skirts and tails (0 to 2)", "Skirts", FT_INT, O(hemCount), 0, MAX_HEMS, NULL, NULL, NULL, F_CLOTHES },
    HEM(1, 0),
    HEM(2, 1),

    OBO("pants", "Trousers", "Legs", pants),
    OCO("pantsCol", "Trouser colour", "Legs", pantsCol, "cloth"),
    OFL("pantsLen", "Trouser length", "Legs", pantsLen, 0.05f, 1.0f, 0),
    OBO("stockings", "Stockings", "Legs", stockings),
    OCO("stockingCol", "Stocking colour", "Legs", stockingCol, "cloth"),
    OFL("stockingTop", "Stockings up to (all the way: tights)", "Legs", stockingTop, 0.1f, 1.0f, 0),
    OBO("garters", "Garters", "Legs", garters),
    OCO("garterCol", "Garter colour", "Legs", garterCol, "trim"),

    OBO("barefoot", "Barefoot", "Feet", barefoot),
    OBO("sandals", "Sandals", "Feet", sandals),
    OBO("laces", "Laces up the calf", "Feet", laces),
    OCO("shoeCol", "Shoe colour", "Feet", shoeCol, "leather"),
    OFL("bootHeight", "Boot height", "Feet", bootHeight, 0.0f, 1.0f, 0),
    NBO("bootCuffs", "Boot tops folded down", "Feet", bootCuffs),
    OBO("anklets", "Anklets", "Feet", anklets),

    OBO("belt", "Belt", "Accessories", belt),
    OCO("beltCol", "Belt colour", "Accessories", beltCol, "leather"),
    OCO("buckleCol", "Buckle colour", "Accessories", buckleCol, "trim"),
    NBO("beltUnder", "Belt on the shirt underneath (shows where the top is open)", "Accessories", beltUnder),
    OBO("sash", "Sash", "Accessories", sash),
    OCO("sashCol", "Sash colour", "Accessories", sashCol, "cloth"),
    OBO("gloves", "Gloves", "Accessories", gloves),
    OCO("gloveCol", "Glove colour", "Accessories", gloveCol, "leather"),
    OBO("bracers", "Bracers", "Accessories", bracers),
    OCO("bracerCol", "Bracer colour", "Accessories", bracerCol, "leather"),
    OBO("pauldrons", "Pauldrons", "Accessories", pauldrons),
    OCO("pauldronCol", "Pauldron colour", "Accessories", pauldronCol, "leather"),
    OBO("cape", "Cape", "Accessories", cape),
    OCO("capeCol", "Cape colour", "Accessories", capeCol, "cloth"),
    OFL("capeLen", "Cape length", "Accessories", capeLen, 0.3f, 1.6f, 0),
    OBO("scarf", "Scarf", "Accessories", scarf),
    OCO("scarfCol", "Scarf colour", "Accessories", scarfCol, "cloth"),
    OEN("hat", "Hat", "Accessories", hat, HAT_K, HAT_L),
    OCO("hatCol", "Hat colour", "Accessories", hatCol, "cloth"),
    OCO("hatBand", "Hat band", "Accessories", hatBand, "trim"),
    OBO("armbands", "Armbands", "Accessories", armbands),
    OBO("bracelets", "Bracelets", "Accessories", bracelets),
    OBO("choker", "Choker", "Accessories", choker),
    OCO("jewelCol", "Jewellery colour", "Accessories", jewelCol, "trim"),
    NBO("earrings", "Earrings", "Accessories", earrings),
    NBO("hairClip", "Hair ornament", "Accessories", hairClip),
    NCO("hairClipCol", "Hair ornament colour", "Accessories", hairClipCol, "trim"),

    NBO("capelet", "Capelet", "Capelet and collar", capelet),
    NCO("capeletCol", "Capelet colour", "Capelet and collar", capeletCol, "cloth"),
    NFL("capeletLen", "Capelet length", "Capelet and collar", capeletLen, 0.1f, 0.32f),
    NBO("collar", "High collar", "Capelet and collar", collar),
    NCO("collarCol", "Collar colour", "Capelet and collar", collarCol, "cloth"),
    NBO("collarFrill", "Frill round the top of the collar", "Capelet and collar", collarFrill),
    NBO("hood", "Hood (down, over the shoulders; not with a capelet)", "Capelet and collar", hood),
    NCO("hoodCol", "Hood colour", "Capelet and collar", hoodCol, "cloth"),
    NCO("trimCol", "Trim colour (collar, capelet, cuffs)", "Capelet and collar", trimCol, "trim"),
};
#define FIELD_COUNT ((int)(sizeof FIELDS / sizeof FIELDS[0]))

static float *f_ptr(const Field *f, const CharacterDesc *d) { return (float *)((char *)d + f->off); }
static bool *b_ptr(const Field *f, const CharacterDesc *d) { return (bool *)((char *)d + f->off); }
static Color *c_ptr(const Field *f, const CharacterDesc *d) { return (Color *)((char *)d + f->off); }
static int *i_ptr(const Field *f, const CharacterDesc *d) { return (int *)((char *)d + f->off); }

static int enum_index(const Field *f, const char *v, int len)
{
    for (int i = 0; f->names[i]; i++)
        if ((int)strlen(f->names[i]) == len && !strncmp(f->names[i], v, (size_t)len)) return i;
    /* a number works too */
    char tmp[16];
    if (len <= 0 || len >= (int)sizeof tmp) return -1;
    memcpy(tmp, v, (size_t)len);
    tmp[len] = 0;
    char *end;
    long n = strtol(tmp, &end, 10);
    if (*end) return -1;
    int count = 0;
    while (f->names[count]) count++;
    return n >= 0 && n < count ? (int)n : -1;
}

static int enum_count(const Field *f)
{
    int n = 0;
    while (f->names[n]) n++;
    return n;
}

/* ---------------------------------------------------------------- writing */

typedef struct Out { char *buf; int size, len; } Out;

#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
static void put(Out *o, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int room = o->size - o->len;
    int n = vsnprintf(o->buf && room > 0 ? o->buf + o->len : NULL, room > 0 ? (size_t)room : 0, fmt, ap);
    va_end(ap);
    if (n > 0) o->len += n;
}

static void put_value(Out *o, const Field *f, const CharacterDesc *d)
{
    switch (f->type) {
    case FT_FLOAT: {
        char num[32];
        snprintf(num, sizeof num, "%.4f", (double)*f_ptr(f, d));
        /* trim the zeros: 1.7800 -> 1.78, 2.0000 -> 2 */
        char *e = num + strlen(num) - 1;
        while (e > num && *e == '0') *e-- = 0;
        if (e > num && *e == '.') *e = 0;
        if (!strcmp(num, "-0")) strcpy(num, "0");
        put(o, "%s", num);
        break;
    }
    case FT_BOOL: put(o, "%d", *b_ptr(f, d) ? 1 : 0); break;
    case FT_COLOR: {
        Color c = *c_ptr(f, d);
        put(o, "#%02x%02x%02x", c.r, c.g, c.b);
        break;
    }
    case FT_ENUM: {
        int v = *i_ptr(f, d);
        put(o, "%s", v >= 0 && v < enum_count(f) ? f->names[v] : f->names[0]);
        break;
    }
    case FT_INT: put(o, "%d", *i_ptr(f, d)); break;
    }
}

int chargen_desc_write(const CharacterDesc *d, char *buf, int size)
{
    Out o = { buf, size, 0 };
    if (buf && size > 0) buf[0] = 0;
    put(&o, "seed=%u", (unsigned)d->seed);
    for (int i = 0; i < FIELD_COUNT; i++) {
        const Field *f = &FIELDS[i];
        /* the second skirt's fields only when there is one */
        if (!strncmp(f->key, "hem", 3) && f->key[3] >= '1' && f->key[3] <= '9' && f->key[3] - '0' > d->outfit.hemCount) continue;
        put(&o, ";%s=", f->key);
        put_value(&o, f, d);
    }
    return o.len;
}

/* ---------------------------------------------------------------- reading */

static const Field *find_field(const char *k, int len)
{
    for (int i = 0; i < FIELD_COUNT; i++)
        if ((int)strlen(FIELDS[i].key) == len && !strncmp(FIELDS[i].key, k, (size_t)len)) return &FIELDS[i];
    return NULL;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool set_value(const Field *f, CharacterDesc *d, const char *v, int len)
{
    char tmp[64];
    if (len <= 0 || len >= (int)sizeof tmp) return false;
    memcpy(tmp, v, (size_t)len);
    tmp[len] = 0;
    switch (f->type) {
    case FT_FLOAT: {
        char *end;
        float x = strtof(tmp, &end);
        if (*end || !isfinite(x)) return false;
        /* a little past the editor's range is fine; far past it breaks the mesh */
        float span = f->max - f->min;
        if (x < f->min - span) x = f->min - span;
        if (x > f->max + span) x = f->max + span;
        *f_ptr(f, d) = x;
        return true;
    }
    case FT_BOOL:
        *b_ptr(f, d) = !(tmp[0] == '0' || !strcmp(tmp, "false") || !strcmp(tmp, "no"));
        return true;
    case FT_COLOR: {
        const char *h = tmp[0] == '#' ? tmp + 1 : tmp;
        if (strlen(h) != 6) return false;
        int c[6];
        for (int k = 0; k < 6; k++)
            if ((c[k] = hexval(h[k])) < 0) return false;
        *c_ptr(f, d) = (Color){ (unsigned char)(c[0] * 16 + c[1]), (unsigned char)(c[2] * 16 + c[3]), (unsigned char)(c[4] * 16 + c[5]), 255 };
        return true;
    }
    case FT_ENUM: {
        int k = enum_index(f, tmp, len);
        if (k < 0) return false;
        *i_ptr(f, d) = k;
        return true;
    }
    case FT_INT: {
        char *end;
        long n = strtol(tmp, &end, 10);
        if (*end) return false;
        if (n < (long)f->min) n = (long)f->min;
        if (n > (long)f->max) n = (long)f->max;
        *i_ptr(f, d) = (int)n;
        return true;
    }
    }
    return false;
}

static bool is_sep(char c) { return c == ';' || c == ',' || c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/* calls fn for each key=value in text */
static void each_pair(const char *text, void (*fn)(const char *k, int kl, const char *v, int vl, void *u), void *u)
{
    for (const char *p = text ? text : ""; *p;) {
        while (*p && is_sep(*p)) p++;
        const char *k = p;
        while (*p && !is_sep(*p) && *p != '=') p++;
        int kl = (int)(p - k);
        if (*p != '=') continue;
        const char *v = ++p;
        while (*p && !is_sep(*p)) p++;
        if (kl > 0) fn(k, kl, v, (int)(p - v), u);
    }
}

typedef struct Pre { bool hasSeed; uint32_t seed; int race, outfit, frame; int keys, older; } Pre;

/* a field every full description has always named: not added later, and not one of a skirt's
 * (written only when there is that skirt) */
static bool always_written(const Field *f) { return !(f->flags & F_NEW) && strncmp(f->key, "hem", 3); }

static void pre_pass(const char *k, int kl, const char *v, int vl, void *u)
{
    Pre *pre = u;
    char val[32];
    snprintf(val, sizeof val, "%.*s", vl < 31 ? vl : 31, v);
    pre->keys++;
    const Field *f = find_field(k, kl);
    if (f && always_written(f)) pre->older++;
    if (kl == 4 && !strncmp(k, "seed", 4)) {
        pre->hasSeed = true;
        pre->seed = (uint32_t)strtoul(val, NULL, 10);
    } else if (kl == 4 && !strncmp(k, "race", 4)) {
        pre->race = enum_index(find_field("race", 4), val, (int)strlen(val));
    } else if (kl == 6 && !strncmp(k, "outfit", 6)) {
        pre->outfit = enum_index(find_field("outfit", 6), val, (int)strlen(val));
    } else if (kl == 5 && !strncmp(k, "frame", 5)) {
        pre->frame = !strcmp(val, "fem") ? 1 : !strcmp(val, "masc") ? 0 : -1;
    }
}

static void apply_pair(const char *k, int kl, const char *v, int vl, void *u)
{
    const Field *f = find_field(k, kl);
    if (f) set_value(f, u, v, vl);
}

bool chargen_desc_read(const char *text, CharacterDesc *out)
{
    Pre pre = { false, 1u, -1, -1, -1, 0, 0 };
    each_pair(text, pre_pass, &pre);
    int older = 0;
    for (int i = 0; i < FIELD_COUNT; i++) older += always_written(&FIELDS[i]);
    uint32_t seed = pre.seed;
    if (pre.frame >= 0) {
        for (uint32_t s = seed; s < seed + 4000u; s++) {
            CharacterDesc t;
            chargen_random(s, &t);
            if (pre.frame ? t.femininity > 0.7f : t.femininity < 0.3f) { seed = s; break; }
        }
    }
    chargen_random_outfit(seed, pre.race, pre.outfit, out);
    if (pre.older >= older)   /* written in full: the parts it doesn't name weren't there */
        for (int i = 0; i < FIELD_COUNT; i++)
            if (FIELDS[i].flags & F_NEW) {
                if (FIELDS[i].type == FT_BOOL) *b_ptr(&FIELDS[i], out) = false;
                else if (FIELDS[i].type == FT_FLOAT) *f_ptr(&FIELDS[i], out) = FIELDS[i].min;   /* the low end is how it was */
            }
    each_pair(text, apply_pair, out);
    chargen_name_colours(out);
    return pre.keys > 0;
}

/* ---------------------------------------------------------------- restyling */

static bool same(const Field *f, const CharacterDesc *a, const CharacterDesc *b)
{
    switch (f->type) {
    case FT_FLOAT: {
        float x = *f_ptr(f, a), y = *f_ptr(f, b);
        return fabsf(x - y) <= 1e-3f * (1.0f + fabsf(y));   /* the text keeps four decimals */
    }
    case FT_BOOL: return *b_ptr(f, a) == *b_ptr(f, b);
    case FT_COLOR: {
        Color x = *c_ptr(f, a), y = *c_ptr(f, b);
        return x.r == y.r && x.g == y.g && x.b == y.b;
    }
    case FT_ENUM:
    case FT_INT: return *i_ptr(f, a) == *i_ptr(f, b);
    }
    return true;
}

static void copy_field(const Field *f, CharacterDesc *to, const CharacterDesc *from)
{
    size_t n = f->type == FT_FLOAT ? sizeof(float) : f->type == FT_BOOL ? sizeof(bool) : f->type == FT_COLOR ? sizeof(Color) : sizeof(int);
    memcpy((char *)to + f->off, (const char *)from + f->off, n);
}

void chargen_desc_restyle(const CharacterDesc *cur, int race, int outfit, CharacterDesc *out)
{
    if (race < 0) race = (int)cur->race;
    if (outfit < 0) outfit = (int)cur->outfit.kind;
    CharacterDesc base, fresh;
    chargen_random_outfit(cur->seed, (int)cur->race, (int)cur->outfit.kind, &base);
    chargen_random_outfit(cur->seed, race, outfit, &fresh);
    bool sameOutfit = outfit == (int)cur->outfit.kind;
    for (int i = 0; i < FIELD_COUNT; i++) {
        const Field *f = &FIELDS[i];
        if (!strcmp(f->key, "race") || !strcmp(f->key, "outfit")) continue;
        if ((f->flags & F_CLOTHES) && !sameOutfit) continue;
        if (!same(f, cur, &base)) copy_field(f, &fresh, cur);   /* changed by hand: keep it */
    }
    *out = fresh;
    chargen_name_colours(out);
}

/* ---------------------------------------------------------------- the schema */

const char *chargen_desc_schema(void)
{
    static char *json;
    if (json) return json;
    Out o = { NULL, 0, 0 };
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            json = malloc((size_t)o.len + 1);
            o = (Out){ json, o.len + 1, 0 };
        }
        put(&o, "{\"fields\":[");
        for (int i = 0; i < FIELD_COUNT; i++) {
            const Field *f = &FIELDS[i];
            static const char *const TYPES[] = { "float", "bool", "color", "enum", "int" };
            put(&o, "%s{\"key\":\"%s\",\"label\":\"%s\",\"group\":\"%s\",\"type\":\"%s\"", i ? "," : "", f->key, f->label, f->group,
                TYPES[f->type]);
            if (f->type == FT_FLOAT || f->type == FT_INT) put(&o, ",\"min\":%g,\"max\":%g", (double)f->min, (double)f->max);
            if (f->type == FT_ENUM) {
                put(&o, ",\"options\":[");
                for (int k = 0; f->names[k]; k++) put(&o, "%s{\"value\":\"%s\",\"label\":\"%s\"}", k ? "," : "", f->names[k], f->labels[k]);
                put(&o, "]");
            }
            if (f->palette) put(&o, ",\"palette\":\"%s\"", f->palette);
            if (f->flags & F_ADV) put(&o, ",\"advanced\":true");
            if (f->flags & F_CLOTHES) put(&o, ",\"clothes\":true");
            put(&o, "}");
        }
        put(&o, "],\"palettes\":{");
        static const char *const PALS[] = { "hair", "eyes", "skin", "cloth", "leather", "trim", "horn" };
        for (int p = 0; p < 7; p++) {
            Color c[64];
            int n = chargen_palette(PALS[p], c, 64);
            put(&o, "%s\"%s\":[", p ? "," : "", PALS[p]);
            for (int k = 0; k < n; k++) put(&o, "%s\"#%02x%02x%02x\"", k ? "," : "", c[k].r, c[k].g, c[k].b);
            put(&o, "]");
        }
        put(&o, "}}");
    }
    return json;
}

/* ======================================================================= in plain English */

/* A colour's everyday name, for clothes, horns and wings (hair, eyes and skin have their own) */
static const char *colour_word(Color c)
{
    float r = c.r / 255.0f, g = c.g / 255.0f, b = c.b / 255.0f;
    float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b)), d = mx - mn;
    float s = mx > 0.0f ? d / mx : 0.0f, v = mx, h = 0.0f;
    if (d > 1e-4f) {
        if (mx == r) h = fmodf((g - b) / d, 6.0f);
        else if (mx == g) h = (b - r) / d + 2.0f;
        else h = (r - g) / d + 4.0f;
        h *= 60.0f;
        if (h < 0.0f) h += 360.0f;
    }
    if (v < 0.2f) return "black";
    if (s < 0.15f) return v > 0.85f ? "white" : (v > 0.5f ? "grey" : "charcoal");
    if (h < 45.0f && v < 0.5f && s > 0.3f) return "brown";
    if (h < 15.0f || h >= 340.0f) return v < 0.6f ? "crimson" : "red";
    if (h < 45.0f) return s < 0.5f ? "tan" : "orange";
    if (h < 70.0f) return v < 0.6f ? "olive" : (s < 0.45f ? "cream" : "gold");
    if (h < 160.0f) return v < 0.5f ? "dark green" : "green";
    if (h < 195.0f) return "teal";
    if (h < 250.0f) return v < 0.5f ? "navy" : "blue";
    if (h < 290.0f) return "purple";
    return v < 0.6f ? "plum" : "pink";
}

static const char *skin_word(Color c)
{
    float l = (0.3f * c.r + 0.59f * c.g + 0.11f * c.b) / 255.0f;
    if (l > 0.86f) return "pale";
    if (l > 0.78f) return "fair";
    if (l > 0.66f) return "light tan";
    if (l > 0.55f) return "tan";
    if (l > 0.42f) return "brown";
    return "dark brown";
}

static const char *hair_words(HairStyle h)
{
    switch (h) {
    case HAIR_BUZZ:      return "buzz-cut";
    case HAIR_SPIKY:     return "spiky";
    case HAIR_MESSY:     return "messy, tousled";
    case HAIR_BOB:       return "bobbed";
    case HAIR_HIME:      return "long hime-cut (blunt bangs and side locks)";
    case HAIR_LONG:      return "long, flowing";
    case HAIR_PONYTAIL:  return "ponytailed";
    case HAIR_TWINTAILS: return "twin-tailed";
    case HAIR_BUNS:      return "double-bun";
    case HAIR_WILD:      return "long, wild spiky";
    case HAIR_TWIN_PONYTAILS: return "long";
    case HAIR_HALF_UP:   return "very long, straight";
    default:             return "";
    }
}

static void lower_into(char *dst, size_t size, const char *src)
{
    size_t i = 0;
    for (; src && src[i] && i + 1 < size; i++) {
        char c = src[i];
        dst[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    }
    dst[i] = '\0';
}

/* a list in words: "a, b and c" */
static void put_list(Out *o, const char *const *items, int n)
{
    for (int i = 0; i < n; i++) put(o, "%s%s", i == 0 ? "" : i == n - 1 ? " and " : ", ", items[i]);
}

/* a garment with its article: "a long coat", "an open vest", "boots" */
static void with_article(char *dst, size_t size, const char *item, int len)
{
    bool plural = len > 0 && item[len - 1] == 's';
    bool vowel = strchr("aeiou", item[0]) != NULL;
    snprintf(dst, size, "%s%.*s", plural ? "" : vowel ? "an " : "a ", len, item);
}

int chargen_describe(const CharacterDesc *d, const char *who, const char *pronoun, char *buf, int size)
{
    /* she, he or they; anything else goes by the frame */
    int p = pronoun && !strcmp(pronoun, "she") ? 0 : pronoun && !strcmp(pronoun, "he") ? 1
          : pronoun && !strcmp(pronoun, "they") ? 2 : (d->femininity >= 0.5f ? 0 : 1);
    static const char *const SUBJ[] = { "She", "He", "They" };
    static const char *const POSS[] = { "her", "his", "their" };
    static const char *const POSS_UP[] = { "Her", "His", "Their" };
    static const char *const IS[] = { "is", "is", "are" };
    static const char *const HAS[] = { "has", "has", "have" };
    static const char *const S[] = { "s", "s", "" };   /* she wears, they wear */
    static const char *const NOUN[] = { "woman", "man", "person" };
    const bool named = who && who[0];

    Out o = { buf, size, 0 };
    if (size > 0) buf[0] = '\0';

    /* who: height, build and what they are, and their colouring */
    const char *tall = d->height > 1.84f ? "very tall" : d->height > 1.74f ? "tall" : d->height < 1.6f ? "short" : "medium-height";
    const char *build = d->build > 0.65f ? "heavyset" : d->build > 0.4f ? "sturdy" : d->build < 0.12f ? "slender" : "lean";
    const char *muscle = d->muscle > 0.6f ? ", muscular" : d->muscle > 0.4f ? ", athletic" : "";
    char what[48];
    switch (d->race) {
    case RACE_ELF:     snprintf(what, sizeof what, "elf %s", NOUN[p]); break;
    case RACE_ORC:     snprintf(what, sizeof what, "orc %s", NOUN[p]); break;
    case RACE_CATFOLK: snprintf(what, sizeof what, "catfolk %s", NOUN[p]); break;
    case RACE_DEMON:   snprintf(what, sizeof what, "%s", p == 0 || (p == 2 && d->femininity >= 0.5f) ? "succubus" : "incubus"); break;
    default:           snprintf(what, sizeof what, "%s", NOUN[p]); break;
    }
    char hairCol[32], eyeCol[32], skinCol[32];
    lower_into(hairCol, sizeof hairCol, d->hairColorName ? d->hairColorName : "dark");
    lower_into(eyeCol, sizeof eyeCol, d->eyeColorName ? d->eyeColorName : "dark");
    lower_into(skinCol, sizeof skinCol, d->skinColorName ? d->skinColorName : skin_word(d->skin));
    put(&o, "%s %s a %s, %s%s %s with %s %s hair%s%s, %s eyes and %s skin.", named ? who : SUBJ[p], named ? "is" : IS[p], tall,
        build, muscle, what, hair_words(d->hairStyle), hairCol,
        d->hairStyle == HAIR_TWIN_PONYTAILS ? " worn in two long ponytails"
        : d->hairStyle == HAIR_HALF_UP ? " with a blunt fringe, half of it gathered up at the back" : "",
        d->ahoge ? " (one stubborn strand sticking up)" : "", eyeCol, skinCol);

    /* what the race adds */
    switch (d->race) {
    case RACE_ELF: put(&o, " %s ears are long and pointed.", POSS_UP[p]); break;
    case RACE_ORC: put(&o, " %s %s heavy-jawed, with small pointed ears.", SUBJ[p], IS[p]); break;
    case RACE_DEMON: {
        char horns[112] = "", wings[64] = "", brow[48];
        const char *parts[4];
        int n = 0;
        parts[n++] = "pointed ears";
        snprintf(brow, sizeof brow, "%s brow", POSS[p]);
        if (d->horns) { snprintf(horns, sizeof horns, "%s horns sweeping back from %s", colour_word(d->hornCol), brow); parts[n++] = horns; }
        if (d->tail) parts[n++] = "a thin tail ending in a spade";
        if (d->wings) { snprintf(wings, sizeof wings, "a pair of %s bat wings", colour_word(d->wingCol)); parts[n++] = wings; }
        put(&o, " %s %s ", SUBJ[p], HAS[p]);
        put_list(&o, parts, n);
        put(&o, ".");
        break;
    }
    case RACE_CATFOLK:
        if (d->catEars && d->tail) put(&o, " %s %s furry cat ears and a long cat's tail.", SUBJ[p], HAS[p]);
        else if (d->catEars) put(&o, " %s %s furry cat ears.", SUBJ[p], HAS[p]);
        else if (d->tail) put(&o, " %s %s a long cat's tail.", SUBJ[p], HAS[p]);
        break;
    default:
        if (d->pointedEars) put(&o, " %s %s pointed ears.", SUBJ[p], HAS[p]);
        break;
    }
    /* facial hair and figure, in one sentence */
    const char *fig[6];
    int nf = 0;
    char beard[40];
    if (d->facialHair != FACIAL_NONE) {
        char name[32];
        lower_into(name, sizeof name, chargen_facial_name(d->facialHair));
        snprintf(beard, sizeof beard, "a %s", name);
        fig[nf++] = beard;
    }
    if (d->bust > 1.8f) fig[nf++] = "a very large bust";
    else if (d->bust > 1.1f) fig[nf++] = "a large bust";
    else if (d->bust > 0.55f) fig[nf++] = "a modest bust";
    if (d->hips > 1.15f) fig[nf++] = "wide hips";
    if (d->glutes > 2.0f) { fig[nf++] = "a very full rear"; fig[nf++] = "thick thighs"; }
    else if (d->glutes > 1.4f) fig[nf++] = "a full rear";
    if (d->shoulders > 1.1f) fig[nf++] = "broad shoulders";
    if (nf) {
        put(&o, " %s %s ", SUBJ[p], HAS[p]);
        put_list(&o, fig, nf);
        put(&o, ".");
    }

    /* clothes: what they wear (with articles), what's bare, and the colours */
    const Outfit *of = &d->outfit;
    char garments[256];
    chargen_outfit_summary(of, garments, sizeof garments);
    char worn[16][48];
    const char *wornP[16];
    int nw = 0;
    bool bareChest = false, bareBelly = false, barefoot = false;
    for (const char *s = garments; *s && nw < 16;) {
        const char *e = strstr(s, ", ");
        int len = e ? (int)(e - s) : (int)strlen(s);
        if (!strncmp(s, "bare chest", 10) || !strncmp(s, "bare-chested", 12)) bareChest = true;
        else if (!strncmp(s, "bare midriff", 12)) bareBelly = true;
        else if (!strncmp(s, "barefoot", 8)) barefoot = true;
        else if (len > 0) {
            with_article(worn[nw], sizeof worn[nw], s, len);
            wornP[nw] = worn[nw];
            nw++;
        }
        s += len;
        if (*s) s += 2;
    }
    if (nw) {
        put(&o, " %s wear%s ", SUBJ[p], S[p]);
        put_list(&o, wornP, nw);
        if (bareBelly) put(&o, ", leaving %s midriff bare", POSS[p]);
        put(&o, ".");
    }
    if (bareChest && barefoot) put(&o, " %s %s bare-chested and barefoot.", SUBJ[p], IS[p]);
    else if (bareChest) put(&o, " %s %s bare-chested.", SUBJ[p], IS[p]);
    else if (barefoot) put(&o, " %s %s barefoot.", SUBJ[p], IS[p]);

    /* the main colour: the top, or what covers the most when the chest is bare; below the waist,
     * the skirt (the outer one) if there is one, else coat tails, else trousers */
    Color mainCol = of->topStyle != TOP_NONE ? of->top : of->vest ? of->vestCol : of->hemCount ? of->hems[of->hemCount - 1].col : of->pantsCol;
    const Hem *skirt = NULL;
    for (int i = 0; i < of->hemCount; i++)
        if (of->hems[i].fromWaist || !skirt) skirt = &of->hems[i];
    const char *below = skirt ? colour_word(skirt->col) : of->pants && of->pantsLen >= 0.35f ? colour_word(of->pantsCol) : NULL;
    put(&o, " %s clothes are mostly %s", POSS_UP[p], colour_word(mainCol));
    if (below && strcmp(below, colour_word(mainCol))) put(&o, ", with %s below the waist", below);
    if (of->cape) {
        const char *cape = colour_word(of->capeCol);
        put(&o, "%s %s %s cape", below && strcmp(below, colour_word(mainCol)) ? " and" : ", with", strchr("aeiou", cape[0]) ? "an" : "a", cape);
    }
    put(&o, ".");

    if (d->expression == EXPR_SMILE) put(&o, " %s usually wear%s an easy smile.", SUBJ[p], S[p]);
    else if (d->expression == EXPR_SURPRISED) put(&o, " %s often look%s a little wide-eyed and startled.", SUBJ[p], S[p]);
    return o.len;
}
