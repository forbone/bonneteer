/* bubbles.c - see bubbles.h. */
#include "bubbles.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "raymath.h"
#include "emote/emote.h"

#define FADE_OUT   0.3f
#define POP_IN     0.12f
#define TEXT_SIZE  18
#define MAX_LINES  4
#define SAMPLE_RATE 44100

/* what's said: light, with dark text; what's told: dark, with light text */
static const Color SAY_FILL = { 252, 248, 238, 255 };
static const Color SAY_EDGE = { 58, 48, 68, 255 };
static const Color SAY_TEXT = { 40, 34, 44, 255 };
static const Color TELL_FILL = { 26, 22, 34, 255 };
static const Color TELL_EDGE = { 128, 110, 160, 255 };
static const Color TELL_TEXT = { 228, 220, 242, 255 };

void bubbles_init(Bubbles *bs)
{
    memset(bs, 0, sizeof *bs);
    bs->topY = 14.0f;
    bs->volume = 0.75f;
    bs->narratorVolume = 0.6f;
    /* the narrator: low, even, unhurried, a little breathy */
    VoiceParams *n = &bs->narrator;
    n->pitch = 96.0f;
    n->spread = 1.6f;
    n->rate = 1.12f;
    n->formant = 0.92f;
    n->buzz = 0.25f;
    n->breath = 0.16f;
    n->vibrato = 0.0f;
    n->glide = -1.0f;
    n->seed = 0x7e11e5u;
}

void bubbles_clear(Bubbles *bs)
{
    for (int i = 0; i < BUBBLES_SLOTS; i++) bs->b[i].on = false;
    if (bs->sound) bs->sound(bs->soundUser, -1, NULL, 0, 0, 0.0f);
}

void bubbles_set_sound(Bubbles *bs, BubblesSoundFn sound, void *user)
{
    if (bs->sound && !sound) bs->sound(bs->soundUser, -1, NULL, 0, 0, 0.0f);
    bs->sound = sound;
    bs->soundUser = user;
}

void bubbles_set_voice(Bubbles *bs, int actor, uint32_t seed, float femininity)
{
    if (actor < 0 || actor >= BUBBLES_MAX) return;
    voice_random(&bs->voice[actor], seed, femininity);
    bs->hasVoice[actor] = true;
}

/* What a character outside plain ASCII becomes in a bubble: the font only has ASCII, and models
 * write curly quotes, dashes and ellipses. Accented Latin letters lose the accent; anything else
 * (emoji, other scripts) is left out rather than shown as "?". */
static const char *ascii_of(unsigned cp)
{
    static const char LATIN1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    static char one[2];
    switch (cp) {
    case 0x2018: case 0x2019: case 0x201A: case 0x201B: case 0x2032: case 0x02BC: case 0x00B4: return "'";
    case 0x201C: case 0x201D: case 0x201E: case 0x201F: case 0x2033: case 0x00AB: case 0x00BB: return "\"";
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2212: return "-";
    case 0x2014: case 0x2015: return " - ";
    case 0x2026: return "...";
    case 0x2022: case 0x00B7: return "*";
    case 0x00A0: case 0x2002: case 0x2003: case 0x2004: case 0x2005: case 0x2006: case 0x2007:
    case 0x2008: case 0x2009: case 0x200A: case 0x202F: return " ";
    case 0x00C6: return "AE";
    case 0x00E6: return "ae";
    case 0x00DF: return "ss";
    case 0x0152: return "OE";
    case 0x0153: return "oe";
    default: break;
    }
    if (cp >= 0xC0 && cp <= 0xFF) {
        one[0] = LATIN1[cp - 0xC0];
        one[1] = 0;
        return one;
    }
    return "";
}

/* The code point at text[*i] (UTF-8), moving *i past it; a broken sequence is one byte. */
static unsigned next_cp(const char *text, int len, int *i)
{
    const unsigned char *t = (const unsigned char *)text;
    unsigned c = t[(*i)++];
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (c < 0x80 || more == 0) return c < 0x80 ? c : 0xFFFDu;
    unsigned cp = c & (0x3Fu >> more);
    for (int k = 0; k < more; k++) {
        if (*i >= len || (t[*i] & 0xC0) != 0x80) return 0xFFFDu;
        cp = (cp << 6) | (t[(*i)++] & 0x3Fu);
    }
    return cp;
}

/* The words as they go in a bubble: one line of plain ASCII (ascii_of), new lines and runs of
 * spaces as one space, cut at a word if it's too long. */
