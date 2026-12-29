/* stage_test.c - plays a chat log on the emote stage, headless, and says where everyone ends up.
 *
 *   stage_test LOG... [--check] [--score] [--floor PCT] [--minimum FILE]
 *
 * The log is a recorded conversation (a "# People:" header, then NARRATOR: / YOU: messages,
 * as emote_test --logs reads them). The player is "You", unless a "# The player: Ada (he/him)"
 * line (before the people) names them as a chat plug-in does: then they write as "ADA:" (or
 * "YOU:"), in the first person, and narration calls them Ada. Each message is parsed with what the ones before it left
 * and played on the stage in a small furnished room (a bed against the back wall, a table, a
 * stool, a bench, a crate, a shelf; or, if the log has an "# In the room: two benches, a barrel
 * and a table with a mug on it..." line as the game writes it, that furniture, set along the walls,
 * two stools at the table, the small things on the table or the floor: viewer/room_line.h); once
 * everyone has settled, each actor's posture, what
 * they're on and where they stand is printed, and so is anything plainly wrong:
 *
 *   INSIDE   standing, kneeling or sitting on the floor inside a piece of furniture
 *   ON TOP   two people's hips in the same spot (and not one on the other's lap, or the two in a position)
 *   AWAY     a two-person position going on between two people far apart
 *   THROUGH  a hip, chest, head, knee or foot sunk into a piece of furniture (a bed, a crate...;
 *            under a table, its legs at the corners, is fine)
 *   MERGED   two bodies in each other (a hip or chest within a hand's width of the other's), not in a position
 *   WALL     some of the body more than 10 cm into a wall
 *   INTO     at any moment while the message played, two bodies (or an arm and its own body) more
 *            than 5 cm into each other (each body as capsules: emote_stage_body_overlap)
 *   JERKS    someone's head snapping back and forth, frame to frame (a pose that flickers)
 *   JUMPS    someone's head (or a hand) somewhere else from one frame to the next: a pose cut to
 *            another one (more than 9 cm in 1/30 s for the head, 25 cm for a hand)
 *
 * (INTO, JERKS and JUMPS are counted apart from the rest: what the animation looks like on the way,
 * not where everyone ends up. BONNETEER_FPS=60 plays at the viewer's frame rate instead of 30;
 * BONNETEER_TEXT=1 plays each message the way the viewer and the plug-in do, each part when its
 * words come up, a character's descriptions told, instead of everything as soon as it can.)
 *
 * (Furniture someone shoved aside or dragged is printed too: "the table moved: (x, z) -> (x, z)".)
 *
 * With --check it prints only the problems and exits with 1 if there were any.
 *
 * Expectations. After a message, lines starting with "?" say what should be true once it has
 * played (names as in the cast; "You" is the player):
 *
 *   ? Hale sitting (table)         posture, as the report prints it: "sitting (table)",
 *   ? Rook not sitting on the floor      "leaning back (crate)", "kneeling", "astride someone"...
 *                                  (the start of it is enough: "sitting" is any seat)
 *   ? Ilse near You [0.6]          hips within 0.6 m (default 0.9) of each other, seen from above
 *   ? Brisa not near You 2         ...or not
 *   ? Brisa near shelf 1.2         ...or a thing: hips within 1.2 m of the middle of it
 *   ? You upright                  head over hips (within 40 degrees): not bent over or toppled
 *   ? Nyra mouth near Mira groin [0.3]   a part of one within that far of a part of another, in
 *                                  3-D (head, hips, chest, hand, foot: the nearer hand or foot;
 *                                  mouth, groin: the points on the body a contact is aimed at)
 *   ? Mira foot not near chest [0.3]   ...or of a thing: the box it fills (a boot left on its lid)
 *   ? + Mira sit t=crate           a command of this message has all these words (whole words;
 *                                  "t=You" also matches "t=You.shoulder")
 *   ? - Hale place t=You           no command of this message has them all
 *
 * Every expectation is checked and printed (ok / FAIL). With several logs, or with --score, the
 * totals are printed at the end: expectations that hold, and messages whose expectations all
 * hold. --score prints only the expectations (not the full report) and exits 0; with --floor PCT
 * it exits 1 if fewer than PCT% of the expectations hold (the scenes' floor, so the score can rise
 * but not silently fall). --minimum FILE does that log by log: each line of the file is a log's name,
 * a tab and how many of its expectations must hold (tools/st_chat.py run keeps one for your own
 * chats), and it exits 1 if any log holds fewer, or can't be scored.
 *
 * "# In the room: the demo room" plays it in the viewer's room instead (viewer/demo_room.h: its
 * walls, its furniture with the mug and the bottle on the table, everyone where the web demo starts
 * them), to check the demo's examples. "# Scene: bedroom" or "# Scene: outside" plays it in one of
 * the viewer's other places (as the SillyTavern plug-in can), "# Scene: room" in the same room.
 *
 * "# Look of Mira: seed=7;race=elf;..." (a description, as the character generator writes it)
 * builds that person as the viewer would, instead of one of the viewer's three saved people, so
 * their size and build are the ones that played (a chat imported by tools/st_chat.py has them).
 *
 * Two more kinds of expectation, about things:
 *
 *   ? Mira holding mug             what someone holds ("not holding mug": they've put it down)
 *   ? Mira facing door             turned to face it, within 30 degrees (the door, the window, a thing,
 *                                  or someone), or within so many: "? Mira facing Brann 75"
 *   ? Mira near window 1.0         hips that far from the window (or the door), where there is one
 *   ? box on table                 a thing resting on another, not held ("not on")
 *
 * And one about the header: "? cast You, Brann, Wren" (everyone on the stage, and no one else).
 *
 * Opens a hidden window (characters build their meshes).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"
#include "raymath.h"
#include "character/character.h"
#include "emote/emote.h"
#include "emote/emote_corpus.h"
#include "emote/emote_stage.h"
#include "emote/emote_stage_rig.h"
#include "world/props.h"
#include "../viewer/demo_room.h"
#include "../viewer/room_line.h"
#ifdef STAGE_TEST_CHARGEN
#include "character/chargen.h"
#endif

extern bool emote_debug_chunks;

#define ROOM_X ROOM_LINE_X   /* the room: viewer/room_line.h */
#define ROOM_Z ROOM_LINE_Z
#define MAX_MSGS 512
#define MAX_EXPECT 24

typedef struct { const char *speaker; char *text; const char *expect[MAX_EXPECT]; int nexpect; } Msg;

static bool room_wall(void *user, Vector3 p, float maxDist, Vector3 *pt, Vector3 *n, bool *door)
{
    (void)user;
    float d[4] = { p.x, ROOM_X - p.x, p.z, ROOM_Z - p.z };
    int best = 0;
    for (int i = 1; i < 4; i++)
        if (d[i] < d[best]) best = i;
    if (d[best] > maxDist) return false;
    static const Vector3 nn[4] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    *n = nn[best];
    *pt = p;
    if (best == 0) pt->x = 0;
    if (best == 1) pt->x = ROOM_X;
    if (best == 2) pt->z = 0;
    if (best == 3) pt->z = ROOM_Z;
    if (door) *door = best == 3 && fabsf(p.x - 3.0f) < 0.5f;
    return true;
}

