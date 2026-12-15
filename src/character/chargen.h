/* chargen.h - random low-poly anime-style humanoid generator.
 *
 * chargen_random() rolls a CharacterDesc (pure data, reproducible from a seed).
 * chargen_build() turns a CharacterDesc into a rigged skeleton + skinned mesh.
 * Keeping those two steps separate means a character creator UI can later edit the
 * description directly and rebuild.
 */
#ifndef CHARACTER_CHARGEN_H
#define CHARACTER_CHARGEN_H

#include <stdbool.h>
#include <stdint.h>
#include "raylib.h"
#include "character/meshbuilder.h"
#include "character/skeleton.h"
#include "character/face.h"
#include "character/parts.h"

typedef enum HairStyle {
    HAIR_BUZZ,
    HAIR_SPIKY,       /* shonen spikes */
    HAIR_MESSY,       /* medium, tousled */
    HAIR_BOB,
    HAIR_HIME,        /* blunt bangs, chin-length side locks, long back */
    HAIR_LONG,
    HAIR_PONYTAIL,
    HAIR_TWINTAILS,
    HAIR_BUNS,
    HAIR_WILD,        /* long spiky mane */
    HAIR_TWIN_PONYTAILS, /* two long ponytails hanging behind the shoulders, a parted fringe and long
                          * locks framing the face */
    HAIR_HALF_UP,     /* very long and straight, blunt bangs and long side locks, the top gathered at the back */
    HAIR_COUNT
} HairStyle;

typedef enum FacialHair {
    FACIAL_NONE,
    FACIAL_MUSTACHE,
    FACIAL_GOATEE,
    FACIAL_FULL_BEARD,
    FACIAL_LONG_BEARD,
    FACIAL_COUNT
} FacialHair;

/* Facial expression: sets how open the eyes are, the brows and the mouth. */
typedef enum Expression {
    EXPR_NEUTRAL,
    EXPR_SMILE,
    EXPR_SURPRISED,
    EXPR_COUNT
} Expression;

typedef enum OutfitKind {
    OUTFIT_BLADEMASTER,
    OUTFIT_MAGE,
    OUTFIT_KNIGHT,
    OUTFIT_ROGUE,
    OUTFIT_ADVENTURER,
    OUTFIT_VILLAGER,
    OUTFIT_BARBARIAN,
    OUTFIT_DANCER,       /* bare midriff, hip-slung silks, jewellery, sandals */
    OUTFIT_GLADIATOR,    /* arena gear: bare skin, leather and bronze, lace-up sandals */
    OUTFIT_RANGER,       /* cropped top, short shorts, thigh boots, bare thighs */
    OUTFIT_CORSAIR,      /* open vest over a bare chest, sash, tall boots */
    OUTFIT_COUNT
} OutfitKind;

typedef enum TopStyle {
    TOP_NONE,     /* bare torso */
    TOP_SHIRT,    /* covers from the waist up */
    TOP_LONG,     /* covers the whole torso (coat / robe body) */
    TOP_CROP,     /* chest band only (a tube top) */
    TOP_BANDEAU,  /* two cups on the bust: a bikini top (see Outfit.halter) */
    TOP_MIDRIFF   /* a shirt cut off above the navel: bare belly, sleeves and neckline as for a shirt */
} TopStyle;

typedef enum HatStyle { HAT_NONE, HAT_WITCH } HatStyle;

/* Fantasy races. A race reshapes the rolled body (height, build, head, colours) and adds its own
 * features: ears, horns, a tail, wings. */
typedef enum Race {
    RACE_HUMAN,
    RACE_ELF,        /* long pointed ears */
    RACE_ORC,        /* tall and heavy, green or grey skin, short pointed ears */
    RACE_DEMON,      /* succubus / incubus: horns, a spaded tail, usually bat wings */
    RACE_CATFOLK,    /* cat ears and a tail */
    RACE_COUNT
} Race;

/* A skirt-like garment hanging from the waist or hips: skirts, kilts, coat tails, robes. */
typedef struct Hem {
    float len;           /* fraction of the leg (hip to ankle) */
    float flare;
    bool fromWaist;      /* skirts start at the waist, coat/tunic tails at the hips */
    float openFront;     /* half-angle (radians) of the gap at the front; 0 = closed */
    float panel;         /* > 0: not a skirt but a loincloth, a panel in front and one behind, each this
                          * many radians either side of the centre line */
    bool pleats;
    Color col;
    bool trim;
    Color trimCol;
} Hem;

#define MAX_HEMS 2