static int clean_copy(char *dst, int size, const char *text, int len)
{
    int n = 0;
    for (int i = 0; i < len && n < size - 1;) {
        unsigned cp = next_cp(text, len, &i);
        char ch[2] = { (char)cp, 0 };
        const char *s = cp < 0x80 ? ch : ascii_of(cp);
        for (; *s && n < size - 1; s++) {
            char c = *s;
            if (c == '\n' || c == '\r' || c == '\t') c = ' ';
            if (c == ' ' && (n == 0 || dst[n - 1] == ' ')) continue;
            if (c < ' ' || c == 127) continue;
            dst[n++] = c;
        }
    }
    if (n >= size - 1) {   /* too long: back to the last space, and an ellipsis */
        int cut = n;
        while (cut > size / 2 && dst[cut - 1] != ' ') cut--;
        n = cut > size / 2 ? cut - 1 : size - 5;
        memcpy(dst + n, "...", 3);
        n += 3;
    }
    while (n > 0 && dst[n - 1] == ' ') n--;
    dst[n] = 0;
    return n;
}

/* When each letter is reached: evenly through the time the words take, with a pause after a
 * sentence and a shorter one after a comma. */
static float pace(Bubble *b)
{
    float dur = emote_speech_estimate(b->text, b->len);
    if (dur < 0.4f) dur = 0.4f;
    float total = 0.0f;
    for (int i = 0; i < b->len; i++) {
        char c = b->text[i];
        total += 1.0f + (c == '.' || c == '!' || c == '?' ? 6.0f : c == ',' || c == ';' || c == ':' ? 3.0f : 0.0f);
    }
    float at = 0.0f;
    for (int i = 0; i < b->len; i++) {
        b->charT[i] = dur * at / total;
        char c = b->text[i];
        at += 1.0f + (c == '.' || c == '!' || c == '?' ? 6.0f : c == ',' || c == ';' || c == ':' ? 3.0f : 0.0f);
    }
    return dur;
}

/* Voices a bubble: the words at the pace the voice says them, and the sound to the page. */
static float voiced(Bubbles *bs, int slot, const VoiceParams *v, float volume)
{
    Bubble *b = &bs->b[slot];
    float dur = voice_timing(v, b->text, b->len, b->charT);
    int n = 0;
    float *samples = voice_render(v, b->text, b->len, SAMPLE_RATE, &n);
    if (samples) bs->sound(bs->soundUser, slot, samples, n, SAMPLE_RATE, volume);
    free(samples);
    return dur > 0.3f ? dur : 0.3f;
}

static float start(Bubbles *bs, int slot, bool dark, const char *text, int len)
{
    Bubble *b = &bs->b[slot];
    b->len = clean_copy(b->text, BUBBLES_TEXT, text, len);
    if (b->len == 0) {
        b->on = false;
        return 0.0f;
    }
    b->dark = dark;
    if (bs->sound) {
        int actor = slot < BUBBLES_MAX ? slot : -1;
        if (actor >= 0 && !bs->hasVoice[actor]) bubbles_set_voice(bs, actor, 0x5eedu + (uint32_t)actor * 7919u, 0.5f);
        b->dur = dark ? voiced(bs, slot, &bs->narrator, bs->narratorVolume) : voiced(bs, slot, &bs->voice[actor], bs->volume);
    } else {
        b->dur = pace(b);
    }
    b->t = 0.0f;
    b->hold = dark ? fminf(0.8f + 0.008f * (float)b->len, 2.0f) : fminf(1.2f + 0.015f * (float)b->len, 3.5f);
    b->on = true;
    bs->order[slot] = ++bs->serial;

    /* whoever spoke before makes way */
    for (int i = 0; i < BUBBLES_SLOTS; i++) {
        Bubble *o = &bs->b[i];
        if (i == slot || !o->on) continue;
        if (o->t >= o->dur) o->hold = fminf(o->hold, o->t - o->dur + 0.35f);
    }
    return b->dur;
}

float bubbles_say(void *user, int actor, const char *text, int len)
{
    Bubbles *bs = user;
    if (!bs || actor < 0 || actor >= BUBBLES_MAX || !text || len <= 0) return 0.0f;
    return start(bs, actor, false, text, len);
}

