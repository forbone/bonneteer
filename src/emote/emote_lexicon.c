/* emote_lexicon.c - the word lists the emote parser knows. The patterns (phrases) live in
 * data/emote/base.emote, read by emote_vocab.c.
 */
#include "emote/emote_lexicon.h"
#include "emote/emote_tree.h"

#include <stddef.h>


/* ---------------------------------------------------------------- body parts (a = part, b: 1 effector, 2 usually your own) */
const LexWord LEX_PARTS[] = {
    { "head", EP_HEAD, 1 }, { "skull", EP_HEAD, 0 }, { "crown", EP_HEAD, 0 }, { "scalp", EP_HEAD, 2 }, { "temple", EP_HEAD, 2 },
    { "face", EP_FACE, 2 }, { "cheek", EP_CHEEK, 0 }, { "cheekbone", EP_CHEEK, 0 }, { "chin", EP_CHIN, 2 }, { "jaw", EP_CHIN, 2 },
    { "jawline", EP_CHIN, 0 }, { "forehead", EP_FOREHEAD, 1 }, { "brow", EP_FOREHEAD, 2 }, { "eyebrow", EP_FOREHEAD, 2 },
    { "hair", EP_HAIR, 2 }, { "curl", EP_HAIR, 2 }, { "braid", EP_HAIR, 2 }, { "ponytail", EP_HAIR, 2 },
    { "mane", EP_HAIR, 2 }, { "strand", EP_HAIR, 2 }, { "fringe", EP_HAIR, 2 }, { "bang", EP_HAIR, 2 }, { "beard", EP_CHIN, 2 },
    { "stubble", EP_CHIN, 2 }, { "goatee", EP_CHIN, 2 }, { "mustache", EP_MOUTH, 2 }, { "moustache", EP_MOUTH, 2 },
    { "ear", EP_EAR, 0 }, { "nose", EP_FACE, 2 }, { "bridge", EP_FACE, 2 }, { "mouth", EP_MOUTH, 2 }, { "lip", EP_MOUTH, 2 },
    { "teeth", EP_MOUTH, 2 }, { "tooth", EP_MOUTH, 2 }, { "fang", EP_MOUTH, 2 }, { "tongue", EP_MOUTH, 2 },
    { "eye", EP_EYES, 2 }, { "gaze", EP_EYES, 2 }, { "eyelid", EP_EYES, 2 }, { "lash", EP_EYES, 2 }, { "eyeline", EP_EYES, 2 },
    { "neck", EP_NECK, 0 }, { "nape", EP_NECK, 2 }, { "throat", EP_NECK, 0 }, { "collar", EP_NECK, 0 }, { "collarbone", EP_NECK, 0 },
    { "scarf", EP_NECK, 2 },
    { "shoulder", EP_SHOULDER, 1 }, { "shoulder_blade", EP_BACK, 0 },
    { "arm", EP_ARM, 1 }, { "bicep", EP_ARM, 0 }, { "upper_arm", EP_ARM, 0 }, { "sleeve", EP_ARM, 0 }, { "elbow", EP_ELBOW, 3 },
    { "forearm", EP_FOREARM, 1 }, { "wrist", EP_FOREARM, 1 }, { "pulse", EP_FOREARM, 0 }, { "bracer", EP_FOREARM, 0 },
    { "hand", EP_HAND, 1 }, { "palm", EP_HAND, 1 }, { "finger", EP_FINGER, 1 }, { "fingertip", EP_FINGER, 1 }, { "thumb", EP_FINGER, 1 },
    { "knuckle", EP_FIST, 1 }, { "fist", EP_FIST, 1 }, { "nail", EP_FINGER, 1 }, { "claw", EP_FINGER, 1 }, { "glove", EP_HAND, 1 },
    { "gauntlet", EP_HAND, 1 }, { "grip", EP_HAND, 1 },
    { "chest", EP_CHEST, 2 }, { "breast", EP_CHEST, 0 }, { "heart", EP_CHEST, 2 }, { "sternum", EP_CHEST, 0 }, { "pec", EP_CHEST, 0 },
    { "breastplate", EP_CHEST, 0 }, { "tunic", EP_CHEST, 2 }, { "shirt", EP_CHEST, 2 }, { "coat", EP_CHEST, 2 }, { "cloak", EP_BACK, 2 },
    { "cape", EP_BACK, 2 }, { "robe", EP_CHEST, 2 }, { "vest", EP_CHEST, 2 }, { "jerkin", EP_CHEST, 2 }, { "armor", EP_CHEST, 0 }, { "armour", EP_CHEST, 0 },
    { "back", EP_BACK, 0 }, { "spine", EP_BACK, 0 }, { "small_of_back", EP_BACK, 0 },
    { "stomach", EP_STOMACH, 2 }, { "belly", EP_STOMACH, 0 }, { "gut", EP_STOMACH, 0 }, { "abdomen", EP_STOMACH, 0 },
    { "midsection", EP_STOMACH, 0 }, { "middle", EP_STOMACH, 0 }, { "rib", EP_STOMACH, 0 }, { "ribcage", EP_STOMACH, 0 },
    { "side", EP_WAIST, 0 }, { "waist", EP_WAIST, 2 }, { "sash", EP_WAIST, 2 }, { "girdle", EP_WAIST, 2 }, { "hip", EP_HIP, 2 }, { "belt", EP_HIP, 2 }, { "pocket", EP_HIP, 2 },
    { "hilt", EP_HIP, 2 }, { "sword", EP_HIP, 2 }, { "blade", EP_HIP, 2 }, { "weapon", EP_HIP, 2 }, { "dagger", EP_HIP, 2 },
    { "knife", EP_HIP, 2 }, { "pommel", EP_HIP, 2 }, { "axe", EP_HIP, 2 }, { "mace", EP_HIP, 2 }, { "scabbard", EP_HIP, 2 },
    { "sheath", EP_HIP, 2 }, { "rapier", EP_HIP, 2 }, { "saber", EP_HIP, 2 }, { "sabre", EP_HIP, 2 }, { "longsword", EP_HIP, 2 },
    { "staff", EP_HIP, 2 }, { "wand", EP_HIP, 2 }, { "club", EP_HIP, 2 }, { "hammer", EP_HIP, 2 }, { "spear", EP_HIP, 2 },
    { "crossbow", EP_HIP, 2 }, { "skirt", EP_HIP, 2 }, { "hem", EP_HIP, 2 },
    { "leg", EP_LEG, 1 }, { "thigh", EP_LEG, 0 }, { "lap", EP_LAP, 0 }, { "knee", EP_KNEE, 3 }, { "shin", EP_LEG, 0 },
    { "calf", EP_LEG, 0 }, { "ankle", EP_FOOT, 0 }, { "foot", EP_FOOT, 1 }, { "boot", EP_FOOT, 1 }, { "toe", EP_FOOT, 1 },
    { "heel", EP_FOOT, 3 }, { "boot-heel", EP_FOOT, 3 }, { "boot-toe", EP_FOOT, 3 }, { "haunch", EP_LEG, 2 }, { "body", EP_BODY, 0 }, { "torso", EP_CHEST, 0 }, { "frame", EP_BODY, 0 },
    { "weight", EP_BODY, 2 }, { "hands_and_knees", EP_HAND, 2 }, { "skin", EP_BODY, 0 }, { "clothes", EP_BODY, 0 },
    { "clothing", EP_BODY, 0 }, { "garb", EP_BODY, 0 }, { "earlobe", EP_EAR, 0 }, { "navel", EP_STOMACH, 0 },
    { "nipple", EP_CHEST, 0 }, { "tit", EP_CHEST, 0 }, { "boob", EP_CHEST, 0 }, { "ass", EP_REAR, 0 }, { "rear", EP_REAR, 0 }, { "backside", EP_REAR, 0 }, { "buttock", EP_REAR, 0 },
    { "butt", EP_REAR, 0 }, { "arse", EP_REAR, 0 }, { "bum", EP_REAR, 0 }, { "rump", EP_REAR, 0 },
    { "groin", EP_GROIN, 0 }, { "crotch", EP_GROIN, 0 }, { "cock", EP_GROIN, 0 }, { "shaft", EP_GROIN, 0 }, { "dick", EP_GROIN, 0 },
    { "penis", EP_GROIN, 0 }, { "member", EP_GROIN, 0 }, { "erection", EP_GROIN, 0 }, { "manhood", EP_GROIN, 0 },
    { "bulge", EP_GROIN, 0 }, { "pussy", EP_GROIN, 0 }, { "cunt", EP_GROIN, 0 }, { "clit", EP_GROIN, 0 }, { "clitoris", EP_GROIN, 0 }, { "tip", EP_GROIN, 0 }, { "hardness", EP_GROIN, 0 }, { "arousal", EP_GROIN, 0 }, { "fastening", EP_BODY, 0 }, { "buckle", EP_BODY, 0 }, { "button", EP_BODY, 0 }, { "tasset", EP_HIP, 0 },
    { "fabric", EP_BODY, 0 }, { "cloth", EP_BODY, 0 },
    /* clothes are the part they cover: "unlaces her trousers" is at her hips */
    { "trousers", EP_HIP, 0 }, { "breeches", EP_HIP, 0 }, { "britches", EP_HIP, 0 }, { "pants", EP_HIP, 0 },
    { "leggings", EP_LEG, 0 }, { "shorts", EP_HIP, 0 }, { "kilt", EP_HIP, 0 }, { "loincloth", EP_HIP, 0 },
    { "waistband", EP_WAIST, 2 }, { "bodice", EP_CHEST, 0 }, { "corset", EP_WAIST, 0 }, { "blouse", EP_CHEST, 0 },
    { "chemise", EP_CHEST, 0 }, { "doublet", EP_CHEST, 0 }, { "gown", EP_CHEST, 0 }, { "dress", EP_CHEST, 0 },
    { "hat", EP_HEAD, 2 }, { "hood", EP_HEAD, 2 }, { "helm", EP_HEAD, 2 }, { "helmet", EP_HEAD, 2 }, { "circlet", EP_HEAD, 2 },
    { "shoe", EP_FOOT, 1 }, { "sandal", EP_FOOT, 1 }, { "stocking", EP_LEG, 0 }, { "greave", EP_LEG, 0 }, { "cuff", EP_FOREARM, 0 },
    { NULL, 0, 0 }
};

