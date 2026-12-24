/* emote_format.c - EmoteCmds as text and back:
 *
 *     [1] Mira wave t=William once
 *     [1] Mira look t=William hold +
 *     [2] Mira place eff=hand.r t=William.shoulder hold
 *     [3] Mira express smile i=0.6 once
 *     [3] Mira arms crossed hold
 *     [4] William give t=Mira obj=mug once
 *
 * Keys: t= target, obj= the thing handed over or put down, eff= what does it, rel= where to go
 * relative to the target, axis= which way something shakes, i= intensity, spd= speed, near= how close
 * a move gets to the person (m, for a 1.7 m body), n= how many
 * times. Targets are an actor ("William", "William.shoulder.l"), a prop ("crate"), a surface ("wall")
 * or a direction ("dir:up"). Names with spaces are written with underscores.
 */
#include "emote/emote.h"
#include "emote/emote_vocab.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const ACTION_NAMES[EA_COUNT] = {
    "none", "look", "glance", "look_away", "turn", "turn_away", "nod", "shake_head", "tilt_head", "lower_head",
    "raise_head", "express", "wave", "point", "beckon", "shrug", "bow", "curtsy", "salute", "clap", "facepalm",
    "cheer", "raise_hand", "sigh", "laugh", "flinch", "tremble", "stretch", "stomp", "tap_foot", "think",
    "scratch_head", "arms", "offer_hand", "fist", "jump", "sway", "drink", "place", "touch", "pat", "stroke",
    "hold", "shake", "push", "pull", "hug", "poke", "strike", "kick", "handshake", "give", "release", "knock",
    "kiss", "open", "close", "throw", "pour", "stand", "sit", "kneel", "crouch", "lie", "crawl", "lean", "slump", "cower", "move", "approach", "retreat",
    "pace", "circle", "tempo", "sex", "piece", "behaviour",
};
static const char *const EXPR_NAMES[EE_COUNT] = {
    "neutral", "smile", "grin", "laugh", "smirk", "frown", "angry", "sad", "surprised", "scared", "disgust",
    "blush", "narrow", "wide", "brow", "closed", "wink", "eyeroll", "pout", "pain",
    "bite_lip", "tongue", "lick_lips",
};
static const char *const ARMS_NAMES[EAR_COUNT] = {
    "crossed", "hips", "behind", "clasped", "heart", "hilt", "raised", "spread", "fists", "hug_self", "cover_face",
};
static const char *const PART_NAMES[EP_COUNT] = {
    "none", "body", "head", "face", "hair", "forehead", "cheek", "chin", "ear", "mouth", "eyes", "neck",
    "shoulder", "arm", "elbow", "forearm", "hand", "fist", "finger", "chest", "back", "stomach", "waist", "hip",
    "leg", "knee", "foot", "lap", "groin", "rear",
};
static const char *const DIR_NAMES[ED_COUNT] = {
    "none", "up", "down", "away", "forward", "back", "left", "right", "around", "closer", "aside", "middle",
};
static const char *const SURFACE_NAMES[EMS_COUNT] = { "none", "wall", "floor", "door", "ceiling", "window" };
static const char *const REL_NAMES[EREL_COUNT] = {
    "none", "to", "next_to", "behind", "front", "away", "around", "between", "past", "on", "against", "down",
    "up",
};
static const char *const AXIS_NAMES[EX_COUNT] = { "none", "fwd_back", "side", "up_down" };
static const char *const MODE_NAMES[] = { "once", "hold", "loop", "stop" };

const char *emote_action_name(int a) { return a >= 0 && a < EA_COUNT ? ACTION_NAMES[a] : NULL; }

const char *emote_cmd_action_name(const EmoteCmd *c)
{
    if (c->action == EA_PIECE) {
        const EmotePiece *p = emote_piece_get(c->ext);
        return p ? p->name : "piece?";
    }
    if (c->action == EA_BEHAVIOUR) {
        const EmoteBehaviour *b = emote_behaviour_get(c->ext);
        return b ? b->name : "behaviour?";
    }
    return emote_action_name(c->action) ? emote_action_name(c->action) : "?";
}
const char *emote_expr_name(int e) { return e >= 0 && e < EE_COUNT ? EXPR_NAMES[e] : NULL; }
const char *emote_arms_name(int a) { return a >= 0 && a < EAR_COUNT ? ARMS_NAMES[a] : NULL; }
const char *emote_part_name(int p) { return p >= 0 && p < EP_COUNT ? PART_NAMES[p] : NULL; }
const char *emote_dir_name(int d) { return d >= 0 && d < ED_COUNT ? DIR_NAMES[d] : NULL; }
const char *emote_surface_name(int s) { return s >= 0 && s < EMS_COUNT ? SURFACE_NAMES[s] : NULL; }
const char *emote_rel_name(int r) { return r >= 0 && r < EREL_COUNT ? REL_NAMES[r] : NULL; }
const char *emote_axis_name(int x) { return x >= 0 && x < EX_COUNT ? AXIS_NAMES[x] : NULL; }
const char *emote_mode_name(int m) { return m >= 0 && m < 4 ? MODE_NAMES[m] : NULL; }

