#include "character/character.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "raymath.h"
#include "rlgl.h"

/* ------------------------------------------------------------------ the face mesh */

/* A dynamic mesh with room for `cap` vertices; drawn with however many the face uses now. */
static Mesh face_mesh_alloc(int cap)
{
    Mesh m = { 0 };
    m.vertexCount = cap;
    m.triangleCount = cap / 3;
    m.vertices = MemAlloc(sizeof(float) * 3 * (unsigned)cap);
    m.normals = MemAlloc(sizeof(float) * 3 * (unsigned)cap);
    m.texcoords = MemAlloc(sizeof(float) * 2 * (unsigned)cap);
    m.colors = MemAlloc(sizeof(unsigned char) * 4 * (unsigned)cap);
    UploadMesh(&m, true);
    m.vertexCount = 0;
    m.triangleCount = 0;
    return m;
}

static void face_rebuild(Character *c)
{
    MeshBuilder mb;
    mb_init(&mb);
    face_build(&c->look, &c->faceRig, &c->face, &mb);
    int n = mb.count;
    if (n > c->faceCap) {
        if (c->faceCap > 0) { c->faceMesh.vertexCount = c->faceCap; UnloadMesh(c->faceMesh); }
        c->faceCap = n + n / 2 + 64;
        c->faceMesh = face_mesh_alloc(c->faceCap);
    }
    Mesh *m = &c->faceMesh;
    for (int i = 0; i < n; i++) {
        m->vertices[i * 3 + 0] = mb.pos[i].x;
        m->vertices[i * 3 + 1] = mb.pos[i].y;
        m->vertices[i * 3 + 2] = mb.pos[i].z;
        m->colors[i * 4 + 0] = mb.col[i].r;
        m->colors[i * 4 + 1] = mb.col[i].g;
        m->colors[i * 4 + 2] = mb.col[i].b;
        m->colors[i * 4 + 3] = mb.col[i].a;
    }
    mb_compute_flat_normals(m->vertices, m->normals, n);
    if (n > 0) {
        UpdateMeshBuffer(*m, 0, m->vertices, (int)(sizeof(float) * 3 * (size_t)n), 0);
        UpdateMeshBuffer(*m, 2, m->normals, (int)(sizeof(float) * 3 * (size_t)n), 0);
        UpdateMeshBuffer(*m, 3, m->colors, (int)(sizeof(unsigned char) * 4 * (size_t)n), 0);
    }
    m->vertexCount = n;
    m->triangleCount = n / 3;
    mb_free(&mb);
    c->faceShown = c->face;
    c->faceBuilt = true;
}

static bool face_changed(const FaceParams *a, const FaceParams *b)
{
    const float *pa = (const float *)a, *pb = (const float *)b;
    for (size_t i = 0; i < sizeof(FaceParams) / sizeof(float); i++)
        if (fabsf(pa[i] - pb[i]) > 0.004f) return true;
    return false;
}

/* ------------------------------------------------------------------ skinning */

static void character_skin_mesh(Character *c, float dt)
{
    skeleton_compute(&c->skel, &c->pose, c->world, c->skinMat);
    jiggle_step(&c->jiggle, c->skinMat, character_transform(c), c->yaw, dt);
    const bool jig = c->jiggle.any;

    float *out = c->mesh.vertices;
    for (int i = 0; i < c->vertexCount; i++) {
        const Vector3 p = c->bindPos[i];
        const Skin *s = &c->skin[i];
        Vector3 acc = { 0 };
        for (int j = 0; j < 4; j++) {
            float w = s->w[j];
            if (w <= 0.0f) continue;
            acc = Vector3Add(acc, Vector3Scale(Vector3Transform(p, c->skinMat[s->bone[j]]), w));
        }
        if (jig) acc = Vector3Add(acc, jiggle_offset(&c->jiggle, i));
        out[i * 3 + 0] = acc.x;
        out[i * 3 + 1] = acc.y;
        out[i * 3 + 2] = acc.z;
    }
    UpdateMeshBuffer(c->mesh, 0, c->mesh.vertices, (int)(sizeof(float) * 3 * (size_t)c->vertexCount), 0);
    if (c->keepNormals) return;   /* someone far off: last time's normals will do */
    if (c->flatShading) mb_compute_flat_normals(c->mesh.vertices, c->mesh.normals, c->vertexCount);
    else ns_compute(&c->smoother, c->mesh.vertices, c->mesh.normals);
    UpdateMeshBuffer(c->mesh, 2, c->mesh.normals, (int)(sizeof(float) * 3 * (size_t)c->vertexCount), 0);
}