const LexWord LEX_SURFACES[] = {
    { "wall", EMS_WALL, 0 }, { "stone", EMS_WALL, 0 }, { "stonework", EMS_WALL, 0 }, { "brick", EMS_WALL, 0 }, { "alcove", EMS_WALL, 0 },
    { "corner", EMS_WALL, 0 }, { "doorframe", EMS_DOOR, 0 },
    { "column", EMS_WALL, 0 }, { "post", EMS_WALL, 0 }, { "beam", EMS_WALL, 0 }, { "pillar", EMS_WALL, 0 },
    { "boulder", EMS_WALL, 0 }, { "railing", EMS_WALL, 0 }, { "wood", EMS_WALL, 0 },
    { "floor", EMS_FLOOR, 0 }, { "ground", EMS_FLOOR, 0 }, { "flagstone", EMS_FLOOR, 0 }, { "dirt", EMS_FLOOR, 0 }, { "straw", EMS_FLOOR, 0 },
    { "door", EMS_DOOR, 0 }, { "doorway", EMS_DOOR, 0 }, { "bar", EMS_DOOR, 0 }, { "gate", EMS_DOOR, 0 }, { "exit", EMS_DOOR, 0 },
    { "entrance", EMS_DOOR, 0 }, { "archway", EMS_DOOR, 0 }, { "portcullis", EMS_DOOR, 0 }, { "grate", EMS_DOOR, 0 },
    { "window", EMS_WINDOW, 0 }, { "windowsill", EMS_WINDOW, 0 }, { "sill", EMS_WINDOW, 0 }, { "windowpane", EMS_WINDOW, 0 }, { "balcony", EMS_WINDOW, 0 },
    { "ceiling", EMS_CEILING, 0 }, { "sky", EMS_CEILING, 0 }, { "heaven", EMS_CEILING, 0 }, { "rafter", EMS_CEILING, 0 },
    { NULL, 0, 0 }
};

