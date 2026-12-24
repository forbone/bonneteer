/* emote_stage_path.c - the way round the furniture.
 *
 * A walk that's clear is a straight line, as it always was. When something solid is in the way
 * (a table between two people, the bench by the wall), the way round it is searched for on a grid
 * laid over that part of the room, and pulled tight into a few corners to walk to in turn. People
 * are gone round where there's room, but don't block: they move. */
#include "emote/emote_stage_rig.h"

#include <math.h>
#include <string.h>
#include "raymath.h"

#define CELLS 64            /* the grid is at most this many cells a side */
#define TIGHT 0.19f         /* no nearer the furniture than this: half a body */
#define EASY 0.38f          /* ... and rather this far */

static float flat_dist(Vector3 a, Vector3 b) { return sqrtf((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z)); }

float stage_prop_dist(const EmoteStageProp *p, Vector3 w)
{
    float dx = w.x - p->pos.x, dz = w.z - p->pos.z, c = cosf(p->yaw), s = sinf(p->yaw);
    float x = dx * c - dz * s, z = dx * s + dz * c;
    if (p->flags & EMOTE_PROP_ROUND) return fmaxf(sqrtf(x * x + z * z) - p->half.x, 0.0f);
    x = fmaxf(fabsf(x) - p->half.x, 0.0f);
    z = fmaxf(fabsf(z) - p->half.z, 0.0f);
    return sqrtf(x * x + z * z);
}

/* the way they're looking for */
typedef struct Trip {
    const EmoteStage *s;
    int ai, to;             /* who's walking; the actor they're walking to (-1) */
    Vector3 from, goal;
} Trip;

/* What it's like to walk through p: 0 fine, more = rather not, < 0 no way through. */
static float going(const Trip *t, Vector3 p)
{
    const EmoteStage *s = t->s;
    /* they're standing, or have to end up, right against something: only its inside is out */
    float ends = fminf(flat_dist(p, t->from), flat_dist(p, t->goal));
    float tight = ends < 0.3f ? 0.0f : TIGHT, cost = 0.0f;
    if (s->world.blocked && ends > 0.05f && s->world.blocked(s->world.user, p, 0.2f)) return -1.0f;
    for (int i = 0; i < s->propCount; i++) {
        const EmoteStageProp *q = &s->props[i];
        if (!(q->flags & EMOTE_PROP_SOLID) || q->holder >= 0 || q->pos.y > 0.05f) continue;
        float d = stage_prop_dist(q, p);
        if (d <= tight && stage_prop_dist(q, t->from) > 0.0f && stage_prop_dist(q, t->goal) > 0.0f) return -1.0f;
        if (d < EASY) cost += 2.0f * (EASY - d) / EASY;
    }
    for (int i = 0; i < s->actorCount; i++) {
        if (i == t->ai || i == t->to || s->actors[i].hasGoal || s->actors[i].gone) continue;
        if (s->actors[i].post.kind == SP_STRADDLE && s->actors[i].post.onActor == t->ai) continue;   /* up in their arms */
        float d = flat_dist(s->actors[i].ch->position, p);
        if (d < 0.5f) cost += 5.0f * (0.5f - d) / 0.5f;
    }
    return cost;
}

/* is someone standing on the straight line there (not right where they start or end up)? */
static bool someone_between(const Trip *t)
{
    const EmoteStage *s = t->s;
    Vector3 d = { t->goal.x - t->from.x, 0, t->goal.z - t->from.z };
    float l2 = d.x * d.x + d.z * d.z;
    for (int i = 0; i < s->actorCount && l2 > 0.01f; i++) {
        if (i == t->ai || i == t->to || s->actors[i].hasGoal || s->actors[i].gone) continue;
        if (s->actors[i].post.kind == SP_STRADDLE && s->actors[i].post.onActor == t->ai) continue;
        Vector3 p = { s->actors[i].ch->position.x, 0, s->actors[i].ch->position.z };
        float u = ((p.x - t->from.x) * d.x + (p.z - t->from.z) * d.z) / l2;
        if (u <= 0.0f || u >= 1.0f) continue;
        Vector3 at = { t->from.x + d.x * u, 0, t->from.z + d.z * u };
        if (flat_dist(at, p) < 0.33f) return true;
    }
    return false;
}

/* can they walk from a straight to b? */
static bool straight(const Trip *t, Vector3 a, Vector3 b, float most)
{
    float d = flat_dist(a, b);
    int n = (int)(d / 0.06f) + 1;
    for (int i = 0; i <= n; i++) {
        float g = going(t, Vector3Lerp(a, b, (float)i / (float)n));
        if (g < 0.0f || g > most) return false;
    }
    return true;
}

