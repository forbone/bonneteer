/* parts.c - see parts.h.
 *
 * The file: "BTCHR" + a version byte, then little-endian fields in a fixed order. Positions are
 * floats; skin weights are bytes (0..255); colours RGBA bytes. About 25 bytes a vertex.
 */
#include "character/parts.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/mods.h"

#define PARTS_MAGIC   "BTCHR"
#define PARTS_VERSION 1
/* The resting face is saved up to here: what comes after (a bitten lip, the tongue) is only ever
 * acted, and a file made before those were added still reads the same. */
#define REST_FLOATS   ((int)(offsetof(FaceParams, bite) / sizeof(float)))

void character_parts_free(CharacterParts *p)
{
    mb_free(&p->body);
    free(p->bust);
    free(p->glute);
    free(p->side);
    memset(p, 0, sizeof *p);
}

/* ------------------------------------------------------------------ writing */

static void put_u32(FILE *f, uint32_t v)
{
    unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) };
    fwrite(b, 1, 4, f);
}

static void put_f(FILE *f, float v)
{
    uint32_t u;
    memcpy(&u, &v, 4);
    put_u32(f, u);
}

static void put_fs(FILE *f, const float *v, int n) { for (int i = 0; i < n; i++) put_f(f, v[i]); }
static void put_v3(FILE *f, Vector3 v) { put_f(f, v.x); put_f(f, v.y); put_f(f, v.z); }
static void put_col(FILE *f, Color c) { unsigned char b[4] = { c.r, c.g, c.b, c.a }; fwrite(b, 1, 4, f); }

static void put_look(FILE *f, const FaceLook *l)
{
    put_col(f, l->skin); put_col(f, l->brows); put_col(f, l->eyes); put_col(f, l->lips);
    put_f(f, l->eyeSize); put_f(f, l->eyeTilt); put_f(f, l->browTilt); put_f(f, l->femininity);
    put_u32(f, l->lashes ? 1u : 0u);
}

bool character_parts_save(const CharacterParts *p, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fwrite(PARTS_MAGIC, 1, 5, f);
    fputc(PARTS_VERSION, f);
    put_u32(f, p->seed);

    put_u32(f, (uint32_t)p->skel.count);
    for (int i = 0; i < p->skel.count; i++) put_v3(f, p->skel.bones[i].bindPos);

    const int n = p->body.count;
    put_u32(f, (uint32_t)n);
    for (int i = 0; i < n; i++) put_v3(f, p->body.pos[i]);
    for (int i = 0; i < n; i++) put_col(f, p->body.col[i]);
    for (int i = 0; i < n; i++) {
        const Skin *s = &p->body.skin[i];
        unsigned char b[8];
        for (int k = 0; k < 4; k++) {
            b[k] = s->bone[k];
            float w = s->w[k] < 0.0f ? 0.0f : (s->w[k] > 1.0f ? 1.0f : s->w[k]);
            b[4 + k] = (unsigned char)(w * 255.0f + 0.5f);
        }
        fwrite(b, 1, 8, f);
    }

    put_look(f, &p->look);
    put_fs(f, (const float *)&p->rig, (int)(sizeof p->rig / sizeof(float)));
    put_fs(f, (const float *)&p->rest, REST_FLOATS);
    put_fs(f, (const float *)&p->measure, (int)(sizeof p->measure / sizeof(float)));

    put_u32(f, p->bust ? 1u : 0u);
    if (p->bust) {
        put_fs(f, p->bust, n);
        put_fs(f, p->glute, n);
        put_fs(f, p->side, n);
        for (int i = 0; i < 4; i++) put_v3(f, p->anchor[i]);
        put_fs(f, p->amp, 2);
    }
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}

/* ------------------------------------------------------------------ reading */

typedef struct Reader { const unsigned char *p, *end; bool bad; } Reader;

static uint32_t get_u32(Reader *r)
{
    if (r->end - r->p < 4) { r->bad = true; return 0; }
    uint32_t v = (uint32_t)r->p[0] | ((uint32_t)r->p[1] << 8) | ((uint32_t)r->p[2] << 16) | ((uint32_t)r->p[3] << 24);
    r->p += 4;
    return v;
}