const LexWord LEX_PERSONS[] = {
    { "man", EMOTE_HE, PERSON_ANY }, { "woman", EMOTE_SHE, PERSON_ANY }, { "girl", EMOTE_SHE, PERSON_ANY }, { "boy", EMOTE_HE, PERSON_ANY },
    { "lady", EMOTE_SHE, PERSON_ANY }, { "lad", EMOTE_HE, PERSON_ANY }, { "lass", EMOTE_SHE, PERSON_ANY }, { "gentleman", EMOTE_HE, PERSON_ANY },
    { "guy", EMOTE_HE, PERSON_ANY }, { "fellow", EMOTE_HE, PERSON_ANY }, { "elf", -1, PERSON_ANY }, { "dwarf", -1, PERSON_ANY },
    { "figure", -1, PERSON_ANY }, { "stranger", -1, PERSON_ANY }, { "guard", -1, PERSON_ANY }, { "warrior", -1, PERSON_ANY },
    { "knight", -1, PERSON_ANY }, { "mage", -1, PERSON_ANY }, { "witch", EMOTE_SHE, PERSON_ANY }, { "wizard", EMOTE_HE, PERSON_ANY },
    { "sorceress", EMOTE_SHE, PERSON_ANY }, { "sorcerer", EMOTE_HE, PERSON_ANY }, { "rogue", -1, PERSON_ANY }, { "thief", -1, PERSON_ANY },
    { "priest", EMOTE_HE, PERSON_ANY }, { "priestess", EMOTE_SHE, PERSON_ANY }, { "monk", -1, PERSON_ANY }, { "hunter", -1, PERSON_ANY },
    { "merchant", -1, PERSON_ANY }, { "smuggler", -1, PERSON_ANY }, { "villager", -1, PERSON_ANY }, { "barbarian", -1, PERSON_ANY },
    { "swordsman", EMOTE_HE, PERSON_ANY }, { "swordswoman", EMOTE_SHE, PERSON_ANY }, { "blademaster", -1, PERSON_ANY },
    { "brute", -1, PERSON_ANY }, { "giant", -1, PERSON_ANY }, { "youth", -1, PERSON_ANY },
    { "sentry", -1, PERSON_ANY }, { "warden", -1, PERSON_ANY }, { "keeper", -1, PERSON_ANY }, { "jailer", -1, PERSON_ANY },
    { "innkeeper", -1, PERSON_ANY }, { "bard", -1, PERSON_ANY }, { "scholar", -1, PERSON_ANY }, { "noble", -1, PERSON_ANY },
    { "captain", -1, PERSON_ANY }, { "soldier", -1, PERSON_ANY }, { "mercenary", -1, PERSON_ANY }, { "assassin", -1, PERSON_ANY },
    { "cultist", -1, PERSON_ANY }, { "acolyte", -1, PERSON_ANY }, { "healer", -1, PERSON_ANY }, { "ranger", -1, PERSON_ANY },
    { "adventurer", -1, PERSON_PLAYER }, { "traveler", -1, PERSON_PLAYER }, { "traveller", -1, PERSON_PLAYER },
    { "newcomer", -1, PERSON_PLAYER }, { "intruder", -1, PERSON_PLAYER }, { "visitor", -1, PERSON_PLAYER }, { "delver", -1, PERSON_PLAYER },
    { "hero", -1, PERSON_PLAYER }, { "heroine", -1, PERSON_PLAYER }, { "challenger", -1, PERSON_PLAYER }, { "outsider", -1, PERSON_PLAYER },
    { "trespasser", -1, PERSON_PLAYER }, { "wanderer", -1, PERSON_PLAYER },
    { "other", -1, PERSON_OTHER }, { "companion", -1, PERSON_OTHER }, { "partner", -1, PERSON_OTHER }, { "friend", -1, PERSON_OTHER },
    { "sibling", -1, PERSON_OTHER }, { "sister", EMOTE_SHE, PERSON_OTHER }, { "brother", EMOTE_HE, PERSON_OTHER },
    { "pair", -1, PERSON_GROUP }, { "duo", -1, PERSON_GROUP }, { "trio", -1, PERSON_GROUP }, { "group", -1, PERSON_GROUP },
    { "everyone", -1, PERSON_GROUP }, { "everybody", -1, PERSON_GROUP }, { "twins", -1, PERSON_GROUP }, { "both", -1, PERSON_GROUP },
    { "all", -1, PERSON_GROUP }, { "each_other", -1, PERSON_GROUP }, { "people", -1, PERSON_GROUP },
    { NULL, 0, 0 }
};

const LexWord LEX_ACTNOUNS[] = {
    { "nod", EA_NOD, 0 }, { "smile", EA_EXPRESS, EE_SMILE }, { "grin", EA_EXPRESS, EE_GRIN }, { "smirk", EA_EXPRESS, EE_SMIRK },
    { "frown", EA_EXPRESS, EE_FROWN }, { "scowl", EA_EXPRESS, EE_ANGRY }, { "glare", EA_LOOK, EE_ANGRY }, { "glower", EA_LOOK, EE_ANGRY },
    { "glance", EA_GLANCE, 0 }, { "look", EA_LOOK, 0 }, { "stare", EA_LOOK, 0 }, { "shrug", EA_SHRUG, 0 }, { "sigh", EA_SIGH, 0 },
    { "laugh", EA_LAUGH, 0 }, { "chuckle", EA_LAUGH, 0 }, { "giggle", EA_LAUGH, 0 }, { "cackle", EA_LAUGH, 0 },
    { "snicker", EA_LAUGH, 0 }, { "guffaw", EA_LAUGH, 0 }, { "laughter", EA_LAUGH, 0 }, { "wave", EA_WAVE, 0 }, { "bow", EA_BOW, 0 },
    { "curtsy", EA_CURTSY, 0 }, { "curtsey", EA_CURTSY, 0 }, { "wink", EA_EXPRESS, EE_WINK }, { "salute", EA_SALUTE, 0 },
    { "gasp", EA_EXPRESS, EE_SURPRISED }, { "yawn", EA_STRETCH, 0 }, { "hug", EA_HUG, 0 }, { "embrace", EA_HUG, 0 },
    { "pat", EA_PAT, 0 }, { "kick", EA_KICK, 0 }, { "shove", EA_PUSH, 0 }, { "push", EA_PUSH, 0 }, { "nudge", EA_PUSH, 0 },
    { "slap", EA_STRIKE, 0 }, { "punch", EA_STRIKE, 0 }, { "grimace", EA_EXPRESS, EE_PAIN }, { "wince", EA_EXPRESS, EE_PAIN },
    { "pout", EA_EXPRESS, EE_POUT }, { "sneer", EA_EXPRESS, EE_DISGUST }, { "squeeze", EA_HOLD, 0 }, { "handshake", EA_HANDSHAKE, 0 },
    { "eyeroll", EA_EXPRESS, EE_EYEROLL }, { "huff", EA_SIGH, 0 }, { "snort", EA_EXPRESS, EE_SMIRK }, { "scoff", EA_EXPRESS, EE_SMIRK },
    { "clap", EA_CLAP, 0 }, { "applause", EA_CLAP, 0 }, { "cheer", EA_CHEER, 0 }, { "shiver", EA_TREMBLE, 0 },
    { "shudder", EA_TREMBLE, 0 }, { "sob", EA_EXPRESS, EE_SAD }, { "beam", EA_EXPRESS, EE_SMILE }, { "tilt", EA_TILT_HEAD, 0 },
    { "headshake", EA_SHAKE_HEAD, 0 }, { "blush", EA_EXPRESS, EE_BLUSH }, { "flush", EA_EXPRESS, EE_BLUSH },
    { "leer", EA_EXPRESS, EE_GRIN }, { "snarl", EA_EXPRESS, EE_ANGRY }, { "toast", EA_DRINK, 0 }, { "sip", EA_DRINK, 0 },
    { "swig", EA_DRINK, 0 }, { "gulp", EA_DRINK, 0 }, { "stretch", EA_STRETCH, 0 }, { "flinch", EA_FLINCH, 0 },
    { "kiss", EA_KISS, 0 }, { "peck", EA_KISS, 0 }, { "smooch", EA_KISS, 0 },
    /* sounds: "a low whistle", "a soft moan" */
    { "whistle", EA_EXPRESS, EE_POUT }, { "moan", EA_SIGH, 0 }, { "groan", EA_SIGH, 0 }, { "whimper", EA_EXPRESS, EE_PAIN },
    { "whine", EA_EXPRESS, EE_POUT }, { "growl", EA_EXPRESS, EE_ANGRY }, { "yelp", EA_FLINCH, 0 }, { "squeak", EA_FLINCH, 0 },
    { NULL, 0, 0 }
};

