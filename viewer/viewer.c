/* viewer.c - the bonneteer 3D viewer: a room, some furniture and three people acting out what
 * you type.
 *
 * Natively it's a window with a line to type in:
 *
 *     bonneteer_viewer                  type a line, Enter plays it
 *     --setup "Ada player she; Brann he; Corin they body=mira"   who's in the room (viewer_setup)
 *     --looks "seed=7;race=elf|seed=12"  a description per person ('|' between them)
 *     --preview "seed=7;outfit=mage"    the character editor's preview of one description
 *     --play TEXT --as NAME             plays a line at the start (repeat for several, in order)
 *     --record SECONDS --fps N          saves every frame as frame_0001.png... in the current
 *                                       folder, at a fixed N per second, then quits (for GIFs)
 *     --mute                           no voices (pictures and recordings have none anyway)
 *     --chat CHAT.jsonl                 plays a SillyTavern chat through, message by message, as
 *                                       the plug-in does (--setup names the persona and the card's
 *                                       people); --from N starts at the Nth (the ones before played
 *                                       at once, unseen); --fixes plays what was put right by hand
 *                                       after a message (the plug-in's Fix bar) too. Right: the next
 *                                       message now, Left: the one before again, Space: pause (time
 *                                       stops), F: faster (1x, 2x, 4x, 8x, round again), Esc: from
 *                                       the start; or the buttons at the bottom right
 *     Tab                              who's speaking (Mira, William, You, the narrator)
 *     Up / Down                        step through the examples
 *     drag / middle-drag / wheel       turn, pan and zoom the camera
 *     Esc                              everyone back to where they started
 *
 * With Emscripten it's the 3D half of the web demo, and of anything else in a browser that wants
 * a stage (web/bonneteer.mjs wraps it): the page owns the text box, calls viewer_setup() for who's
 * in the room and viewer_play() for each message. The voices go to the page to play
 * (Module.bonneteerVoice); natively they play through raylib. Everything that moves is the same code a game
 * links (bonneteer_stage): the parser turns the text into commands, the stage plays them on saved
 * characters (data/characters: three bodies, shared out when there are more people).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"

#include "character/character.h"
#ifdef VIEWER_CHARGEN
#include "character/chargen.h"
#endif
#include "character/meshbuilder.h"
#include "emote/emote.h"
#include "emote/emote_corpus.h"
#include "emote/emote_mods.h"
#include "emote/emote_stage.h"
#include "emote/emote_vocab.h"
#include "render/render.h"
#include "world/props.h"
#include "bubbles.h"
#include "demo_room.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define VIEWER_API EMSCRIPTEN_KEEPALIVE
#define SSAA 1
#else
#define VIEWER_API
#define SSAA 2
#endif

/* viewer_play_as flags */
#define VIEWER_TELL    1   /* the narrator tells the descriptions too */
#define VIEWER_INSTANT 2   /* played to the end at once, unseen and unsaid */

/* ------------------------------------------------------------------ the room */

#define MAX_PEOPLE DEMO_MAX_PEOPLE

/* the bodies anyone can have: data/characters/<name>.chr */
static const char *const BODIES[] = { "you", "william", "mira" };
#define BODY_COUNT ((int)(sizeof BODIES / sizeof BODIES[0]))

/* who's in the room when nobody says otherwise */
#define DEFAULT_SETUP "You player they body=you; William he body=william; Mira she body=mira"


#ifndef __EMSCRIPTEN__   /* the native window's example lines (the web page has its own) */
typedef struct Example { const char *speaker, *text; } Example;

static const Example EXAMPLES[] = {
    { "Mira", "\"Hello William!\" *waves at William*" },
    { "Mira", "\"William, I know you've had a hard time getting this far.\" *She places a hand on his shoulder.*" },
    { "William", "\"I need a rest.\" *sits down on the crate*" },
    { "William", "*leans against the wall, arms crossed, and nods at you*" },
    { "Mira", "*picks up the mug and takes a sip*" },
    { "Mira", "\"Here, try this.\" *hands you the mug*" },
    { "William", "*yawns and lies down on the bench*" },
    { "narrator", "*Mira rolls her eyes while William laughs and slaps the table.*" },
    { "William", "*bows deeply* \"At your service.\"" },
    { "Mira", "*kneels before you and lowers her head*" },
    { "William", "*paces back and forth, muttering to himself*" },
    { "Mira", "*smiles warmly, then winks at you*" },
    { "William", "*walks to the door and knocks on it three times*" },
    { "Mira", "*sits on the treasure chest and crosses her arms*" },
    { "William", "\"Deal.\" *shakes your hand firmly*" },
    { "Mira", "*shoves William away*" },
};
#define EXAMPLE_COUNT ((int)(sizeof EXAMPLES / sizeof EXAMPLES[0]))
#endif

typedef struct Viewer {
    Character chars[MAX_PEOPLE];
    int people;               /* how many of chars[] are in the room (cast actor i is chars[i]) */
    CharacterParts bodies[BODY_COUNT];
    bool hasBody[BODY_COUNT];
    EmoteCast cast;
    EmoteStage *stage;
    EmoteContext ctx;         /* what the messages so far said: who "she" is, what's carried */
    EmoteScript script;
    PropMeshes meshes;
    Mesh floorMesh, wallMesh, shadowMesh;
    Shader lit, composite;
    Material litMat, plainMat;
    RenderTargetMRT target;
    bool outlines;            /* the off-screen target works (else everything is drawn straight to the screen) */

    float camYaw, camPitch, camDist;
    Vector3 camTarget;

    int speaker;              /* cast actor speaking (-1 = the narrator) */
    char text[16384];         /* what was played last */
    char input[1024];         /* the line being typed (native) */
    int example;

    Bubbles bubbles;          /* what's being said and told */
    bool noLabels;            /* no name (and what they're doing) over each head */
    bool voices;              /* the words are voiced (bubbles_set_sound) */
#ifndef __EMSCRIPTEN__
    Sound sounds[BUBBLES_SLOTS];
    bool hasSound[BUBBLES_SLOTS];
#endif
    char status[4096];
    bool noHud;               /* --screenshot: just the scene */
    float fixedDt;            /* --record: every frame is this long, however long it took */
    bool hudPress;            /* the mouse went down on the bar at the bottom (a button, not the camera) */

    /* the character editor's preview: one person alone in the room, the camera on them */
    bool preview;
    Character previewChar;
    bool hasPreview;
    float keepYaw, keepPitch, keepDist;
    Vector3 keepTarget;
    char *out;                /* what the chargen calls return, until the next one */
} Viewer;

static Viewer V;

static void box(MeshBuilder *mb, Vector3 c, Vector3 h, Color col)
{
    mb_box(mb, c, h, (Vector3){ 1, 0, 0 }, (Vector3){ 0, 1, 0 }, (Vector3){ 0, 0, 1 }, col, skin_one(0));
}