static float get_f(Reader *r)
{
    uint32_t u = get_u32(r);
    float v;
    memcpy(&v, &u, 4);
    return v;
}

static void get_fs(Reader *r, float *v, int n) { for (int i = 0; i < n; i++) v[i] = get_f(r); }
static Vector3 get_v3(Reader *r) { Vector3 v; v.x = get_f(r); v.y = get_f(r); v.z = get_f(r); return v; }

static Color get_col(Reader *r)
{
    if (r->end - r->p < 4) { r->bad = true; return BLACK; }
    Color c = { r->p[0], r->p[1], r->p[2], r->p[3] };
    r->p += 4;
    return c;
}

static void get_look(Reader *r, FaceLook *l)
{
    l->skin = get_col(r); l->brows = get_col(r); l->eyes = get_col(r); l->lips = get_col(r);
    l->eyeSize = get_f(r); l->eyeTilt = get_f(r); l->browTilt = get_f(r); l->femininity = get_f(r);
    uint32_t b = get_u32(r);
    l->lashes = b & 1u;
}

bool character_parts_load(CharacterParts *p, const char *path)
{
    memset(p, 0, sizeof *p);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = size > 0 ? malloc((size_t)size) : NULL;
    bool read = buf && fread(buf, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!read || size < 6 || memcmp(buf, PARTS_MAGIC, 5) || buf[5] != PARTS_VERSION) { free(buf); return false; }

    Reader r = { buf + 6, buf + size, false };
    p->seed = get_u32(&r);

    skeleton_init_humanoid(&p->skel);
    int bones = (int)get_u32(&r);
    if (bones != p->skel.count) r.bad = true;
    for (int i = 0; i < bones && !r.bad; i++) skeleton_set_joint(&p->skel, i, get_v3(&r));
    skeleton_finalize(&p->skel);

    int n = (int)get_u32(&r);
    if (n < 0 || (long)n * 24 > size) r.bad = true;
    mb_init(&p->body);
    if (!r.bad && n > 0) {
        p->body.count = p->body.cap = n;
        p->body.pos = malloc(sizeof(Vector3) * (size_t)n);
        p->body.col = malloc(sizeof(Color) * (size_t)n);
        p->body.skin = malloc(sizeof(Skin) * (size_t)n);
        p->body.tag = calloc((size_t)n, 1);
        for (int i = 0; i < n; i++) p->body.pos[i] = get_v3(&r);
        for (int i = 0; i < n; i++) p->body.col[i] = get_col(&r);
        for (int i = 0; i < n && !r.bad; i++) {
            if (r.end - r.p < 8) { r.bad = true; break; }
            Skin *s = &p->body.skin[i];
            for (int k = 0; k < 4; k++) {
                s->bone[k] = r.p[k] < MAX_BONES ? r.p[k] : 0;
                s->w[k] = (float)r.p[4 + k] / 255.0f;
            }
            r.p += 8;
        }
    }

    get_look(&r, &p->look);
    get_fs(&r, (float *)&p->rig, (int)(sizeof p->rig / sizeof(float)));
    get_fs(&r, (float *)&p->rest, REST_FLOATS);
    get_fs(&r, (float *)&p->measure, (int)(sizeof p->measure / sizeof(float)));

    if (get_u32(&r) && !r.bad) {
        p->bust = malloc(sizeof(float) * (size_t)n);
        p->glute = malloc(sizeof(float) * (size_t)n);
        p->side = malloc(sizeof(float) * (size_t)n);
        get_fs(&r, p->bust, n);
        get_fs(&r, p->glute, n);
        get_fs(&r, p->side, n);
        for (int i = 0; i < 4; i++) p->anchor[i] = get_v3(&r);
        get_fs(&r, p->amp, 2);
    }
    free(buf);
    if (r.bad) {
        character_parts_free(p);
        return false;
    }
    return true;
}

bool character_parts_load_named(CharacterParts *p, const char *name)
{
    char rel[128], path[1024];
    snprintf(rel, sizeof rel, "characters/%s.chr", name);
    if (!mods_data_path(rel, path, sizeof path)) {
        memset(p, 0, sizeof *p);
        return false;
    }
    return character_parts_load(p, path);
}