const char *const LEX_LIGHT_VERBS[] = {
    "give", "offer", "flash", "shoot", "throw", "cast", "manage", "force", "crack", "let", "break", "wear", "sport", "muster",
    "spare", "send", "fire", "deliver", "return", "exchange", "share", "trade", "make", "dart", "level", "aim", "steal",
    "sneak", "risk", "bestow", "favor", "favour", "turn", "allow", "afford", "release", "emit", "utter", "summon", "plaster",
    "paste", "put", "do", "perform", "execute", "add", "slip", "attempt", "try", "plant", "press", "drop", "land",
    "place", "brush", "let_out", NULL
};

const LexWord LEX_DIRS[] = {
    { "up", ED_UP, 0 }, { "upward", ED_UP, 0 }, { "upwards", ED_UP, 0 }, { "skyward", ED_UP, 0 }, { "heavenward", ED_UP, 0 },
    { "ceiling", ED_UP, 0 }, { "sky", ED_UP, 0 }, { "heavens", ED_UP, 0 }, { "overhead", ED_UP, 0 },
    { "down", ED_DOWN, 0 }, { "downward", ED_DOWN, 0 }, { "downwards", ED_DOWN, 0 }, { "floor", ED_DOWN, 0 }, { "ground", ED_DOWN, 0 },
    { "floorboards", ED_DOWN, 0 }, { "flagstones", ED_DOWN, 0 },
    { "away", ED_AWAY, 0 }, { "aside", ED_ASIDE, 0 }, { "sideways", ED_ASIDE, 0 }, { "elsewhere", ED_AWAY, 0 },
    { "forward", ED_FORWARD, 0 }, { "forwards", ED_FORWARD, 0 }, { "ahead", ED_FORWARD, 0 }, { "front", ED_FORWARD, 0 },
    { "back", ED_BACK, 0 }, { "backward", ED_BACK, 0 }, { "backwards", ED_BACK, 0 }, { "behind", ED_BACK, 0 },
    { "left", ED_LEFT, 0 }, { "right", ED_RIGHT, 0 }, { "around", ED_AROUND, 0 }, { "round", ED_AROUND, 0 }, { "about", ED_AROUND, 0 },
    { "closer", ED_CLOSER, 0 }, { "nearer", ED_CLOSER, 0 }, { "distance", ED_AWAY, 0 }, { "shadows", ED_AWAY, 0 },
    { NULL, 0, 0 }
};

