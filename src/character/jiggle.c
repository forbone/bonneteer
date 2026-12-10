#include "character/jiggle.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "raymath.h"
#include "core/mods.h"

/* ------------------------------------------------------------------ the settings */

static JiggleConfig g_cfg;
static bool g_loaded;

static void defaults(JiggleConfig *c)
{
    c->strength[JIGGLE_BUST] = 1.0f;
    c->stiffness[JIGGLE_BUST] = 120.0f;
    c->damping[JIGGLE_BUST] = 8.0f;
    c->strength[JIGGLE_GLUTES] = 1.0f;
    c->stiffness[JIGGLE_GLUTES] = 160.0f;
    c->damping[JIGGLE_GLUTES] = 10.0f;
    c->maxOffset = 0.04f;
    c->gravity = 0.5f;
}

void jiggle_config_reload(void)
{
    g_loaded = true;
    defaults(&g_cfg);
    char path[1200];
    if (!mods_data_path("jiggle.cfg", path, sizeof path)) {
        TraceLog(LOG_INFO, "JIGGLE: no data/jiggle.cfg, using the defaults");
        return;
    }
    char *text = mods_read_file(path);
    if (!text) return;
    int line = 0;
    for (char *p = text; *p;) {
        char *end = strchr(p, '\n');
        if (end) *end = 0;
        line++;
        char *hash = strchr(p, '#');
        if (hash) *hash = 0;
        char key[64];
        float v;
        if (sscanf(p, "%63s %f", key, &v) == 2) {
            if (!strcmp(key, "strength")) g_cfg.strength[0] = g_cfg.strength[1] = v;   /* both at once */
            else if (!strcmp(key, "bust_strength")) g_cfg.strength[JIGGLE_BUST] = v;
            else if (!strcmp(key, "bust_stiffness")) g_cfg.stiffness[JIGGLE_BUST] = v;
            else if (!strcmp(key, "bust_damping")) g_cfg.damping[JIGGLE_BUST] = v;
            else if (!strcmp(key, "glutes_strength")) g_cfg.strength[JIGGLE_GLUTES] = v;
            else if (!strcmp(key, "glutes_stiffness")) g_cfg.stiffness[JIGGLE_GLUTES] = v;
            else if (!strcmp(key, "glutes_damping")) g_cfg.damping[JIGGLE_GLUTES] = v;
            else if (!strcmp(key, "max_offset")) g_cfg.maxOffset = v;
            else if (!strcmp(key, "gravity")) g_cfg.gravity = v;
            else TraceLog(LOG_WARNING, "JIGGLE: %s:%d: unknown setting \"%s\"", path, line, key);
        } else if (sscanf(p, "%63s", key) == 1) {
            TraceLog(LOG_WARNING, "JIGGLE: %s:%d: \"%s\" needs a number", path, line, key);
        }
        if (!end) break;
        p = end + 1;
    }
    free(text);
    for (int k = 0; k < JIGGLE_PARTS; k++) {
        g_cfg.strength[k] = Clamp(g_cfg.strength[k], 0.0f, 10.0f);
        g_cfg.stiffness[k] = Clamp(g_cfg.stiffness[k], 4.0f, 4000.0f);
        g_cfg.damping[k] = Clamp(g_cfg.damping[k], 0.0f, 200.0f);
    }
    g_cfg.maxOffset = Clamp(g_cfg.maxOffset, 0.0f, 0.5f);
    g_cfg.gravity = Clamp(g_cfg.gravity, 0.0f, 4.0f);
    TraceLog(LOG_INFO, "JIGGLE: bust %.2f (stiffness %.0f, damping %.1f), glutes %.2f (stiffness %.0f, damping %.1f) from %s",
             g_cfg.strength[0], g_cfg.stiffness[0], g_cfg.damping[0], g_cfg.strength[1], g_cfg.stiffness[1], g_cfg.damping[1], path);
}

const JiggleConfig *jiggle_config(void)
{
    if (!g_loaded) jiggle_config_reload();
    return &g_cfg;
}

/* ------------------------------------------------------------------ the springs */

void jiggle_init(JiggleState *j, const CharacterParts *p)
{
    memset(j, 0, sizeof *j);
    const int n = p->body.count;
    j->count = n;
    j->bust = calloc((size_t)n, sizeof(float));
    j->glute = calloc((size_t)n, sizeof(float));
    j->side = calloc((size_t)n, sizeof(float));
    if (!p->bust) return;
    memcpy(j->bust, p->bust, sizeof(float) * (size_t)n);
    memcpy(j->glute, p->glute, sizeof(float) * (size_t)n);
    memcpy(j->side, p->side, sizeof(float) * (size_t)n);
    memcpy(j->anchor, p->anchor, sizeof j->anchor);
    j->amp[JIGGLE_BUST] = p->amp[0];
    j->amp[JIGGLE_GLUTES] = p->amp[1];
}