static bool room_blocked(void *user, Vector3 p, float r)
{
    (void)user;
    return p.x - r < 0 || p.z - r < 0 || p.x + r > ROOM_X || p.z + r > ROOM_Z;
}

static bool room_door(void *user, Vector3 from, Vector3 *pt, Vector3 *n)
{
    (void)user;
    *pt = (Vector3){ 3.0f, from.y, ROOM_Z };
    *n = (Vector3){ 0, 0, -1 };
    return true;
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (!b) { fclose(f); return NULL; }
    size_t got = fread(b, 1, (size_t)n, f);
    b[got] = 0;
    fclose(f);
    return b;
}

/* the people of "#   Name (...)" lines, for messages they write ("MIRA:", their name in capitals) */
static char g_people[EMOTE_MAX_ACTORS][64];
static int g_npeople;
static char g_player[64];   /* the player's name, if the log gives one ("# The player: Ada (he/him)") */

/* "# Look of Mira: seed=7;race=elf;...": who's built from a description, and from which */
static char g_lookName[EMOTE_MAX_ACTORS][64];
static char g_look[EMOTE_MAX_ACTORS][4096];   /* (a whole description is 1500 characters or more) */
static int g_nlooks;

/* the "# Look of" lines of a log (before read_log takes it apart) */
static void read_looks(const char *data)
{
    g_nlooks = 0;
    for (const char *l = strstr(data, "# Look of "); l && g_nlooks < EMOTE_MAX_ACTORS; l = strstr(l + 1, "# Look of ")) {
        if (l != data && l[-1] != '\n') continue;   /* only at the start of a line */
        const char *n = l + 10, *eol = strchr(n, '\n'), *colon = strstr(n, ": ");
        if (!eol) eol = n + strlen(n);
        if (!colon || colon > eol) continue;
        const char *v = colon + 2;
        int vl = (int)(eol - v);
        while (vl > 0 && (v[vl - 1] == '\r' || v[vl - 1] == ' ')) vl--;
        snprintf(g_lookName[g_nlooks], sizeof g_lookName[0], "%.*s", (int)(colon - n), n);
        snprintf(g_look[g_nlooks], sizeof g_look[0], "%.*s", vl, v);
        g_nlooks++;
    }
}

/* the look given for someone in the cast ('_' and ' ' alike, any case), or NULL */
static const char *look_for(const char *name)
{
    for (int k = 0; k < g_nlooks; k++) {
        const char *a = g_lookName[k], *b = name;
        for (; *a && *b; a++, b++) {
            char x = *a == '_' ? ' ' : *a, y = *b == '_' ? ' ' : *b;
            if ((x >= 'A' && x <= 'Z' ? x + 32 : x) != (y >= 'A' && y <= 'Z' ? y + 32 : y)) break;
        }
        if (!*a && !*b) return g_look[k];
    }
    return NULL;
}

static const char *person_line(const char *l)
{
    for (int k = 0; k < g_npeople; k++) {
        size_t n = strlen(g_people[k]);
        if (strlen(l) != n + 1 || l[n] != ':') continue;
        bool same = true;
        for (size_t c = 0; c < n && same; c++)
            same = l[c] == (g_people[k][c] >= 'a' && g_people[k][c] <= 'z' ? g_people[k][c] - 32 : g_people[k][c]);
        if (same) return g_people[k];
    }
    return NULL;
}

static bool message_start(const char *l)
{
    return !strcmp(l, "NARRATOR:") || !strcmp(l, "YOU:") || person_line(l);
}

/* "#   Name (female, she/her), role" lines and the messages (NARRATOR:, YOU:, or a person's name
 * in capitals: "MIRA:") */
static int read_log(char *data, char *spec, int specSize, Msg *msgs)
{
    g_npeople = 0;
    g_player[0] = 0;
    snprintf(spec, (size_t)specSize, "You player they aliases=adventurer|the_adventurer");
    int nm = 0;
    char *lines[8192];
    int nl = 0;
    for (char *l = strtok(data, "\n"); l && nl < 8192; l = strtok(NULL, "\n")) {
        int k = (int)strlen(l);
        while (k > 0 && (l[k - 1] == '\r' || l[k - 1] == ' ')) l[--k] = 0;
        lines[nl++] = l;
    }
    for (int i = 0; i < nl; i++) {
        char *l = lines[i];
        if (!strncmp(l, "# The player: ", 14) && strchr(l, '(')) {
            /* "# The player: Ada (he/him)": the player has a name (a chat's persona), and writes
             * under it ("ADA:"), as a plug-in sets the room up; "YOU:" is still them */
            const char *open = strchr(l, '(');
            char name[64];
            snprintf(name, sizeof name, "%.*s", (int)(open - l - 15), l + 14);
            for (char *p = name; *p; p++) if (*p == ' ') *p = '_';
            const char *pr = strstr(open, "she/her") ? "she" : strstr(open, "he/him") ? "he" : "they";
            snprintf(g_player, sizeof g_player, "%s", name);
            if (g_npeople < EMOTE_MAX_ACTORS) snprintf(g_people[g_npeople++], sizeof g_people[0], "%s", name);
            snprintf(spec, (size_t)specSize, "%s player %s", name, pr);
        } else if (!strncmp(l, "# The adventurer", 16)) {
            const char *pr = strstr(l, "she/her") ? "she" : strstr(l, "he/him") ? "he" : "they";
            char rest[2048];
            snprintf(rest, sizeof rest, "%s", spec + strlen("You player they"));
            int n = snprintf(spec, (size_t)specSize, "You player %s", pr);
            if (n > 0 && n < specSize) memcpy(spec + n, rest, strnlen(rest, (size_t)(specSize - n - 1)) + 1), spec[specSize - 1] = 0;
        } else if (!strncmp(l, "#   ", 4) && l[4] != ' ' && strchr(l, '(')) {
            /* (only a person's own line: the game indents their looks, personality, attitude and
             * weak spot under it further, "#     looks: ... a tall man (he/him) ...") */
            char *open = strchr(l, '('), *close = strchr(open, ')');
            if (!close) continue;
            /* (nor a simulated run's details, "#   outcome: a line of the run, with a (bracket)") */
            if (memchr(l, ':', (size_t)(open - l))) continue;
            char name[64], role[96] = "";
            snprintf(name, sizeof name, "%.*s", (int)(open - l - 5), l + 4);
            for (char *p = name; *p; p++) if (*p == ' ') *p = '_';
            if (g_npeople < EMOTE_MAX_ACTORS) snprintf(g_people[g_npeople++], sizeof g_people[0], "%s", name);
            if (close[1] == ',' && close[2] == ' ') snprintf(role, sizeof role, "%s", close + 3);
            for (char *p = role; *p; p++) if (*p == ' ') *p = '_';
            const char *pr = strstr(open, "she/her") ? "she" : strstr(open, "he/him") ? "he" : "they";
            int n = (int)strlen(spec);
            snprintf(spec + n, (size_t)(specSize - n), "; %s %s%s%s%s%s", name, pr, role[0] ? " aliases=" : "", role,
                     role[0] ? "|the_" : "", role);
        } else if (message_start(l) && nm < MAX_MSGS) {
            Msg *m = &msgs[nm];
            m->speaker = !strcmp(l, "NARRATOR:") ? "narrator" : !strcmp(l, "YOU:") ? (g_player[0] ? g_player : "You") : person_line(l);
            size_t cap = 16384, len = 0;
            m->text = calloc(cap, 1);
            for (i++; i < nl; i++) {
                const char *t = lines[i];
                if (message_start(t) || !strncmp(t, "-- ", 3) || t[0] == '#' || t[0] == '?') break;
                len += (size_t)snprintf(m->text + len, cap - len, "%s%s", len ? "\n\n" : "", t);
                if (len >= cap) len = cap - 1;
            }
            i--;
            if (m->text[0]) nm++;
            else free(m->text);
        } else if (l[0] == '?' && nm > 0 && msgs[nm - 1].nexpect < MAX_EXPECT) {
            Msg *m = &msgs[nm - 1];
            const char *e = l + 1;
            while (*e == ' ') e++;
            m->expect[m->nexpect++] = e;
        }
    }
    return nm;
}

