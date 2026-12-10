/* bubbles.h - what people say and what the narrator tells, in bubbles over the scene.
 *
 * Plug it into an EmoteStage (emote_stage_set_voice(stage, bubbles_say, &b) and
 * emote_stage_set_narrator(stage, bubbles_tell, &b)) and each quoted line shows in a light bubble
 * over the speaker's head as it's said, a few words at a time, and each description in a dark
 * bubble over the one person acting it out (or at the top of the scene when it's about several
 * people, or nobody). Long lines wrap and scroll, four lines at a time. Bubbles stay up a moment
 * after, and whoever spoke before makes way for the next.
 *
 * With a sound callback (bubbles_set_sound) the words are voiced too: each person babbles in a
 * voice of their own (voice.h) and the narrator in a low, even one, and the words show at the
 * pace they're said. Without one, nobody really speaks: the words come at the pace
 * emote_speech_estimate gives them.
 *
 * Indices are EmoteCast actors.
 */
#ifndef VIEWER_BUBBLES_H
#define VIEWER_BUBBLES_H

#include <stdbool.h>
#include "raylib.h"
#include "voice.h"

#define BUBBLES_MAX   8
#define BUBBLES_TEXT  1200
/* slots: [0, MAX) what each one says, [MAX, 2 MAX) told over each one, then the scene's */
#define BUBBLES_SLOTS (BUBBLES_MAX * 2 + 1)
#define BUBBLES_TOP   (BUBBLES_MAX * 2)

typedef struct Bubble {
    bool on;
    bool dark;                    /* the narrator's */
    char text[BUBBLES_TEXT];
    int len;
    float charT[BUBBLES_TEXT];    /* when each byte is reached */
    float t, dur;                 /* seconds into it; how long the words take */
    float hold;                   /* seconds it stays up once they're said */
} Bubble;

/* Plays samples[0, count) (mono, -1..1, `rate` per second) for a bubble slot at volume 0..1,
 * stopping whatever that slot was playing; samples NULL just stops it (slot -1: every slot). The
 * samples are only lent: copy them. */
typedef void (*BubblesSoundFn)(void *user, int slot, const float *samples, int count, int rate, float volume);

typedef struct Bubbles {
    Bubble b[BUBBLES_SLOTS];
    int serial, order[BUBBLES_SLOTS];   /* the newest is drawn on top */
    float topY;                   /* how far below the top of the scene its own bubble goes (pixels) */
    VoiceParams voice[BUBBLES_MAX], narrator;
    bool hasVoice[BUBBLES_MAX];
    float volume, narratorVolume; /* 0..1 */
    BubblesSoundFn sound;         /* NULL: silent */
    void *soundUser;
} Bubbles;

void bubbles_init(Bubbles *bs);
/* Everyone stops talking and the bubbles go. */
void bubbles_clear(Bubbles *bs);
/* Voices the words through `sound` (NULL: silent, paced by emote_speech_estimate). */
void bubbles_set_sound(Bubbles *bs, BubblesSoundFn sound, void *user);
/* actor's voice, rolled from a seed and how feminine the frame is (0 .. 1): the same person
 * always sounds the same. */
void bubbles_set_voice(Bubbles *bs, int actor, uint32_t seed, float femininity);
/* An EmoteSayFn: actor starts saying text[0, len) (user is the Bubbles). Returns the seconds it takes. */
float bubbles_say(void *user, int actor, const char *text, int len);
/* An EmoteTellFn: the narrator tells text[0, len) over actor (-1: at the top of the scene). */
float bubbles_tell(void *user, int actor, const char *text, int len);
/* Everything being said is said now: the whole text shows, and goes after a short moment. */
void bubbles_hurry(Bubbles *bs);
void bubbles_update(Bubbles *bs, float dt);
/* Are words still coming? */
bool bubbles_busy(const Bubbles *bs);
/* Draws every bubble that's up, oldest first, inside bounds: an actor's pointing at anchors[actor]
 * when visible[actor], the scene's at the top. */
void bubbles_draw(const Bubbles *bs, const Vector2 *anchors, const bool *visible, int count, Rectangle bounds);

#endif