EmoteMode emote_action_default_mode(EmoteAction a)
{
    switch (a) {
    case EA_LOOK: case EA_LOOK_AWAY: case EA_TURN: case EA_TURN_AWAY: case EA_LOWER_HEAD: case EA_RAISE_HEAD:
    case EA_ARMS: case EA_PLACE: case EA_HOLD: case EA_STAND: case EA_SIT: case EA_KNEEL: case EA_CROUCH:
    case EA_LIE: case EA_CRAWL: case EA_LEAN: case EA_SLUMP: case EA_COWER: case EA_MOVE:
        return EM_HOLD;
    case EA_TREMBLE: case EA_TAP_FOOT: case EA_SWAY: case EA_PACE:
        return EM_LOOP;
    default:
        return EM_ONCE;
    }
}

/* ------------------------------------------------------------------ writing */

typedef struct Out { char *buf; int size, len; } Out;

static void put(Out *o, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int room = o->size - o->len;
    int n = vsnprintf(room > 0 ? o->buf + o->len : NULL, room > 0 ? (size_t)room : 0, fmt, ap);
    va_end(ap);
    if (n > 0) o->len += n;
    if (o->len > o->size - 1 && o->size > 0) o->len = o->size - 1;
}

static void put_name(Out *o, const char *name)
{
    char b[64];
    int k = 0;
    for (int i = 0; name[i] && k < 63; i++) b[k++] = name[i] == ' ' ? '_' : name[i];
    b[k] = 0;
    put(o, "%s", b[0] ? b : "?");
}

static const char *side_name(EmoteSide s)
{
    switch (s) {
    case ES_LEFT: return "l";
    case ES_RIGHT: return "r";
    case ES_BOTH: return "both";
    default: return NULL;
    }
}

static void put_ref(Out *o, const EmoteRef *r, const EmoteCast *cast)
{
    switch (r->kind) {
    case ER_ACTOR:
        if (r->id >= 0 && r->id < cast->actorCount) put_name(o, cast->actors[r->id].name);
        else put(o, "actor%d", r->id);
        if (r->part) put(o, ".%s", PART_NAMES[r->part]);
        if (side_name(r->side)) put(o, "%s%s", r->part ? "." : ".body.", side_name(r->side));
        break;
    case ER_PROP:
        if (r->id >= 0 && r->id < cast->propCount) put_name(o, cast->props[r->id].name);
        else put(o, "prop%d", r->id);
        if (r->other) put(o, ".other");
        break;
    case ER_SURFACE: put(o, "%s", emote_surface_name(r->id) ? emote_surface_name(r->id) : "?"); break;
    case ER_DIR: put(o, "dir:%s", emote_dir_name(r->id) ? emote_dir_name(r->id) : "?"); break;
    default: put(o, "?"); break;
    }
}

static void put_float(Out *o, const char *key, float v)
{
    if (fabsf(v - 1.0f) < 0.01f) return;
    char b[16];
    snprintf(b, sizeof b, "%.2f", v);
    int l = (int)strlen(b);
    while (l > 0 && b[l - 1] == '0') b[--l] = 0;
    if (l > 0 && b[l - 1] == '.') b[--l] = 0;
    put(o, " %s=%s", key, b);
}