static Mesh build_walls(void)
{
    MeshBuilder mb;
    mb_init(&mb);
    const float H = 2.7f, T = 0.25f;
    /* stone courses with a little colour variation */
    for (int row = 0; row < 6; row++) {
        float y0 = row * H / 6.0f, y1 = (row + 1) * H / 6.0f;
        for (int k = 0; k < 9; k++) {
            float x0 = WALL_LEFT + k * 0.92f + (row % 2) * 0.46f - 0.46f, x1 = x0 + 0.92f;
            x0 = fmaxf(x0, WALL_LEFT - T);
            x1 = fminf(x1, ROOM_RIGHT + 0.1f);
            if (x1 <= x0) continue;
            if (x1 > DOOR_X0 && x0 < DOOR_X1 && y0 < 2.0f) {
                if (x0 < DOOR_X0) box(&mb, (Vector3){ (x0 + DOOR_X0) * 0.5f, (y0 + y1) * 0.5f, WALL_BACK - T * 0.5f },
                                      (Vector3){ (DOOR_X0 - x0) * 0.5f - 0.005f, (y1 - y0) * 0.5f - 0.005f, T * 0.5f }, (Color){ 84, 80, 94, 255 });
                if (x1 > DOOR_X1) box(&mb, (Vector3){ (x1 + DOOR_X1) * 0.5f, (y0 + y1) * 0.5f, WALL_BACK - T * 0.5f },
                                      (Vector3){ (x1 - DOOR_X1) * 0.5f - 0.005f, (y1 - y0) * 0.5f - 0.005f, T * 0.5f }, (Color){ 84, 80, 94, 255 });
                continue;
            }
            unsigned char v = (unsigned char)(78 + ((row * 7 + k * 13) % 5) * 4);
            box(&mb, (Vector3){ (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, WALL_BACK - T * 0.5f },
                (Vector3){ (x1 - x0) * 0.5f - 0.005f, (y1 - y0) * 0.5f - 0.005f, T * 0.5f }, (Color){ v, (unsigned char)(v - 4), (unsigned char)(v + 10), 255 });
        }
        for (int k = 0; k < 8; k++) {
            float z0 = WALL_BACK + k * 0.92f + (row % 2) * 0.46f - 0.46f, z1 = z0 + 0.92f;
            z0 = fmaxf(z0, WALL_BACK);
            z1 = fminf(z1, ROOM_FRONT);
            if (z1 <= z0) continue;
            unsigned char v = (unsigned char)(74 + ((row * 5 + k * 11) % 5) * 4);
            box(&mb, (Vector3){ WALL_LEFT - T * 0.5f, (y0 + y1) * 0.5f, (z0 + z1) * 0.5f },
                (Vector3){ T * 0.5f, (y1 - y0) * 0.5f - 0.005f, (z1 - z0) * 0.5f - 0.005f }, (Color){ v, (unsigned char)(v - 4), (unsigned char)(v + 10), 255 });
        }
    }
    /* the door: planks, a frame and a ring */
    const Color wood = { 112, 74, 46, 255 }, dark = { 70, 46, 30, 255 }, iron = { 50, 48, 56, 255 };
    for (int k = 0; k < 4; k++) {
        float w = (DOOR_X1 - DOOR_X0) / 4.0f;
        box(&mb, (Vector3){ DOOR_X0 + w * (k + 0.5f), 1.0f, WALL_BACK - 0.06f }, (Vector3){ w * 0.5f - 0.008f, 1.0f, 0.04f },
            k % 2 ? wood : (Color){ 104, 68, 42, 255 });
    }
    box(&mb, (Vector3){ DOOR_X0 - 0.05f, 1.05f, WALL_BACK }, (Vector3){ 0.06f, 1.05f, 0.06f }, dark);
    box(&mb, (Vector3){ DOOR_X1 + 0.05f, 1.05f, WALL_BACK }, (Vector3){ 0.06f, 1.05f, 0.06f }, dark);
    box(&mb, (Vector3){ (DOOR_X0 + DOOR_X1) * 0.5f, 2.06f, WALL_BACK }, (Vector3){ (DOOR_X1 - DOOR_X0) * 0.5f + 0.11f, 0.06f, 0.06f }, dark);
    for (int k = 0; k < 2; k++)
        box(&mb, (Vector3){ (DOOR_X0 + DOOR_X1) * 0.5f, 0.45f + k * 1.1f, WALL_BACK - 0.005f }, (Vector3){ 0.5f, 0.035f, 0.025f }, iron);
    box(&mb, (Vector3){ DOOR_X1 - 0.2f, 1.0f, WALL_BACK + 0.01f }, (Vector3){ 0.035f, 0.035f, 0.02f }, iron);
    Mesh m = mb_to_mesh(&mb, false);
    mb_free(&mb);
    return m;
}

/* ------------------------------------------------------------------ the people */

static int speaker_index(const char *name)
{
    if (!name || !name[0]) return V.speaker;
    return emote_cast_find_actor(&V.cast, name);   /* -1 (the narrator) for anyone not in the room */
}

static int player_index(void)
{
    for (int i = 0; i < V.cast.actorCount; i++)
        if (V.cast.actors[i].player) return i;
    return -1;
}

#ifndef __EMSCRIPTEN__
static const char *speaker_name(int i) { return i >= 0 && i < V.cast.actorCount ? V.cast.actors[i].name : "Narrator"; }
#endif

/* body=NAME from the n-th entry of a setup line ("" if it has none) */
static void body_of(const char *spec, int n, char *out, int size)
{
    out[0] = 0;
    for (const char *e = spec; e && *e; n--) {
        const char *end = strchr(e, ';');
        int len = end ? (int)(end - e) : (int)strlen(e);
        while (len > 0 && (*e == ' ' || *e == '\t')) e++, len--;
        if (len <= 0) { n++; e = end ? end + 1 : NULL; continue; }   /* an empty entry adds nobody */
        if (n == 0) {
            for (const char *b = e; b < e + len - 5; b++)
                if (!strncmp(b, "body=", 5) && (b == e || b[-1] == ' ')) {
                    int k = 0;
                    for (b += 5; b < e + len && *b != ' ' && k < size - 1; b++) out[k++] = *b;
                    out[k] = 0;
                }
            return;
        }
        e = end ? end + 1 : NULL;
    }
}

/* a description (chargen_desc_read) as a body; false: no generator, or nothing in the text */
/* *seed and *femininity (optional) get what the voice is rolled from */
static bool build_look(const char *text, CharacterParts *p, uint32_t *seed, float *femininity)
{
#ifdef VIEWER_CHARGEN
    CharacterDesc d;
    if (!text || !text[0] || !chargen_desc_read(text, &d)) return false;
    chargen_parts(&d, p);
    if (seed) *seed = d.seed;
    if (femininity) *femininity = d.femininity;
    return true;
#else
    (void)text, (void)p, (void)seed, (void)femininity;
    return false;
#endif
}

/* the n-th line of `lines` (malloc'd, "" past the end) */
static char *nth_line(const char *lines, int n)
{
    const char *l = lines ? lines : "";
    for (; n > 0 && l; n--) {
        l = strchr(l, '\n');
        if (l) l++;
    }
    if (!l) l = "";
    const char *e = strchr(l, '\n');
    size_t len = e ? (size_t)(e - l) : strlen(l);
    if (len && l[len - 1] == '\r') len--;
    char *out = malloc(len + 1);
    memcpy(out, l, len);
    out[len] = 0;
    return out;
}

/* Who's in the room: a cast line as emote_cast_from_spec reads it ("Name [player] [he|she|they]
 * [aliases=a|b]", entries separated by ';', '_' for a space in a name), plus body=you|william|mira.
 * Without a body, the player gets "you", he "william", she "mira", and a second one of a kind the
 * body nobody has yet. `looks`, if given, has a line per person in the same order: a description
 * (chargen_desc_read: "seed=7;race=elf;..."), which the generator builds instead of a saved body;
 * an empty line keeps the saved one. Everyone starts again, standing, and the conversation is
 * forgotten. */
static void setup_people(const char *spec, const char *looks)
{
    for (int i = 0; i < V.people; i++) character_free(&V.chars[i]);
    V.people = 0;

    emote_cast_init(&V.cast);
    emote_cast_from_spec(&V.cast, spec && spec[0] ? spec : DEFAULT_SETUP);
    if (V.cast.actorCount == 0) emote_cast_from_spec(&V.cast, DEFAULT_SETUP);
    if (V.cast.actorCount > MAX_PEOPLE) V.cast.actorCount = MAX_PEOPLE;
    for (int k = 0; k < PROP_KIND_COUNT; k++) {
        const PropInfo *in = prop_info((PropKind)k);
        emote_cast_add_prop(&V.cast, in->name, in->aliases, in->flags & 63u);
    }
    int player = player_index();

    /* bodies: as asked, else by kind, preferring one nobody has yet */
    int body[MAX_PEOPLE], used[BODY_COUNT] = { 0 };
    for (int i = 0; i < V.cast.actorCount; i++) {
        char want[32];
        body[i] = -1;
        body_of(spec && spec[0] ? spec : DEFAULT_SETUP, i, want, sizeof want);
        for (int b = 0; b < BODY_COUNT; b++)
            if (!strcmp(want, BODIES[b])) body[i] = b;
        if (body[i] >= 0) used[body[i]]++;
    }
    for (int i = 0; i < V.cast.actorCount; i++) {
        if (body[i] >= 0) continue;
        const EmoteActorDef *a = &V.cast.actors[i];
        int pref[BODY_COUNT] = { 0, 1, 2 };   /* you, william, mira */
        if (!a->player && a->gender == EMOTE_HE) pref[0] = 1, pref[1] = 0, pref[2] = 2;
        else if (!a->player && a->gender == EMOTE_SHE) pref[0] = 2, pref[1] = 0, pref[2] = 1;
        int pick = pref[0];
        if (used[pick])
            for (int k = 0; k < BODY_COUNT; k++)
                if (!used[pref[k]] && (k < 2 || a->gender == EMOTE_THEY)) { pick = pref[k]; break; }
        body[i] = pick;
        used[pick]++;
    }

    int spot = 0;
    for (int i = 0; i < V.cast.actorCount; i++) {
        Vector3 pos;
        float yaw;
        demo_start(i == player ? 0 : spot++, i == player, player >= 0, &pos, &yaw);
        int b = body[i];
        if (!V.hasBody[b])
            for (int k = 0; k < BODY_COUNT; k++)
                if (V.hasBody[k]) b = k;
        char *lookText = nth_line(looks, i);
        CharacterParts made;
        /* a saved body's voice: from the name, as feminine as the pronoun says */
        const EmoteActorDef *a = &V.cast.actors[i];
        uint32_t seed = 2166136261u;
        for (const char *n = a->name; *n; n++) seed = (seed ^ (unsigned char)*n) * 16777619u;
        float fem = a->gender == EMOTE_SHE ? 0.85f : a->gender == EMOTE_HE ? 0.15f : 0.5f;
        bool built = build_look(lookText, &made, &seed, &fem);
        free(lookText);
        bubbles_set_voice(&V.bubbles, i, seed, fem);
        if (built) {
            character_init_parts(&V.chars[i], &made, pos, yaw);
            character_parts_free(&made);
        } else {
            if (!V.hasBody[b]) break;
            character_init_parts(&V.chars[i], &V.bodies[b], pos, yaw);
        }
        V.people = i + 1;
    }
    V.cast.actorCount = V.people;   /* nobody without a body */

    V.speaker = V.people - 1;   /* the native window's first speaker: the last one set up */
    V.cast.speaker = V.speaker;
    V.cast.listener = -1;
    emote_context_init(&V.ctx);

    emote_stage_init(V.stage, &V.cast);
    emote_stage_set_world(V.stage, (EmoteStageWorld){ NULL, demo_room_wall, demo_room_blocked, demo_room_door });
    for (int i = 0; i < V.people; i++) emote_stage_add_actor(V.stage, i, &V.chars[i]);
    emote_stage_set_voice(V.stage, bubbles_say, &V.bubbles);
    emote_stage_set_narrator(V.stage, bubbles_tell, &V.bubbles);
    for (int i = 0; i < DEMO_PROP_COUNT; i++) {
        const DemoProp *rp = &DEMO_PROPS[i];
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
        emote_stage_add_prop(V.stage, &p);
    }
    bubbles_clear(&V.bubbles);
}

static void viewer_init(void)
{
    memset(&V, 0, sizeof V);
#ifdef __EMSCRIPTEN__
    emote_mods_reload("/", true, NULL);
#else
    emote_mods_reload(GetApplicationDirectory(), true, NULL);
#endif

    for (int b = 0; b < BODY_COUNT; b++) {
        V.hasBody[b] = character_parts_load_named(&V.bodies[b], BODIES[b]);
        if (!V.hasBody[b]) TraceLog(LOG_ERROR, "viewer: can't load data/characters/%s.chr", BODIES[b]);
    }
    V.stage = malloc(sizeof *V.stage);
    bubbles_init(&V.bubbles);
    setup_people(DEFAULT_SETUP, NULL);

    prop_meshes_load(&V.meshes);
    V.floorMesh = render_make_floor(14, 14, 0.6f, 4321u);
    V.wallMesh = build_walls();
    V.shadowMesh = render_make_blob_shadow(0.42f);
    V.lit = render_load_lit_shader();
    V.composite = render_load_composite_shader();
    V.litMat = LoadMaterialDefault();
    V.litMat.shader = V.lit;
    V.plainMat = LoadMaterialDefault();
    V.target = render_target_load(GetScreenWidth(), GetScreenHeight(), SSAA);
    V.outlines = V.target.fbo && rlFramebufferComplete(V.target.fbo);

    V.camYaw = -0.32f;
    V.camPitch = 0.38f;
    V.camDist = 8.6f;
    V.camTarget = (Vector3){ 0.5f, 0.75f, 0.1f };
    V.example = -1;
}

/* ------------------------------------------------------------------ voices */

static float chat_time(void);

#ifdef __EMSCRIPTEN__
/* the page plays them: Module.bonneteerVoice(slot, samples or null, rate, volume), slot -1 all */
EM_JS(void, page_voice, (int slot, const float *samples, int count, int rate, float volume), {
    if (typeof Module.bonneteerVoice !== "function") return;
    const s = samples && count > 0 ? HEAPF32.slice(samples >> 2, (samples >> 2) + count) : null;
    Module.bonneteerVoice(slot, s, rate, volume);
});

static void play_voice(void *user, int slot, const float *samples, int count, int rate, float volume)
{
    (void)user;
    page_voice(slot, samples, count, rate, volume);
}
#else
static void stop_voice(int slot)
{
    if (slot < 0 || slot >= BUBBLES_SLOTS || !V.hasSound[slot]) return;
    StopSound(V.sounds[slot]);
    UnloadSound(V.sounds[slot]);
    V.hasSound[slot] = false;
}

static void play_voice(void *user, int slot, const float *samples, int count, int rate, float volume)
{
    (void)user;
    if (slot < 0) {
        for (int i = 0; i < BUBBLES_SLOTS; i++) stop_voice(i);
        return;
    }
    if (slot >= BUBBLES_SLOTS) return;
    stop_voice(slot);
    if (!samples || count <= 0 || !IsAudioDeviceReady()) return;
    if (chat_time() > 2.0f) return;   /* (a chat played fast: babble that fast is only noise) */
    short *pcm = malloc(sizeof(short) * (size_t)count);
    if (!pcm) return;
    for (int i = 0; i < count; i++) pcm[i] = (short)(Clamp(samples[i], -1.0f, 1.0f) * 32000.0f);
    Wave w = { (unsigned int)count, (unsigned int)rate, 16, 1, pcm };
    V.sounds[slot] = LoadSoundFromWave(w);
    free(pcm);
    V.hasSound[slot] = V.sounds[slot].frameCount > 0;
    if (V.hasSound[slot]) {
        SetSoundVolume(V.sounds[slot], volume);
        PlaySound(V.sounds[slot]);
    }
}
#endif

static void set_voices(bool on)
{
    V.voices = on;
    bubbles_set_sound(&V.bubbles, on ? play_voice : NULL, NULL);
}

/* ------------------------------------------------------------------ the API (the web page calls these) */

/* Who's in the room (see setup_people for the line it takes); everyone starts again. */
VIEWER_API void viewer_setup(const char *spec)
{
    setup_people(spec, NULL);
}

/* The same, with a description per person (a line each, in the spec's order; "" for a saved body). */
VIEWER_API void viewer_setup_looks(const char *spec, const char *looks)
{
    setup_people(spec, looks);
}

/* ---------------------------------------------------------------- the character editor */

static const Vector3 PREVIEW_SPOT = { 0.6f, 0, 1.0f };

/* Shows one person built from a description alone in the room, the camera on them (the stage
 * carries on unseen); "" goes back to the stage. */
VIEWER_API void viewer_preview(const char *text)
{
    if (V.hasPreview) {
        character_free(&V.previewChar);
        V.hasPreview = false;
    }
    CharacterParts p;
    if (!text || !text[0] || !build_look(text, &p, NULL, NULL)) {
        if (V.preview) {
            V.preview = false;
            V.camYaw = V.keepYaw, V.camPitch = V.keepPitch, V.camDist = V.keepDist, V.camTarget = V.keepTarget;
        }
        return;
    }
    if (!V.preview) {
        V.keepYaw = V.camYaw, V.keepPitch = V.camPitch, V.keepDist = V.camDist, V.keepTarget = V.camTarget;
        V.camYaw = -0.25f;
        V.camPitch = 0.12f;
        V.camDist = 3.6f;
        V.camTarget = (Vector3){ PREVIEW_SPOT.x, 0.95f, PREVIEW_SPOT.z };
        V.preview = true;
    }
    character_init_parts(&V.previewChar, &p, PREVIEW_SPOT, V.camYaw + 0.3f);
    character_parts_free(&p);
    V.hasPreview = true;
}

static const char *keep_out(const char *s)
{
    free(V.out);
    size_t n = strlen(s);
    V.out = malloc(n + 1);
    memcpy(V.out, s, n + 1);
    return V.out;
}

/* What an editor can change, as JSON (chargen_desc_schema); "" without the generator. */
VIEWER_API const char *viewer_chargen_schema(void)
{
#ifdef VIEWER_CHARGEN
    return chargen_desc_schema();
#else
    return "";
#endif
}

#ifdef VIEWER_CHARGEN
static const char *desc_text(const CharacterDesc *d)
{
    int n = chargen_desc_write(d, NULL, 0);
    char *buf = malloc((size_t)n + 1);
    chargen_desc_write(d, buf, n + 1);
    const char *r = keep_out(buf);
    free(buf);
    return r;
}
#endif

/* A description written out in full ("seed=7" -> every field); "" if there's nothing in it. */
VIEWER_API const char *viewer_chargen_read(const char *text)
{
#ifdef VIEWER_CHARGEN
    CharacterDesc d;
    if (!chargen_desc_read(text, &d)) return keep_out("");
    return desc_text(&d);
#else
    (void)text;
    return "";
#endif
}

/* The same person in another race and/or outfit (index into the schema's options; -1 keeps it),
 * keeping what was changed by hand. */
VIEWER_API const char *viewer_chargen_restyle(const char *text, int race, int outfit)
{
#ifdef VIEWER_CHARGEN
    CharacterDesc d, r;
    chargen_desc_read(text, &d);
    chargen_desc_restyle(&d, race, outfit, &r);
    return desc_text(&r);
#else
    (void)text, (void)race, (void)outfit;
    return "";
#endif
}

/* A line about a description: "Elf, 1.72 m, mage: robe, sandals, sash". */
VIEWER_API const char *viewer_chargen_summary(const char *text)
{
#ifdef VIEWER_CHARGEN
    CharacterDesc d;
    chargen_desc_read(text, &d);
    char clothes[256], line[400];
    chargen_outfit_summary(&d.outfit, clothes, sizeof clothes);
    snprintf(line, sizeof line, "%s, %.2f m, %s: %s", chargen_race_title(&d), (double)d.height, chargen_outfit_name(d.outfit.kind), clothes);
    return keep_out(line);
#else
    (void)text;
    return "";
#endif
}

/* A description in plain English, naming them `who` (chargen_describe). */
VIEWER_API const char *viewer_chargen_describe(const char *text, const char *who, const char *pronoun)
{
#ifdef VIEWER_CHARGEN
    CharacterDesc d;
    chargen_desc_read(text, &d);
    char line[1024];
    chargen_describe(&d, who, pronoun, line, sizeof line);
    return keep_out(line);
#else
    (void)text, (void)who, (void)pronoun;
    return "";
#endif
}

/* V.script played to its end at once, unseen and unsaid: where everyone ends up, what they hold. */
static void play_instant(void)
{
    emote_stage_play(V.stage, &V.script);
    emote_stage_hush(V.stage);   /* nobody says anything: just where everything ends up */
    /* the bones only: nobody sees the steps, so the meshes aren't skinned until the next frame */
    bool skin[MAX_PEOPLE];
    for (int i = 0; i < V.people; i++) skin[i] = !V.chars[i].noSkin, V.chars[i].noSkin = true;
    float t = 0.0f;
    while (t < 90.0f && emote_stage_busy(V.stage)) emote_stage_update(V.stage, 0.1f), t += 0.1f;
    /* the last group has started, not finished: time for what it does (a sip, then the mug down) */
    for (float settle = 0.0f; settle < 5.0f; settle += 0.1f) emote_stage_update(V.stage, 0.1f);
    for (int i = 0; i < V.people; i++) V.chars[i].noSkin = !skin[i];
    bubbles_clear(&V.bubbles);
}

/* Plays a message, as said by `speaker`: a name set up in the room, or anything else (say
 * "narrator") for a narrator; "" keeps the last. The messages before it are remembered (who "she"
 * is, what's being carried) until the next viewer_setup or viewer_reset. */
VIEWER_API void viewer_play_as(const char *text, const char *speaker, int flags);

VIEWER_API void viewer_play(const char *text, const char *speaker)
{
    viewer_play_as(text, speaker, speaker_index(speaker) < 0 ? VIEWER_TELL : 0);
}

/* The same, with VIEWER_* flags: VIEWER_TELL has the narrator tell the descriptions too (a
 * narrator's message always does), VIEWER_INSTANT plays it to the end at once, unseen and unsaid
 * (catching the room up with a conversation: where everyone is, what they hold, who "she" is). */
VIEWER_API void viewer_play_as(const char *text, const char *speaker, int flags)
{
    V.speaker = speaker_index(speaker);
    V.cast.speaker = V.speaker;
    V.cast.listener = V.speaker < 0 ? player_index() : -1;
    emote_stage_set_cast(V.stage, &V.cast);
    snprintf(V.text, sizeof V.text, "%s", text);
    emote_parse_in(V.text, &V.cast, &V.ctx, &V.script);
    emote_stage_hush(V.stage);
    bubbles_hurry(&V.bubbles);
    if (flags & VIEWER_INSTANT) {
        play_instant();
        return;
    }
    if (V.speaker < 0 || (flags & VIEWER_TELL)) emote_stage_play_told(V.stage, &V.script, V.text);
    else emote_stage_play_text(V.stage, &V.script, V.text);
}

/* A stage direction from whoever is watching, to put right what a message got wrong ("Mira sits
 * next to you", "Brann stands up and walks to the door"): read as narration, "you" being the player,
 * and played at once over whatever was playing. It cuts off the line being said, drops what was
 * still to come and takes over whoever it gives new orders to; nobody tells it. If nothing in it
 * reads as an action or a line, nothing changes. flags: VIEWER_INSTANT as for viewer_play_as (a
 * direction caught up with, after the message it put right). Returns "COMMANDS UNKNOWN": how many
 * commands it gave and how many parts of it weren't understood ("0 0": nothing changed). */
VIEWER_API const char *viewer_direct(const char *text, int flags)
{
    static char out[32];
    static EmoteScript sc;
    EmoteCast cast = V.cast;
    cast.speaker = -1;
    cast.listener = player_index();
    EmoteContext cx = V.ctx;
    emote_parse_in(text ? text : "", &cast, &cx, &sc);
    int unknown = 0;
    bool words = false;
    for (int k = 0; k < sc.clauseCount; k++) {
        unknown += sc.clauses[k].status == ECS_UNKNOWN;
        words |= sc.clauses[k].status == ECS_SPEECH && sc.clauses[k].said;
    }
    snprintf(out, sizeof out, "%d %d", sc.count, unknown);
    if (sc.count == 0 && !words) return out;
    V.speaker = -1;
    V.cast = cast;
    V.ctx = cx;
    V.script = sc;
    snprintf(V.text, sizeof V.text, "%s", text);
    emote_stage_set_cast(V.stage, &V.cast);
    emote_stage_hush(V.stage);
    bubbles_hurry(&V.bubbles);
    if (flags & VIEWER_INSTANT) play_instant();
    else emote_stage_play_text(V.stage, &V.script, V.text);
    return out;
}

/* Settings: "labels" 0 hides the name over each head (and, natively, what they're doing);
 * "voices" 0 makes everyone silent (the words come at a reading pace); "volume" and
 * "narrator_volume" 0..1. Unknown names are ignored. */
VIEWER_API void viewer_option(const char *name, float value)
{
    if (!name) return;
    if (!strcmp(name, "labels")) V.noLabels = value == 0.0f;
    else if (!strcmp(name, "voices")) set_voices(value != 0.0f);
    else if (!strcmp(name, "volume")) V.bubbles.volume = Clamp(value, 0.0f, 1.0f);
    else if (!strcmp(name, "narrator_volume")) V.bubbles.narratorVolume = Clamp(value, 0.0f, 1.0f);
}

/* The page's canvas is this many pixels: the picture and its outline buffers follow. (raylib's own
 * web resizing sizes the picture to the whole browser window, not to the canvas.) */
VIEWER_API void viewer_resize(int width, int height)
{
    if (width < 64 || height < 64 || (width == GetScreenWidth() && height == GetScreenHeight())) return;
    SetWindowSize(width, height);
}

/* 1 while the last message is still being acted out (its steps, its lines). */
VIEWER_API int viewer_busy(void)
{
    return emote_stage_busy(V.stage) || bubbles_busy(&V.bubbles);
}

/* Everyone back where they started, standing; the conversation is forgotten. */
VIEWER_API void viewer_reset(void)
{
    emote_stage_reset(V.stage);
    emote_context_init(&V.ctx);
    bubbles_clear(&V.bubbles);
}

/* Everyone stops and stands up where they are, putting back what they held; whatever two of them
 * were in together is over. Who "she" is is remembered. */
VIEWER_API void viewer_reset_poses(void)
{
    emote_stage_reset_poses(V.stage);
    V.ctx.npos = 0;
    for (int a = 0; a < EMOTE_MAX_ACTORS; a++) {
        V.ctx.pose[a] = EPOSE_STAND;
        V.ctx.poseOn[a] = -1;
    }
    bubbles_clear(&V.bubbles);
}

/* Cuts the lines being said short, so the message's remaining steps play without waiting for its
 * speech (the page has another message waiting). */
VIEWER_API void viewer_hurry(void)
{
    emote_stage_hush(V.stage);
    bubbles_hurry(&V.bubbles);
}

/* 1: stop drawing and moving (the page hid the stage); 0: carry on. */
VIEWER_API void viewer_pause(int paused)
{
#ifdef __EMSCRIPTEN__
    if (paused) emscripten_pause_main_loop();
    else emscripten_resume_main_loop();
#else
    (void)paused;
#endif
}

/* What everyone is doing right now, one line each: "Mira: sit crate, look William, arms crossed". */
VIEWER_API const char *viewer_status(void)
{
    int n = 0;
    V.status[0] = 0;
    for (int i = 0; i < V.stage->actorCount && n < (int)sizeof V.status - 1; i++) {
        char what[512];
        emote_stage_describe(V.stage, i, what, sizeof what);
        n += snprintf(V.status + n, sizeof V.status - (size_t)n, "%s: %s\n", V.cast.actors[V.stage->actors[i].cast].name, what);
    }
    return V.status;
}

/* ------------------------------------------------------------------ input (native) */

static bool chat_on(void);

static void native_input(void)
{
#ifndef __EMSCRIPTEN__
    if (chat_on()) return;   /* the chat's own keys (chat_input) */
    int len = (int)strlen(V.input);
    for (int c = GetCharPressed(); c > 0; c = GetCharPressed()) {
        if (c >= 32 && c < 127 && len < (int)sizeof V.input - 1) {
            V.input[len++] = (char)c;
            V.input[len] = 0;
        }
    }
    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && len > 0) V.input[--len] = 0;
    if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) {
        if (V.input[0]) viewer_play(V.input, speaker_name(V.speaker));
    }
    if (IsKeyPressed(KEY_TAB)) {
        /* each person in turn, then the narrator */
        V.speaker = V.speaker + 1 >= V.people ? -1 : V.speaker + 1;
    }
    if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_DOWN)) {
        if (IsKeyPressed(KEY_UP)) V.example = V.example <= 0 ? EXAMPLE_COUNT - 1 : V.example - 1;
        else V.example = (V.example + 1) % EXAMPLE_COUNT;
        snprintf(V.input, sizeof V.input, "%s", EXAMPLES[V.example].text);
        V.speaker = speaker_index(EXAMPLES[V.example].speaker);
    }
    if (IsKeyPressed(KEY_ESCAPE)) viewer_reset();
