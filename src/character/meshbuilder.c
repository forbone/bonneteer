#include "character/meshbuilder.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "raymath.h"

#define MB_PI 3.14159265358979f

/* ------------------------------------------------------------------ skin weights */

Skin skin_one(int bone)
{
    Skin s;
    memset(&s, 0, sizeof s);
    s.bone[0] = (unsigned char)bone;
    s.w[0] = 1.0f;
    return s;
}

Skin skin_mix(Skin a, Skin b, float t)
{
    int ids[8];
    float ws[8];
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {
        const Skin *s = pass == 0 ? &a : &b;
        float k = pass == 0 ? (1.0f - t) : t;
        for (int i = 0; i < 4; i++) {
            float w = s->w[i] * k;
            if (w <= 1e-5f) continue;
            int j = 0;
            while (j < n && ids[j] != s->bone[i]) j++;
            if (j == n) { ids[n] = s->bone[i]; ws[n] = 0.0f; n++; }
            ws[j] += w;
        }
    }
    /* sort by weight, descending */
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0 && ws[j] > ws[j - 1]; j--) {
            float tw = ws[j]; ws[j] = ws[j - 1]; ws[j - 1] = tw;
            int ti = ids[j]; ids[j] = ids[j - 1]; ids[j - 1] = ti;
        }
    }
    Skin out;
    memset(&out, 0, sizeof out);
    float total = 0.0f;
    for (int i = 0; i < n && i < 4; i++) total += ws[i];
    if (total <= 0.0f) return a;
    for (int i = 0; i < n && i < 4; i++) {
        out.bone[i] = (unsigned char)ids[i];
        out.w[i] = ws[i] / total;
    }
    return out;
}

Skin skin_two(int a, int b, float t)
{
    return skin_mix(skin_one(a), skin_one(b), t);
}

/* ------------------------------------------------------------------ builder */

void mb_init(MeshBuilder *mb)
{
    memset(mb, 0, sizeof *mb);
}

void mb_free(MeshBuilder *mb)
{
    free(mb->pos);
    free(mb->col);
    free(mb->skin);
    free(mb->tag);
    memset(mb, 0, sizeof *mb);
}

static void mb_reserve(MeshBuilder *mb, int extra)
{
    if (mb->count + extra <= mb->cap) return;
    int cap = mb->cap ? mb->cap : 1024;
    while (cap < mb->count + extra) cap *= 2;
    mb->pos = realloc(mb->pos, sizeof(Vector3) * (size_t)cap);
    mb->col = realloc(mb->col, sizeof(Color) * (size_t)cap);
    mb->skin = realloc(mb->skin, sizeof(Skin) * (size_t)cap);
    mb->tag = realloc(mb->tag, (size_t)cap);
    mb->cap = cap;
}

void mb_tri(MeshBuilder *mb, Vector3 a, Vector3 b, Vector3 c, Color col, Skin sa, Skin sb, Skin sc)
{
    Vector3 n = Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a));
    if (Vector3DotProduct(n, n) < 1e-18f) return;   /* degenerate (e.g. sphere poles) */
    mb_reserve(mb, 3);
    int i = mb->count;
    mb->pos[i] = a; mb->pos[i + 1] = b; mb->pos[i + 2] = c;
    mb->col[i] = col; mb->col[i + 1] = col; mb->col[i + 2] = col;
    mb->skin[i] = sa; mb->skin[i + 1] = sb; mb->skin[i + 2] = sc;
    mb->tag[i] = mb->tag[i + 1] = mb->tag[i + 2] = mb->curTag;
    mb->count += 3;
}

void mb_quad(MeshBuilder *mb, Vector3 a, Vector3 b, Vector3 c, Vector3 d, Color col, Skin s)
{
    mb_tri(mb, a, b, c, col, s, s, s);
    mb_tri(mb, a, c, d, col, s, s, s);
}

void mb_grid(MeshBuilder *mb, const Vector3 *pts, const Skin *skins, int cols, int rows,
             bool wrap, const Color *cellCols, Color fallback)
{
    int cc = wrap ? cols : cols - 1;
    for (int r = 0; r < rows - 1; r++) {
        for (int c = 0; c < cc; c++) {
            int c2 = (c + 1) % cols;
            int i00 = r * cols + c, i01 = r * cols + c2;
            int i10 = (r + 1) * cols + c, i11 = (r + 1) * cols + c2;
            Color col = cellCols ? cellCols[r * cc + c] : fallback;
            mb_tri(mb, pts[i00], pts[i10], pts[i11], col, skins[i00], skins[i10], skins[i11]);
            mb_tri(mb, pts[i00], pts[i11], pts[i01], col, skins[i00], skins[i11], skins[i01]);
        }
    }
}