const LexWord LEX_CUES[] = {
    /* intensity (b = x100) */
    { "slightly", CUE_INT, 50 }, { "just_enough", CUE_INT, 50 }, { "a_fraction", CUE_INT, 45 }, { "a_little", CUE_INT, 55 }, { "a_bit", CUE_INT, 55 }, { "faintly", CUE_INT, 45 },
    { "barely", CUE_INT, 35 }, { "softly", CUE_INT, 65 }, { "gently", CUE_INT, 65 }, { "lightly", CUE_INT, 60 },
    { "small", CUE_INT, 60 }, { "slight", CUE_INT, 50 }, { "faint", CUE_INT, 45 }, { "faintish", CUE_INT, 45 }, { "thin", CUE_INT, 60 }, { "half", CUE_INT, 55 },
    { "weak", CUE_INT, 55 }, { "weakly", CUE_INT, 55 }, { "tiny", CUE_INT, 45 }, { "subtle", CUE_INT, 50 }, { "subtly", CUE_INT, 50 },
    { "tightly", CUE_INT, 120 }, { "wry", CUE_INT, 70 }, { "wryly", CUE_INT, 70 }, { "curt", CUE_INT, 70 },
    { "curtly", CUE_INT, 70 }, { "polite", CUE_INT, 75 }, { "politely", CUE_INT, 75 }, { "ghost", CUE_INT, 40 },
    { "hint", CUE_INT, 45 }, { "trace", CUE_INT, 45 }, { "flicker", CUE_INT, 45 }, { "shadow", CUE_INT, 45 },
    { "deeply", CUE_INT, 140 }, { "vigorously", CUE_INT, 150 }, { "violently", CUE_INT, 160 }, { "wildly", CUE_INT, 150 },
    { "hard", CUE_INT, 140 }, { "firmly", CUE_INT, 125 }, { "fiercely", CUE_INT, 145 }, { "broadly", CUE_INT, 140 },
    { "wide", CUE_INT, 135 }, { "big", CUE_INT, 135 }, { "huge", CUE_INT, 150 }, { "deep", CUE_INT, 140 }, { "loudly", CUE_INT, 140 },
    { "heartily", CUE_INT, 145 }, { "exaggerated", CUE_INT, 150 }, { "theatrically", CUE_INT, 150 }, { "dramatically", CUE_INT, 150 },
    { "emphatically", CUE_INT, 140 }, { "enthusiastically", CUE_INT, 140 }, { "eagerly", CUE_INT, 125 }, { "frantically", CUE_INT, 160 },
    { "furiously", CUE_INT, 150 }, { "uproariously", CUE_INT, 160 }, { "warm", CUE_INT, 110 }, { "warmly", CUE_INT, 110 },
    { "brilliant", CUE_INT, 140 }, { "bright", CUE_INT, 125 }, { "brightly", CUE_INT, 125 }, { "sharp", CUE_INT, 125 },
    { "sharply", CUE_INT, 125 }, { "hearty", CUE_INT, 140 }, { "booming", CUE_INT, 150 }, { "full", CUE_INT, 130 },
    /* speed */
    { "slowly", CUE_SPEED, 60 }, { "lazily", CUE_SPEED, 60 }, { "languidly", CUE_SPEED, 55 }, { "leisurely", CUE_SPEED, 60 },
    { "deliberately", CUE_SPEED, 70 }, { "carefully", CUE_SPEED, 75 }, { "cautiously", CUE_SPEED, 70 }, { "hesitantly", CUE_SPEED, 70 },
    { "warily", CUE_SPEED, 80 }, { "slow", CUE_SPEED, 60 }, { "measured", CUE_SPEED, 75 }, { "unhurried", CUE_SPEED, 65 },
    { "quickly", CUE_SPEED, 150 }, { "abruptly", CUE_SPEED, 160 }, { "suddenly", CUE_SPEED, 150 }, { "swiftly", CUE_SPEED, 150 },
    { "briskly", CUE_SPEED, 140 }, { "hastily", CUE_SPEED, 150 }, { "hurriedly", CUE_SPEED, 150 }, { "rapidly", CUE_SPEED, 160 },
    { "quick", CUE_SPEED, 140 }, { "brisk", CUE_SPEED, 140 }, { "sudden", CUE_SPEED, 150 }, { "fast", CUE_SPEED, 150 },
    /* how long */
    { "keep", CUE_LOOP, 0 }, { "continue", CUE_LOOP, 0 }, { "repeatedly", CUE_LOOP, 0 }, { "again_and_again", CUE_LOOP, 0 },
    { "over_and_over", CUE_LOOP, 0 }, { "constantly", CUE_LOOP, 0 }, { "incessantly", CUE_LOOP, 0 }, { "rhythmically", CUE_LOOP, 0 },
    { "absently", CUE_LOOP, 0 }, { "idly", CUE_LOOP, 0 }, { "nervously", CUE_LOOP, 0 }, { "endlessly", CUE_LOOP, 0 },
    { "restlessly", CUE_LOOP, 0 }, { "impatiently", CUE_LOOP, 0 }, { "steadily", CUE_LOOP, 0 },
    { "briefly", CUE_ONCE, 0 }, { "for_a_moment", CUE_ONCE, 0 }, { "momentarily", CUE_ONCE, 0 }, { "brief", CUE_ONCE, 0 },
    { "single", CUE_ONCE, 0 }, { "fleeting", CUE_ONCE, 0 }, { "quick", CUE_ONCE, 0 },
    { "remain", CUE_HOLD, 0 }, { "stay", CUE_HOLD, 0 }, { "linger", CUE_HOLD, 0 }, { "still", CUE_HOLD, 0 },
    { "twice", CUE_COUNT, 2 }, { "three_times", CUE_COUNT, 3 }, { "once", CUE_COUNT, 1 },
    /* time */
    { "pause", CUE_PAUSE, 0 }, { "after_a_moment", CUE_PAUSE, 0 }, { "a_moment_later", CUE_PAUSE, 0 }, { "after_a_beat", CUE_PAUSE, 0 },
    { "a_beat_later", CUE_PAUSE, 0 }, { "finally", CUE_PAUSE, 0 }, { "at_last", CUE_PAUSE, 0 }, { "eventually", CUE_PAUSE, 0 },
    { "for_a_long_moment", CUE_PAUSE, 0 }, { "hesitate", CUE_PAUSE, 0 },
    { "then", CUE_SEQ, 0 }, { "before", CUE_SEQ, 0 }, { "after", CUE_SEQ, 0 }, { "afterward", CUE_SEQ, 0 },
    { "afterwards", CUE_SEQ, 0 }, { "next", CUE_SEQ, 0 },
    /* not doing it */
    { "not", CUE_NEG, 0 }, { "never", CUE_NEG, 0 }, { "without", CUE_NEG, 0 }, { "refuse", CUE_NEG, 0 }, { "nor", CUE_NEG, 0 },
    { "fail", CUE_NEG, 0 }, { "no", CUE_NEG, 0 }, { "neither", CUE_NEG, 0 }, { "instead_of", CUE_NEG, 0 }, { "rather_than", CUE_NEG, 0 },
    { "stop", CUE_STOP, 0 }, { "cease", CUE_STOP, 0 },
    /* how close a move ends up (b = cm between them, for a 1.7 m body; the word itself, not its
     * lemma: "closing her eyes" isn't close). "closer" is a step nearer, from wherever they are. */
    { "close", CUE_NEAR, 55 }, { "intimately", CUE_NEAR, 45 }, { "face_to_face", CUE_NEAR, 60 },
    { "toe_to_toe", CUE_NEAR, 50 }, { "inches_from", CUE_NEAR, 40 }, { "inches_away", CUE_NEAR, 40 },
    { "a_breath_away", CUE_NEAR, 38 }, { "a_breath_from", CUE_NEAR, 38 }, { "nose_to_nose", CUE_NEAR, 38 },
    { "flush", CUE_NEAR, 34 }, { "chest_to_chest", CUE_NEAR, 34 }, { "body_to_body", CUE_NEAR, 34 },
    { "almost_bumping", CUE_NEAR, 45 }, { "shoulder_to_shoulder", CUE_NEAR, 45 },
    { NULL, 0, 0 }
};

const char *const LEX_LOCATION_NOUNS[] = {
    "edge", "top", "side", "corner", "front", "surface", "rim", "lid", "end", "middle", "center", "centre", "base", "foot", "head",
    "arm", "leg", "back", "nape", "crook", "curve", "length", "tip", "bottom", "seat", "lip", "band", "hinge", "lock", "keyhole", "latch", "clasp", "handle", "strap", "grain",
    "carving", "plank", "board", "panel", "rune", "glyph", "span", "slope", "stretch", "swell", "hollow", "line", NULL
};

/* Everyday words for furniture, for a scene that doesn't list them among a prop's other names: the
 * word, and the props it could be, best first. Only after "the", "a", "her"... */
