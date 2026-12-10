/* emote_corpus.h - the file format for recorded texts and test cases.
 *
 * One block per text:
 *
 *     @case wave-hello
 *     @cast You player they; William he; Mira she aliases=the elf|warden
 *     @speaker Mira
 *     @model deepseek/deepseek-v4-flash
 *     @text
 *     "Hello William!" *waves at William*
 *     @expect
 *     [1] Mira wave t=William once
 *     [1] Mira look t=William hold +
 *     @end
 *
 * @cast lists the actors (';' between them): a name (underscores for spaces), then any of
 * player / he / she / they / aliases=a|b. @speaker is an actor or "narrator". @conv names a
 * conversation: its cases, in file order, are its messages, and each is read with what the ones
 * before it left (EmoteContext). @expect is what
 * emote_format() should print; corpora of recorded LLM output have no @expect, the golden file
 * made from them does. @key is a looser check, scored rather than passed or failed (the key
 * clauses: who does what to whom): "+ Mira kneel t=William" must match a command (the same actor
 * and action, and each word of it there; a person's t= matches any part of them), "- Mira hold"
 * mustn't match any, "- Mira" means nothing by Mira, "- anything" nothing at all. Lines starting
 * with '#' outside @text are comments.
 *
 * Plain C, no dependencies beyond emote.h.
 */
#ifndef EMOTE_CORPUS_H
#define EMOTE_CORPUS_H

#include <stdio.h>
#include "emote/emote.h"

#define EMOTE_DEFAULT_CAST "You player they; William he; Mira she"

typedef struct EmoteCase {
    char id[96];
    char cast[512];
    char speaker[EMOTE_NAME_LEN];
    char model[96];
    char conv[96];       /* @conv: the conversation it's a message of ("" = on its own) */
    char text[4096];
    char expect[4096];
    bool hasExpect;
    char key[2048];      /* @key: "+ <command>" lines that must be there, "- <command>" that mustn't */
    bool hasKey;
} EmoteCase;

/* Reads the next block from *cursor (advancing it). Returns false at the end. */
bool emote_case_next(const char **cursor, EmoteCase *out);
void emote_case_write(FILE *f, const EmoteCase *c);

/* Adds the actors in a @cast line to a cast (props are the caller's: they depend on the scene),
 * and sets the speaker (NULL or "narrator" = -1). */
void emote_cast_from_spec(EmoteCast *cast, const char *spec);
void emote_cast_set_speaker(EmoteCast *cast, const char *speaker);

/* Adds props from text, one per line: "name | alias,alias | flags", where flags are any of seat,
 * surface, lean, hold, carry, lie (EMOTE_PROP_*). '#' starts a comment. Returns how many it added.
 * See examples/props.txt. */
int emote_cast_add_props_text(EmoteCast *cast, const char *text);

/* The @cast line for a cast's actors (the reverse of emote_cast_from_spec). */
void emote_cast_spec(const EmoteCast *cast, char *buf, int size);

/* Appends one recorded text to a log file in this format: kind and the time make its id, the
 * speaker is cast->speaker, expect may be NULL. Returns false if the file can't be opened. */
bool emote_log_append(const char *path, const char *kind, const EmoteCast *cast, const char *model, const char *text,
                      const char *expect);

/* Reads a whole file into a NUL-terminated buffer (free() it). NULL if it can't be read. */
char *emote_read_file(const char *path);

#endif