int stage_find_way(const EmoteStage *s, int ai, int to, Vector3 goal, Vector3 *way, int max)
{
    static float cost[CELLS][CELLS], best[CELLS][CELLS];
    static short back[CELLS][CELLS];
    static bool done[CELLS][CELLS];
    static struct { float f; short c; } heap[CELLS * CELLS * 8];
    const Vector3 from = s->actors[ai].ch->position;
    /* (round behind the one they're going to: they're in the way then, like anyone else) */
    if (to >= 0) {
        Vector3 b = s->actors[to].ch->position;
        if (flat_dist(goal, b) > 0.25f && (goal.x - b.x) * (from.x - b.x) + (goal.z - b.z) * (from.z - b.z) < 0.0f) to = -1;
    }
    Trip t = { s, ai, to, { from.x, 0, from.z }, { goal.x, 0, goal.z } };
    if (straight(&t, t.from, t.goal, 1e9f) && !someone_between(&t)) return 0;

    /* the part of the room it could take, and how finely it's looked at */
    const float room = 2.2f;
    float x0 = fminf(t.from.x, t.goal.x) - room, x1 = fmaxf(t.from.x, t.goal.x) + room;
    float z0 = fminf(t.from.z, t.goal.z) - room, z1 = fmaxf(t.from.z, t.goal.z) + room;
    float cell = fmaxf(0.1f, fmaxf(x1 - x0, z1 - z0) / (float)(CELLS - 1));
    int w = (int)((x1 - x0) / cell) + 1, h = (int)((z1 - z0) / cell) + 1;
    if (w > CELLS) w = CELLS;
    if (h > CELLS) h = CELLS;
#define AT(i, j) ((Vector3){ x0 + (float)(i) * cell, 0, z0 + (float)(j) * cell })
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            cost[j][i] = -2.0f;   /* not looked at yet */
            best[j][i] = 1e9f;
            done[j][i] = false;
        }
    int si = (int)((t.from.x - x0) / cell + 0.5f), sj = (int)((t.from.z - z0) / cell + 0.5f);
    int gi = (int)((t.goal.x - x0) / cell + 0.5f), gj = (int)((t.goal.z - z0) / cell + 0.5f);

    /* A* */
    int n = 0;
    best[sj][si] = 0.0f;
    back[sj][si] = -1;
    heap[n].f = 0.0f;
    heap[n++].c = (short)(sj * CELLS + si);
    bool found = false;
    while (n > 0) {
        int c = heap[0].c, ci = c % CELLS, cj = c / CELLS;
        heap[0] = heap[--n];
        for (int k = 0;;) {
            int l = 2 * k + 1, m = k;
            if (l < n && heap[l].f < heap[m].f) m = l;
            if (l + 1 < n && heap[l + 1].f < heap[m].f) m = l + 1;
            if (m == k) break;
            float f = heap[m].f; short cc = heap[m].c;
            heap[m] = heap[k];
            heap[k].f = f; heap[k].c = cc;
            k = m;
        }
        if (done[cj][ci]) continue;
        done[cj][ci] = true;
        if (ci == gi && cj == gj) { found = true; break; }
        for (int dj = -1; dj <= 1; dj++)
            for (int di = -1; di <= 1; di++) {
                int i = ci + di, j = cj + dj;
                if ((!di && !dj) || i < 0 || j < 0 || i >= w || j >= h || done[j][i]) continue;
                if (cost[j][i] < -1.5f) cost[j][i] = going(&t, AT(i, j));
                if (cost[j][i] < 0.0f && !(i == gi && j == gj)) continue;
                float g = best[cj][ci] + (di && dj ? 1.4142f : 1.0f) * (1.0f + fmaxf(cost[j][i], 0.0f));
                if (g >= best[j][i] - 1e-4f || n >= (int)(sizeof heap / sizeof heap[0])) continue;
                best[j][i] = g;
                back[j][i] = (short)c;
                float f = g + sqrtf((float)((i - gi) * (i - gi) + (j - gj) * (j - gj)));
                int k = n++;
                while (k > 0 && heap[(k - 1) / 2].f > f) { heap[k] = heap[(k - 1) / 2]; k = (k - 1) / 2; }
                heap[k].f = f;
                heap[k].c = (short)(j * CELLS + i);
            }
    }
    if (!found) return 0;   /* no way there: straight on, and stop where it stops */

    /* back from the goal, then only the corners */
    static Vector3 all[CELLS * CELLS];
    int m = 0;
    for (int c = gj * CELLS + gi; c >= 0 && m < CELLS * CELLS; c = back[c / CELLS][c % CELLS]) all[m++] = AT(c % CELLS, c / CELLS);
#undef AT
    all[0] = t.goal;
    all[m - 1] = t.from;
    int count = 0, at = m - 1;
    while (at > 0 && count < max) {
        int next = at - 1;
        /* as far along it as can be walked straight without squeezing past anything */
        for (int k = 0; k < at - 1; k++)
            if (straight(&t, all[at], all[k], 1.1f)) { next = k; break; }
        if (next == 0) break;
        way[count++] = all[next];
        at = next;
    }
    return count;
}