#endif
}

static void camera_input(void)
{
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT))
        V.hudPress = chat_on() && GetMousePosition().y >= (float)GetScreenHeight() - 64.0f;
    if ((IsMouseButtonDown(MOUSE_BUTTON_LEFT) || IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) && !V.hudPress) {
        Vector2 md = GetMouseDelta();
        V.camYaw -= md.x * 0.008f;
        V.camPitch = Clamp(V.camPitch + md.y * 0.006f, 0.04f, 1.35f);
    }
    if (IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) {   /* pan: the floor moves with the mouse */
        Vector2 md = GetMouseDelta();
        float k = V.camDist * 0.0016f;
        Vector3 right = { cosf(V.camYaw), 0.0f, -sinf(V.camYaw) };
        Vector3 ahead = { -sinf(V.camYaw), 0.0f, -cosf(V.camYaw) };
        V.camTarget = Vector3Add(V.camTarget, Vector3Add(Vector3Scale(right, -md.x * k), Vector3Scale(ahead, md.y * k)));
        V.camTarget.x = Clamp(V.camTarget.x, -5.0f, 5.0f);   /* not past the room */
        V.camTarget.z = Clamp(V.camTarget.z, -5.0f, 5.0f);
    }
    float wheel = GetMouseWheelMove();
    if (wheel != 0.0f) V.camDist = Clamp(V.camDist * (1.0f - wheel * 0.1f), 2.0f, 16.0f);
}

