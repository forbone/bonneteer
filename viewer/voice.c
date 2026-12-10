/* voice.c - see voice.h. */
#include "voice.h"

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265f

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static float unit(uint32_t *s)   /* 0..1 */
{
    *s = hash32(*s + 0x9e3779b9u);
    return (float)(*s >> 8) / 16777216.0f;
}

static float lerpf(float a, float b, float t) { return a + (b - a) * t; }

void voice_random(VoiceParams *v, uint32_t seed, float femininity)
{
    uint32_t s = hash32(seed ^ 0x51ced00du);
    if (femininity < 0.0f) femininity = 0.0f;
    if (femininity > 1.0f) femininity = 1.0f;
    memset(v, 0, sizeof *v);
    /* low and gruff .. high and bright, with a lot of room either side */
    float mid = lerpf(150.0f, 300.0f, femininity);
    v->pitch = mid * powf(2.0f, (unit(&s) - 0.5f) * 0.9f);
    v->spread = lerpf(2.0f, 6.0f, unit(&s));
    v->rate = lerpf(0.86f, 1.16f, unit(&s));
    v->formant = lerpf(1.0f, 1.3f, unit(&s)) + femininity * 0.12f;
    v->buzz = lerpf(0.1f, 0.85f, unit(&s));
    v->breath = unit(&s) < 0.35f ? lerpf(0.1f, 0.35f, unit(&s)) : lerpf(0.0f, 0.06f, unit(&s));
    v->vibrato = unit(&s) < 0.3f ? lerpf(0.15f, 0.5f, unit(&s)) : 0.0f;
    v->glide = lerpf(-2.5f, 2.0f, unit(&s));
    v->seed = hash32(s);
}

/* ------------------------------------------------------------------ timing */

static bool is_letter(unsigned char c) { return isalnum(c) || c >= 0xC0; }

/* Seconds the byte at i takes (letters get a blip, the rest are gaps). */
static float slot(const VoiceParams *v, const unsigned char *t, int len, int i)
{
    unsigned char c = t[i];
    float r = v->rate > 0.1f ? v->rate : 1.0f;
    if (c >= 0x80 && c < 0xC0) return 0.0f;                /* the rest of a UTF-8 letter */
    if (is_letter(c)) return 0.055f / r;
    bool afterPunct = i > 0 && strchr(",;:.!?-", t[i - 1]) && t[i - 1];
    bool last = true;
    for (int j = i + 1; j < len && last; j++) last = !is_letter(t[j]);
    if (last) return 0.0f;                                   /* nothing more to say */
    if (c == ',' || c == ';' || c == ':') return (afterPunct ? 0.06f : 0.2f) / r;
    if (c == '.' || c == '!' || c == '?') return (afterPunct ? 0.1f : 0.32f) / r;
    if (c == '-') return (afterPunct ? 0.04f : 0.12f) / r;
    if (c == ' ' || c == '\n' || c == '\t') return (i > 0 && isspace(t[i - 1])) ? 0.0f : 0.03f / r;
    return 0.0f;                                              /* quotes, apostrophes */
}

float voice_timing(const VoiceParams *v, const char *text, int len, float *charStart)
{
    const unsigned char *t = (const unsigned char *)text;
    float time = 0.0f;
    for (int i = 0; i < len; i++) {
        if (charStart) charStart[i] = time;
        time += slot(v, t, len, i);
    }
    return time;
}

/* ------------------------------------------------------------------ the voice */

/* Vowel formants (Hz, an adult's; the voice's `formant` scales them) and their widths. */
static const float FORMANT[5][2] = { { 730, 1090 }, { 530, 1840 }, { 290, 2250 }, { 570, 840 }, { 320, 870 } };

static int vowel_of(const VoiceParams *v, unsigned char c)
{
    switch (tolower(c)) {
    case 'a': return 0;
    case 'e': return 1;
    case 'i': case 'y': return 2;
    case 'o': return 3;
    case 'u': case 'w': return 4;
    default: return (int)(hash32(v->seed * 31u + c) % 5u);
    }
}

typedef struct Res { float a1, a2, g, y1, y2; } Res;

static void res_set(Res *r, float f, float bw, float rate)
{
    if (f > rate * 0.45f) f = rate * 0.45f;
    float rr = expf(-PI_F * bw / rate);
    r->a1 = 2.0f * rr * cosf(2.0f * PI_F * f / rate);
    r->a2 = -rr * rr;
    r->g = 1.0f - rr;
}

static float res_run(Res *r, float x)
{
    float y = r->g * x + r->a1 * r->y1 + r->a2 * r->y2;
    r->y2 = r->y1;
    r->y1 = y;
    return y;
}

typedef struct Blip {
    float start, dur;      /* seconds */
    float note;            /* semitones from the voice's pitch */
    int vowel;
    int onset;             /* 0 vowel, 1 hiss (s, t, k...), 2 stop (b, d, g), 3 soft (m, n, l...) */
    float gain;
} Blip;

static int onset_of(unsigned char c)
{
    c = (unsigned char)tolower(c);
    if (strchr("aeiouy", c)) return 0;
    if (strchr("sztfhcxkpqj", c)) return 1;
    if (strchr("bdg", c)) return 2;
    return 3;
}

