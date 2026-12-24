/* emote_json.c - see emote_json.h. */
#include "emote/emote_json.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct Out { char *buf; int size, len; } Out;

static void put(Out *o, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int room = o->size - o->len;
    int n = vsnprintf(room > 0 ? o->buf + o->len : NULL, room > 0 ? (size_t)room : 0, fmt, ap);
    va_end(ap);
    if (n > 0) o->len += n;   /* keeps counting past the end, so the caller learns the size */
}

static void put_str(Out *o, const char *s)
{
    put(o, "\"");
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') put(o, "\\%c", c);
        else if (c == '\n') put(o, "\\n");
        else if (c == '\r') put(o, "\\r");
        else if (c == '\t') put(o, "\\t");
        else if (c < 0x20) put(o, "\\u%04x", c);
        else put(o, "%c", c);
    }
    put(o, "\"");
}

static void put_num(Out *o, float v)
{
    char b[32];
    snprintf(b, sizeof b, "%.3f", isfinite(v) ? v : 0.0f);
    int l = (int)strlen(b);
    while (l > 0 && b[l - 1] == '0') b[--l] = 0;
    if (l > 0 && b[l - 1] == '.') b[--l] = 0;
    put(o, "%s", b);
}

static const char *side_word(EmoteSide s)
{
    switch (s) {
    case ES_LEFT: return "left";
    case ES_RIGHT: return "right";
    case ES_BOTH: return "both";
    default: return NULL;
    }
}

const char *emote_clause_status_name(EmoteClauseStatus s)
{
    switch (s) {
    case ECS_SPEECH: return "speech";
    case ECS_MATCHED: return "ok";
    case ECS_NO_ACTOR: return "no_actor";
    case ECS_NEGATED: return "negated";
    case ECS_UNREAL: return "unreal";
    default: return "unknown";
    }
}

static void put_actor(Out *o, const EmoteCast *cast, int a)
{
    if (a >= 0 && a < cast->actorCount) put_str(o, cast->actors[a].name);
    else put(o, "null");
}

static void put_ref(Out *o, const EmoteRef *r, const EmoteCast *cast)
{
    switch (r->kind) {
    case ER_ACTOR:
        put(o, "{\"kind\":\"actor\",\"name\":");
        put_actor(o, cast, r->id);
        if (r->part) put(o, ",\"part\":\"%s\"", emote_part_name(r->part));
        break;
    case ER_PROP:
        put(o, "{\"kind\":\"prop\",\"name\":");
        if (r->id >= 0 && r->id < cast->propCount) put_str(o, cast->props[r->id].name);
        else put(o, "null");
        if (r->other) put(o, ",\"other\":true");
        break;
    case ER_SURFACE:
        put(o, "{\"kind\":\"surface\",\"name\":\"%s\"", emote_surface_name(r->id) ? emote_surface_name(r->id) : "none");
        break;
    case ER_DIR:
        put(o, "{\"kind\":\"direction\",\"name\":\"%s\"", emote_dir_name(r->id) ? emote_dir_name(r->id) : "none");
        break;
    default:
        put(o, "null");
        return;
    }
    if (side_word(r->side)) put(o, ",\"side\":\"%s\"", side_word(r->side));
    put(o, "}");
}

int emote_script_json(const EmoteScript *s, const EmoteCast *cast, char *buf, int size)
{
    Out o = { buf, size, 0 };
    if (size > 0) buf[0] = 0;
    put(&o, "{\"groups\":%d,\"delays\":[", s->groups);
    for (int g = 0; g < s->groups && g < EMOTE_MAX_CLAUSES; g++) {
        if (g) put(&o, ",");
        put_num(&o, s->delay[g]);
    }
    put(&o, "],\"commands\":[");
    for (int i = 0; i < s->count; i++) {
        const EmoteCmd *c = &s->cmds[i];
        if (i) put(&o, ",");
        put(&o, "{\"group\":%d,\"actor\":", c->group);
        put_actor(&o, cast, c->actor);
        put(&o, ",\"action\":");
        put_str(&o, emote_cmd_action_name(c));
        if (c->action == EA_PIECE) put(&o, ",\"kind\":\"piece\"");
        if (c->action == EA_BEHAVIOUR) put(&o, ",\"kind\":\"behaviour\"");
        put(&o, ",\"mode\":\"%s\"", emote_mode_name(c->mode) ? emote_mode_name(c->mode) : "once");
        if (c->action == EA_EXPRESS && emote_expr_name(c->expr)) put(&o, ",\"expression\":\"%s\"", emote_expr_name(c->expr));
        if (c->action == EA_ARMS && emote_arms_name(c->arms)) put(&o, ",\"arms\":\"%s\"", emote_arms_name(c->arms));
        if (c->target.kind) {
            put(&o, ",\"target\":");
            put_ref(&o, &c->target, cast);
        }
        if (c->obj.kind) {
            put(&o, ",\"object\":");
            put_ref(&o, &c->obj, cast);
        }
        if (c->eff) put(&o, ",\"effector\":\"%s\"", emote_part_name(c->eff));
        if (side_word(c->effSide)) put(&o, ",\"side\":\"%s\"", side_word(c->effSide));
        if (c->rel) put(&o, ",\"relation\":\"%s\"", emote_rel_name(c->rel));
        if (c->axis) put(&o, ",\"axis\":\"%s\"", emote_axis_name(c->axis));
        put(&o, ",\"intensity\":");
        put_num(&o, c->intensity);
        put(&o, ",\"speed\":");
        put_num(&o, c->speed);
        if (c->near > 0) {
            put(&o, ",\"near\":");
            put_num(&o, c->near);
        }
        if (c->count) put(&o, ",\"count\":%d", c->count);
        put(&o, ",\"implied\":%s,\"clause\":%d,\"line\":", c->implied ? "true" : "false", c->clause);
        char line[512];
        emote_format_cmd(c, cast, line, sizeof line);
        put_str(&o, line);
        put(&o, "}");
    }
    put(&o, "],\"clauses\":[");
    for (int i = 0; i < s->clauseCount; i++) {
        const EmoteClause *cl = &s->clauses[i];
        if (i) put(&o, ",");
        put(&o, "{\"start\":%d,\"length\":%d,\"status\":\"%s\",\"actor\":", cl->start, cl->len, emote_clause_status_name(cl->status));
        put_actor(&o, cast, cl->actor);
        put(&o, ",\"group\":%d,\"said\":%s", cl->group, cl->said ? "true" : "false");
        if (cl->parent >= 0) put(&o, ",\"parent\":%d,\"link\":\"%s\"", cl->parent, emote_link_name(cl->link));
        if (cl->pattern >= 0) {
            put(&o, ",\"pattern\":");
            put_str(&o, emote_pattern_spec(cl->pattern));
        }
        put(&o, "}");
    }
    put(&o, "],\"narration\":[");
    for (int i = 0; i < s->narrCount; i++) {
        const EmoteNarration *n = &s->narr[i];
        if (i) put(&o, ",");
        put(&o, "{\"start\":%d,\"length\":%d,\"with\":%s,\"group\":%d,\"lastGroup\":%d,\"actor\":", n->start, n->len,
            n->with ? "true" : "false", n->group, n->lastGroup);
        put_actor(&o, cast, n->actor);
        put(&o, "}");
    }
    put(&o, "]}");
    if (size > 0 && o.len >= size) buf[size - 1] = 0;
    return o.len;
}