static Camera3D camera(void)
{
    Camera3D cam = { 0 };
    /* 38 degrees tall at 16:10 or wider; a narrower canvas (a side panel) widens it to keep the
     * same width of room in view, so nobody at the sides falls out of the picture */
    float aspect = (float)GetScreenWidth() / (float)(GetScreenHeight() > 0 ? GetScreenHeight() : 1);
    const float wide = 1.6f, tall = 38.0f * DEG2RAD;
    cam.fovy = aspect >= wide ? 38.0f
             : fminf(2.0f * atanf(tanf(tall * 0.5f) * wide / aspect) * RAD2DEG, 80.0f);
    cam.projection = CAMERA_PERSPECTIVE;
    cam.up = (Vector3){ 0, 1, 0 };
    Vector3 dir = { sinf(V.camYaw) * cosf(V.camPitch), sinf(V.camPitch), cosf(V.camYaw) * cosf(V.camPitch) };
    cam.target = V.camTarget;
    cam.position = Vector3Add(cam.target, Vector3Scale(dir, V.camDist));
    return cam;
}

/* ------------------------------------------------------------------ drawing */

static void draw_scene(Camera3D cam)
{
    render_reset_scene_params(V.lit);
    render_set_view_pos(V.lit, cam.position);
    if (V.outlines) render_gbuffer_writes(true);
    render_set_outlined(V.lit, false);
    render_set_rim(V.lit, false);
    DrawMesh(V.floorMesh, V.litMat, MatrixIdentity());
    render_set_outlined(V.lit, true);
    DrawMesh(V.wallMesh, V.litMat, MatrixIdentity());
    for (int i = 0; i < V.stage->propCount; i++) {
        const EmoteStageProp *p = &V.stage->props[i];
        if ((p->flags & EMOTE_PROP_LID) && p->user == PROP_CHEST) {
            DrawMesh(V.meshes.chestBase, V.litMat, p->xf);
            float k = p->lid * p->lid * (3.0f - 2.0f * p->lid);
            Matrix lid = MatrixMultiply(MatrixRotateX(-k * PROP_LID_SWING), MatrixTranslate(0.0f, PROP_LID_HINGE_Y, PROP_LID_HINGE_Z));
            DrawMesh(V.meshes.chestLid, V.litMat, MatrixMultiply(lid, p->xf));
        } else {
            DrawMesh(V.meshes.m[p->user], V.litMat, p->xf);
        }
    }
    if (V.outlines) render_gbuffer_writes(false);
    for (int i = 0; i < (V.preview ? 0 : V.people); i++) {
        Vector3 p = V.chars[i].position;
        DrawMesh(V.shadowMesh, V.plainMat, MatrixTranslate(p.x, 0.004f, p.z));
    }
    if (V.preview && V.hasPreview) DrawMesh(V.shadowMesh, V.plainMat, MatrixTranslate(PREVIEW_SPOT.x, 0.004f, PREVIEW_SPOT.z));
    if (V.outlines) render_gbuffer_writes(true);
    render_set_rim(V.lit, true);
    /* skirts, capes, shoe tops and the right eye (a mirror of the left) are single sheets, seen
     * from both sides: no culling for the characters (the lit shader turns the normal round) */
    rlDisableBackfaceCulling();
    if (V.preview) {
        if (V.hasPreview) character_draw(&V.previewChar, V.litMat);
    } else {
        for (int i = 0; i < V.people; i++) character_draw(&V.chars[i], V.litMat);
    }
    rlEnableBackfaceCulling();
    if (V.outlines) render_gbuffer_writes(false);
}