int emote_format_cmd(const EmoteCmd *c, const EmoteCast *cast, char *buf, int size)
{
    Out o = { buf, size, 0 };
    if (size > 0) buf[0] = 0;
    if (c->actor >= 0 && c->actor < cast->actorCount) put_name(&o, cast->actors[c->actor].name);
    else put(&o, "?");
    put(&o, " %s", emote_cmd_action_name(c));
    if (c->action == EA_EXPRESS) put(&o, " %s", emote_expr_name(c->expr) ? emote_expr_name(c->expr) : "?");
    if (c->action == EA_ARMS) put(&o, " %s", emote_arms_name(c->arms) ? emote_arms_name(c->arms) : "?");
    if (c->eff) {
        put(&o, " eff=%s", PART_NAMES[c->eff]);
        if (side_name(c->effSide)) put(&o, ".%s", side_name(c->effSide));
    } else if (side_name(c->effSide)) {
        put(&o, " side=%s", side_name(c->effSide));
    }
    if (c->target.kind) { put(&o, " t="); put_ref(&o, &c->target, cast); }
    if (c->obj.kind) { put(&o, " obj="); put_ref(&o, &c->obj, cast); }
    if (c->rel) put(&o, " rel=%s", REL_NAMES[c->rel]);
    if (c->axis) put(&o, " axis=%s", AXIS_NAMES[c->axis]);
    put_float(&o, "i", c->intensity);
    put_float(&o, "spd", c->speed);
    if (c->near > 0) put_float(&o, "near", c->near);
    if (c->count) put(&o, " n=%d", c->count);
    put(&o, " %s", emote_mode_name(c->mode) ? emote_mode_name(c->mode) : "?");
    if (c->implied) put(&o, " +");
    return o.len;
}

int emote_format(const EmoteScript *s, const EmoteCast *cast, char *buf, int size)
{
    Out o = { buf, size, 0 };
    if (size > 0) buf[0] = 0;
    for (int i = 0; i < s->count; i++) {
        put(&o, "[%d] ", s->cmds[i].group + 1);
        if (o.len < size) o.len += emote_format_cmd(&s->cmds[i], cast, buf + o.len, size - o.len);
        put(&o, "\n");
    }
    return o.len;
}

/* ------------------------------------------------------------------ reading */

static int find_name(const char *const *names, int count, const char *w)
{
    for (int i = 0; i < count; i++)
        if (names[i] && !strcmp(names[i], w)) return i;
    return -1;
}

static EmoteSide side_of(const char *w)
{
    if (!strcmp(w, "l") || !strcmp(w, "left")) return ES_LEFT;
    if (!strcmp(w, "r") || !strcmp(w, "right")) return ES_RIGHT;
    if (!strcmp(w, "both")) return ES_BOTH;
    return ES_ANY;
}

static void lower(char *s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }

static bool read_ref(const char *v, const EmoteCast *cast, EmoteRef *r)
{
    memset(r, 0, sizeof *r);
    char b[96];
    snprintf(b, sizeof b, "%s", v);
    if (!strncmp(b, "dir:", 4)) {
        char *d = b + 4;
        lower(d);
        int i = find_name(DIR_NAMES, ED_COUNT, d);
        if (i <= 0) return false;
        r->kind = ER_DIR;
        r->id = i;
        return true;
    }
    char *parts[4] = { b, NULL, NULL, NULL };
    int np = 1;
    for (char *p = b; *p && np < 4; p++)
        if (*p == '.') { *p = 0; parts[np++] = p + 1; }
    for (char *p = parts[0]; *p; p++)
        if (*p == '_') *p = ' ';
    int a = emote_cast_find_actor(cast, parts[0]);
    if (a >= 0) {
        r->kind = ER_ACTOR;
        r->id = a;
        for (int i = 1; i < np; i++) {
            lower(parts[i]);
            int pi = find_name(PART_NAMES, EP_COUNT, parts[i]);
            if (pi > 0) r->part = (EmotePart)pi;
            else if (side_of(parts[i])) r->side = side_of(parts[i]);
        }
        return true;
    }
    int p = emote_cast_find_prop(cast, parts[0]);
    if (p >= 0) {
        r->kind = ER_PROP;
        r->id = p;
        for (int i = 1; i < np; i++) {
            lower(parts[i]);
            if (!strcmp(parts[i], "other")) r->other = true;
        }
        return true;
    }
    lower(parts[0]);
    int s = find_name(SURFACE_NAMES, EMS_COUNT, parts[0]);
    if (s > 0) {
        r->kind = ER_SURFACE;
        r->id = s;
        return true;
    }
    int d = find_name(DIR_NAMES, ED_COUNT, parts[0]);
    if (d > 0) {
        r->kind = ER_DIR;
        r->id = d;
        return true;
    }
    return false;
}

