/* emote_prompt.h - prompts for the optional LLM side of the emote system.
 *
 * The parser (emote.h) is the main path and costs nothing. These are for two extras:
 *
 *   - translation: when the parser misses something, a model can be asked to write the
 *     commands itself, in the text form emote_parse_commands() reads. The prompt lists the
 *     whole vocabulary and the cast, so any model can do it.
 *   - writing: asks a model to write a roleplay reply the way chat models do (speech in quotes,
 *     *actions* in asterisks), to collect real model output for the parser's test corpus.
 *
 * Plain C, no dependencies beyond emote.h. Sending the prompts is up to you.
 */
#ifndef EMOTE_EMOTE_PROMPT_H
#define EMOTE_EMOTE_PROMPT_H

#include "emote/emote.h"

/* The system prompt for translating text into commands, for this cast. Returns the length. */
int emote_prompt_translate_system(const EmoteCast *cast, char *buf, int size);
/* The user message: who wrote the text (cast->speaker) and the text. */
int emote_prompt_translate_user(const EmoteCast *cast, const char *text, char *buf, int size);

/* Asking for a roleplay reply. speaker: a cast actor, or -1 for a narrator voicing everyone
 * but the player. scene: one line about the place (the props in it), or NULL. situation: what
 * just happened (see emote_prompt_situation), or NULL. */
int emote_prompt_write_system(const EmoteCast *cast, int speaker, const char *scene, char *buf, int size);
int emote_prompt_write_user(const EmoteCast *cast, int speaker, const char *situation, char *buf, int size);

/* A stock of situations to prompt with (cast actors 1 and 2 are the two non-player characters).
 * Returns NULL past the end. */
const char *emote_prompt_situation(int i);
int emote_prompt_situation_count(void);

/* Cleans a model's command reply in place: drops code fences and anything before the first
 * command line. */
void emote_prompt_clean_commands(char *text);

#endif