static Vector2 head_point(int i, Camera3D cam, bool *visible)
{
    const Character *c = &V.chars[i];
    Matrix xf = character_transform(c);
    Vector3 h = { c->world[BONE_HEAD].m12, c->world[BONE_HEAD].m13, c->world[BONE_HEAD].m14 };
    Vector3 top = Vector3Transform(Vector3Add(h, (Vector3){ 0, 0.36f * c->measure.s, 0 }), xf);
    *visible = Vector3DotProduct(Vector3Subtract(top, cam.position), Vector3Subtract(cam.target, cam.position)) > 0.0f;
    return GetWorldToScreen(top, cam);
}

static void draw_labels(Camera3D cam)
{
    if (V.preview) return;
    Vector2 anchor[BUBBLES_MAX] = { 0 };
    bool shown[BUBBLES_MAX] = { 0 };
    for (int i = 0; i < V.people; i++) {
        bool vis;
        Vector2 sp = head_point(i, cam, &vis);
        if (!vis) continue;
        if (V.noLabels) {   /* a bubble sits over the head */
            if (i < BUBBLES_MAX) anchor[i] = sp, shown[i] = true;
            continue;
        }
        const char *name = V.cast.actors[i].name;
        char what[256];
        what[0] = 0;
        if (!V.noHud) emote_stage_describe(V.stage, i, what, sizeof what);   /* pictures: just the name */
        int nw = MeasureText(name, 18), dw = MeasureText(what, 14);
        int w = (nw > dw ? nw : dw) + 14;
        float h = what[0] ? 40.0f : 22.0f;
        Rectangle r = { sp.x - w * 0.5f, sp.y - 4.0f - h, (float)w, h };
        DrawRectangleRounded(r, 0.3f, 6, Fade(BLACK, 0.5f));
        DrawText(name, (int)(sp.x - nw * 0.5f), (int)r.y + 3, 18, i == V.speaker ? (Color){ 255, 196, 110, 255 } : RAYWHITE);
        if (what[0]) DrawText(what, (int)(sp.x - dw * 0.5f), (int)r.y + 23, 14, (Color){ 190, 186, 204, 255 });
        if (i < BUBBLES_MAX) {
            anchor[i] = (Vector2){ sp.x, r.y - 2.0f };   /* a bubble sits over the name */
            shown[i] = true;
        }
    }
    bubbles_draw(&V.bubbles, anchor, shown, V.people < BUBBLES_MAX ? V.people : BUBBLES_MAX,
                 (Rectangle){ 0, 0, (float)GetScreenWidth(), (float)GetScreenHeight() });
}