static bool read_line(char *line, const EmoteCast *cast, EmoteCmd *c, int *group, bool *join)
{
    char *w[24];
    int n = 0;
    for (char *s = strtok(line, " \t\r"); s && n < 24; s = strtok(NULL, " \t\r")) w[n++] = s;
    if (!n) return false;
    int i = 0;
    *group = -1;
    *join = false;
    if (w[0][0] == '[') {
        *group = atoi(w[0] + 1) - 1;
        i++;
    } else if (!strcmp(w[0], "&")) {
        *join = true;
        i++;
    } else if (w[0][0] == '&') {
        *join = true;
        w[0]++;
    }
    if (i + 1 >= n) return false;
    memset(c, 0, sizeof *c);
    c->intensity = 1;
    c->speed = 1;
    c->clause = -1;
    char name[64];
    snprintf(name, sizeof name, "%s", w[i]);
    for (char *p = name; *p; p++)
        if (*p == '_') *p = ' ';
    c->actor = emote_cast_find_actor(cast, name);
    if (c->actor < 0) return false;
    char act[48];
    snprintf(act, sizeof act, "%s", w[i + 1]);
    lower(act);
    int a = find_name(ACTION_NAMES, EA_PIECE, act);   /* the built-in actions */
    if (a > 0) {
        c->action = (EmoteAction)a;
        c->mode = emote_action_default_mode(c->action);
    } else if ((a = emote_piece_find(act)) >= 0) {
        c->action = EA_PIECE;
        c->ext = a;
        c->mode = emote_piece_get(a)->mode;
    } else if ((a = emote_behaviour_find(act)) >= 0) {
        c->action = EA_BEHAVIOUR;
        c->ext = a;
        c->mode = EM_ONCE;
    } else {
        return false;
    }
    for (int k = i + 2; k < n; k++) {
        char *t = w[k];
        char *eq = strchr(t, '=');
        if (!strcmp(t, "+")) { c->implied = true; continue; }
        if (!eq) {
            char lw[48];
            snprintf(lw, sizeof lw, "%s", t);
            lower(lw);
            int m = find_name(MODE_NAMES, 4, lw);
            if (m >= 0) { c->mode = (EmoteMode)m; continue; }
            if (c->action == EA_EXPRESS) {
                int e = find_name(EXPR_NAMES, EE_COUNT, lw);
                if (e >= 0) { c->expr = e; continue; }
            }
            if (c->action == EA_ARMS) {
                int e = find_name(ARMS_NAMES, EAR_COUNT, lw);
                if (e >= 0) { c->arms = e; continue; }
            }
            continue;
        }
        *eq = 0;
        const char *key = t, *val = eq + 1;
        if (!strcmp(key, "t")) read_ref(val, cast, &c->target);
        else if (!strcmp(key, "obj")) read_ref(val, cast, &c->obj);
        else if (!strcmp(key, "eff")) {
            char b[48];
            snprintf(b, sizeof b, "%s", val);
            lower(b);
            char *dot = strchr(b, '.');
            if (dot) { *dot = 0; c->effSide = side_of(dot + 1); }
            int p = find_name(PART_NAMES, EP_COUNT, b);
            if (p > 0) c->eff = (EmotePart)p;
        } else if (!strcmp(key, "side")) c->effSide = side_of(val);
        else if (!strcmp(key, "rel")) { int r = find_name(REL_NAMES, EREL_COUNT, val); if (r > 0) c->rel = (EmoteRel)r; }
        else if (!strcmp(key, "axis")) { int r = find_name(AXIS_NAMES, EX_COUNT, val); if (r > 0) c->axis = (EmoteAxis)r; }
        else if (!strcmp(key, "i")) c->intensity = (float)atof(val);
        else if (!strcmp(key, "spd")) c->speed = (float)atof(val);
        else if (!strcmp(key, "near")) c->near = (float)atof(val);
        else if (!strcmp(key, "n")) c->count = atoi(val);
        else if (!strcmp(key, "expr")) { int e = find_name(EXPR_NAMES, EE_COUNT, val); if (e >= 0) c->expr = e; }
        else if (!strcmp(key, "arms")) { int e = find_name(ARMS_NAMES, EAR_COUNT, val); if (e >= 0) c->arms = e; }
        else if (!strcmp(key, "mode")) { int m = find_name(MODE_NAMES, 4, val); if (m >= 0) c->mode = (EmoteMode)m; }
    }
    if (c->intensity <= 0) c->intensity = 1;
    if (c->speed <= 0) c->speed = 1;
    return true;
}