const char *const LEX_ALIKE[][2] = {
    { "chair", "stool" }, { "chair", "bench" }, { "armchair", "chair" }, { "armchair", "stool" }, { "seat", "stool" }, { "seat", "chair" },
    { "seat", "bench" }, { "couch", "sofa" }, { "couch", "bench" }, { "couch", "bed" }, { "sofa", "couch" }, { "sofa", "bench" },
    { "settee", "bench" }, { "pew", "bench" }, { "stool", "chair" }, { "bench", "log" }, { "log", "bench" },
    { "desk", "table" }, { "desk", "counter" }, { "counter", "table" }, { "nightstand", "table" }, { "workbench", "table" }, { "altar", "table" },
    { "cot", "bed" }, { "bunk", "bed" }, { "mattress", "bed" }, { "bedroll", "bed" }, { "pallet", "bed" },
    { "fire", "brazier" }, { "fire", "hearth" }, { "fire", "fireplace" }, { "fire", "campfire" }, { "fireplace", "hearth" }, { "fireplace", "brazier" },
    { "hearth", "fireplace" }, { "hearth", "brazier" }, { "campfire", "brazier" }, { "bonfire", "campfire" }, { "bonfire", "brazier" }, { "stove", "brazier" },
    { "flame", "brazier" }, { "ember", "brazier" }, { "coal", "brazier" },
    { "pot", "cauldron" }, { "cookpot", "cauldron" }, { "kettle", "cauldron" },
    { "trunk", "chest" }, { "coffer", "chest" }, { "strongbox", "chest" }, { "cask", "barrel" }, { "keg", "barrel" },
    { "bookcase", "shelf" }, { "bookshelf", "shelf" }, { "cupboard", "shelf" }, { "wardrobe", "shelf" }, { "cabinet", "shelf" },
    { "box", "crate" }, { "crate", "box" }, { "carpet", "rug" }, { "mat", "rug" },
    { "cup", "mug" }, { "goblet", "mug" }, { "tankard", "mug" }, { "chalice", "mug" }, { "stein", "mug" }, { "flask", "bottle" },
    { NULL, NULL }
};

const char *const LEX_JOINS[][2] = {
    { "in front of", "in_front_of" }, { "in-between", "between" }, { "in between", "between" }, { "next to", "next_to" }, { "close to", "close_to" }, { "away from", "away_from" },
    { "up to", "up_to" }, { "over to", "over_to" }, { "on top of", "on_top_of" }, { "out of reach of", "out_of_reach_of" },
    { "out of", "out_of" }, { "ahead of", "ahead_of" }, { "across from", "across_from" }, { "across to", "across_to" }, { "in the direction of", "in_the_direction_of" },
    { "all fours", "all_fours" }, { "hands and knees", "hands_and_knees" }, { "back and forth", "back_and_forth" },
    { "to and fro", "back_and_forth" }, { "forward and back", "back_and_forth" }, { "backward and forward", "back_and_forth" },
    { "forward and backward", "back_and_forth" }, { "forward and backwards", "back_and_forth" }, { "forwards and backwards", "back_and_forth" },
    { "backwards and forwards", "back_and_forth" }, { "up and down", "up_and_down" },
    { "in and out of", "in_and_out_of" }, { "rising and falling", "rise_and_fall" }, { "rises and falls", "rise_and_fall" }, { "rise and fall", "rise_and_fall" }, { "rose and fell", "rise_and_fall" }, { "from side to side", "side_to_side" },
    { "side to side", "side_to_side" }, { "left and right", "side_to_side" }, { "each other", "each_other" },
    { "one another", "each_other" }, { "a little", "a_little" }, { "just enough", "just_enough" }, { "a fraction", "a_fraction" }, { "a bit", "a_bit" }, { "for a moment", "for_a_moment" },
    { "for a second", "for_a_moment" }, { "for a heartbeat", "for_a_moment" }, { "for a long moment", "for_a_long_moment" },
    { "after a moment", "after_a_moment" }, { "a moment later", "a_moment_later" }, { "after a beat", "after_a_beat" },
    { "a beat later", "a_beat_later" }, { "at last", "at_last" }, { "over and over", "over_and_over" },
    { "again and again", "again_and_again" }, { "three times", "three_times" }, { "have trouble", "have_trouble" }, { "has trouble", "have_trouble" },
    { "had trouble", "have_trouble" }, { "having trouble", "have_trouble" }, { "have difficulty", "have_trouble" },
    { "has difficulty", "have_trouble" }, { "had difficulty", "have_trouble" }, { "upper arm", "upper_arm" },
    { "shoulder blade", "shoulder_blade" }, { "guard post", "guardpost" }, { "guard room", "guardroom" }, { "guard tower", "guardtower" }, { "guard house", "guardhouse" }, { "shoulder blades", "shoulder_blade" }, { "small of her back", "small_of_back" }, { "small of his back", "small_of_back" },
    { "small of their back", "small_of_back" }, { "small of your back", "small_of_back" }, { "small of my back", "small_of_back" }, { "cross legged", "cross-legged" },
    { "eye contact", "eye_contact" }, { "instead of", "instead_of" }, { "as soon as", "as_soon_as" }, { "so much as", "even" }, { "rather than", "rather_than" },
    { "to stand beside", "to_stand_beside" }, { "to stand next to", "to_stand_next_to" }, { "to stand by", "to_stand_by" },
    { "to stand near", "to_stand_near" }, { "to face", "to_face" }, { "out of the way", "out_of_the_way" },
    { "to the side", "to_the_side" }, { "slow clap", "slow_clap" }, { "at attention", "at_attention" },
    { "on the spot", "on_the_spot" }, { "into the air", "into_the_air" }, { "in the air", "in_the_air" }, { "stock still", "stock_still" },
    { "let out", "let_out" }, { "lets out", "let_out" }, { "letting out", "let_out" },
    { "go still", "go_still" }, { "goes still", "go_still" }, { "went still", "go_still" }, { "going still", "go_still" },
    { "go rigid", "go_rigid" }, { "goes rigid", "go_rigid" }, { "go pale", "go_pale" }, { "goes pale", "go_pale" },
    { "turns pale", "turn_pale" }, { "go white", "go_white" }, { "goes white", "go_white" }, { "goes red", "go_red" },
    { "turns red", "turn_red" }, { "turn red", "turn_red" }, { "turns pink", "turn_pink" }, { "go cold", "go_cold" },
    { "goes cold", "go_cold" }, { "turn cold", "turn_cold" }, { "turns cold", "turn_cold" }, { "grow cold", "grow_cold" },
    { "grows cold", "grow_cold" }, { "go flat", "go_flat" }, { "goes flat", "go_flat" }, { "over at", "over_at" },
    { "across at", "across_at" }, { "down at", "down_at" }, { "up at", "up_at" }, { "back at", "back_at" }, { "round at", "round_at" },
    { "around at", "around_at" }, { "out at", "out_at" }, { "sideways at", "sideways_at" }, { "nearer at", "nearer_at" },
    { "close in on", "close_in_on" }, { "closes in on", "close_in_on" }, { "close on", "close_on" },
    { "knock back", "knock_back" }, { "knocks back", "knock_back" },
    { "toss back", "toss_back" }, { "tosses back", "toss_back" }, { "point out", "point_out" }, { "points out", "point_out" },
    { "back off", "back_off" }, { "backs off", "back_off" }, { "close in", "close_in" }, { "closes in", "close_in" },
    { "draw near", "draw_near" }, { "draws near", "draw_near" }, { "come closer", "come_closer" }, { "comes closer", "come_closer" },
    { "almost bumping", "almost_bumping" }, { "nearly bumping", "almost_bumping" }, { "all but bumping", "almost_bumping" },
    { "shoulder to shoulder", "shoulder_to_shoulder" }, { "face to face", "face_to_face" }, { "toe to toe", "toe_to_toe" }, { "nose to nose", "nose_to_nose" },
    { "chest to chest", "chest_to_chest" }, { "body to body", "body_to_body" }, { "inches from", "inches_from" },
    { "inches away", "inches_away" }, { "a breath away", "a_breath_away" }, { "a breath from", "a_breath_from" },
    { "drink it all in", "drink_in" }, { "drinks it all in", "drink_in" }, { "drank it all in", "drink_in" },
    { "drinking it all in", "drink_in" }, { "drink it in", "drink_in" }, { "drinks it in", "drink_in" },
    { "drinking it in", "drink_in" }, { "drank it in", "drink_in" },
    { "get up", "get_up" }, { "gets up", "get_up" }, { "got up", "got_up" },
    { "stand up", "stand_up" }, { "stands up", "stand_up" }, { "stood up", "stood_up" }, { "tense up", "tense_up" },
    { "tenses up", "tense_up" }, { "to the music", "to_the_music" }, { "out of the corner of", "out_of_the_corner_of" },
    { NULL, NULL }
};