float bubbles_tell(void *user, int actor, const char *text, int len)
{
    Bubbles *bs = user;
    if (!bs || !text || len <= 0) return 0.0f;
    int slot = actor >= 0 && actor < BUBBLES_MAX ? BUBBLES_MAX + actor : BUBBLES_TOP;
    /* one thing told at a time: the one before goes */
    for (int i = BUBBLES_MAX; i < BUBBLES_SLOTS; i++)
        if (i != slot && bs->b[i].on && bs->b[i].t >= bs->b[i].dur)
            bs->b[i].hold = fminf(bs->b[i].hold, bs->b[i].t - bs->b[i].dur);
    return start(bs, slot, true, text, len);
}

void bubbles_hurry(Bubbles *bs)
{
    for (int i = 0; i < BUBBLES_SLOTS; i++) {
        Bubble *b = &bs->b[i];
        if (!b->on || b->t >= b->dur) continue;
        b->dur = b->t;
        b->hold = fminf(b->hold, 1.0f);
        if (bs->sound) bs->sound(bs->soundUser, i, NULL, 0, 0, 0.0f);
    }
}

void bubbles_update(Bubbles *bs, float dt)
{
    if (dt > 0.5f) dt = 0.5f;   /* in step with the stage (the viewer drops a longer frame the same way) */
    for (int i = 0; i < BUBBLES_SLOTS; i++) {
        Bubble *b = &bs->b[i];
        if (!b->on) continue;
        b->t += dt;
        if (b->t > b->dur + b->hold + FADE_OUT) b->on = false;
    }
}

bool bubbles_busy(const Bubbles *bs)
{
    for (int i = 0; i < BUBBLES_SLOTS; i++)
        if (bs->b[i].on && bs->b[i].t < bs->b[i].dur + 0.4f) return true;
    return false;
}

/* ------------------------------------------------------------------ drawing */

static int width_of(const char *s, int a, int b)
{
    char buf[BUBBLES_TEXT];
    int n = b - a;
    if (n <= 0) return 0;
    memcpy(buf, s + a, (size_t)n);
    buf[n] = 0;
    return MeasureText(buf, TEXT_SIZE);
}

/* Word-wraps the whole text (so lines don't jump about as the words come in). */
static int wrap(const char *s, int len, int maxW, int *ls, int *le, int cap)
{
    int n = 0, i = 0;
    while (i < len && n < cap) {
        int from = i, end = -1, j = i;
        for (;;) {
            int w = j;
            while (w < len && s[w] != ' ') w++;   /* the next word ends at w */
            if (end >= 0 && width_of(s, from, w) > maxW) break;   /* (a first word always fits) */
            end = w;
            if (w >= len) break;
            j = w + 1;
        }
        ls[n] = from;
        le[n] = end;
        n++;
        i = end;
        while (i < len && s[i] == ' ') i++;
    }
    return n;
}