void character_init_parts(Character *c, const CharacterParts *p, Vector3 position, float yaw)
{
    const uint32_t seed = p->seed;
    memset(c, 0, sizeof *c);
    c->seed = seed;
    c->look = p->look;
    c->skel = p->skel;

    c->vertexCount = p->body.count;
    c->bindPos = malloc(sizeof(Vector3) * (size_t)c->vertexCount);
    c->skin = malloc(sizeof(Skin) * (size_t)c->vertexCount);
    memcpy(c->bindPos, p->body.pos, sizeof(Vector3) * (size_t)c->vertexCount);
    memcpy(c->skin, p->body.skin, sizeof(Skin) * (size_t)c->vertexCount);
    c->mesh = mb_to_mesh(&p->body, true);
    ns_init(&c->smoother, c->bindPos, c->vertexCount, 62.0f);
    jiggle_init(&c->jiggle, p);

    c->faceRig = p->rig;
    c->faceRest = p->rest;
    c->measure = p->measure;
    c->face = c->faceRest;
    face_rebuild(c);
    c->blinkWait = 1.0f + (float)(seed % 997u) / 997.0f * 3.0f;
    c->blinkT = -1.0f;

    animator_init(&c->anim, anim_idle());
    /* de-synchronise idles so crowds don't breathe in lockstep */
    c->anim.baseTime = (float)(seed % 1000u) / 1000.0f * anim_idle()->duration;

    c->position = position;
    c->yaw = yaw;
    c->alive = true;

    pose_identity(&c->pose);
    character_update(c, 0.0f, false);
}

void character_free(Character *c)
{
    if (!c->alive) return;
    UnloadMesh(c->mesh);
    if (c->faceCap > 0) { c->faceMesh.vertexCount = c->faceCap; UnloadMesh(c->faceMesh); }
    free(c->bindPos);
    free(c->skin);
    ns_free(&c->smoother);
    jiggle_free(&c->jiggle);
    memset(c, 0, sizeof *c);
}

void character_animate(Character *c, float dt, bool bindPose)
{
    if (bindPose) pose_identity(&c->pose);
    else animator_update(&c->anim, dt, &c->pose);
    c->face = c->faceRest;
}

/* Blinks every few seconds: the lids close over ~0.07 s and open over ~0.1 s. A face that's
 * already closing its eyes (a wink, a laugh) doesn't blink. */
static void blink(Character *c, float dt)
{
    if (c->noBlink || dt <= 0.0f) return;
    if (c->blinkT < 0.0f) {
        c->blinkWait -= dt;
        if (c->blinkWait <= 0.0f) {
            c->blinkT = 0.0f;
            /* irregular gaps, and now and then a double blink */
            unsigned r = (unsigned)(c->seed * 2654435761u + (unsigned)(c->blinkWait * -10000.0f) + (unsigned)(c->position.x * 977.0f));
            c->blinkWait = 1.6f + (float)(r % 1000u) / 1000.0f * 3.6f;
            if (r % 7u == 0u) c->blinkWait = 0.28f;
        }
        return;
    }
    c->blinkT += dt;
    const float close = 0.07f, open = 0.11f;
    float k;
    if (c->blinkT < close) k = c->blinkT / close;
    else if (c->blinkT < close + open) k = 1.0f - (c->blinkT - close) / open;
    else { c->blinkT = -1.0f; return; }
    for (int e = 0; e < 2; e++) {
        c->face.lidTop[e] *= 1.0f - k;
        c->face.lidBot[e] *= 1.0f - k * 0.6f;
    }
}

void character_finish(Character *c, float dt)
{
    if (c->noSkin) {
        skeleton_compute(&c->skel, &c->pose, c->world, c->skinMat);   /* the bones, for whoever reads them */
        return;
    }
    blink(c, dt);
    character_skin_mesh(c, dt);
    if (!c->faceBuilt || face_changed(&c->face, &c->faceShown)) face_rebuild(c);
}

void character_update(Character *c, float dt, bool bindPose)
{
    character_animate(c, dt, bindPose);
    character_finish(c, bindPose ? 0.0f : dt);
}

void character_pose_world(const Character *c, const Pose *p, Matrix *world)
{
    skeleton_compute(&c->skel, p, world, NULL);
}

Matrix character_transform(const Character *c)
{
    return MatrixMultiply(MatrixRotateY(c->yaw), MatrixTranslate(c->position.x, c->position.y, c->position.z));
}

void character_draw(const Character *c, Material material)
{
    Matrix xf = character_transform(c);
    DrawMesh(c->mesh, material, xf);
    if (c->faceMesh.vertexCount > 0) DrawMesh(c->faceMesh, material, MatrixMultiply(c->skinMat[BONE_HEAD], xf));
}

void character_draw_skeleton(const Character *c)
{
    Matrix model = character_transform(c);
    rlDrawRenderBatchActive();
    rlDisableDepthTest();
    for (int i = 0; i < c->skel.count; i++) {
        Vector3 p = Vector3Transform(Vector3Transform(Vector3Zero(), c->world[i]), model);
        int parent = c->skel.bones[i].parent;
        if (parent >= 0) {
            Vector3 q = Vector3Transform(Vector3Transform(Vector3Zero(), c->world[parent]), model);
            DrawLine3D(q, p, (Color){ 255, 220, 90, 255 });
        }
        DrawSphereEx(p, 0.012f, 6, 6, (Color){ 255, 120, 60, 255 });
    }
    rlDrawRenderBatchActive();
    rlEnableDepthTest();
}