static const char *prop_name(const EmoteStage *st, int pi)
{
    if (pi < 0 || pi >= st->propCount) return "?";
    int cp = st->props[pi].castProp;
    return cp >= 0 && cp < st->cast.propCount ? st->cast.props[cp].name : "?";
}

/* is p inside prop pi's footprint (shrunk a little)? */
static bool inside(const EmoteStageProp *p, Vector3 pos)
{
    if (!(p->flags & EMOTE_PROP_SOLID)) return false;
    float c = cosf(p->yaw), s = sinf(p->yaw);
    float dx = pos.x - p->pos.x, dz = pos.z - p->pos.z;
    float lx = dx * c - dz * s, lz = dx * s + dz * c;
    return fabsf(lx) < p->half.x - 0.08f && fabsf(lz) < p->half.z - 0.08f;
}

static int g_problems = 0, g_into = 0, g_jerks = 0, g_jumps = 0;

static int strncasecmp_(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) {
        int x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x) return x - y;
    }
    return 0;
}
static Vector3 joint(const StageActor *a, int bone);

static Vector3 joint(const StageActor *a, int bone)
{
    return Vector3Transform(rig_jpos(a->world, bone), character_transform(a->ch));
}

/* is the world point inside prop p's body (under its top, in from its sides)? */
static bool sunk(const EmoteStageProp *p, Vector3 w)
{
    if (!(p->flags & EMOTE_PROP_SOLID) || p->holder >= 0) return false;
    float c = cosf(p->yaw), s = sinf(p->yaw);
    float dx = w.x - p->pos.x, dz = w.z - p->pos.z;
    float lx = dx * c - dz * s, lz = dx * s + dz * c;
    float y = w.y - p->pos.y;
    /* a table is open underneath (four legs at the corners): feet and knees under it, sitting at
     * it, are fine; only its top and the rail under it are solid */
    float low = p->castProp == PROP_TABLE ? p->top - 0.16f : 0.03f;
    return fabsf(lx) < p->half.x - 0.06f && fabsf(lz) < p->half.z - 0.06f && y > low && y < p->top - 0.08f;
}

static const int BODY[] = { BONE_PELVIS, BONE_CHEST, BONE_HEAD, BONE_SHIN_L, BONE_SHIN_R, BONE_FOOT_L, BONE_FOOT_R };
static const char *BODY_NAME[] = { "hips", "chest", "head", "left knee", "right knee", "left foot", "right foot" };

static void report(const EmoteStage *st, const EmoteContext *cx, int msg, bool check)
{
    char buf[1024];
    for (int i = 0; i < st->actorCount; i++) {
        const StageActor *a = &st->actors[i];
        emote_stage_describe(st, i, buf, sizeof buf);
        if (!check)
            printf("  %-10s at (%.2f, %.2f) facing %4.0f: %s\n", st->cast.actors[a->cast].name, a->ch->position.x,
                   a->ch->position.z, a->ch->yaw * RAD2DEG, buf);
        if (!check) {
            Vector3 hd = joint(a, BONE_HEAD), pv = joint(a, BONE_PELVIS), ft = Vector3Lerp(joint(a, BONE_FOOT_L), joint(a, BONE_FOOT_R), 0.5f);
            printf("             head (%.2f, %.2f, %.2f) hips (%.2f, %.2f, %.2f) feet (%.2f, %.2f, %.2f)\n", hd.x, hd.y, hd.z, pv.x, pv.y,
                   pv.z, ft.x, ft.y, ft.z);
        }
        int clipBone = -1;
        float clip = emote_stage_wall_clip(st, i, &clipBone);
        if (clip > 0.1f) {
            printf("  #%d WALL: %s is %.2f m into the wall\n", msg, st->cast.actors[a->cast].name, clip);
            g_problems++;
        }
        StagePosture k = a->post.kind;
        bool floor = k == SP_STAND || k == SP_KNEEL || k == SP_KNEEL2 || k == SP_CROUCH || k == SP_SIT_FLOOR || k == SP_CRAWL;
        for (int p = 0; p < st->propCount; p++) {
            if (a->post.prop == p || a->top == p + 1 || a->gone) continue;   /* (up on it, or out of the room) */
            if (floor && inside(&st->props[p], a->ch->position)) {
                printf("  #%d INSIDE: %s is %s inside the %s\n", msg, st->cast.actors[a->cast].name,
                       k == SP_STAND ? "standing" : "on the floor", prop_name(st, p));
                g_problems++;
            }
        }
        for (int p = 0; p < st->propCount; p++)
            for (int k = 0; k < (int)(sizeof BODY / sizeof BODY[0]); k++)
                if (sunk(&st->props[p], joint(a, BODY[k]))) {
                    printf("  #%d THROUGH: %s's %s is in the %s\n", msg, st->cast.actors[a->cast].name, BODY_NAME[k], prop_name(st, p));
                    g_problems++;
                    break;
                }
        for (int j = i + 1; j < st->actorCount; j++) {
            const StageActor *b = &st->actors[j];
            if (a->gone || b->gone) continue;
            static const int CORE[] = { BONE_PELVIS, BONE_CHEST };
            bool paired = false;   /* in a position: that close on purpose */
            for (int k = 0; k < cx->npos; k++)
                if ((cx->pos[k].actor == a->cast && cx->pos[k].partner == b->cast) || (cx->pos[k].actor == b->cast && cx->pos[k].partner == a->cast))
                    paired = true;
            bool merged = false;
            for (int u = 0; u < 2 && !merged; u++)
                for (int v = 0; v < 2 && !merged; v++)
                    merged = Vector3Distance(joint(a, CORE[u]), joint(b, CORE[v])) < 0.14f;
            if (merged && !paired) {
                printf("  #%d MERGED: %s and %s are in each other\n", msg, st->cast.actors[a->cast].name, st->cast.actors[b->cast].name);
                g_problems++;
            }
            /* where the bodies are (someone on a bed isn't where they'd stand up) */
            Vector3 pa = joint(a, BONE_PELVIS), pb = joint(b, BONE_PELVIS);
            float d = Vector2Distance((Vector2){ pa.x, pa.z }, (Vector2){ pb.x, pb.z });
            bool lap = (a->post.kind == SP_STRADDLE && a->post.onActor == j) || (b->post.kind == SP_STRADDLE && b->post.onActor == i);
            for (int k = 0; k < cx->npos; k++)
                if ((cx->pos[k].actor == a->cast && cx->pos[k].partner == b->cast) || (cx->pos[k].actor == b->cast && cx->pos[k].partner == a->cast))
                    lap = true;
            if (d < 0.2f && !lap) {
                printf("  #%d ON TOP: %s and %s are %.2f m apart\n", msg, st->cast.actors[a->cast].name,
                       st->cast.actors[b->cast].name, d);
                g_problems++;
            }
        }
    }
    for (int k = 0; k < cx->npos; k++) {
        int a = -1, b = -1;
        for (int i = 0; i < st->actorCount; i++) {
            if (st->actors[i].cast == cx->pos[k].actor) a = i;
            if (st->actors[i].cast == cx->pos[k].partner) b = i;
        }
        if (a < 0 || b < 0) continue;
        float d = Vector3Distance(st->actors[a].ch->position, st->actors[b].ch->position);
        if (!check)
            printf("  position: %s with %s (%.2f m)\n", st->cast.actors[cx->pos[k].actor].name,
                   st->cast.actors[cx->pos[k].partner].name, d);
        if (d > 1.6f) {
            printf("  #%d AWAY: %s and %s are in a position %.2f m apart\n", msg, st->cast.actors[cx->pos[k].actor].name,
                   st->cast.actors[cx->pos[k].partner].name, d);
            g_problems++;
        }
    }
    /* furniture someone shoved aside (or dragged) since the last message: where it is now */
    static Vector3 was[EMOTE_STAGE_MAX_PROPS];
    static const EmoteStage *wasStage;
    if (wasStage != st || msg <= 1) {
        for (int p = 0; p < st->propCount && p < EMOTE_STAGE_MAX_PROPS; p++) was[p] = st->props[p].pos;
        wasStage = st;
    }
    for (int p = 0; p < st->propCount && p < EMOTE_STAGE_MAX_PROPS; p++) {
        const EmoteStageProp *q = &st->props[p];
        if (q->holder >= 0 || q->pos.y > 0.05f || Vector3Distance(q->pos, was[p]) < 0.05f) continue;
        if (!check) printf("  the %s moved: (%.2f, %.2f) -> (%.2f, %.2f)\n", prop_name(st, p), was[p].x, was[p].z, q->pos.x, q->pos.z);
        was[p] = q->pos;
    }
}