const char *const LEX_IRREGULAR[][2] = {
    { "sat", "sit" }, { "lain", "lie" }, { "laid", "lay" }, { "lying", "lie" }, { "held", "hold" }, { "shook", "shake" },
    { "shaken", "shake" }, { "stood", "stand" }, { "knelt", "kneel" }, { "took", "take" }, { "taken", "take" }, { "threw", "throw" },
    { "thrown", "throw" }, { "drew", "draw" }, { "drawn", "draw" }, { "rose", "rise" }, { "risen", "rise" }, { "fell", "fall" },
    { "fallen", "fall" }, { "leant", "lean" }, { "ran", "run" }, { "went", "go" }, { "gone", "go" }, { "got", "get" },
    { "gotten", "get" }, { "gave", "give" }, { "given", "give" }, { "brought", "bring" }, { "bit", "bite" }, { "bitten", "bite" },
    { "swept", "sweep" }, { "spun", "spin" }, { "struck", "strike" }, { "stricken", "strike" }, { "sank", "sink" }, { "sunk", "sink" },
    { "slid", "slide" }, { "swung", "swing" }, { "flung", "fling" }, { "clung", "cling" }, { "crept", "creep" }, { "wept", "weep" },
    { "leapt", "leap" }, { "lept", "leap" }, { "began", "begin" }, { "begun", "begin" }, { "kept", "keep" }, { "felt", "feel" },
    { "made", "make" }, { "caught", "catch" }, { "shot", "shoot" }, { "stuck", "stick" }, { "strode", "stride" }, { "bent", "bend" },
    { "lit", "light" }, { "hid", "hide" }, { "hidden", "hide" }, { "came", "come" }, { "broke", "break" }, { "broken", "break" },
    { "tore", "tear" }, { "torn", "tear" }, { "wore", "wear" }, { "worn", "wear" }, { "rode", "ride" }, { "froze", "freeze" },
    { "frozen", "freeze" }, { "shrank", "shrink" }, { "shrunk", "shrink" }, { "sprang", "spring" }, { "sprung", "spring" },
    { "dove", "dive" }, { "spat", "spit" }, { "told", "tell" }, { "said", "say" }, { "led", "lead" }, { "met", "meet" },
    { "slung", "sling" }, { "wrung", "wring" }, { "flew", "fly" }, { "grew", "grow" }, { "grown", "grow" }, { "blew", "blow" },
    { "drank", "drink" }, { "drunk", "drink" }, { "hung", "hang" }, { "shone", "shine" }, { "dug", "dig" }, { "fought", "fight" },
    { "sought", "seek" }, { "thought", "think" }, { "saw", "see" }, { "seen", "see" }, { "feet", "foot" }, { "teeth", "tooth" },
    { "men", "man" }, { "women", "woman" }, { "knives", "knife" }, { "shelves", "shelf" }, { "calves", "calf" }, { "halves", "half" },
    { "got_up", "get_up" }, { "stood_up", "stand_up" }, { "dying", "die" }, { "tying", "tie" }, { "wove", "weave" }, { "woven", "weave" },
    { "strove", "strive" }, { "awoke", "awake" }, { "bade", "bid" }, { "fled", "flee" }, { "dealt", "deal" }, { "meant", "mean" },
    { "smelt", "smell" }, { "spilt", "spill" }, { "spoke", "speak" }, { "spoken", "speak" }, { "wound", "wind" }, { "bound", "bind" },
    { "ground", "grind" }, { "sped", "speed" }, { "fed", "feed" }, { "bled", "bleed" }, { "slunk", "slink" }, { "stank", "stink" },
    { "trod", "tread" }, { "lost", "lose" }, { "left", "leave" }, { "sent", "send" }, { "spent", "spend" }, { "lent", "lend" },
    { "half-step", "step" }, { "half-steps", "step" },
    { NULL, NULL }
};