int emote_parse_commands(const char *text, const EmoteCast *cast, EmoteScript *out)
{
    memset(out, 0, sizeof *out);
    if (!text) return 0;
    emote_vocab_ensure();
    int lastGroup = -1, read = 0;
    const char *s = text;
    while (*s) {
        const char *e = strchr(s, '\n');
        int len = e ? (int)(e - s) : (int)strlen(s);
        char line[512];
        snprintf(line, sizeof line, "%.*s", len < 511 ? len : 511, s);
        char *hash = strchr(line, '#');   /* comments */
        if (hash) *hash = 0;
        EmoteCmd c;
        int group;
        bool join;
        if (read_line(line, cast, &c, &group, &join) && out->count < EMOTE_MAX_CMDS) {
            if (group < 0) group = join && lastGroup >= 0 ? lastGroup : lastGroup + 1;
            if (group >= EMOTE_MAX_CLAUSES) group = EMOTE_MAX_CLAUSES - 1;
            c.group = group;
            out->cmds[out->count++] = c;
            if (group + 1 > out->groups) out->groups = group + 1;
            lastGroup = group;
            read++;
        }
        if (!e) break;
        s = e + 1;
    }
    emote_expand_behaviours(out, cast);
    return read;
}

/* ------------------------------------------------------------------ behaviours */

#define EXPAND_MAX 32

/* one behaviour line as a command: "<actor> <line>", with "=@" made the behaviour's target
 * ("=@.groin": that part of the person it's aimed at). A line starting "@:" is done by the one
 * it's aimed at, and its "=@" is the one doing the behaviour. */
static bool behaviour_line(const char *line, const EmoteCmd *inv, const char *tgt, const EmoteCast *cast, EmoteCmd *c)
{
    char text[512];
    Out o = { text, sizeof text, 0 };
    text[0] = 0;
    while (*line == ' ' || *line == '	') line++;
    int doer = inv->actor;
    char whom[64] = "";      /* the person "@" is, for "=@.part" */
    if (inv->target.kind == ER_ACTOR && inv->target.id >= 0 && inv->target.id < cast->actorCount) {
        Out w = { whom, sizeof whom, 0 };
        put_name(&w, cast->actors[inv->target.id].name);
    }
    char me[64] = "";
    {
        Out w = { me, sizeof me, 0 };
        put_name(&w, cast->actors[inv->actor].name);
    }
    char own[64];            /* "~" is the one doing the line, for "=~.part" */
    if (line[0] == '@' && line[1] == ':') {
        if (!whom[0]) return false;   /* aimed at no one: nobody to do it */
        doer = inv->target.id;
        line += 2;
        tgt = me;
        snprintf(whom, sizeof whom, "%s", me);
    }
    put_name(&o, cast->actors[doer].name);
    {
        Out w = { own, sizeof own, 0 };
        own[0] = 0;
        put_name(&w, cast->actors[doer].name);
    }
    const char *s = line;
    bool aimless = false;   /* a t=@ with nothing to aim at */
    while (*s) {
        while (*s == ' ' || *s == '	') s++;
        if (!*s) break;
        const char *e = s;
        while (*e && *e != ' ' && *e != '	') e++;
        char tok[160];
        snprintf(tok, sizeof tok, "%.*s", (int)(e - s), s);
        char *at = strstr(tok, "=@"), *self = strstr(tok, "=~.");
        if (self) {
            self[1] = 0;
            put(&o, " %s%s%s", tok, own, self + 2);
        } else if (at) {
            bool part = at[2] == '.';
            const char *who = part ? whom : tgt;
            if (!who[0]) { s = e; aimless = true; continue; }   /* aimed at nothing: leave the key out */
            at[1] = 0;
            put(&o, " %s%s%s", tok, who, at + 2);
        } else {
            put(&o, " %s", tok);
        }
        s = e;
    }
    int g;
    bool join;
    if (!read_line(text, cast, c, &g, &join)) return false;
    /* a look at the behaviour's target, when it has none, would stare straight ahead: leave it out */
    if (aimless && !c->target.kind && (c->action == EA_LOOK || c->action == EA_GLANCE || c->action == EA_TURN)) return false;
    return true;
}

static void target_text(const EmoteCmd *inv, const EmoteCast *cast, char *tgt, int size)
{
    tgt[0] = 0;
    if (inv->target.kind) {
        Out o = { tgt, size, 0 };
        put_ref(&o, &inv->target, cast);
    }
}

