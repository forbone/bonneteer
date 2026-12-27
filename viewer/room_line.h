/* room_line.h - the room of a game's log: "# In the room: two benches, a barrel, a skull on the
 * floor, a table with a mug on it and a treasure chest", as the low-poly dungeon game writes it.
 * Its furniture is set out along the walls of a small room, ROOM_LINE_X by ROOM_LINE_Z metres (x and
 * z from 0, the back wall at z = 0), and its people start in a row in the middle. tests/stage_test.c
 * plays a log in that room; the viewer (--room) shows the same room in its stone one, the two
 * rooms' back left corners together, so what it plays is what stage_test played.
 */
#ifndef BONNETEER_ROOM_LINE_H
#define BONNETEER_ROOM_LINE_H

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "raylib.h"
#include "world/props.h"

#define ROOM_LINE_X 6.0f
#define ROOM_LINE_Z 5.0f

typedef struct RoomProp { PropKind kind; float x, z, yawDeg, y; } RoomProp;   /* y: on top of something */

/* the room when the log names none: a bed against the back wall, a table, a stool, a bench, a
 * crate and a shelf */
static const RoomProp ROOM_LINE_DEFAULT[] = {
    { PROP_BED, 1.0f, 1.0f, 0 },        /* head against the back wall, its length along z */
    { PROP_TABLE, 4.2f, 1.2f, 0 },
    { PROP_STOOL, 3.0f, 1.9f, 0 },
    { PROP_BENCH, 4.2f, 3.9f, 0 },
    { PROP_CRATE, 5.4f, 3.0f, 15 },
    { PROP_SHELF, 0.2f, 3.6f, 90 },
};
#define ROOM_LINE_DEFAULT_COUNT ((int)(sizeof ROOM_LINE_DEFAULT / sizeof ROOM_LINE_DEFAULT[0]))

/* a prop by its name or one of its aliases; PROP_KIND_COUNT for none */
static inline PropKind room_line_prop_named(const char *w)
{
    /* (a name before an alias: "a crate and a box" is a crate and a box, though a crate is
     * called a box too) */
    for (int k = 0; k < PROP_KIND_COUNT; k++)
        if (!strcmp(prop_info((PropKind)k)->name, w)) return (PropKind)k;
    for (int k = 0; k < PROP_KIND_COUNT; k++) {
        const PropInfo *in = prop_info((PropKind)k);
        for (const char *a = in->aliases; a && *a;) {
            const char *e = strchr(a, ',');
            int n = e ? (int)(e - a) : (int)strlen(a);
            if ((int)strlen(w) == n && !strncmp(a, w, (size_t)n)) return (PropKind)k;
            a = e ? e + 1 : a + n;
        }
    }
    return PROP_KIND_COUNT;
}

/* a free spot on the floor for a small thing (a skull, a candle, a mug nobody set on a table):
 * near the walls, clear of what's already there; false when none is left */
static inline bool room_line_floor_spot(const RoomProp *out, int n, float rad, float *x, float *z)
{
    static const struct { float x, z; } SPOT[] = {
        { 0.35f, 0.35f }, { 5.65f, 0.35f }, { 0.35f, 4.65f }, { 5.65f, 4.65f }, { 1.6f, 0.3f }, { 3.9f, 0.3f },
        { 0.3f, 1.4f }, { 5.7f, 1.6f }, { 0.3f, 3.4f }, { 5.7f, 3.4f }, { 3.0f, 4.7f }, { 2.4f, 1.6f },
    };
    for (int k = 0; k < (int)(sizeof SPOT / sizeof SPOT[0]); k++) {
        bool free = true;
        for (int i = 0; i < n && free; i++) {
            if (out[i].y > 0.0f) continue;   /* on top of something */
            const PropInfo *in = prop_info(out[i].kind);
            float r = sqrtf(in->half.x * in->half.x + in->half.z * in->half.z);
            float dx = SPOT[k].x - out[i].x, dz = SPOT[k].z - out[i].z;
            if (dx * dx + dz * dz < (r + rad + 0.08f) * (r + rad + 0.08f)) free = false;
        }
        if (free) {
            *x = SPOT[k].x, *z = SPOT[k].z;
            return true;
        }
    }
    return false;
}

/* how many, and which prop, an item of a room line is ("two mugs", "a skull on the floor",
 * "some rubble"); PROP_KIND_COUNT when it's no prop (said on stderr, unless it's "(nothing)") */