/* ------------------------------------------------------------------ a chat played through (native) */

#ifndef __EMSCRIPTEN__
/* a SillyTavern chat (data/<user>/chats/<card>/<chat>.jsonl): a line of JSON per message, after one
 * for the chat itself. Only what playing it takes is read: who, whether it's the user's, the text,
 * and what was put right by hand after it. */
typedef struct ChatFix { char kind; char *text; } ChatFix;   /* 'd' a direction, 'p' everyone stood up, 'r' everyone back */
typedef struct ChatMsg {
    char name[64];
    bool user, flagged;
    char *text;
    ChatFix fix[8];
    int nfix;
} ChatMsg;

static struct {
    ChatMsg *m;
    int n;
    int next;          /* the message to play next */
    int fixNext;       /* the fix of message next-1 to play next (with --fixes) */
    bool fixes, paused;
    int speed;         /* 1 to 4: how much faster than life it plays */
    float idle;
} Chat;

static const char *json_ws(const char *p) { while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++; return p; }

/* a JSON string at p (its opening quote) as UTF-8, malloc'd; *end after its closing quote */
static char *json_str(const char *p, const char **end)
{
    if (*p != '"') { *end = p; return NULL; }
    p++;
    size_t cap = 64, n = 0;
    char *o = malloc(cap);
    while (*p && *p != '"') {
        if (n + 8 >= cap) o = realloc(o, cap *= 2);
        if (*p != '\\') { o[n++] = *p++; continue; }
        p++;
        char e = *p ? *p++ : 0;
        if (e == 'n') o[n++] = '\n';
        else if (e == 't') o[n++] = '\t';
        else if (e == 'r') o[n++] = '\r';
        else if (e == 'b' || e == 'f') o[n++] = ' ';
        else if (e == 'u') {
            unsigned cp = 0;
            for (int i = 0; i < 4 && *p; i++, p++) cp = cp * 16 + (unsigned)(*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10);
            if (cp >= 0xD800 && cp < 0xDC00 && p[0] == '\\' && p[1] == 'u') {
                unsigned lo = 0;
                const char *q = p + 2;
                for (int i = 0; i < 4 && *q; i++, q++) lo = lo * 16 + (unsigned)(*q <= '9' ? *q - '0' : (*q | 32) - 'a' + 10);
                if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p = q; }
            }
            if (cp < 0x80) o[n++] = (char)cp;
            else if (cp < 0x800) { o[n++] = (char)(0xC0 | cp >> 6); o[n++] = (char)(0x80 | (cp & 63)); }
            else if (cp < 0x10000) { o[n++] = (char)(0xE0 | cp >> 12); o[n++] = (char)(0x80 | (cp >> 6 & 63)); o[n++] = (char)(0x80 | (cp & 63)); }
            else { o[n++] = (char)(0xF0 | cp >> 18); o[n++] = (char)(0x80 | (cp >> 12 & 63)); o[n++] = (char)(0x80 | (cp >> 6 & 63)); o[n++] = (char)(0x80 | (cp & 63)); }
        } else if (e) o[n++] = e;
    }
    o[n] = 0;
    *end = *p == '"' ? p + 1 : p;
    return o;
}

