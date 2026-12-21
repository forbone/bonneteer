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

typedef struct RoomProp { PropKind kind; float x, z, yawDeg; } RoomProp;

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
    for (int k = 0; k < PROP_KIND_COUNT; k++) {
        const PropInfo *in = prop_info((PropKind)k);
        if (!strcmp(in->name, w)) return (PropKind)k;
        for (const char *a = in->aliases; a && *a;) {
            const char *e = strchr(a, ',');
            int n = e ? (int)(e - a) : (int)strlen(a);
            if ((int)strlen(w) == n && !strncmp(a, w, (size_t)n)) return (PropKind)k;
            a = e ? e + 1 : a + n;
        }
    }
    return PROP_KIND_COUNT;
}

/* The furniture of a room line, along the walls (small things, and what's on the table, left out:
 * they're props in the cast either way). Returns how many, 0 if none were recognised (each word it
 * doesn't know is said on stderr). */
static inline int room_line_props(const char *line, RoomProp *out, int max)
{
    static const struct { float x, z, yaw; } SLOT[] = {
        { 2.6f, 0.6f, 0 }, { 5.4f, 0.8f, 0 }, { 0.6f, 2.4f, 90 }, { 5.4f, 2.4f, 15 }, { 1.7f, 4.4f, 0 },
        { 4.3f, 4.5f, 0 }, { 0.6f, 4.3f, 90 }, { 5.5f, 4.4f, 0 }, { 3.0f, 1.9f, 0 },
    };
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", line ? line : "");
    /* "X with a mug and a candle on it" -> "X" */
    for (char *w; (w = strstr(buf, " with ")) != NULL;) {
        char *on = strstr(w, " on it");
        if (!on) break;
        memmove(w, on + 6, strlen(on + 6) + 1);
    }
    for (char *a; (a = strstr(buf, " and ")) != NULL;) {
        a[0] = ',';
        memmove(a + 1, a + 4, strlen(a + 4) + 1);
    }
    int n = 0, slot = 0;
    bool bed = false, table = false, shelf = false;
    for (char *item = strtok(buf, ","); item && n < max; item = strtok(NULL, ",")) {
        while (*item == ' ') item++;
        int count = 1;
        static const char *const NUM[] = { "a ", "an ", "one ", "two ", "three ", "four ", "some ", "the " };
        static const int NUMV[] = { 1, 1, 1, 2, 3, 4, 1, 1 };
        for (int k = 0; k < 8; k++)
            if (!strncmp(item, NUM[k], strlen(NUM[k]))) {
                count = NUMV[k];
                item += strlen(NUM[k]);
                break;
            }
        char *fl = strstr(item, " on the floor");
        if (fl) *fl = 0;
        int len = (int)strlen(item);
        while (len > 0 && item[len - 1] == ' ') item[--len] = 0;
        if (!len || !strcmp(item, "(nothing)")) continue;
        PropKind k = room_line_prop_named(item);
        if (k == PROP_KIND_COUNT && strchr(item, ' ')) k = room_line_prop_named(strrchr(item, ' ') + 1);
        if (k == PROP_KIND_COUNT) {
            fprintf(stderr, "room line: no prop for \"%s\"\n", item);
            continue;
        }
        const PropInfo *in = prop_info(k);
        if (!(in->flags & PROPF_SOLID)) continue;   /* skulls, mugs, rugs, rubble */
        for (int c = 0; c < count && n < max; c++) {
            RoomProp r = { k, 0, 0, 0 };
            if (k == PROP_BED && !bed) r = (RoomProp){ k, 1.0f, 1.0f, 0 }, bed = true;
            else if (k == PROP_TABLE && !table) r = (RoomProp){ k, 4.2f, 1.2f, 0 }, table = true;
            else if (k == PROP_SHELF && !shelf) r = (RoomProp){ k, 0.2f, 3.6f, 90 }, shelf = true;
            else if (slot < (int)(sizeof SLOT / sizeof SLOT[0])) r = (RoomProp){ k, SLOT[slot].x, SLOT[slot].z, SLOT[slot].yaw }, slot++;
            else continue;
            out[n++] = r;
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
