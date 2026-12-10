/* voice.h - game-style character voices: babble, not words.
 *
 * Like the voices in a lot of games, a line isn't spoken but "sung" one blip per letter: each
 * letter is a short tone with a vowel colour, on a note the voice picks for that letter (so a
 * word sounds the same every time that voice says it), along a sentence melody that drifts down
 * and goes up at a question. Spaces and punctuation are the gaps. Every character gets a voice
 * rolled from their seed: how high, how sing-song, how fast, how buzzy or breathy.
 *
 * Plain C11, no dependencies: voice_render writes samples, and bubbles.c hands them to the page
 * (or raylib, natively) to play.
 */
#ifndef VIEWER_VOICE_H
#define VIEWER_VOICE_H

#include <stdint.h>

typedef struct VoiceParams {
    float pitch;       /* Hz: the voice's middle note */
    float spread;      /* semitones the letters wander above and below it */
    float rate;        /* how fast it talks (1 = normal) */
    float formant;     /* vowel brightness: 1 = adult, more = smaller, cartoonier */
    float buzz;        /* 0 soft and round .. 1 buzzy */
    float breath;      /* 0 .. 1 noise in the voice */
    float vibrato;     /* semitones of wobble */
    float glide;       /* semitones each blip slides (+ up, - down) */
    uint32_t seed;     /* which note each letter gets */
} VoiceParams;

/* A voice for someone: femininity 0 (masculine frame) .. 1 (feminine) sets the range it's
 * rolled in; the seed rolls the rest, so the same character always sounds the same. */
void voice_random(VoiceParams *v, uint32_t seed, float femininity);

/* How long text[0, len) takes to say. charStart (optional, len entries) gets the second each
 * byte is reached (for showing the words as they're said). */
float voice_timing(const VoiceParams *v, const char *text, int len, float *charStart);

/* Renders text[0, len) at `rate` samples per second, mono, -1..1. Returns a malloc'd buffer
 * (free it) and its length in *count; NULL if there's nothing to say. */
float *voice_render(const VoiceParams *v, const char *text, int len, int rate, int *count);

#endif
