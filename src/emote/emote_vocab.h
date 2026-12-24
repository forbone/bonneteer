/* emote_vocab.h - the emote vocabulary as data: phrases, pieces and behaviours read from .emote
 * files (data/emote/base.emote for the base vocabulary, and every .emote file in mods/<name>/).
 *
 *   phrase   words the parser recognises and the command they become
 *            ("phrase pump #fist ?in_the_air  =>  fist_pump once")
 *   piece    a new animation: keyframed bone rotations, played by the stage like any action
 *   behaviour a combination of commands (built-in actions, pieces, other behaviours) under one
 *            name, some at the same time and some one after another
 *
 * Pieces and behaviours are used by name, exactly like the built-in actions: in phrases, in the
 * command text form ("[1] Mira fist_pump once") and in the LLM translation prompt. The format
 * is described at the top of data/emote/base.emote.
 *
 * Loading order decides who wins: the base file is read first, then each mod; a mod's phrases
 * go before everything read earlier (earlier phrases win ties) and a mod's piece or behaviour
 * replaces one of the same name. emote_parse() loads the base file by itself if nothing is
 * loaded yet (looking in data/ next to the working directory, or under emote_vocab_set_root()).
 *
 * Plain C11 like the parser; emote_mods.h finds the files on disk, or pass text you loaded yourself.
 */
#ifndef EMOTE_EMOTE_VOCAB_H
#define EMOTE_EMOTE_VOCAB_H

#include <stdbool.h>
#include "emote/emote.h"

/* Bones a piece can key, in this order (a 20-bone humanoid; docs/COMMANDS.md lists them). */
#define EMOTE_BONE_COUNT 20
const char *emote_bone_name(int b);   /* "pelvis", "upperarm.l"... NULL past the end */

typedef struct EmotePieceKey { float t; int bone; float x, y, z; } EmotePieceKey;

typedef struct EmotePiece {
    char name[EMOTE_NAME_LEN];
    char source[64];          /* the mod (or "base") it came from */
    float length;             /* seconds */
    float fade;               /* fade in and out, seconds */
    EmoteMode mode;           /* how it plays when the text doesn't say */
    int face;                 /* an EmoteExpr to wear while it plays, or -1 */
    bool additive;            /* layered on top instead of taking the bones over */
    char walk[96];            /* a way of walking: played once a stride, for as long as they walk,
                               * by anyone who walks with one of these verbs ("limp|hobble") */
    unsigned bones;           /* bit per bone it keys */
    int keyCount;
    EmotePieceKey *keys;      /* sorted by time */
} EmotePiece;

typedef struct EmoteBehaviour {
    char name[EMOTE_NAME_LEN];
    char source[64];
    int lineCount;
    char **lines;             /* commands without the actor: "look t=@ hold", "& express grin";
                               * "@: hip_roll loop" is done by the one it's aimed at (and its @ is
                               * the one doing the behaviour) */
    bool position;            /* two people in a position ("position" in the file): it lasts until
                               * one of them gets up or goes, and "keeps going", "faster" play its
                               * loops again (EmoteContext) */
} EmoteBehaviour;

/* Forgets everything (the parser falls back to loading the base file on its next use). */
void emote_vocab_clear(void);
/* Where to look for data/emote/base.emote besides the working directory (the exe's folder). */
void emote_vocab_set_root(const char *dir);
/* Reads the base vocabulary if nothing is loaded yet. False if it can't be found. */
bool emote_vocab_ensure(void);
/* Finds data/emote/base.emote and reads it (no finish: mods may follow). */
bool emote_vocab_load_base(void);
/* Reads one file / one text. source names it in messages ("base", the mod's folder name). */
bool emote_vocab_load_file(const char *path, const char *source);
bool emote_vocab_load_text(const char *text, const char *source, const char *fileName);
/* After loading: resolves names (a phrase that plays a piece, a behaviour line that calls
 * another behaviour). Call once after the last load; emote_vocab_ensure() calls it itself. */
void emote_vocab_finish(void);
/* Changes every time the vocabulary does (the parser recompiles when it moves). */
int emote_vocab_generation(void);
/* Warnings and errors from loading, one per line ("" when everything was fine). */
const char *emote_vocab_messages(void);
/* The folder base.emote was found in (for messages), or "". */
const char *emote_vocab_base_path(void);

int emote_piece_count(void);
const EmotePiece *emote_piece_get(int i);
int emote_piece_find(const char *name);
int emote_behaviour_count(void);
const EmoteBehaviour *emote_behaviour_get(int i);
int emote_behaviour_find(const char *name);
/* How many phrases came from a source ("base", a mod's name), or from all of them (NULL). */
int emote_phrase_count(const char *source);

#endif