typedef struct Outfit {
    OutfitKind kind;

    TopStyle topStyle;
    Color top;
    float topMul;        /* thickness multiplier over the body */
    float sleeve;        /* 0 = sleeveless .. 1 = to the wrist */
    float sleeveMul, sleeveFlare;
    float sleeveStart;   /* > 0: detached sleeves, starting this far down the arm, leaving the shoulder bare */
    float neckline;      /* 0 = closed .. 1 = a V plunging to the waist (shirts, coats, robes) */
    bool halter;         /* bikini top: straps up to the neck */
    bool armoured;       /* the chest piece is armour: thick, leather or metal */
    bool lowRise;        /* belt, skirts and trousers ride on the hips and leave the midriff bare */

    bool vest;           /* vest / chest armour over the top */
    Color vestCol;
    float vestMul;
    float vestOpen;      /* 0 = closed .. 1 = open in a V down to the waist */
    bool vestShort;      /* a bolero: ends under the bust instead of at the waist */

    int hemCount;        /* drawn inner to outer */
    Hem hems[MAX_HEMS];

    bool pants;
    Color pantsCol;
    float pantsLen;      /* fraction of leg covered from the hip */

    bool stockings;
    Color stockingCol;
    float stockingTop;   /* fraction of the leg covered from the ankle up */

    bool barefoot;       /* no shoes (sandals, below, can go on bare feet) */
    bool sandals, laces; /* a sole and straps on bare feet; laces climb the calf */
    Color shoeCol;
    float bootHeight;    /* fraction of the leg covered from the ankle up */

    bool belt;
    Color beltCol, buckleCol;
    bool sash;           /* cloth belt with hanging tails */
    Color sashCol;
    bool gloves;
    Color gloveCol;
    bool bracers;
    Color bracerCol;
    bool armbands, bracelets, anklets, choker, garters;   /* jewellery and straps on bare skin */
    Color jewelCol, garterCol;
    bool pauldrons;
    Color pauldronCol;
    bool cape;
    Color capeCol;
    float capeLen;       /* metres (scaled by height) below the shoulders */
    bool scarf;
    Color scarfCol;
    HatStyle hat;
    Color hatCol, hatBand;

    /* Added later, and rolled from a stream of their own (so every older seed kept its outfit). */
    bool undershirt;     /* a shirt under the top, showing in a band down the front (or in a V neckline) */
    Color undershirtCol;
    bool stripes;        /* ... striped across */
    Color stripeCol;
    bool collar;         /* a high standing collar */
    Color collarCol;
    bool capelet;        /* a short cape round the shoulders and upper arms, open at the front */
    Color capeletCol;
    float capeletLen;    /* metres (scaled by height) below the shoulders */
    bool cuffs;          /* bands of trim round the ends of the sleeves */
    Color trimCol;       /* edging on the collar, the capelet and the cuffs */
    bool bootCuffs;      /* the tops of the boots folded down */
    bool earrings;       /* drops hanging from the ears (jewelCol) */
    bool hood;           /* a hood lying down round the shoulders and the back (not with a capelet) */
    Color hoodCol;
    float frontGap;      /* with a shirt underneath: 0 = the top open in a narrow band .. 1 = wide open */
    bool beltUnder;      /* the belt is on the shirt underneath, showing only where the top is open */
    bool collarFrill;    /* a ruffle round the top of the high collar */
    bool buttons;        /* a row of buttons down the front (on the shirt underneath, if it shows) */
    Color buttonCol;
    bool pintucks;       /* fine pleats down the shirt underneath */
    bool hairClip;       /* an ornament in the hair: where it's gathered at the back, else above an ear */
    Color hairClipCol;
} Outfit;

typedef struct CharacterDesc {
    uint32_t seed;

    /* body */
    float height;        /* metres */
    float femininity;    /* 0 = masculine frame .. 1 = feminine frame (biases the values below) */
    float build;         /* 0 = slim .. 1 = heavy */
    float muscle;        /* 0 .. 1 */
    float bust;          /* 0 = flat .. 1 = large .. 3 = huge (stylised) */
    float glutes;        /* glute size multiplier, 1 = typical .. 3 = huge */
    float waist;         /* width multiplier */
    float hips;          /* width multiplier */
    float shoulders;     /* width multiplier */
    float legRatio;      /* leg length multiplier */
    float headScale;

    /* face */
    float jaw;           /* jaw width relative to the cranium */
    float chin;          /* chin prominence */
    float eyeSize;
    float eyeTilt;       /* radians, positive = outer corners up */
    bool lashes;
    bool blush;
    float noseSize;
    float browTilt;
    bool pointedEars;
    float earSize;       /* pointed ears: 1 = elf, smaller for orcs */
    Expression expression;

    /* race and its features */
    Race race;
    bool horns;
    float hornLen;       /* 1 = typical */
    bool catEars;        /* cat ears on top of the head instead of human ears */
    bool tail;           /* a cat's tail, or a demon's spaded one */
    bool wings;          /* bat wings */
    Color hornCol, tailCol, wingCol;

    /* colours */
    Color skin, hair, brows, eyes, lips;
    const char *hairColorName;
    const char *eyeColorName;
    const char *skinColorName;   /* for skins no human has ("green", "lavender"); NULL otherwise */

    HairStyle hairStyle;
    bool ahoge;          /* the single rebellious strand on top */
    FacialHair facialHair;
    Outfit outfit;
} CharacterDesc;