int emote_behaviour_lines(const EmoteCmd *inv, const EmoteCast *cast, bool loops, EmoteCmd *out, int max, int *step)
{
    const EmoteBehaviour *b = inv->action == EA_BEHAVIOUR ? emote_behaviour_get(inv->ext) : NULL;
    if (!b || inv->actor < 0 || inv->actor >= cast->actorCount) return 0;
    char tgt[128];
    target_text(inv, cast, tgt, sizeof tgt);
    int n = 0, st = -1;
    for (int l = 0; l < b->lineCount && n < max; l++) {
        const char *line = b->lines[l];
        bool join = false;
        while (*line == '&' || *line == ' ' || *line == '	') {
            if (*line == '&') join = true;
            line++;
        }
        EmoteCmd c;
        if (!behaviour_line(line, inv, tgt, cast, &c)) continue;
        st = join && st >= 0 ? st : st + 1;
        if (loops && c.mode != EM_LOOP) continue;
        c.clause = inv->clause;
        /* ("with her left hand": the hand in it is that one) */
        if ((inv->effSide == ES_LEFT || inv->effSide == ES_RIGHT) && c.actor == inv->actor && c.effSide == ES_ANY &&
            (c.eff == EP_HAND || c.eff == EP_FINGER || c.eff == EP_FIST))
            c.effSide = inv->effSide;
        c.implied = c.implied || inv->implied;
        c.intensity *= inv->intensity;
        c.speed *= inv->speed;
        if (inv->mode == EM_STOP) c.mode = EM_STOP;
        if (step) step[n] = st;
        out[n++] = c;
    }
    return n;
}

void emote_expand_behaviours(EmoteScript *s, const EmoteCast *cast)
{
    for (int guard = 0; guard < 64; guard++) {
        int i = -1;
        for (int k = 0; k < s->count && i < 0; k++)
            if (s->cmds[k].action == EA_BEHAVIOUR) i = k;
        if (i < 0) return;
        EmoteCmd inv = s->cmds[i];
        const EmoteBehaviour *b = emote_behaviour_get(inv.ext);
        EmoteCmd add[EXPAND_MAX];
        int step[EXPAND_MAX], na = 0, st = -1;
        /* a behaviour that keeps calling itself runs out of guard and is dropped */
        if (b && guard < 48 && inv.actor >= 0 && inv.actor < cast->actorCount) {
            na = emote_behaviour_lines(&inv, cast, false, add, EXPAND_MAX, step);
            for (int k = 0; k < na; k++) {
                if (!add[k].count && inv.count && add[k].action != EA_BEHAVIOUR) add[k].count = inv.count;
                if (step[k] > st) st = step[k];
            }
        }
        int g = inv.group;
        int shift = st > 0 ? st : 0;
        if (s->groups + shift > EMOTE_MAX_CLAUSES) shift = EMOTE_MAX_CLAUSES - s->groups;
        if (shift < 0) shift = 0;
        if (shift > 0) {
            for (int k = 0; k < s->count; k++)
                if (s->cmds[k].group > g) s->cmds[k].group += shift;
            for (int k = 0; k < s->clauseCount; k++)
                if (s->clauses[k].group > g) s->clauses[k].group += shift;
            for (int k = 0; k < s->narrCount; k++) {   /* one told with the behaviour covers its steps */
                EmoteNarration *nr = &s->narr[k];
                if (nr->group > g) nr->group += shift;
                if (nr->lastGroup > g || (nr->with && nr->lastGroup == g)) nr->lastGroup += shift;
                if (nr->lastGroup < nr->group) nr->lastGroup = nr->group;
            }
            for (int G = s->groups - 1; G > g; G--) s->delay[G + shift] = s->delay[G];
            for (int G = g + 1; G <= g + shift; G++) s->delay[G] = 0.0f;
            s->groups += shift;
        }
        int room = EMOTE_MAX_CMDS - (s->count - 1);
        if (na > room) na = room;
        memmove(&s->cmds[i + na], &s->cmds[i + 1], (size_t)(s->count - i - 1) * sizeof s->cmds[0]);
        for (int k = 0; k < na; k++) {
            int sg = step[k] > shift ? shift : step[k];
            s->cmds[i + k] = add[k];
            s->cmds[i + k].group = g + sg;
        }
        s->count += na - 1;
    }
    /* still some left (they kept calling each other): drop them */
    int k = 0;
    for (int j = 0; j < s->count; j++)
        if (s->cmds[j].action != EA_BEHAVIOUR) s->cmds[k++] = s->cmds[j];
    s->count = k;
}