static inline PropKind room_line_item(char *item, int *count)
{
    while (*item == ' ') item++;
    *count = 1;
    static const char *const NUM[] = { "a ", "an ", "one ", "two ", "three ", "four ", "five ", "six ", "some ", "the " };
    static const int NUMV[] = { 1, 1, 1, 2, 3, 4, 5, 6, 1, 1 };
    for (int k = 0; k < (int)(sizeof NUMV / sizeof NUMV[0]); k++)
        if (!strncmp(item, NUM[k], strlen(NUM[k]))) {
            *count = NUMV[k];
            item += strlen(NUM[k]);
            break;
        }
    char *fl = strstr(item, " on the floor");
    if (fl) *fl = 0;
    int len = (int)strlen(item);
    while (len > 0 && item[len - 1] == ' ') item[--len] = 0;
    if (!len || !strcmp(item, "(nothing)")) return PROP_KIND_COUNT;
    PropKind k = room_line_prop_named(item);
    if (k == PROP_KIND_COUNT && strchr(item, ' ')) k = room_line_prop_named(strrchr(item, ' ') + 1);
    if (k == PROP_KIND_COUNT) fprintf(stderr, "room line: no prop for \"%s\"\n", item);
    return k;
}

/* The furniture of a room line, along the walls (two stools at the table), and the small things
 * the game sets out with it:
 * "a table with a mug and a bottle on it" puts the mug and the bottle on top of the table (spread
 * along it, as the game's furnisher does), "a skull on the floor", "some rubble" or a mug of its
 * own go on the floor by a wall. Returns how many, 0 if none were recognised (each word it doesn't
 * know is said on stderr). */