/* One bubble. top: the scene's, at the top of bounds with no tail; else its tail points at anchor. */
static void draw_one(const Bubble *b, Vector2 anchor, bool top, float topY, Rectangle bounds)
{
    if (!b->on || b->len == 0) return;
    float a = 1.0f, pop = 1.0f;
    if (b->t < POP_IN) {
        a = b->t / POP_IN;
        pop = 0.85f + 0.15f * a;
    }
    float left = b->dur + b->hold + FADE_OUT - b->t;
    if (left < FADE_OUT) a = fmaxf(0.0f, left / FADE_OUT);
    if (a <= 0.0f) return;

    /* how much is said so far (whole UTF-8 letters) */
    int shown = b->len;
    if (b->t < b->dur) {
        shown = 0;
        while (shown < b->len && b->charT[shown] <= b->t) shown++;
        while (shown < b->len && ((unsigned char)b->text[shown] & 0xC0) == 0x80) shown++;
    }

    /* as wide as there's room for, up to a comfortable line */
    float boxW = top ? fminf(bounds.width - 48.0f, 560.0f) : fminf(b->dark ? 340.0f : 300.0f, bounds.width - 24.0f);
    int ls[96], le[96];
    int lines = wrap(b->text, b->len, (int)(boxW - 28.0f), ls, le, 96);
    if (lines == 0) return;
    int widest = 0;
    for (int i = 0; i < lines; i++) {
        int w = width_of(b->text, ls[i], le[i]);
        if (w > widest) widest = w;
    }
    int cur = 0;   /* the line being said */
    while (cur < lines - 1 && ls[cur + 1] <= shown && shown > 0) cur++;
    int first = cur - (MAX_LINES - 1);
    if (first < 0) first = 0;
    int showLines = lines < MAX_LINES ? lines : MAX_LINES;
    if (first + showLines > lines) first = lines - showLines;

    float lh = (float)TEXT_SIZE + 5.0f;
    float w = ((float)widest + 28.0f) * pop, h = (lh * (float)showLines + 12.0f) * pop;
    float tail = 14.0f * pop;
    Rectangle r;
    if (top) r = (Rectangle){ bounds.x + (bounds.width - w) * 0.5f, bounds.y + topY + (1.0f - pop) * 20.0f, w, h };
    else r = (Rectangle){ anchor.x - w * 0.5f, anchor.y - tail - h, w, h };
    if (r.x < bounds.x + 6.0f) r.x = bounds.x + 6.0f;
    if (r.x + r.width > bounds.x + bounds.width - 6.0f) r.x = bounds.x + bounds.width - 6.0f - r.width;
    if (r.y < bounds.y + 8.0f) r.y = bounds.y + 8.0f;

    Color fill = Fade(b->dark ? TELL_FILL : SAY_FILL, (b->dark ? 0.92f : 0.96f) * a);
    Color edge = Fade(b->dark ? TELL_EDGE : SAY_EDGE, 0.9f * a);
    float round = top ? 0.22f : 0.35f;
    Vector2 t0 = { 0 }, t1 = { 0 }, tip = { 0 };
    bool hasTail = !top && anchor.y > r.y + r.height + 4.0f;   /* pushed down over the head: no tail */
    if (hasTail) {
        float tx = Clamp(anchor.x, r.x + 16.0f, r.x + r.width - 16.0f);
        t0 = (Vector2){ tx - 8.0f * pop, r.y + r.height - 1.0f };
        t1 = (Vector2){ tx + 8.0f * pop, r.y + r.height - 1.0f };
        tip = (Vector2){ anchor.x, fmaxf(anchor.y - 2.0f, r.y + r.height + 4.0f) };
        DrawTriangle(t0, tip, t1, edge);
    }
    DrawRectangleRounded((Rectangle){ r.x - 2.0f, r.y - 2.0f, r.width + 4.0f, r.height + 4.0f }, round, 8, edge);
    DrawRectangleRounded(r, round, 8, fill);
    if (hasTail)
        DrawTriangle((Vector2){ t0.x + 2.5f, t0.y - 1.0f }, (Vector2){ tip.x, tip.y - 3.5f }, (Vector2){ t1.x - 2.5f, t1.y - 1.0f }, fill);

    if (pop >= 0.999f) {
        Color tc = Fade(b->dark ? TELL_TEXT : SAY_TEXT, a);
        char buf[BUBBLES_TEXT];
        for (int i = 0; i < showLines; i++) {
            int li = first + i, e = le[li];
            if (e > shown) e = shown;
            int n = e - ls[li];
            if (n <= 0) continue;
            memcpy(buf, b->text + ls[li], (size_t)n);
            buf[n] = 0;
            DrawText(buf, (int)(r.x + 14.0f), (int)(r.y + 8.0f + lh * (float)i), TEXT_SIZE, tc);
        }
        if (first > 0)   /* there's more above: a little arrow */
            DrawTriangle((Vector2){ r.x + r.width - 14.0f, r.y + 7.0f }, (Vector2){ r.x + r.width - 18.0f, r.y + 12.0f },
                         (Vector2){ r.x + r.width - 10.0f, r.y + 12.0f }, Fade(edge, 0.6f * a));
    }
}

void bubbles_draw(const Bubbles *bs, const Vector2 *anchors, const bool *visible, int count, Rectangle bounds)
{
    int idx[BUBBLES_SLOTS], n = 0;
    for (int i = 0; i < BUBBLES_SLOTS; i++) {
        if (!bs->b[i].on) continue;
        int who = i < BUBBLES_MAX ? i : i < BUBBLES_TOP ? i - BUBBLES_MAX : -1;
        if (who >= 0 && (who >= count || !visible[who])) continue;
        idx[n++] = i;
    }
    for (int i = 1; i < n; i++) {   /* oldest first, so the newest is on top */
        int v = idx[i], j = i;
        while (j > 0 && bs->order[idx[j - 1]] > bs->order[v]) { idx[j] = idx[j - 1]; j--; }
        idx[j] = v;
    }
    for (int i = 0; i < n; i++) {
        int k = idx[i];
        if (k == BUBBLES_TOP) draw_one(&bs->b[k], (Vector2){ 0 }, true, bs->topY, bounds);
        else draw_one(&bs->b[k], anchors[k < BUBBLES_MAX ? k : k - BUBBLES_MAX], false, 0.0f, bounds);
    }
}