void jiggle_free(JiggleState *j)
{
    free(j->bust);
    free(j->glute);
    free(j->side);
    memset(j, 0, sizeof *j);
}

void jiggle_step(JiggleState *j, const Matrix *skinMat, Matrix model, float yaw, float dt)
{
    const JiggleConfig *cfg = jiggle_config();
    static const int BONE[4] = { BONE_CHEST, BONE_CHEST, BONE_PELVIS, BONE_PELVIS };
    j->any = false;
    if (!j->bust) return;
    float cy = cosf(-yaw), sy = sinf(-yaw);
    for (int m = 0; m < 4; m++) {
        int part = m < 2 ? JIGGLE_BUST : JIGGLE_GLUTES;
        float amp = j->amp[part] * cfg->strength[part];
        Vector3 at = Vector3Transform(Vector3Transform(j->anchor[m], skinMat[BONE[m]]), model);
        if (amp <= 0.0f || dt <= 0.0f) {   /* off, or frozen (a paused or bind pose): at rest */
            j->lag[m] = (Vector3){ 0 };
            j->pos[m] = j->at[m] = at;
            j->vel[m] = (Vector3){ 0 };
            continue;
        }
        /* where it rests: where the bone has it, sagging toward the floor as the body tips away
         * from upright (the built shape already hangs right when standing) */
        Matrix bm = MatrixMultiply(skinMat[BONE[m]], model);
        Vector3 boneDown = Vector3Normalize((Vector3){ -bm.m4, -bm.m5, -bm.m6 });
        Vector3 sag = Vector3Scale(Vector3Subtract((Vector3){ 0, -1, 0 }, boneDown), 0.5f * cfg->gravity * cfg->maxOffset);
        /* ... but never into the body: the bust hangs out from the chest, while the glutes,
         * bent forward, rest against the hips rather than sinking into them */
        Vector3 out = Vector3Normalize(Vector3Scale((Vector3){ bm.m8, bm.m9, bm.m10 }, m < 2 ? 1.0f : -1.0f));
        float into = Vector3DotProduct(sag, out);
        if (into < 0.0f) sag = Vector3Subtract(sag, Vector3Scale(out, into));
        Vector3 rest = Vector3Add(at, sag);
        /* a jump (a new floor, a reset): start at rest there */
        if (!j->live || Vector3Distance(at, j->at[m]) > 0.5f) {
            j->pos[m] = rest;
            j->vel[m] = (Vector3){ 0 };
        } else {
            float k = cfg->stiffness[part], c = cfg->damping[part];
            int steps = (int)ceilf(dt / 0.004f);
            if (steps > 40) steps = 40;
            float h = dt / (float)steps;
            Vector3 prevRest = Vector3Add(j->at[m], sag);
            /* damped against the body's own velocity, so walking at a steady pace leaves it
             * where it belongs; only changes of speed (steps, stops, turns, bounces) swing it */
            Vector3 restVel = Vector3Scale(Vector3Subtract(rest, prevRest), 1.0f / dt);
            for (int s = 1; s <= steps; s++) {
                Vector3 target = Vector3Lerp(prevRest, rest, (float)s / (float)steps);
                Vector3 acc = Vector3Subtract(Vector3Scale(Vector3Subtract(target, j->pos[m]), k),
                                              Vector3Scale(Vector3Subtract(j->vel[m], restVel), c));
                j->vel[m] = Vector3Add(j->vel[m], Vector3Scale(acc, h));   /* semi-implicit Euler */
                j->pos[m] = Vector3Add(j->pos[m], Vector3Scale(j->vel[m], h));
            }
        }
        j->at[m] = at;
        /* the lag from where the bone has it, scaled and capped, into model space */
        Vector3 lag = Vector3Scale(Vector3Subtract(j->pos[m], at), amp);
        float len = Vector3Length(lag), cap = cfg->maxOffset * fmaxf(amp, 0.2f);
        if (len > cap) lag = Vector3Scale(lag, cap / len);
        j->lag[m] = (Vector3){ lag.x * cy + lag.z * sy, lag.y, -lag.x * sy + lag.z * cy };
        j->any = j->any || len > 1e-5f;
    }
    j->live = true;
}