void mb_cap(MeshBuilder *mb, const Vector3 *ring, const Skin *skins, int n, Color col)
{
    Vector3 c = { 0 };
    for (int i = 0; i < n; i++) c = Vector3Add(c, ring[i]);
    c = Vector3Scale(c, 1.0f / (float)n);
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        mb_tri(mb, c, ring[j], ring[i], col, skins[0], skins[j], skins[i]);
    }
}

void mb_box(MeshBuilder *mb, Vector3 c, Vector3 h, Vector3 ax, Vector3 ay, Vector3 az, Color col, Skin s)
{
    Vector3 X = Vector3Scale(ax, h.x), Y = Vector3Scale(ay, h.y), Z = Vector3Scale(az, h.z);
    Vector3 p[8];
    for (int i = 0; i < 8; i++) {
        Vector3 v = c;
        v = Vector3Add(v, Vector3Scale(X, (i & 1) ? 1.0f : -1.0f));
        v = Vector3Add(v, Vector3Scale(Y, (i & 2) ? 1.0f : -1.0f));
        v = Vector3Add(v, Vector3Scale(Z, (i & 4) ? 1.0f : -1.0f));
        p[i] = v;
    }
    static const int F[6][4] = {
        { 0, 2, 3, 1 }, { 4, 5, 7, 6 },   /* -z, +z */
        { 0, 1, 5, 4 }, { 2, 6, 7, 3 },   /* -y, +y */
        { 0, 4, 6, 2 }, { 1, 3, 7, 5 },   /* -x, +x */
    };
    for (int f = 0; f < 6; f++) mb_quad(mb, p[F[f][0]], p[F[f][1]], p[F[f][2]], p[F[f][3]], col, s);
}

void mb_ellipsoid(MeshBuilder *mb, Vector3 c, Vector3 r, int segs, int rings, float latMin, Color col, Skin s)
{
    enum { MAXS = 24, MAXR = 16 };
    Vector3 pts[MAXS * (MAXR + 1)];
    Skin sk[MAXS * (MAXR + 1)];
    if (segs > MAXS) segs = MAXS;
    if (rings > MAXR) rings = MAXR;
    for (int i = 0; i <= rings; i++) {
        float lat = MB_PI * 0.5f + (latMin - MB_PI * 0.5f) * (float)i / (float)rings;
        for (int j = 0; j < segs; j++) {
            float lon = 2.0f * MB_PI * (float)j / (float)segs;
            pts[i * segs + j] = (Vector3){ c.x + r.x * cosf(lat) * sinf(lon),
                                           c.y + r.y * sinf(lat),
                                           c.z + r.z * cosf(lat) * cosf(lon) };
            sk[i * segs + j] = s;
        }
    }
    mb_grid(mb, pts, sk, segs, rings + 1, true, NULL, col);
    if (latMin > -MB_PI * 0.5f + 1e-3f) mb_cap(mb, &pts[rings * segs], &sk[rings * segs], segs, col);
}

/* ------------------------------------------------------------------ GPU mesh */

void mb_compute_flat_normals(const float *v, float *n, int vertexCount)
{
    for (int i = 0; i + 2 < vertexCount; i += 3) {
        const float *a = &v[i * 3], *b = &v[i * 3 + 3], *c = &v[i * 3 + 6];
        float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
        float vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
        float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        float len = sqrtf(nx * nx + ny * ny + nz * nz);
        if (len > 1e-12f) { nx /= len; ny /= len; nz /= len; } else { nx = 0; ny = 1; nz = 0; }
        for (int k = 0; k < 3; k++) {
            n[(i + k) * 3 + 0] = nx;
            n[(i + k) * 3 + 1] = ny;
            n[(i + k) * 3 + 2] = nz;
        }
    }
}

Mesh mb_to_mesh(const MeshBuilder *mb, bool dynamic)
{
    Mesh m = { 0 };
    m.vertexCount = mb->count;
    m.triangleCount = mb->count / 3;
    m.vertices = MemAlloc(sizeof(float) * 3 * (unsigned)mb->count);
    m.normals = MemAlloc(sizeof(float) * 3 * (unsigned)mb->count);
    m.texcoords = MemAlloc(sizeof(float) * 2 * (unsigned)mb->count);
    m.colors = MemAlloc(sizeof(unsigned char) * 4 * (unsigned)mb->count);
    for (int i = 0; i < mb->count; i++) {
        m.vertices[i * 3 + 0] = mb->pos[i].x;
        m.vertices[i * 3 + 1] = mb->pos[i].y;
        m.vertices[i * 3 + 2] = mb->pos[i].z;
        m.colors[i * 4 + 0] = mb->col[i].r;
        m.colors[i * 4 + 1] = mb->col[i].g;
        m.colors[i * 4 + 2] = mb->col[i].b;
        m.colors[i * 4 + 3] = mb->col[i].a;
    }
    mb_compute_flat_normals(m.vertices, m.normals, m.vertexCount);
    UploadMesh(&m, dynamic);
    return m;
}