static void render_blip(const VoiceParams *v, const Blip *b, float *out, int count, int rate, uint32_t *noise)
{
    int s0 = (int)(b->start * (float)rate), n = (int)(b->dur * (float)rate);
    if (s0 >= count) return;
    if (s0 + n > count) n = count - s0;
    float fs = (float)rate;
    float k = v->formant;
    Res r1, r2, rh;
    memset(&r1, 0, sizeof r1);
    memset(&r2, 0, sizeof r2);
    memset(&rh, 0, sizeof rh);
    res_set(&r1, FORMANT[b->vowel][0] * k, 90.0f * k, fs);
    res_set(&r2, FORMANT[b->vowel][1] * k, 130.0f * k, fs);
    res_set(&rh, 4200.0f, 1800.0f, fs);
    float phase = 0.0f;
    float attack = b->onset == 3 ? 0.016f : 0.005f;
    float voiceAt = b->onset == 1 ? 0.012f : b->onset == 2 ? 0.006f : 0.0f;
    for (int i = 0; i < n; i++) {
        float tl = (float)i / fs, u = (float)i / (float)n;
        float tg = b->start + tl;
        float st = b->note + v->glide * (u - 0.4f) + v->vibrato * sinf(2.0f * PI_F * 5.5f * tg);
        float f0 = v->pitch * powf(2.0f, st / 12.0f);
        phase += f0 / fs;
        phase -= floorf(phase);
        float saw = 2.0f * phase - 1.0f;
        float tri = 1.0f - 4.0f * fabsf(phase - 0.5f);
        float nz = unit(noise) * 2.0f - 1.0f;
        float src = tri * (1.0f - v->buzz) + saw * v->buzz + nz * v->breath * 0.7f;

        float env = 0.0f;
        float tv = tl - voiceAt;
        if (tv > 0.0f) {
            env = tv < attack ? tv / attack : 1.0f;
            float rel = (u - 0.55f) / 0.45f;   /* the tail dies away */
            if (rel > 0.0f) env *= 0.5f + 0.5f * cosf(PI_F * fminf(rel, 1.0f));
            env *= 1.0f - 0.3f * u;
        }
        float y = env * (0.55f * res_run(&r1, src) * 4.0f + 0.35f * res_run(&r2, src) * 4.0f + 0.12f * src);
        if (b->onset == 1 && tl < 0.02f) {   /* a hiss in front: s, t, k */
            float h = res_run(&rh, nz) * 2.5f;
            y += h * (1.0f - tl / 0.02f) * 0.5f;
        }
        out[s0 + i] += y * b->gain;
    }
}

float *voice_render(const VoiceParams *v, const char *text, int len, int rate, int *count)
{
    *count = 0;
    if (!text || len <= 0 || rate <= 0) return NULL;
    const unsigned char *t = (const unsigned char *)text;
    float *starts = malloc(sizeof(float) * (size_t)len);
    if (!starts) return NULL;
    float total = voice_timing(v, text, len, starts);
    if (total <= 0.0f) { free(starts); return NULL; }
    int n = (int)((total + 0.12f) * (float)rate) + 1;
    float *out = calloc((size_t)n, sizeof(float));
    if (!out) { free(starts); return NULL; }

    uint32_t noise = v->seed ^ 0xa511e9b3u;
    float r = v->rate > 0.1f ? v->rate : 1.0f;
    int i = 0;
    while (i < len) {
        /* one sentence at a time, for the melody: a drift down, up at a question, up and louder
         * for an exclamation */
        int s = i, e = i, letters = 0;
        while (e < len && !strchr(".!?", t[e])) letters += is_letter(t[e]) ? 1 : 0, e++;
        char endc = e < len ? (char)t[e] : '.';
        while (e < len && strchr(".!?\"' ", t[e])) { if (t[e] == '?') endc = '?'; e++; }
        int k = 0;
        for (int j = s; j < e; j++) {
            if (!is_letter(t[j])) continue;
            /* a shouted word (ALL CAPS) */
            bool caps = false;
            if (isupper(t[j])) {
                int w0 = j, w1 = j;
                while (w0 > 0 && isalpha(t[w0 - 1])) w0--;
                while (w1 < len && isalpha(t[w1])) w1++;
                caps = w1 - w0 >= 2;
                for (int q = w0; q < w1 && caps; q++) caps = isupper(t[q]) != 0;
            }
            float pos = letters > 1 ? (float)k / (float)(letters - 1) : 0.0f;
            uint32_t h = hash32(v->seed ^ (uint32_t)tolower(t[j]) * 2654435761u);
            Blip b;
            b.start = starts[j];
            b.dur = 0.055f / r * 0.92f;
            b.note = ((float)(h >> 8) / 16777216.0f * 2.0f - 1.0f) * v->spread + 1.2f - 2.4f * pos;
            b.vowel = vowel_of(v, t[j]);
            b.onset = onset_of(t[j]);
            b.gain = 1.0f;
            int fromEnd = letters - 1 - k;
            if (endc == '?' && fromEnd < 4) b.note += (float)(4 - fromEnd) * 1.3f;
            if (endc == '!') { b.note += 1.5f; b.gain = 1.2f; }
            if (caps) { b.note += 2.0f; b.gain *= 1.25f; }
            if (b.onset == 2) b.gain *= 0.9f;
            render_blip(v, &b, out, n, rate, &noise);
            k++;
        }
        i = e > s ? e : s + 1;
    }
    free(starts);

    /* soften the top end, bring every voice to the same loudness, and round off the peaks */
    float lp = 0.0f, a = 1.0f - expf(-2.0f * PI_F * 5000.0f / (float)rate);
    double sum = 0.0;
    int voiced = 0;
    for (int j = 0; j < n; j++) {
        lp += a * (out[j] - lp);
        out[j] = lp;
        if (fabsf(lp) > 1e-4f) { sum += (double)lp * lp; voiced++; }
    }
    if (voiced > 0 && sum > 0.0) {
        float g = 0.2f / sqrtf((float)(sum / voiced));
        for (int j = 0; j < n; j++) out[j] = 0.8f * tanhf(out[j] * g / 0.8f);
    }
    *count = n;
    return out;
}