const LexFrame LEX_FRAMES[] = {
    /* not done */
    { "fail", VT_TO, SF_NOT }, { "refuse", VT_TO, SF_NOT }, { "forget", VT_TO, SF_NOT }, { "neglect", VT_TO, SF_NOT },
    { "decline", VT_TO, SF_NOT }, { "avoid", VT_ING, SF_NOT }, { "resist", VT_ING, SF_NOT }, { "refrain", VT_FROM, SF_NOT },
    { "keep", VT_FROM, SF_NOT }, { "stop", VT_FROM, SF_NOT }, { "prevent", VT_FROM, SF_NOT }, { "restrain", VT_FROM, SF_NOT },
    { "hold", VT_FROM, SF_NOT }, { "save", VT_FROM, SF_NOT }, { "discourage", VT_FROM, SF_NOT }, { "abstain", VT_FROM, SF_NOT },
    { "have_trouble", VT_ING, SF_NOT }, { "shrink", VT_FROM, SF_NOT }, { "deny", VT_ING | VT_THAT, SF_TOLD },
    { "help", VT_ING, SF_HAPPENS },   /* ("can't help laughing") */
    /* done once, not now */
    { "remember", VT_ING, SF_PAST }, { "recall", VT_ING | VT_THAT, SF_PAST }, { "regret", VT_ING, SF_PAST },
    { "admit", VT_ING | VT_THAT, SF_PAST }, { "mention", VT_ING | VT_THAT, SF_PAST }, { "describe", VT_ING, SF_PAST },
    /* wanted, asked for, thought of */
    { "want", VT_TO, SF_TOLD }, { "wish", VT_TO | VT_THAT, SF_TOLD }, { "long", VT_TO, SF_TOLD }, { "mean", VT_TO, SF_TOLD },
    { "intend", VT_TO, SF_TOLD }, { "plan", VT_TO, SF_TOLD }, { "hope", VT_TO | VT_THAT, SF_TOLD }, { "yearn", VT_TO, SF_TOLD },
    { "need", VT_TO, SF_TOLD }, { "desire", VT_TO, SF_TOLD }, { "crave", VT_TO, SF_TOLD }, { "itch", VT_TO, SF_TOLD },
    { "ache", VT_TO, SF_TOLD }, { "aim", VT_TO, SF_TOLD }, { "threaten", VT_TO, SF_TOLD }, { "promise", VT_TO | VT_THAT, SF_TOLD },
    { "offer", VT_TO, SF_TOLD }, { "agree", VT_TO | VT_THAT, SF_TOLD }, { "hesitate", VT_TO, SF_TOLD },
    { "dream", VT_TO | VT_ING, SF_TOLD }, { "think", VT_ING | VT_THAT, SF_TOLD }, { "imagine", VT_ING | VT_THAT, SF_TOLD },
    { "consider", VT_ING, SF_TOLD }, { "contemplate", VT_ING, SF_TOLD }, { "picture", VT_ING, SF_TOLD },
    { "suggest", VT_ING | VT_THAT, SF_TOLD }, { "propose", VT_ING | VT_THAT, SF_TOLD }, { "risk", VT_ING, SF_TOLD },
    { "dread", VT_ING, SF_TOLD }, { "fear", VT_ING | VT_THAT, SF_TOLD }, { "expect", VT_TO | VT_THAT, SF_TOLD },
    { "ask", VT_TO, SF_TOLD }, { "demand", VT_TO | VT_THAT, SF_TOLD },
    /* said */
    { "say", VT_THAT, SF_TOLD }, { "tell", VT_THAT, SF_TOLD }, { "believe", VT_THAT, SF_TOLD }, { "claim", VT_TO | VT_THAT, SF_TOLD },
    { "swear", VT_TO | VT_THAT, SF_TOLD }, { "insist", VT_THAT, SF_TOLD }, { "explain", VT_THAT, SF_TOLD },
    { "warn", VT_THAT, SF_TOLD }, { "declare", VT_THAT, SF_TOLD }, { "announce", VT_THAT, SF_TOLD }, { "suppose", VT_THAT, SF_TOLD },
    { "pray", VT_TO | VT_THAT, SF_TOLD }, { "doubt", VT_THAT, SF_TOLD }, { "whisper", VT_THAT, SF_TOLD }, { "murmur", VT_THAT, SF_TOLD },
    /* seen, known: so it is ("sees that he is kneeling") */
    { "see", VT_THAT, SF_HAPPENS }, { "notice", VT_THAT, SF_HAPPENS }, { "realize", VT_THAT, SF_HAPPENS },
    { "realise", VT_THAT, SF_HAPPENS }, { "know", VT_THAT, SF_HAPPENS }, { "find", VT_THAT, SF_HAPPENS },
    { "discover", VT_THAT, SF_HAPPENS }, { "hear", VT_THAT, SF_HAPPENS }, { "feel", VT_THAT, SF_HAPPENS },
    { "observe", VT_THAT, SF_HAPPENS }, { "learn", VT_THAT, SF_HAPPENS },
    { NULL, 0, 0 }
};

const char *const LEX_SPEECH_VERBS[] = {
    "say", "speak", "whisper", "reply", "mutter", "murmur", "add", "continue", "answer", "ask", "call", "shout", "yell", "hiss",
    "purr", "drawl", "rasp", "croak", "bark", "snap", "retort", "declare", "announce", "intone", "repeat", "tell", "explain",
    "insist", "admit", "concede", "warn", "chide", "scold", "tease", "quip", "remark", "note", "observe", "muse", "breathe",
    "rumble", "grunt", "mumble", "stammer", "stutter", "blurt", "exclaim", "cry", "plead", "beg", "demand", "command", "order",
    "offer", "suggest", "inform", "counter", "interject", "chime", "trail", "begin", "finish", "conclude", "argue",
    "respond", "enquire", "inquire", "echo", "agree", "protest", "object", "confess", "promise", "joke", "correct",
    "prompt", "relent", NULL
};

const char *const LEX_VOICE_WORDS[] = {
    "voice", "tone", "word", "name", "sound", "noise", "whisper", "murmur", "drawl", "reply", "retort", "question",
    "answer", "accent", "cadence", "syllable", "plea", "request", "silence", "scuff", "click", "rustle", "clink",
    "jingle", "creak", "swish", "clang", "sputter", "crackle", NULL
};

const char *const LEX_STAY_VERBS[] = {
    "stay", "remain", "linger", "wait", "stop", "halt", "pause", "hold", "freeze", "keep_still", "still", NULL
};

const char *const LEX_STILL_NEG[] = { "move", "budge", "react", "change", "stir", "flinch", "reply", "respond", NULL };