/* past the JSON value at p */
static const char *json_skip(const char *p)
{
    p = json_ws(p);
    if (*p == '"') {
        for (p++; *p && *p != '"'; p++)
            if (*p == '\\' && p[1]) p++;
        return *p ? p + 1 : p;
    }
    if (*p == '{' || *p == '[') {
        int depth = 0;
        for (; *p; p++) {
            if (*p == '"') { p = json_skip(p) - 1; continue; }
            if (*p == '{' || *p == '[') depth++;
            else if ((*p == '}' || *p == ']') && --depth == 0) return p + 1;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}

/* the value of `key` in the object at p (its '{'), or NULL */
static const char *json_get(const char *p, const char *key)
{
    p = json_ws(p);
    if (*p != '{') return NULL;
    p++;
    for (;;) {
        p = json_ws(p);
        if (*p != '"') return NULL;
        const char *after;
        char *k = json_str(p, &after);
        p = json_ws(after);
        if (*p != ':') { free(k); return NULL; }
        p = json_ws(p + 1);
        bool hit = k && !strcmp(k, key);
        free(k);
        if (hit) return p;
        p = json_ws(json_skip(p));
        if (*p != ',') return NULL;
        p++;
    }
}

static bool json_true(const char *v) { return v && !strncmp(v, "true", 4); }

/* the text as the plug-in has the stage read it: no hidden reasoning, code or HTML */
static void chat_clean(char *t)
{
    static const char *const HIDDEN[] = { "think", "thinking", "reasoning", NULL };
    for (int h = 0; HIDDEN[h]; h++) {
        char open[24], close[24];
        snprintf(open, sizeof open, "<%s>", HIDDEN[h]);
        snprintf(close, sizeof close, "</%s>", HIDDEN[h]);
        for (char *a; (a = strstr(t, open));) {
            char *b = strstr(a, close);
            if (!b) break;
            b += strlen(close);
            memset(a, ' ', (size_t)(b - a));
        }
    }
    for (char *a; (a = strstr(t, "```"));) {
        char *b = strstr(a + 3, "```");
        if (!b) break;
        memset(a, ' ', (size_t)(b + 3 - a));
    }
    for (char *a = t; (a = strchr(a, '<'));) {
        char *b = strchr(a, '>');
        if (!b) break;
        memset(a, ' ', (size_t)(b + 1 - a));
    }
    for (char *a; (a = strstr(t, "&nbsp;"));) memset(a, ' ', 6);
}

static void chat_fix(ChatMsg *m, const char *f)
{
    if (m->nfix >= 8) return;
    const char *d = json_get(f, "direct");
    if (d && *d == '"') {
        const char *e;
        char *text = json_str(d, &e);
        if (text && text[0]) m->fix[m->nfix++] = (ChatFix){ 'd', text };
        else free(text);
    } else if (json_true(json_get(f, "resetPoses"))) m->fix[m->nfix++] = (ChatFix){ 'p', NULL };
    else if (json_true(json_get(f, "reset"))) m->fix[m->nfix++] = (ChatFix){ 'r', NULL };
}

static bool chat_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "viewer: can't open %s\n", path); return false; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *all = malloc((size_t)size + 1);
    size_t got = fread(all, 1, (size_t)size, f);
    all[got] = 0;
    fclose(f);
    int cap = 64;
    Chat.m = calloc((size_t)cap, sizeof *Chat.m);
    for (char *line = all; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        const char *mes = json_get(line, "mes");
        if (mes && *mes == '"' && !json_true(json_get(line, "is_system"))) {
            if (Chat.n == cap) {
                Chat.m = realloc(Chat.m, sizeof *Chat.m * (size_t)(cap *= 2));
                memset(Chat.m + Chat.n, 0, sizeof *Chat.m * (size_t)(cap - Chat.n));
            }
            ChatMsg *m = &Chat.m[Chat.n++];
            const char *e;
            m->text = json_str(mes, &e);
            chat_clean(m->text);
            m->user = json_true(json_get(line, "is_user"));
            const char *nm = json_get(line, "name");
            char *name = nm && *nm == '"' ? json_str(nm, &e) : NULL;
            snprintf(m->name, sizeof m->name, "%s", name ? name : "narrator");
            free(name);
            const char *extra = json_get(line, "extra");
            if (extra && *extra == '{') {
                m->flagged = json_get(extra, "bonneteer_flag") != NULL;
                const char *fx = json_get(extra, "bonneteer_fixes");
                if (fx && *fx == '[') {
                    const char *p = json_ws(fx + 1);
                    while (*p == '{') {
                        chat_fix(m, p);
                        p = json_ws(json_skip(p));
                        if (*p != ',') break;
                        p = json_ws(p + 1);
                    }
                }
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(all);
    if (Chat.n == 0) fprintf(stderr, "viewer: no messages in %s\n", path);
    return Chat.n > 0;
}

static bool chat_blank(const char *t)
{
    for (; t && *t; t++)
        if (*t != ' ' && *t != '\n' && *t != '\t' && *t != '\r') return false;
    return true;
}

/* message i, as the plug-in plays it: a character's prose told by the narrator as it's acted out,
 * the user's own only acted out */
static void chat_play(int i, int flags)
{
    const ChatMsg *m = &Chat.m[i];
    if (chat_blank(m->text)) return;
    viewer_play_as(m->text, m->name, flags | (m->user ? 0 : VIEWER_TELL));
    if (!(flags & VIEWER_INSTANT)) {
        printf("#%d %s%s%s\n", i + 1, m->name, m->flagged ? "  (flagged)" : "", m->nfix ? "  (put right by hand after it)" : "");
        fflush(stdout);
    }
}

static void chat_play_fix(const ChatFix *f, int flags)
{
    if (f->kind == 'd') viewer_direct(f->text, flags);
    else if (f->kind == 'p') viewer_reset_poses();
    else viewer_reset();
    if (!(flags & VIEWER_INSTANT)) {
        printf("   put right by hand: %s\n", f->kind == 'd' ? f->text : f->kind == 'p' ? "everyone stood up" : "everyone back");
        fflush(stdout);
    }
}

/* everything before message k played at once, unseen; k is next */
static void chat_seek(int k)
{
    if (k < 0) k = 0;
    if (k > Chat.n) k = Chat.n;
    viewer_reset();
    for (int i = 0; i < k; i++) {
        chat_play(i, VIEWER_INSTANT);
        for (int j = 0; Chat.fixes && j < Chat.m[i].nfix; j++) chat_play_fix(&Chat.m[i].fix[j], VIEWER_INSTANT);
    }
    Chat.next = k;
    Chat.fixNext = Chat.fixes && k > 0 ? Chat.m[k - 1].nfix : 0;
    Chat.idle = 1.0f;
}

/* the next thing: the fixes after the last message (with --fixes), then the next message */
static void chat_step(void)
{
    if (Chat.fixes && Chat.next > 0 && Chat.fixNext < Chat.m[Chat.next - 1].nfix) {
        chat_play_fix(&Chat.m[Chat.next - 1].fix[Chat.fixNext++], 0);
        return;
    }
    if (Chat.next >= Chat.n) return;
    chat_play(Chat.next++, 0);
    Chat.fixNext = 0;
}

/* the buttons at the bottom right: back one, pause / play, faster, next */
enum { CB_BACK, CB_PAUSE, CB_FASTER, CB_NEXT, CB_COUNT };

static Rectangle chat_button(int b, int sw, int sh)
{
    static const float W[CB_COUNT] = { 40, 40, 64, 40 };
    float x = (float)sw - 14.0f;
    for (int i = CB_COUNT - 1; i >= b; i--) x -= W[i] + (i < CB_COUNT - 1 ? 6.0f : 0.0f);
    return (Rectangle){ x, (float)sh - 56.0f, W[b], 40.0f };
}

static void chat_back(void)
{
    chat_seek(Chat.next - 2);
    Chat.idle = 1.0f;
    Chat.paused = false;
}

static void chat_next(void)
{
    viewer_hurry();
    chat_step();
    Chat.idle = 0.0f;
    Chat.paused = false;
}

static void chat_faster(void)
{
    Chat.speed = Chat.speed >= 8 ? 1 : Chat.speed * 2;   /* (the same play, in more of its 1/20 s steps a frame: nothing skipped) */
}

static void chat_input(float dt)
{
    int sw = GetScreenWidth(), sh = GetScreenHeight();
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        Vector2 at = GetMousePosition();
        V.hudPress = at.y >= (float)sh - 64.0f;
        for (int b = 0; b < CB_COUNT; b++) {
            if (!CheckCollisionPointRec(at, chat_button(b, sw, sh))) continue;
            if (b == CB_BACK) chat_back();
            else if (b == CB_PAUSE) Chat.paused = !Chat.paused;
            else if (b == CB_FASTER) chat_faster();
            else {
                chat_next();
                return;
            }
        }
    }
    if (IsKeyPressed(KEY_SPACE)) Chat.paused = !Chat.paused;
    if (IsKeyPressed(KEY_F)) chat_faster();
    if (IsKeyPressed(KEY_ESCAPE)) chat_seek(0);
    if (IsKeyPressed(KEY_LEFT)) chat_back();
    if (IsKeyPressed(KEY_RIGHT)) {
        chat_next();
        return;
    }
    if (Chat.paused) return;
    Chat.idle = viewer_busy() ? 0.0f : Chat.idle + dt * (float)Chat.speed;
    if (Chat.idle > 1.0f) {
        chat_step();
        Chat.idle = 0.0f;
    }
}

static void chat_hud(int sw, int sh)
{
    char line[200];
    const ChatMsg *m = Chat.next > 0 ? &Chat.m[Chat.next - 1] : NULL;
    snprintf(line, sizeof line, "message %d of %d%s%s%s%s", Chat.next, Chat.n, m ? ": " : "", m ? m->name : "",
             m && m->flagged ? "   (flagged)" : "", Chat.paused ? "   PAUSED" : Chat.next >= Chat.n && !viewer_busy() ? "   (the end)" : "");
    DrawText(line, 14, sh - 52, 20, RAYWHITE);
    DrawText(Chat.fixes ? "Right: next   Left: back one   Space: pause   F: faster   Esc: from the start   (with the fixes made by hand)"
                        : "Right: next   Left: back one   Space: pause   F: faster   Esc: from the start   drag/wheel: camera",
             14, sh - 24, 14, (Color){ 150, 146, 166, 255 });

    Vector2 mouse = GetMousePosition();
    const Color ink = RAYWHITE, lit = (Color){ 255, 196, 110, 255 };
    for (int b = 0; b < CB_COUNT; b++) {
        Rectangle r = chat_button(b, sw, sh);
        bool hover = CheckCollisionPointRec(mouse, r);
        bool on = (b == CB_PAUSE && Chat.paused) || (b == CB_FASTER && Chat.speed > 1);
        DrawRectangleRounded(r, 0.25f, 6, hover ? (Color){ 74, 68, 92, 255 } : (Color){ 46, 42, 58, 255 });
        if (on) DrawRectangleRoundedLinesEx(r, 0.25f, 6, 1.5f, lit);
        Color c = on ? lit : ink;
        float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
        switch (b) {
        case CB_BACK:      /* |< */
            DrawRectangle((int)(cx - 8), (int)(cy - 8), 3, 16, c);
            DrawTriangle((Vector2){ cx + 7, cy - 8 }, (Vector2){ cx - 4, cy }, (Vector2){ cx + 7, cy + 8 }, c);
            break;
        case CB_PAUSE:     /* || while playing, > while paused */
            if (Chat.paused) DrawTriangle((Vector2){ cx - 5, cy - 9 }, (Vector2){ cx - 5, cy + 9 }, (Vector2){ cx + 8, cy }, c);
            else {
                DrawRectangle((int)(cx - 7), (int)(cy - 8), 5, 16, c);
                DrawRectangle((int)(cx + 2), (int)(cy - 8), 5, 16, c);
            }
            break;
        case CB_FASTER: {  /* >> and how fast */
            float x0 = r.x + 10;
            DrawTriangle((Vector2){ x0, cy - 7 }, (Vector2){ x0, cy + 7 }, (Vector2){ x0 + 9, cy }, c);
            DrawTriangle((Vector2){ x0 + 9, cy - 7 }, (Vector2){ x0 + 9, cy + 7 }, (Vector2){ x0 + 18, cy }, c);
            DrawText(TextFormat("%dx", Chat.speed), (int)(x0 + 24), (int)(cy - 9), 18, c);
            break;
        }
        default:           /* >| */
            DrawTriangle((Vector2){ cx - 7, cy - 8 }, (Vector2){ cx - 7, cy + 8 }, (Vector2){ cx + 4, cy }, c);
            DrawRectangle((int)(cx + 5), (int)(cy - 8), 3, 16, c);
            break;
        }
    }
}
#endif

/* how fast time goes: a chat played faster, or stopped */
static float chat_time(void)
{
#ifndef __EMSCRIPTEN__
    if (Chat.n > 0) return Chat.paused ? 0.0f : (float)Chat.speed;
#endif
    return 1.0f;
}

static bool chat_on(void)
{
#ifndef __EMSCRIPTEN__
    return Chat.n > 0;
#else
    return false;
#endif
}

static void draw_hud(void)
{
#ifndef __EMSCRIPTEN__
    if (V.noHud) return;
    int sw = GetScreenWidth(), sh = GetScreenHeight();
    DrawRectangle(0, sh - 64, sw, 64, (Color){ 22, 20, 28, 236 });
    if (Chat.n > 0) {
        chat_hud(sw, sh);
        return;
    }
    char who[64];
    snprintf(who, sizeof who, "%s:", speaker_name(V.speaker));
    DrawText(who, 14, sh - 52, 20, (Color){ 255, 196, 110, 255 });
    int x = 24 + MeasureText(who, 20);
    DrawText(V.input, x, sh - 52, 20, RAYWHITE);
    if (((int)(GetTime() * 2.0)) % 2 == 0) DrawText("_", x + MeasureText(V.input, 20) + 2, sh - 52, 20, RAYWHITE);
    DrawText("Enter: play   Tab: who speaks   Up/Down: examples   drag/middle-drag/wheel: camera   Esc: reset",
             14, sh - 24, 14, (Color){ 150, 146, 166, 255 });
#endif
}

static void frame(void)
{
    /* the stage steps at most 1/20 s at a time, so a slow frame (a slow GPU, a background tab)
     * is played as several steps rather than slowing everything down; past half a second
     * the time is dropped (the tab was asleep) */
    float dt = V.fixedDt > 0.0f ? V.fixedDt : fminf(GetFrameTime(), 0.5f);
    native_input();
    camera_input();
    /* (a chat played faster or paused: the stage and what's said, not the camera) */
    float play = dt * chat_time();
    for (float left = play; left > 0.0f; left -= 1.0f / 20.0f) emote_stage_update(V.stage, fminf(left, 1.0f / 20.0f));
    if (V.preview && V.hasPreview) character_update(&V.previewChar, dt, false);
    bubbles_update(&V.bubbles, play);

    if (IsWindowResized() && V.target.fbo) {
        render_target_unload(&V.target);
        V.target = render_target_load(GetScreenWidth(), GetScreenHeight(), SSAA);
        V.outlines = V.target.fbo && rlFramebufferComplete(V.target.fbo);
    }

    Camera3D cam = camera();
    if (V.outlines) {
        render_target_begin(&V.target, RENDER_BG_COLOR);
        BeginMode3D(cam);
        draw_scene(cam);
        EndMode3D();
        render_target_end();
    }
    BeginDrawing();
    ClearBackground(RENDER_BG_COLOR);
    if (V.outlines) {
        render_composite(&V.target, V.composite, 0.035f);
    } else {
        BeginMode3D(cam);
        draw_scene(cam);
        EndMode3D();
    }
    draw_labels(cam);
    draw_hud();
    EndDrawing();
}

int main(int argc, char **argv)
{
    const char *play[8] = { 0 }, *speaker[8] = { 0 }, *shot = NULL, *camArg = NULL, *setup = NULL, *looks = NULL,
               *preview = NULL, *chat = NULL;
    int nplay = 0, chatFrom = 1;
    bool chatFixes = false;
    float shotAfter = 3.0f, record = 0.0f, fps = 15.0f;
    bool mute = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--play") && i + 1 < argc && nplay < 8) play[nplay++] = argv[++i];
        else if (!strcmp(argv[i], "--as") && i + 1 < argc) speaker[nplay > 0 ? nplay - 1 : 0] = argv[++i];
        else if (!strcmp(argv[i], "--record") && i + 1 < argc) record = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc) fps = fmaxf(1.0f, (float)atof(argv[++i]));
        else if (!strcmp(argv[i], "--setup") && i + 1 < argc) setup = argv[++i];
        else if (!strcmp(argv[i], "--looks") && i + 1 < argc) looks = argv[++i];
        else if (!strcmp(argv[i], "--preview") && i + 1 < argc) preview = argv[++i];
        else if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--after") && i + 1 < argc) shotAfter = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--camera") && i + 1 < argc) camArg = argv[++i];
        else if (!strcmp(argv[i], "--mute")) mute = true;
        else if (!strcmp(argv[i], "--chat") && i + 1 < argc) chat = argv[++i];
        else if (!strcmp(argv[i], "--from") && i + 1 < argc) chatFrom = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--fixes")) chatFixes = true;
    }