/* ------------------------------------------------------------------ expectations */

static int g_expect = 0, g_expectOk = 0, g_msgs = 0, g_msgsOk = 0;

static int actor_named(const EmoteStage *st, const char *name, int len)
{
    for (int i = 0; i < st->actorCount; i++) {
        const char *n = st->cast.actors[st->actors[i].cast].name;
        if ((int)strlen(n) == len && !strncasecmp_(n, name, len)) return i;
    }
    return -1;
}

static const char *word(const char *s, int *len)
{
    while (*s == ' ') s++;
    int n = 0;
    while (s[n] && s[n] != ' ') n++;
    *len = n;
    return s;
}

/* the first prop on the stage of that kind (its name, as props.c gives it), or -1 */
static int prop_on_stage(const EmoteStage *st, const char *name, int len, const StageActor *a)
{
    /* (two benches: the one nearest whoever it's about) */
    int best = -1;
    float bd = 1e9f;
    for (int i = 0; i < st->propCount; i++) {
        const char *n = prop_info((PropKind)st->props[i].castProp)->name;
        if ((int)strlen(n) != len || strncmp(n, name, (size_t)len)) continue;
        float d = a ? Vector2Distance((Vector2){ a->ch->position.x, a->ch->position.z }, (Vector2){ st->props[i].pos.x, st->props[i].pos.z }) : 0.0f;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

/* "? box on table": rest is " on table" or " not on table" */
static bool check_prop(const EmoteStage *st, int pi, const char *rest, char *why, int whySize)
{
    const EmoteStageProp *p = &st->props[pi];
    while (*rest == ' ') rest++;
    bool neg = !strncmp(rest, "not ", 4);
    if (neg) rest += 4;
    if (strncmp(rest, "on ", 3)) {
        snprintf(why, (size_t)whySize, "say \"on THING\"");
        return false;
    }
    int m;
    const char *o = word(rest + 3, &m);
    int qi = prop_on_stage(st, o, m, NULL);
    if (qi < 0) {
        snprintf(why, (size_t)whySize, "no %.*s in the room", m, o);
        return false;
    }
    const EmoteStageProp *q = &st->props[qi];
    bool ok;
    if (p->holder >= 0) {
        ok = false;
        snprintf(why, (size_t)whySize, "held by %s", st->cast.actors[st->actors[p->holder].cast].name);
    } else {
        Vector3 at = { p->xf.m12, p->xf.m13, p->xf.m14 };   /* where it's drawn: its base */
        float dx = at.x - q->pos.x, dz = at.z - q->pos.z;
        float c = cosf(-q->yaw), s = sinf(-q->yaw);
        float lx = dx * c + dz * s, lz = -dx * s + dz * c;
        ok = fabsf(lx) <= q->half.x + 0.05f && fabsf(lz) <= q->half.z + 0.05f && fabsf(at.y - q->top) < 0.1f;
        snprintf(why, (size_t)whySize, "at %.2f %.2f %.2f", at.x, at.y, at.z);
    }
    return neg ? !ok : ok;
}

/* does the command line have every word of pat? A word matches a word of the command that is the
 * same, or that it starts up to a dot ("t=You" matches "t=You.hair", "eff=arm" "eff=arm.both").
 * A pattern starting with a capital letter starts with who does it: that must be the actor. */
static bool cmd_has(const char *cmd, const char *pat)
{
    bool first = true;
    for (const char *p = pat; *p; first = false) {
        int n;
        const char *w = word(p, &n);
        if (!n) break;
        bool found = false;
        bool actor = first && w[0] >= 'A' && w[0] <= 'Z' && !memchr(w, '=', (size_t)n);
        for (const char *c = cmd; *c && !found;) {
            int m;
            const char *v = word(c, &m);
            if (!m) break;
            found = m >= n && !strncmp(v, w, (size_t)n) && (m == n || v[n] == '.');
            if (actor) break;   /* only the command's first word */
            c = v + m;
        }
        if (!found) return false;
        p = w + n;
    }
    return true;
}

/* "door", "window": the nearest one to `from`, in a place that has it */
static bool way_in_wall(const EmoteStage *st, const char *w, int n, Vector3 from, Vector3 *pt, Vector3 *normal)
{
    if (n == 4 && !strncmp(w, "door", 4) && st->world.door) return st->world.door(st->world.user, from, pt, normal);
    if (n == 6 && !strncmp(w, "window", 6) && st->world.window) return st->world.window(st->world.user, from, pt, normal);
    return false;
}

static bool check_one(const EmoteStage *st, const EmoteScript *sc, const EmoteCast *cast, const char *e, char *why, int whySize)
{
    why[0] = 0;
    if (!strncmp(e, "cast ", 5)) {
        /* "cast You, Brann, Wren": everyone on the stage, no one else (any order) */
        int named = 0, n;
        bool ok = true;
        for (const char *p = e + 5;; p += n) {
            while (*p == ' ' || *p == ',') p++;
            if (!*p) break;
            for (n = 0; p[n] && p[n] != ','; n++) {}
            int k = n;
            while (k > 0 && p[k - 1] == ' ') k--;
            named++;
            if (actor_named(st, p, k) < 0) ok = false;
        }
        int w = snprintf(why, (size_t)whySize, "on the stage:");
        for (int i = 0; i < st->actorCount && w < whySize; i++)
            w += snprintf(why + w, (size_t)(whySize - w), "%s %s", i ? "," : "", st->cast.actors[st->actors[i].cast].name);
        return ok && named == st->actorCount;
    }
    if (e[0] == '+' || e[0] == '-') {
        bool want = e[0] == '+';
        const char *pat = e + 1;
        while (*pat == ' ') pat++;
        bool found = false;
        for (int c = 0; c < sc->count && !found; c++) {
            char line[256];
            emote_format_cmd(&sc->cmds[c], cast, line, sizeof line);
            if (cmd_has(line, pat)) {
                found = true;
                if (!want) snprintf(why, (size_t)whySize, "got: %s", line);
            }
        }
        if (want && !found) snprintf(why, (size_t)whySize, "no such command");
        return found == want;
    }
    int n;
    const char *w = word(e, &n);
    int ai = actor_named(st, w, n);
    int pi = ai < 0 ? prop_on_stage(st, w, n, NULL) : -1;
    if (pi >= 0) return check_prop(st, pi, w + n, why, whySize);
    if (ai < 0) {
        snprintf(why, (size_t)whySize, "nobody called %.*s", n, w);
        return false;
    }
    const StageActor *a = &st->actors[ai];
    const char *rest = w + n;
    while (*rest == ' ') rest++;
    bool neg = !strncmp(rest, "not ", 4);
    if (neg) rest += 4;
    bool ok;
    /* "head near Wren hips 0.35": one part of one to a part of another (the nearer of two hands
     * or feet) */
    static const char *const PN[] = { "head", "hips", "chest", "hand", "foot", "mouth", "groin", "knee", NULL };
    static const int PB[][2] = { { BONE_HEAD, BONE_HEAD }, { BONE_PELVIS, BONE_PELVIS }, { BONE_CHEST, BONE_CHEST },
                                 { BONE_HAND_L, BONE_HAND_R }, { BONE_FOOT_L, BONE_FOOT_R }, { BONE_HEAD, BONE_HEAD }, { BONE_PELVIS, BONE_PELVIS },
                                 { BONE_SHIN_L, BONE_SHIN_R } };
    int pa = -1, pb = -1, m0, m1, m2, m3;
    const char *w0 = word(rest, &m0), *w1 = word(w0 + m0, &m1), *w2 = word(w1 + m1, &m2), *w3 = word(w2 + m2, &m3);
    if (m1 == 3 && !strncmp(w1, "not", 3)) {
        /* ("foot not near chest": the part first) */
        neg = !neg;
        w1 = w2, m1 = m2;
        w2 = w3, m2 = m3;
        w3 = word(w2 + m2, &m3);
    }
    for (int k = 0; PN[k]; k++) {
        if ((int)strlen(PN[k]) == m0 && !strncmp(w0, PN[k], (size_t)m0)) pa = k;
        if ((int)strlen(PN[k]) == m3 && !strncmp(w3, PN[k], (size_t)m3)) pb = k;
    }
    if (pa >= 0 && pb >= 0 && m1 == 4 && !strncmp(w1, "near", 4)) {
        int bi = actor_named(st, w2, m2);
        if (bi < 0) {
            snprintf(why, (size_t)whySize, "nobody called %.*s", m2, w2);
            return false;
        }
        float lim = 0.3f;
        if (w3[m3]) lim = (float)atof(w3 + m3);
        float d = 1e9f;
        /* (the mouth and the groin: the points on the body the stage aims a contact at) */
        static const EmotePart SURF[] = { EP_NONE, EP_NONE, EP_NONE, EP_NONE, EP_NONE, EP_MOUTH, EP_GROIN, EP_NONE };
        for (int i = 0; i < 2; i++)
            for (int j = 0; j < 2; j++) {
                /* one's own: the other side's (an ankle on the other knee), but a hand on either */
                if (ai == bi && i == j && !SURF[pa] && (pa == pb || strcmp(PN[pa], "hand"))) continue;
                Vector3 u = SURF[pa] ? emote_stage_part_point(st, ai, SURF[pa], i) : joint(a, PB[pa][i]);
                Vector3 v = SURF[pb] ? emote_stage_part_point(st, bi, SURF[pb], j) : joint(&st->actors[bi], PB[pb][j]);
                d = fminf(d, Vector3Distance(u, v));
            }
        ok = d < lim + 0.005f;   /* (to the centimetre, as it is printed) */
        snprintf(why, (size_t)whySize, "%.2f m apart", d);
    } else if (pa >= 0 && m1 == 4 && !strncmp(w1, "near", 4) && actor_named(st, w2, m2) < 0 && prop_on_stage(st, w2, m2, a) >= 0) {
        /* "foot near chest 0.3": a part of one (the nearer hand or foot) within that far of the
         * box a thing fills (its top, say: a boot resting on it) */
        const EmoteStageProp *p = &st->props[prop_on_stage(st, w2, m2, a)];
        float lim = 0.3f;
        if (w2[m2]) lim = (float)atof(w2 + m2);
        float d = 1e9f;
        Matrix inv = MatrixInvert(p->xf);
        for (int i = 0; i < 2; i++) {
            /* (in the thing's own frame: its base in the middle, half extents across, up, deep) */
            Vector3 l = Vector3Transform(joint(a, PB[pa][i]), inv);
            float dx = fmaxf(fabsf(l.x) - p->half.x, 0.0f), dz = fmaxf(fabsf(l.z) - p->half.z, 0.0f);
            float dy = fmaxf(fabsf(l.y - p->half.y) - p->half.y, 0.0f);
            d = fminf(d, sqrtf(dx * dx + dy * dy + dz * dz));
        }
        ok = d < lim + 0.005f;   /* (to the centimetre, as it is printed) */
        snprintf(why, (size_t)whySize, "%.2f m from it", d);
    } else if (!strncmp(rest, "near ", 5)) {
        int m;
        const char *o = word(rest + 5, &m);
        int bi = actor_named(st, o, m), pi = bi < 0 ? prop_on_stage(st, o, m, a) : -1;
        /* ("near window 1", "near door 1": the nearest point of it, in a place that has one) */
        Vector3 way, wn;
        bool isWay = bi < 0 && pi < 0 && way_in_wall(st, o, m, joint(a, BONE_PELVIS), &way, &wn);
        if (bi < 0 && pi < 0 && !isWay) {
            snprintf(why, (size_t)whySize, "nobody called %.*s", m, o);
            return false;
        }
        float lim = 0.9f;
        if (o[m]) lim = (float)atof(o + m);
        /* "near shelf 1.2": hips within that far of the middle of it */
        Vector3 pa = joint(a, BONE_PELVIS), pb = bi >= 0 ? joint(&st->actors[bi], BONE_PELVIS) : isWay ? way : st->props[pi].pos;
        float d = Vector2Distance((Vector2){ pa.x, pa.z }, (Vector2){ pb.x, pb.z });
        ok = d < lim + 0.005f;   /* (to the centimetre, as it is printed) */
        snprintf(why, (size_t)whySize, "%.2f m apart", d);
    } else if (!strncmp(rest, "facing ", 7)) {
        int m;
        const char *o = word(rest + 7, &m);
        Vector3 at = a->ch->position, to;
        int bi = actor_named(st, o, m), pi = prop_on_stage(st, o, m, a);
        Vector3 n;
        if (way_in_wall(st, o, m, at, &to, &n)) {
        } else if (bi >= 0) {
            /* hips to hips: sitting, the spot someone stands on is out by their feet */
            at = joint(a, BONE_PELVIS);
            to = joint(&st->actors[bi], BONE_PELVIS);
        } else if (pi >= 0) {
            to = st->props[pi].pos;
        } else {
            snprintf(why, (size_t)whySize, "no %.*s here", m, o);
            return false;
        }
        float want = atan2f(to.x - at.x, to.z - at.z), off = fabsf(remainderf(a->ch->yaw - want, 2.0f * PI)) * RAD2DEG;
        float most = o[m] ? (float)atof(o + m) : 30.0f;
        ok = off <= (most > 0.0f ? most : 30.0f);
        snprintf(why, (size_t)whySize, "%.0f degrees off", off);
    } else if (!strncmp(rest, "holding ", 8)) {
        char desc[1024];
        emote_stage_describe(st, ai, desc, sizeof desc);
        ok = false;
        for (const char *h = strstr(desc, rest); h && !ok; h = strstr(h + 1, rest)) {
            char after = h[strlen(rest)];
            ok = after == 0 || after == ',' || after == ' ';
        }
        snprintf(why, (size_t)whySize, "%s", desc);
    } else if (!strcmp(rest, "upright")) {
        Vector3 up = Vector3Subtract(joint(a, BONE_HEAD), joint(a, BONE_PELVIS));
        float ang = acosf(fmaxf(-1.0f, fminf(1.0f, up.y / fmaxf(Vector3Length(up), 1e-4f)))) * RAD2DEG;
        ok = ang <= 40.0f;
        snprintf(why, (size_t)whySize, "head %.0f degrees off vertical", ang);
    } else {
        char desc[1024];
        emote_stage_describe(st, ai, desc, sizeof desc);
        char *comma = strchr(desc, ',');
        if (comma) *comma = 0;
        ok = !strncmp(desc, rest, strlen(rest));
        snprintf(why, (size_t)whySize, "%s", desc);
    }
    return neg ? !ok : ok;
}

static void check_expect(const EmoteStage *st, const EmoteScript *sc, const EmoteCast *cast, const Msg *m, int msg, const char *file)
{
    if (!m->nexpect) return;
    int good = 0;
    for (int k = 0; k < m->nexpect; k++) {
        char why[1100];
        bool ok = check_one(st, sc, cast, m->expect[k], why, sizeof why);
        good += ok;
        printf("  %s %s #%d: ? %s%s%s%s\n", ok ? "ok  " : "FAIL", file, msg, m->expect[k], why[0] ? "  (" : "", why, why[0] ? ")" : "");
    }
    g_expect += m->nexpect;
    g_expectOk += good;
    g_msgs++;
    g_msgsOk += good == m->nexpect;
}

static const char *base_name(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

static int run_log(const char *path, bool check, bool score);

/* how many expectations of a log must hold, by --minimum's file; -1 if it isn't in it */
static int minimum_for(const char *list, const char *path)
{
    const char *name = base_name(path);
    size_t n = strlen(name);
    for (const char *l = list; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
        if (!strncmp(l, name, n) && l[n] == '\t') return atoi(l + n + 1);
    return -1;
}

int main(int argc, char **argv)
{
    const char *paths[256];
    int np = 0;
    bool check = false, score = false;
    float floorPct = -1.0f;
    const char *minimumFile = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--check")) check = true;
        else if (!strcmp(argv[i], "--score")) score = true;
        else if (!strcmp(argv[i], "--chunks")) emote_debug_chunks = true;   /* each clause's chunks and matches, to stderr */
        else if (!strcmp(argv[i], "--floor") && i + 1 < argc) floorPct = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--minimum") && i + 1 < argc) minimumFile = argv[++i];
        else if (np < 256) paths[np++] = argv[i];
    }
    if (!np) {
        fprintf(stderr, "usage: stage_test LOG... [--check] [--score] [--floor PCT] [--minimum FILE]\n");
        return 2;
    }
    char *minimum = minimumFile ? read_file(minimumFile) : NULL;
    if (minimumFile && !minimum) printf("no %s yet: nothing to hold the logs to\n", minimumFile);
    int below = 0;
    static char belowText[4096];
    SetTraceLogLevel(LOG_WARNING);
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(320, 200, "stage_test");
    int rc = 0;
    for (int i = 0; i < np; i++) {
        int held = g_expectOk;
        int r = run_log(paths[i], check, score);
        if (r > rc) rc = r;
        held = g_expectOk - held;
        int want = minimum ? minimum_for(minimum, paths[i]) : -1;
        if (held < want) {
            below++;
            size_t n = strlen(belowText);
            snprintf(belowText + n, sizeof belowText - n, "BELOW ITS MINIMUM: %s holds %d, and held %d\n", base_name(paths[i]), held, want);
        }
    }
    if (np > 1 || score) printf("\n");
    printf("%d problem%s\n", g_problems, g_problems == 1 ? "" : "s");
    printf("bodies into each other in %d message%s, heads jerking in %d, jumps in %d\n", g_into, g_into == 1 ? "" : "s", g_jerks, g_jumps);
    if (g_expect)
        printf("expectations: %d of %d hold (%.0f%%); messages with every expectation holding: %d of %d (%.0f%%)\n",
               g_expectOk, g_expect, 100.0 * g_expectOk / g_expect, g_msgsOk, g_msgs, 100.0 * g_msgsOk / g_msgs);
    CloseWindow();
    free(minimum);
    printf("%s", belowText);
    if (below) return 1;
    if (score) {
        if (rc == 2) return 2;
        if (floorPct >= 0.0f && g_expect && 100.0f * (float)g_expectOk / (float)g_expect < floorPct) {
            printf("below the floor of %.0f%%\n", floorPct);
            return 1;
        }
        return 0;
    }
    return rc ? rc : check && g_problems ? 1 : 0;
}

static int run_log(const char *path, bool check, bool score)
{
    char *data = read_file(path);
    if (!data) {
        fprintf(stderr, "can't read %s\n", path);
        return 2;
    }
    static Msg msgs[MAX_MSGS];
    char spec[2048];
    memset(msgs, 0, sizeof msgs);
    RoomProp room[24];
    int nroom = 0;
    const char *roomLine = strstr(data, "# In the room: ");
    bool demo = roomLine && !strncmp(roomLine + 15, "the demo room", 13);
    /* "# Scene: bedroom": one of the viewer's places (demo_room.h), the plug-in's scenes */
    int sceneId = demo ? DEMO_SCENE_ROOM : -1;
    for (const char *l = strstr(data, "# Scene: "); l; l = strstr(l + 1, "# Scene: ")) {
        if (l != data && l[-1] != '\n') continue;   /* only at the start of a line */
        char name[32] = "";
        sscanf(l + 9, "%31[A-Za-z]", name);
        sceneId = demo_scene_id(name);
        if (sceneId < 0) {
            fprintf(stderr, "stage_test: %s: no scene \"%s\" (room, bedroom or outside)\n", path, name);
            free(data);
            return 2;
        }
        demo = true;
        break;
    }
    const DemoScene *scene = demo ? &DEMO_SCENES[sceneId] : NULL;
    if (roomLine && !demo) {
        char line[1024];
        const char *e = strchr(roomLine, '\n');
        int len = e ? (int)(e - roomLine) : (int)strlen(roomLine);
        snprintf(line, sizeof line, "%.*s", len - 15, roomLine + 15);
        len = (int)strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ')) line[--len] = 0;
        nroom = room_line_props(line, room, 24);
    }
    if (!nroom && !demo) {
        memcpy(room, ROOM_LINE_DEFAULT, sizeof ROOM_LINE_DEFAULT);
        nroom = ROOM_LINE_DEFAULT_COUNT;
    }
    read_looks(data);
    int nm = read_log(data, spec, sizeof spec, msgs);
    const char *file = base_name(path);
    if (score) check = true;   /* the expectations, and the problems, but not the full report */

    static EmoteCast cast;
    emote_cast_init(&cast);
    emote_cast_from_spec(&cast, spec);
    for (int k = 0; k < PROP_KIND_COUNT; k++) {
        const PropInfo *in = prop_info((PropKind)k);
        emote_cast_add_prop(&cast, in->name, in->aliases, in->flags & 63u);
    }

    EmoteStage *st = calloc(1, sizeof *st);
    emote_stage_init(st, &cast);
    emote_stage_set_world(st, demo ? demo_scene_world(scene) : (EmoteStageWorld){ NULL, room_wall, room_blocked, room_door });
    static Character chars[EMOTE_MAX_ACTORS];
    /* the viewer's three people (data/characters), taking turns */
    static const char *const PEOPLE[3] = { "you", "william", "mira" };
    CharacterParts parts[3];
    for (int k = 0; k < 3; k++)
        if (!character_parts_load_named(&parts[k], PEOPLE[k])) {
            fprintf(stderr, "stage_test: can't load data/characters/%s.chr\n", PEOPLE[k]);
            return 2;
        }
    int player = -1;
    for (int i = 0; i < cast.actorCount; i++)
        if (cast.actors[i].player) player = i;
    for (int i = 0, spot = 0; i < cast.actorCount; i++) {
        Vector3 pos;
        float yaw;
        room_line_start(i, &pos, &yaw);
        if (demo) demo_scene_start(scene, i == player ? 0 : spot++, i == player, player >= 0, &pos, &yaw);
        /* someone with a look is built from it, as the viewer builds them; the rest take turns */
        const char *look = look_for(cast.actors[i].name);
        bool built = false;
#ifdef STAGE_TEST_CHARGEN
        CharacterParts made;
        CharacterDesc d;
        if (look && chargen_desc_read(look, &d)) {
            chargen_parts(&d, &made);
            character_init_parts(&chars[i], &made, pos, yaw);
            character_parts_free(&made);
            built = true;
            if (!check)
                printf("  %s is built from their look: %s %s, %.2f m tall, build %.2f, muscle %.2f\n", cast.actors[i].name,
                       chargen_race_title(&d), chargen_outfit_name(d.outfit.kind), (double)d.height, (double)d.build,
                       (double)d.muscle);
        }
#endif
        if (look && !built)
            fprintf(stderr, "stage_test: %s: %s's look isn't used (%s)\n", base_name(path), cast.actors[i].name,
#ifdef STAGE_TEST_CHARGEN
                    "it can't be read"
#else
                    "built without the character generator"
#endif
            );
        if (!built) character_init_parts(&chars[i], &parts[i % 3], pos, yaw);
        chars[i].noSkin = true;
        emote_stage_add_actor(st, i, &chars[i]);
    }
    for (int i = 0; i < nroom; i++) {
        const PropInfo *in = prop_info(room[i].kind);
        EmoteStageProp p;
        memset(&p, 0, sizeof p);
        p.castProp = (int)room[i].kind;
        p.pos = (Vector3){ room[i].x, room[i].y, room[i].z };
        p.yaw = room[i].yawDeg * DEG2RAD;
        p.half = in->half;
        p.top = in->top;
        p.seat = in->seat;
        p.flags = in->flags;
        emote_stage_add_prop(st, &p);
    }
    for (int i = 0; demo && i < scene->propCount; i++) {   /* as viewer.c sets them out */
        const DemoProp *rp = &scene->props[i];
        const PropInfo *in = prop_info(rp->kind);
        EmoteStageProp p;
        memset(&p, 0, sizeof p);
        p.castProp = (int)rp->kind;
        p.user = (int)rp->kind;
        p.pos = (Vector3){ rp->x, rp->y, rp->z };
        p.yaw = rp->yawDeg * DEG2RAD;
        p.half = in->half;
        p.top = in->top;
        p.seat = in->seat;
        p.flags = in->flags;
        emote_stage_add_prop(st, &p);
    }
    if (!check && !demo) {   /* the room as set out: what's where, the small things on what */
        printf("  the room:");
        for (int i = 0; i < st->propCount; i++)
            printf("%s %s (%.2f, %.2f%s)", i ? "," : "", prop_name(st, i), st->props[i].pos.x, st->props[i].pos.z,
                   st->props[i].pos.y > 0.05f ? ", on top" : "");
        printf("\n");
    }

    static EmoteContext cx;
    emote_context_init(&cx);
    static EmoteScript sc;
    for (int m = 0; m < nm; m++) {
        emote_cast_set_speaker(&cast, msgs[m].speaker);
        emote_stage_set_cast(st, &cast);
        emote_parse_in(msgs[m].text, &cast, &cx, &sc);
        if (!check) {
            printf("#%d (%s) %.150s\n", m + 1, msgs[m].speaker, msgs[m].text);
            for (int c = 0; c < sc.count; c++) {
                char line[256];
                emote_format_cmd(&sc.cmds[c], &cast, line, sizeof line);
                printf("    [%d] %s\n", sc.cmds[c].group + 1, line);
            }
        }
        /* BONNETEER_TEXT=1: each group when its words are reached, as the viewer and the plug-in
         * play a message (the speech, here "-", said; a character's descriptions told too), not
         * all as soon as can be */
        bool byPlayer = player >= 0 && !strcmp(msgs[m].speaker, cast.actors[player].name);
        if (!getenv("BONNETEER_TEXT")) emote_stage_play(st, &sc);
        else if (byPlayer) emote_stage_play_text(st, &sc, msgs[m].text);
        else emote_stage_play_told(st, &sc, msgs[m].text);
        const float dt = getenv("BONNETEER_FPS") ? 1.0f / (float)atof(getenv("BONNETEER_FPS")) : 1.0f / 30.0f;
        /* the deepest two bodies go into each other while it plays, and heads snapping to and fro */
        float into[8][8] = { { 0 } }, intoT[8][8] = { { 0 } };
        const char *intoA[8][8] = { { 0 } }, *intoB[8][8] = { { 0 } };
        Vector3 lastHead[8], lastStep[8];
        int jerks[8] = { 0 };
        static const int LIMB[3] = { BONE_HEAD, BONE_HAND_L, BONE_HAND_R };
        Vector3 limbWas[8][3];
        int goneWas[8] = { 0 };
        float jump[8][3] = { { 0 } }, jumpT[8][3] = { { 0 } };
        for (int i = 0; i < st->actorCount && i < 8; i++) {
            lastHead[i] = joint(&st->actors[i], BONE_HEAD);
            lastStep[i] = (Vector3){ 0 };
            goneWas[i] = st->actors[i].gone;
            for (int b = 0; b < 3; b++) limbWas[i][b] = joint(&st->actors[i], LIMB[b]);
        }
        float t = 0, lingerUntil = -1.0f;
        /* BONNETEER_TRACE=NAME: where that person's head is, every frame (to see a pose
         * that flickers, which the state after each message doesn't show) */
        const char *trace = getenv("BONNETEER_TRACE");
        int ti = -1;
        for (int i = 0; trace && i < st->actorCount; i++)
            if (!strcmp(cast.actors[st->actors[i].cast].name, trace)) ti = i;
        for (; t < (getenv("BONNETEER_TEXT") ? 120.0f : 45.0f); t += dt) {
            emote_stage_update(st, dt);
            for (int i = 0; i < st->actorCount && i < 8; i++) {
                for (int j = i; j < st->actorCount && j < 8; j++) {
                    const char *pa, *pb;
                    float d = emote_stage_body_overlap(st, i, j, &pa, &pb);
                    if (d > into[i][j]) into[i][j] = d, intoT[i][j] = t, intoA[i][j] = pa, intoB[i][j] = pb;
                }
                Vector3 h = joint(&st->actors[i], BONE_HEAD), step = Vector3Subtract(h, lastHead[i]);
                /* (per 1/30 s, whatever the frame rate) */
                float k = (1.0f / 30.0f) / dt, now = Vector3Length(step) * k, before = Vector3Length(lastStep[i]) * k;
                if (now > 0.02f && before > 0.02f && Vector3DotProduct(step, lastStep[i]) < -0.5f * Vector3Length(step) * Vector3Length(lastStep[i]))
                    jerks[i]++;
                lastHead[i] = h;
                lastStep[i] = step;
                /* (out of sight at the door, back in by it, and a real leap onto a table: not a pose cut short) */
                bool cut = st->actors[i].gone == 2 || (st->actors[i].gone == 3 && goneWas[i] == 2) || (st->actors[i].hop.on && st->actors[i].hop.jump);
                goneWas[i] = st->actors[i].gone;
                for (int b = 0; b < 3; b++) {
                    Vector3 at = joint(&st->actors[i], LIMB[b]);
                    float d = cut ? 0.0f : Vector3Distance(at, limbWas[i][b]) * k;
                    if (d > jump[i][b]) jump[i][b] = d, jumpT[i][b] = t;
                    limbWas[i][b] = at;
                }
            }
            if (ti >= 0) {
                const StageActor *a = &st->actors[ti];
                Vector3 hd = joint(a, BONE_HEAD), pv = joint(a, BONE_PELVIS);
                /* (and how far their mouth is from the other one's groin) */
                float mg = 9.0f;
                for (int j = 0; j < st->actorCount; j++)
                    if (j != ti) mg = fminf(mg, Vector3Distance(emote_stage_part_point(st, ti, EP_MOUTH, 1), emote_stage_part_point(st, j, EP_GROIN, 1)));
                printf("      t=%5.2f root (%5.2f %5.2f) goal %d (%5.2f %5.2f) st %4.2f head (%5.2f %5.2f %5.2f) lean %5.1f mouth-groin %.2f feet%s (%5.2f %5.2f)%s (%5.2f %5.2f) gait %.2f hands (%5.2f %5.2f %5.2f) (%5.2f %5.2f %5.2f)\n", t, a->ch->position.x, a->ch->position.z, a->hasGoal, a->goal.x, a->goal.z, a->stuckT, hd.x, hd.y, hd.z,
                       atan2f(sqrtf((hd.x - pv.x) * (hd.x - pv.x) + (hd.z - pv.z) * (hd.z - pv.z)), hd.y - pv.y) * 57.3f, mg,
                       a->feet[0].up ? " up" : "", a->feet[0].at.x, a->feet[0].at.z,
                       a->feet[1].up ? " up" : "", a->feet[1].at.x, a->feet[1].at.z, a->gait,
                       joint(a, LIMB[1]).x, joint(a, LIMB[1]).y, joint(a, LIMB[1]).z, joint(a, LIMB[2]).x, joint(a, LIMB[2]).y, joint(a, LIMB[2]).z);
            }
            if (t > 1.0f && !emote_stage_busy(st)) {
                /* (BONNETEER_LINGER=S: then S seconds more, as a viewer reading the message would) */
                if (lingerUntil < 0.0f) lingerUntil = t + (getenv("BONNETEER_LINGER") ? (float)atof(getenv("BONNETEER_LINGER")) : 0.0f);
                if (t >= lingerUntil) break;
            }
        }
        for (int k = 0; k < 45; k++) emote_stage_update(st, dt);   /* a moment for the limbs */
        report(st, &cx, m + 1, check);
        for (int i = 0; i < st->actorCount && i < 8; i++) {
            const char *ni = cast.actors[st->actors[i].cast].name;
            for (int j = i; j < st->actorCount && j < 8; j++) {
                if (into[i][j] <= 0.05f) continue;
                printf("  #%d INTO: %s's %s %.2f m into %s's %s (at %.1f s)\n", m + 1, ni, intoA[i][j], into[i][j],
                       cast.actors[st->actors[j].cast].name, intoB[i][j], intoT[i][j]);
                g_into++;
            }
            if (jerks[i] >= 2) {
                printf("  #%d JERKS: %s's head snaps back and forth %d times\n", m + 1, ni, jerks[i]);
                g_jerks++;
            }
            for (int b = 0; b < 3; b++) {
                if (jump[i][b] <= (b ? 0.25f : 0.09f)) continue;
                printf("  #%d JUMPS: %s's %s, %.0f cm in one frame (at %.2f s)\n", m + 1, ni, b == 0 ? "head" : b == 1 ? "left hand" : "right hand",
                       jump[i][b] * 100.0f, jumpT[i][b]);
                g_jumps++;
            }
        }
        check_expect(st, &sc, &cast, &msgs[m], m + 1, file);
    }
    for (int m = 0; m < nm; m++) free(msgs[m].text);
    for (int k = 0; k < 3; k++) character_parts_free(&parts[k]);
    for (int i = 0; i < cast.actorCount; i++) character_free(&chars[i]);
    free(st);
    free(data);
    return 0;
}
