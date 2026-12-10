/* bubbles.h - what people say and what the narrator tells, in bubbles over the scene.
 *
 * Plug it into an EmoteStage (emote_stage_set_voice(stage, bubbles_say, &b) and
 * emote_stage_set_narrator(stage, bubbles_tell, &b)) and each quoted line shows in a light bubble
 * over the speaker's head as it's said, a few words at a time, and each description in a dark
 * bubble over the one person acting it out (or at the top of the scene when it's about several
 * people, or nobody). Long lines wrap and scroll, four lines at a time. Bubbles stay up a moment
 * after, and whoever spoke before makes way for the next. Nobody really speaks: the words come at
 * the pace emote_speech_estimate gives them.
 *
 * Indices are EmoteCast actors.
 */
#ifndef VIEWER_BUBBLES_H
#define VIEWER_BUBBLES_H

#include <stdbool.h>
#include "raylib.h"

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

typedef struct Bubbles {
    Bubble b[BUBBLES_SLOTS];
    int serial, order[BUBBLES_SLOTS];   /* the newest is drawn on top */
    float topY;                   /* how far below the top of the scene its own bubble goes (pixels) */
} Bubbles;

void bubbles_init(Bubbles *bs);
/* Everyone stops talking and the bubbles go. */
void bubbles_clear(Bubbles *bs);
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