static inline int room_line_props(const char *line, RoomProp *out, int max)
{
    static const struct { float x, z, yaw; } SLOT[] = {
        { 2.6f, 0.6f, 0 }, { 5.4f, 0.8f, 0 }, { 0.6f, 2.4f, 90 }, { 5.4f, 2.4f, 15 }, { 1.7f, 4.4f, 0 },
        { 4.3f, 4.5f, 0 }, { 0.6f, 4.3f, 90 }, { 5.4f, 4.4f, 0 }, { 3.0f, 1.9f, 0 },
    };
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", line ? line : "");
    /* "X with a mug and a candle on it" -> "X\x01<k>", what's on it kept in on[k] */
    enum { ON_MAX = 4 };
    char on[ON_MAX][256];
    int non = 0;
    for (char *w = buf; (w = strstr(w, " with ")) != NULL;) {
        char *e = strstr(w, " on it"), *e2 = strstr(w, " on them");
        int skip = 6;
        if (e2 && (!e || e2 < e)) e = e2, skip = 8;
        if (!e || non >= ON_MAX) break;
        snprintf(on[non], sizeof on[0], "%.*s", (int)(e - (w + 6)), w + 6);
        w[0] = '\x01';
        w[1] = (char)('0' + non++);
        memmove(w + 2, e + skip, strlen(e + skip) + 1);
        w += 2;
    }
    for (int k = -1; k < non; k++) {   /* "a, b and c" -> "a, b, c" (the line, then what's on each) */
        char *s = k < 0 ? buf : on[k];
        for (char *a; (a = strstr(s, " and ")) != NULL;) {
            a[0] = ',';
            memmove(a + 1, a + 4, strlen(a + 4) + 1);
        }
    }
    int n = 0, slot = 0, atTable = 0;
    bool bed = false, table = false, shelf = false;
    /* stools go at the table if there is one, one on each side (people "at the table" sit there,
     * and the mug on it is in reach); the rest along the walls */
    bool hasTable = strstr(buf, "table") != NULL;
    /* the small things, set out once the furniture is all there (they go round it) */
    struct { PropKind kind; int count, base, bases; } small[24];
    int nsmall = 0;
    int onBase[ON_MAX], onBases[ON_MAX];
    for (int g = 0; g < ON_MAX; g++) onBase[g] = -1, onBases[g] = 0;
    for (char *item = strtok(buf, ","); item && n < max; item = strtok(NULL, ",")) {
        int group = -1;
        char *mark = strchr(item, '\x01');
        if (mark) {
            group = mark[1] - '0';
            *mark = 0;
        }
        int count;
        PropKind k = room_line_item(item, &count);
        if (k == PROP_KIND_COUNT) continue;
        const PropInfo *in = prop_info(k);
        if (!(in->flags & PROPF_SOLID)) {   /* skulls, mugs, rugs, rubble */
            if (nsmall < 24) small[nsmall].kind = k, small[nsmall].count = count, small[nsmall].base = -1, small[nsmall++].bases = 0;
            continue;
        }
        int first = n;
        for (int c = 0; c < count && n < max; c++) {
            RoomProp r = { k, 0, 0, 0, 0 };
            if (k == PROP_BED && !bed) r = (RoomProp){ k, 1.0f, 1.0f, 0, 0 }, bed = true;
            else if (k == PROP_TABLE && !table) r = (RoomProp){ k, 4.2f, 1.2f, 0, 0 }, table = true;
            else if (k == PROP_SHELF && !shelf) r = (RoomProp){ k, 0.2f, 3.6f, 90, 0 }, shelf = true;
            else if (k == PROP_STOOL && hasTable && atTable < 2) r = (RoomProp){ k, 4.2f, atTable ? 0.42f : 1.98f, 0, 0 }, atTable++;
            else if (slot < (int)(sizeof SLOT / sizeof SLOT[0])) r = (RoomProp){ k, SLOT[slot].x, SLOT[slot].z, SLOT[slot].yaw, 0 }, slot++;
            else continue;
            out[n++] = r;
        }
        if (group >= 0 && n > first && (in->flags & PROPF_SURFACE)) onBase[group] = first, onBases[group] = n - first;
    }
    for (int g = 0; g < non; g++) {   /* what's on a table: on the tables just set out, spread over them */
        if (onBase[g] < 0) continue;
        for (char *it = strtok(on[g], ","); it; it = strtok(NULL, ",")) {
            int c2;
            PropKind k2 = room_line_item(it, &c2);
            if (k2 != PROP_KIND_COUNT && nsmall < 24)
                small[nsmall].kind = k2, small[nsmall].count = c2, small[nsmall].base = onBase[g], small[nsmall++].bases = onBases[g];
        }
    }
    /* on top of a table (or whatever they're on): in a row along it, as the game's sk_fz_on_top
     * spreads them (here without its random jitter) */
    int base = -1, total = 0, at = 0;
    for (int i = 0; i < nsmall; i++) {
        if (small[i].base < 0) continue;
        if (small[i].base != base) {
            base = small[i].base, total = 0, at = 0;
            for (int j = i; j < nsmall && small[j].base == base; j++) total += small[j].count;
        }
        for (int c = 0; c < small[i].count && n < max; c++, at++) {
            int b = base + at % small[i].bases;   /* "two tables with ... on them": in turn */
            int onB = (total + small[i].bases - 1 - at % small[i].bases) / small[i].bases, idx = at / small[i].bases;
            const PropInfo *bi = prop_info(out[b].kind);
            float hx = fmaxf(bi->half.x - 0.14f, 0.0f), hz = fmaxf(bi->half.z - 0.12f, 0.0f);
            float lx = onB == 1 ? 0.0f : -hx + 2.0f * hx * ((float)idx + 0.5f) / (float)onB;
            float lz = (idx % 2 ? 0.35f : -0.25f) * hz;
            float yr = out[b].yawDeg * DEG2RAD, cs = cosf(yr), sn = sinf(yr);
            out[n++] = (RoomProp){ small[i].kind, out[b].x + lx * cs + lz * sn, out[b].z - lx * sn + lz * cs,
                                   small[i].kind == PROP_BOTTLE || small[i].kind == PROP_CANDLE ? 0.0f : 30.0f * (float)idx,
                                   out[b].y + bi->top };
        }
    }
    /* the rest on the floor, by the walls (a rug in the middle) */
    for (int i = 0; i < nsmall; i++) {
        if (small[i].base >= 0) continue;
        const PropInfo *in = prop_info(small[i].kind);
        for (int c = 0; c < small[i].count && n < max; c++) {
            float x, z;
            if (small[i].kind == PROP_RUG) x = 3.0f, z = 2.7f;
            else if (!room_line_floor_spot(out, n, fmaxf(in->half.x, in->half.z), &x, &z)) break;
            out[n++] = (RoomProp){ small[i].kind, x, z, small[i].kind == PROP_RUG ? 0.0f : 40.0f * (float)c, 0 };
        }
    }
    return n;
}

/* where the i-th of the cast starts (in the order they're set up), facing the middle of the room */
static inline void room_line_start(int i, Vector3 *pos, float *yaw)
{
    *pos = (Vector3){ 2.2f + 0.9f * (float)i, 0, 3.2f + (float)(i % 2) * 0.4f };
    *yaw = atan2f(3.0f - pos->x, 2.0f - pos->z);
}

#endif