void chargen_random(uint32_t seed, CharacterDesc *out);
/* The same character as chargen_random(seed), but of the given race (< 0: the one it rolls). Everything
 * the race doesn't touch stays the same, so a seed can be tried as every race. */
void chargen_random_race(uint32_t seed, int race, CharacterDesc *out);
/* The same character again, but in the given outfit (< 0: the one it rolls). Like the race, it
 * changes nothing else, so a seed can be tried in every outfit. */
void chargen_random_outfit(uint32_t seed, int race, int outfit, CharacterDesc *out);
/* The body, clothes and hair. The eyes, brows, mouth and blush are built separately (below), so
 * a face can animate without rebuilding the body. */
void chargen_build(const CharacterDesc *desc, Skeleton *skel, MeshBuilder *mb);


/* FaceParams, FaceRig and FaceLook are bonneteer's (character/face.h); BodyMeasure is in
 * character/parts.h. */
void chargen_face_preset(Expression e, const CharacterDesc *d, FaceParams *out);
void chargen_face_rig(const CharacterDesc *d, FaceRig *out);

void chargen_measure(const CharacterDesc *d, BodyMeasure *m);
/* Jiggle physics (character/jiggle.h): per vertex of the built mesh (bind positions and skin), how
 * much it belongs to the bust and the glutes (0..1) and which side (1 = left), plus the bind-pose
 * centres of the four masses (bust left, right, glute left, right). */
void chargen_jiggle_weights(const CharacterDesc *d, const Vector3 *pos, const Skin *skin, int n, float *bust, float *glute,
                            float *side, Vector3 anchors[4]);

/* How bust and glutes swing (CharacterParts.amp). */
void chargen_jiggle_amp(const CharacterDesc *d, float amp[2]);
/* The face's colours and proportions, for bonneteer's face builder. */
void chargen_face_look(const CharacterDesc *d, FaceLook *out);
/* Everything bonneteer needs to make a Character from this description. */
void chargen_parts(const CharacterDesc *d, CharacterParts *out);

const char *chargen_hair_name(HairStyle h);
const char *chargen_facial_name(FacialHair f);
const char *chargen_outfit_name(OutfitKind o);
const char *chargen_expression_name(Expression e);
const char *chargen_race_name(Race r);                /* "Demon" for the race as a whole */
/* What this character is called: "Orc", "Succubus" / "Incubus" (by their frame)... */
const char *chargen_race_title(const CharacterDesc *d);
/* Human-readable list of garments, e.g. "long coat, pleated skirt, thigh boots, sash" */
void chargen_outfit_summary(const Outfit *o, char *buf, int bufSize);

/* Names the hair, eye and skin colours (hairColorName...) after the nearest in the generator's
 * palettes: for a description whose colours were set by hand. */
void chargen_name_colours(CharacterDesc *d);
/* The generator's colours, for a colour picker: which = "hair", "eyes", "skin", "cloth", "leather",
 * "trim" or "horn". Returns how many were written. */
int chargen_palette(const char *which, Color *out, int max);

/* ---------------------------------------------------------------- descriptions as text
 * (chargen_desc.c) A description is "key=value" pairs separated by ';' (or spaces, commas, new
 * lines): "seed=7;race=elf;height=1.72;hair=#f0cc78;outfit=mage;hem1.len=0.9". Floats are numbers,
 * switches 0 or 1, colours #rrggbb, choices their names in chargen_desc_schema(). Reading starts
 * from the character the seed rolls (of that race and outfit, if given; frame=fem or frame=masc
 * moves to the first seed from there with that frame) and applies every other key over it, so
 * "seed=7" alone is a whole character and keys it doesn't know are ignored. */
int chargen_desc_write(const CharacterDesc *d, char *buf, int size);   /* the length it needs */
bool chargen_desc_read(const char *text, CharacterDesc *out);          /* false: no key in it */
/* The same character in another race and/or outfit (< 0: keep), keeping what was changed by hand
 * from what its seed rolls (the clothes only if the outfit stays). */
void chargen_desc_restyle(const CharacterDesc *cur, int race, int outfit, CharacterDesc *out);
/* Every field an editor can show, as JSON: {"fields":[{"key","label","group","type","min","max",
 * "options":[{"value","label"}],"palette","advanced"}...],"palettes":{"hair":["#..."],...}} */
const char *chargen_desc_schema(void);
/* The character in plain English, for a prompt or a character card: "Ada is a tall, slender elf
 * woman with long, flowing golden hair, green eyes and fair skin. Her ears are long and pointed. ...
 * She wears a robe, sandals and a sash. Her clothes are mostly blue." `who` names them (NULL: the
 * pronoun); pronoun is "she", "he" or "they" (anything else: by the frame). Returns the length it
 * needs. */
int chargen_describe(const CharacterDesc *d, const char *who, const char *pronoun, char *buf, int size);

#endif