#ifdef __EMSCRIPTEN__
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);   /* the page sizes it: viewer_resize() */
#else
    /* --screenshot: the picture is all it's for, so no window is shown */
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT | (shot ? FLAG_WINDOW_HIDDEN : 0));
#endif
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(1280, 720, "bonneteer");
    SetExitKey(KEY_NULL);
    viewer_init();
    V.noHud = shot != NULL || record > 0.0f;
#ifdef __EMSCRIPTEN__
    set_voices(true);   /* the page plays them, if it wants to */
#else
    if (!V.noHud && !mute) {
        InitAudioDevice();
        set_voices(IsAudioDeviceReady());
    }
#endif
    if (record > 0.0f) V.fixedDt = 1.0f / fps;
    if (setup || looks) {
        /* --looks: '|' between people on the command line */
        char *l = NULL;
        if (looks) {
            l = malloc(strlen(looks) + 1);
            strcpy(l, looks);
            for (char *c = l; *c; c++)
                if (*c == '|') *c = '\n';
        }
        viewer_setup_looks(setup ? setup : DEFAULT_SETUP, l);
        free(l);
    }
    if (preview) viewer_preview(preview);
    /* --camera YAW,PITCH,DIST[,X,Y,Z]: degrees, metres; where it looks from, and at */
    if (camArg) {
        float yaw, pitch, dist, x = V.camTarget.x, y = V.camTarget.y, z = V.camTarget.z;
        if (sscanf(camArg, "%f,%f,%f,%f,%f,%f", &yaw, &pitch, &dist, &x, &y, &z) >= 3) {
            V.camYaw = yaw * DEG2RAD;
            V.camPitch = pitch * DEG2RAD;
            V.camDist = dist;
            V.camTarget = (Vector3){ x, y, z };
        }
    }
#ifndef __EMSCRIPTEN__
    if (chat && chat_load(chat)) {
        Chat.fixes = chatFixes;
        Chat.speed = 1;
        chat_seek(chatFrom - 1);
    }
#else
    (void)chat;
    (void)chatFrom;
    (void)chatFixes;
#endif
    int next = 0;               /* --play lines wait for the one before to finish, and a breath */
    float idle = 0.0f;
    if (nplay > 0) viewer_play(play[next], speaker[next] ? speaker[next] : "Mira"), next++;
#ifdef __EMSCRIPTEN__
    (void)mute;
    (void)shot;
    (void)shotAfter;
    (void)record;
    (void)next;
    (void)idle;
    emscripten_set_main_loop(frame, 0, 1);
#else
    SetTargetFPS(60);
    double start = GetTime();
    int frames = 0;
    if (record > 0.0f) SetTargetFPS(0);
    while (!WindowShouldClose()) {
        frame();
        if (Chat.n > 0) chat_input(V.fixedDt > 0.0f ? V.fixedDt : GetFrameTime());
        if (next < nplay) {
            idle = viewer_busy() ? 0.0f : idle + (V.fixedDt > 0.0f ? V.fixedDt : GetFrameTime());
            if (idle > 0.6f) {
                viewer_play(play[next], speaker[next] ? speaker[next] : "Mira");
                next++;
                idle = 0.0f;
            }
        }
        if (record > 0.0f) {
            TakeScreenshot(TextFormat("frame_%04d.png", ++frames));
            if (frames >= (int)(record * fps)) break;
            continue;
        }
        /* --screenshot FILE: a picture after a few seconds, then quit (for the docs) */
        if (shot && GetTime() - start > shotAfter) {
            TakeScreenshot(shot);
            break;
        }
    }
    for (int i = 0; i < V.people; i++) character_free(&V.chars[i]);
    for (int b = 0; b < BODY_COUNT; b++)
        if (V.hasBody[b]) character_parts_free(&V.bodies[b]);
    prop_meshes_unload(&V.meshes);
    free(V.stage);
    if (V.voices) {
        bubbles_set_sound(&V.bubbles, NULL, NULL);
        CloseAudioDevice();
    }
    CloseWindow();
#endif
    return 0;
}