/* ------------------------------------------------------------------ smooth normals */

static unsigned int hash3(int x, int y, int z)
{
    unsigned int h = (unsigned int)x * 73856093u ^ (unsigned int)y * 19349663u ^ (unsigned int)z * 83492791u;
    return h ^ (h >> 15);
}

void ns_init(NormalSmoother *ns, const Vector3 *p, int n, float maxAngleDeg)
{
    memset(ns, 0, sizeof *ns);
    ns->vertexCount = n;
    ns->cosLimit = cosf(maxAngleDeg * DEG2RAD);
    ns->group = malloc(sizeof(int) * (size_t)n);

    /* weld positions closer than ~0.05 mm into groups with an open-addressing hash */
    int cap = 1;
    while (cap < n * 2) cap <<= 1;
    int *slot = malloc(sizeof(int) * (size_t)cap);       /* -> representative vertex */
    for (int i = 0; i < cap; i++) slot[i] = -1;
    const float q = 20000.0f;
    for (int i = 0; i < n; i++) {
        int x = (int)lroundf(p[i].x * q), y = (int)lroundf(p[i].y * q), z = (int)lroundf(p[i].z * q);
        unsigned int h = hash3(x, y, z) & (unsigned int)(cap - 1);
        for (;;) {
            int r = slot[h];
            if (r < 0) { slot[h] = i; ns->group[i] = ns->groupCount++; break; }
            if ((int)lroundf(p[r].x * q) == x && (int)lroundf(p[r].y * q) == y && (int)lroundf(p[r].z * q) == z) {
                ns->group[i] = ns->group[r];
                break;
            }
            h = (h + 1) & (unsigned int)(cap - 1);
        }
    }
    free(slot);

    /* group -> faces (CSR) */
    ns->start = calloc((size_t)ns->groupCount + 1, sizeof(int));
    for (int i = 0; i < n; i++) ns->start[ns->group[i] + 1]++;
    for (int g = 0; g < ns->groupCount; g++) ns->start[g + 1] += ns->start[g];
    ns->faces = malloc(sizeof(int) * (size_t)n);
    int *fill = malloc(sizeof(int) * (size_t)ns->groupCount);
    memcpy(fill, ns->start, sizeof(int) * (size_t)ns->groupCount);
    for (int i = 0; i < n; i++) ns->faces[fill[ns->group[i]]++] = i / 3;
    free(fill);

    ns->faceN = malloc(sizeof(float) * 3 * (size_t)(n / 3 + 1));
    ns->faceU = malloc(sizeof(float) * 3 * (size_t)(n / 3 + 1));
}

void ns_free(NormalSmoother *ns)
{
    free(ns->group);
    free(ns->start);
    free(ns->faces);
    free(ns->faceN);
    free(ns->faceU);
    memset(ns, 0, sizeof *ns);
}

void ns_compute(NormalSmoother *ns, const float *v, float *out)
{
    const int n = ns->vertexCount, tris = n / 3;
    for (int f = 0; f < tris; f++) {
        const float *a = &v[f * 9], *b = &v[f * 9 + 3], *c = &v[f * 9 + 6];
        float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
        float vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
        float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        float len = sqrtf(nx * nx + ny * ny + nz * nz);
        float *N = &ns->faceN[f * 3], *U = &ns->faceU[f * 3];
        N[0] = nx; N[1] = ny; N[2] = nz;
        if (len > 1e-14f) { U[0] = nx / len; U[1] = ny / len; U[2] = nz / len; }
        else { U[0] = 0; U[1] = 0; U[2] = 0; }
    }
    for (int i = 0; i < tris * 3; i++) {
        const int f = i / 3, g = ns->group[i];
        const float *U = &ns->faceU[f * 3];
        float sx = 0, sy = 0, sz = 0;
        for (int k = ns->start[g]; k < ns->start[g + 1]; k++) {
            const int o = ns->faces[k];
            const float *Uo = &ns->faceU[o * 3];
            if (U[0] * Uo[0] + U[1] * Uo[1] + U[2] * Uo[2] < ns->cosLimit) continue;
            const float *No = &ns->faceN[o * 3];
            sx += No[0]; sy += No[1]; sz += No[2];
        }
        float len = sqrtf(sx * sx + sy * sy + sz * sz);
        if (len > 1e-14f) { sx /= len; sy /= len; sz /= len; }
        else { sx = U[0]; sy = U[1]; sz = U[2]; }
        out[i * 3 + 0] = sx; out[i * 3 + 1] = sy; out[i * 3 + 2] = sz;
    }
}
