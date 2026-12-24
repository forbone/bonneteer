/* face.c - see face.h. The eyes, brows, mouth and blush, rebuilt whenever the face changes. */
#include "character/face.h"

#include <math.h>
#include <string.h>
#include "raymath.h"
#include "character/skeleton.h"

#define TAU_F 6.28318530717959f
#define COUNT_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static float smooth01(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
static Vector3 v3(float x, float y, float z) { return (Vector3){ x, y, z }; }
static Vector3 vadd(Vector3 a, Vector3 b) { return Vector3Add(a, b); }
static Vector3 vsub(Vector3 a, Vector3 b) { return Vector3Subtract(a, b); }
static Vector3 vmul(Vector3 a, float k) { return Vector3Scale(a, k); }
static float side_sign(int side) { return side == 0 ? 1.0f : -1.0f; }   /* left = +X */

static Color col_mix(Color a, Color b, float t)
{
    return (Color){ (unsigned char)lerpf(a.r, b.r, t), (unsigned char)lerpf(a.g, b.g, t),
                    (unsigned char)lerpf(a.b, b.b, t), 255 };
}
static Color col_scale(Color c, float k)
{
    return (Color){ (unsigned char)clampf(c.r * k, 0, 255), (unsigned char)clampf(c.g * k, 0, 255),
                    (unsigned char)clampf(c.b * k, 0, 255), c.a };
}

/* the head's shape, from the FaceRig */
typedef struct HeadShape {
    Vector3 c;
    float hw, hh, hd;    /* half width / height / depth */
    float jaw, chin, chinTaper;
} HeadShape;


static Vector3 head_from_unit(const HeadShape *h, float ux, float uy, float uz, float inflate)
{
    /* round, full anime face: wide cheeks that only start to narrow below the mouth line,
     * into a small soft chin */
    float jm = 1.0f;
    if (uy < 0.0f) jm = lerpf(1.0f, h->jaw, smooth01(-uy));
    if (uy < -0.55f) jm *= lerpf(1.0f, h->chinTaper, smooth01((-uy - 0.55f) / 0.45f));
    jm *= 1.0f + 0.05f * expf(-((uy + 0.28f) * (uy + 0.28f)) / 0.06f);   /* cheek fullness */
    float x = ux * h->hw * jm, y = uy * h->hh, z = uz * h->hd;
    if (uy < 0.0f) y *= 0.92f;                                         /* short lower face */
    if (uz < 0.0f) z *= 1.06f;                                         /* back of the skull */
    if (uy < 0.0f && uz > 0.0f) z += h->chin * h->hd * uz * smooth01(-uy / 0.9f);
    return v3(h->c.x + x * inflate, h->c.y + y * inflate, h->c.z + z * inflate);
}

/* lat: -PI/2..PI/2 (up), lon: 0 = facing forward (+Z), +PI/2 = character's left (+X) */
static Vector3 face_point(const HeadShape *h, float ux, float uy, float inflate)
{
    float uz = sqrtf(fmaxf(0.0f, 1.0f - ux * ux - uy * uy));
    return head_from_unit(h, ux, uy, uz, inflate);
}

/* A little tangent frame on the face surface for placing flat features. */
typedef struct FaceFrame { Vector3 p, ax, ay, n; } FaceFrame;

static FaceFrame face_frame(const HeadShape *h, float ux, float uy, float roll)
{
    const float e = 0.01f;
    FaceFrame f;
    f.p = face_point(h, ux, uy, 1.0f);
    Vector3 dx = vsub(face_point(h, ux + e, uy, 1.0f), face_point(h, ux - e, uy, 1.0f));
    Vector3 dy = vsub(face_point(h, ux, uy + e, 1.0f), face_point(h, ux, uy - e, 1.0f));
    f.n = Vector3Normalize(Vector3CrossProduct(dx, dy));
    Vector3 ax = Vector3Normalize(Vector3CrossProduct(v3(0, 1, 0), f.n));
    Vector3 ay = Vector3CrossProduct(f.n, ax);
    f.ax = vadd(vmul(ax, cosf(roll)), vmul(ay, sinf(roll)));
    f.ay = vadd(vmul(ax, -sinf(roll)), vmul(ay, cosf(roll)));
    return f;
}

static void ff_box(MeshBuilder *mb, const FaceFrame *f, float dx, float dy, float hx, float hy,
                   float protrude, float roll, Color col)
{
    const float hz = 0.006f;
    Vector3 ax = vadd(vmul(f->ax, cosf(roll)), vmul(f->ay, sinf(roll)));
    Vector3 ay = vadd(vmul(f->ax, -sinf(roll)), vmul(f->ay, cosf(roll)));
    Vector3 c = vadd(f->p, vadd(vadd(vmul(f->ax, dx), vmul(f->ay, dy)), vmul(f->n, protrude - hz)));
    mb_box(mb, c, v3(hx, hy, hz), ax, ay, f->n, col, skin_one(BONE_HEAD));
}


/* Flat face features drawn as shapes that hug the curved face surface. Shapes are authored in
 * a local 2D space (x: -1 inner corner .. +1 outer corner, y: -1 .. +1 up) and mapped onto
 * the face with a centre, scale and roll, mirrored for the right side. */
typedef struct FaceMap {
    const HeadShape *h;
    float cx, cy, sx, sy, sg, c, s;
} FaceMap;

static FaceMap face_map(const HeadShape *h, float cx, float cy, float halfW, float halfH, float sg, float roll)
{
    FaceMap m = { h, cx, cy, halfW / (h->hw * 1.02f), halfH / (h->hh * 0.92f), sg, cosf(roll), sinf(roll) };
    return m;
}

static Vector3 fm_point(const FaceMap *m, float x, float y, float protrude)
{
    float xr = x * m->c - y * m->s, yr = x * m->s + y * m->c;
    FaceFrame f = face_frame(m->h, m->cx + m->sg * xr * m->sx, m->cy + yr * m->sy, 0.0f);
    return vadd(f.p, vmul(f.n, protrude));
}

/* filled convex-ish polygon as a fan around its centroid */
static void fm_poly(MeshBuilder *mb, const FaceMap *m, const float (*pts)[2], int n, float protrude, Color col)
{
    const Skin sk = skin_one(BONE_HEAD);
    float cx = 0.0f, cy = 0.0f;
    for (int i = 0; i < n; i++) { cx += pts[i][0]; cy += pts[i][1]; }
    Vector3 c = fm_point(m, cx / (float)n, cy / (float)n, protrude);
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        mb_tri(mb, c, fm_point(m, pts[i][0], pts[i][1], protrude), fm_point(m, pts[j][0], pts[j][1], protrude), col, sk, sk, sk);
    }
}

/* A band of varying thickness along a path; `outward` of each point's thickness lies away
 * from (ox, oy), the rest overlaps inward. */
static void fm_strip(MeshBuilder *mb, const FaceMap *m, const float (*pts)[2], const float *th, int n,
                     float ox, float oy, float outward, float protrude, Color col)
{
    const Skin sk = skin_one(BONE_HEAD);
    Vector3 prevIn = { 0 }, prevOut = { 0 };
    for (int i = 0; i < n; i++) {
        float dx = pts[i][0] - ox, dy = pts[i][1] - oy;
        float l = sqrtf(dx * dx + dy * dy);
        dx /= l; dy /= l;
        Vector3 in = fm_point(m, pts[i][0] - dx * th[i] * (1.0f - outward), pts[i][1] - dy * th[i] * (1.0f - outward), protrude);
        Vector3 out = fm_point(m, pts[i][0] + dx * th[i] * outward, pts[i][1] + dy * th[i] * outward, protrude);
        if (i > 0) mb_quad(mb, prevIn, prevOut, out, in, col, sk);
        prevIn = in;
        prevOut = out;
    }
}

/* Eye outline, inner corner -> over the top -> down the outer side -> along the bottom. */
static const float EYE_OUTLINE[][2] = {
    { -1.00f,  0.02f }, { -0.80f,  0.42f }, { -0.50f,  0.74f }, { -0.15f,  0.92f }, { 0.20f,  0.98f },
    {  0.55f,  0.90f }, {  0.82f,  0.70f }, {  0.98f,  0.42f }, {  1.02f,  0.10f }, { 0.95f, -0.25f },
    {  0.75f, -0.58f }, {  0.45f, -0.80f }, {  0.10f, -0.88f }, { -0.25f, -0.80f }, { -0.58f, -0.55f },
    { -0.85f, -0.25f },
};
/* lash thickness along the outline: thin at the inner corner, heaviest across the top and the
 * outer corner, then running on as a fine lower lash line - one connected stroke */
static const float LASH_FEM[]  = { 0.05f, 0.10f, 0.15f, 0.19f, 0.22f, 0.25f, 0.28f, 0.28f, 0.22f, 0.14f, 0.09f, 0.06f, 0.03f };
static const float LASH_MASC[] = { 0.05f, 0.08f, 0.10f, 0.12f, 0.13f, 0.14f, 0.15f, 0.14f, 0.10f, 0.06f, 0.035f };

/* Sutherland-Hodgman: clips polygon `in` to the convex, clockwise polygon `clip`. */
static int clip_poly(const float (*in)[2], int n, const float (*clip)[2], int nc, float (*out)[2])
{
    float buf[2][64][2];
    int cnt = n;
    for (int i = 0; i < n; i++) { buf[0][i][0] = in[i][0]; buf[0][i][1] = in[i][1]; }
    int cur = 0;
    for (int e = 0; e < nc && cnt > 0; e++) {
        const float *a = clip[e], *b = clip[(e + 1) % nc];
        const float ex = b[0] - a[0], ey = b[1] - a[1];
        float (*src)[2] = buf[cur], (*dst)[2] = buf[cur ^ 1];
        int m = 0;
        for (int i = 0; i < cnt; i++) {
            const float *p = src[i], *q = src[(i + 1) % cnt];
            float dp = ex * (p[1] - a[1]) - ey * (p[0] - a[0]);   /* <= 0: inside (clockwise) */
            float dq = ex * (q[1] - a[1]) - ey * (q[0] - a[0]);
            if (dp <= 0.0f && m < 63) { dst[m][0] = p[0]; dst[m][1] = p[1]; m++; }
            if ((dp <= 0.0f) != (dq <= 0.0f) && m < 63) {
                float t = dp / (dp - dq);
                dst[m][0] = p[0] + (q[0] - p[0]) * t;
                dst[m][1] = p[1] + (q[1] - p[1]) * t;
                m++;
            }
        }
        cnt = m;
        cur ^= 1;
    }
    for (int i = 0; i < cnt; i++) { out[i][0] = buf[cur][i][0]; out[i][1] = buf[cur][i][1]; }
    return cnt;
}

/* an ellipse trimmed to the eye opening, so the lids cover the top and bottom of the iris */
static void fm_ellipse_clipped(MeshBuilder *mb, const FaceMap *m, float ex, float ey, float rx, float ry,
                               const float (*clip)[2], int nc, float protrude, Color col)
{
    enum { N = 20 };
    float pts[N][2], out[64][2];
    for (int i = 0; i < N; i++) {
        float a = -TAU_F * (float)i / (float)N;   /* clockwise, like the outline */
        pts[i][0] = ex + rx * cosf(a);
        pts[i][1] = ey + ry * sinf(a);
    }
    int n = clip_poly((const float (*)[2])pts, N, clip, nc, out);
    if (n >= 3) fm_poly(mb, m, (const float (*)[2])out, n, protrude, col);
}


void face_blend(const FaceParams *a, const FaceParams *b, float t, FaceParams *out)
{
    const float *pa = (const float *)a, *pb = (const float *)b;
    float *po = (float *)out;
    for (size_t i = 0; i < sizeof(FaceParams) / sizeof(float); i++) po[i] = pa[i] + (pb[i] - pa[i]) * t;
}

static void build_eye(MeshBuilder *mb, const HeadShape *h, const FaceLook *d, const FaceParams *f, int side)
{
    const float fs = h->hh / 0.135f;
    const float sg = side_sign(side);
    const float masc = 1.0f - d->femininity;
    const float ew = 0.023f * fs * lerpf(1.0f, 1.03f, masc) * d->eyeSize;     /* half width */
    const float eh = 0.026f * fs * lerpf(1.0f, 0.70f, masc) * d->eyeSize;     /* half height of the eyeball */
    const FaceMap m = face_map(h, sg * 0.37f, -0.10f, ew, eh, sg, d->eyeTilt);
    const Color dark = { 30, 20, 28, 255 };
    const float lidTop = clampf(f->lidTop[side], 0.0f, 1.1f), lidBot = clampf(f->lidBot[side], 0.0f, 1.1f);

    if (lidTop < 0.14f) {
        /* closed: just the lash line, sagging a little, or arched up into a happy ^ */
        enum { K = 9 };
        float pts[K][2], th[K];
        const float happy = clampf(f->happyEyes, 0.0f, 1.0f);
        for (int k = 0; k < K; k++) {
            float x = -1.0f + 2.0f * (float)k / (float)(K - 1);
            pts[k][0] = x * 0.98f;
            pts[k][1] = lerpf(-0.06f, 0.42f, happy) * (1.0f - x * x) + lidTop * 0.4f - 0.04f;
            th[k] = (d->lashes ? 0.20f : 0.14f) * (0.55f + 0.45f * (1.0f - x * x));
        }
        fm_strip(mb, &m, (const float (*)[2])pts, th, K, 0.0f, -6.0f, 0.5f, 0.0033f, dark);
    } else {
        /* the lids close in over the eyeball: the opening is squashed, the eyeball keeps its size */
        enum { NO = COUNT_OF(EYE_OUTLINE) };
        float lid[NO][2];
        for (int i = 0; i < NO; i++) {
            lid[i][0] = EYE_OUTLINE[i][0];
            lid[i][1] = EYE_OUTLINE[i][1] * (EYE_OUTLINE[i][1] > 0.0f ? lidTop : lidBot);
        }
        const float (*clip)[2] = (const float (*)[2])lid;
        /* where the eye looks: the iris slides inside the opening (x mirrored per eye) */
        const float dx = clampf(f->lookX, -1.0f, 1.0f) * 0.30f * sg, dy = clampf(f->lookY, -1.0f, 1.0f) * 0.22f;
        const float pupil = f->pupil > 0.2f ? f->pupil : 1.0f;

        fm_poly(mb, &m, clip, NO, 0.0010f, (Color){ 246, 244, 242, 255 });                                              /* white */
        fm_ellipse_clipped(mb, &m, -0.05f + dx, 0.0f + dy, 0.58f, 0.84f, clip, NO, 0.0015f, col_scale(d->eyes, 0.55f));   /* iris, dark top */
        fm_ellipse_clipped(mb, &m, -0.05f + dx, -0.2f + dy, 0.50f, 0.62f, clip, NO, 0.0018f, col_scale(d->eyes, 1.08f)); /* lighter lower iris */
        fm_ellipse_clipped(mb, &m, -0.05f + dx, -0.46f + dy, 0.36f, 0.30f, clip, NO, 0.0021f, col_mix(d->eyes, WHITE, 0.3f));
        fm_ellipse_clipped(mb, &m, -0.05f + dx, 0.05f + dy, 0.24f * pupil, 0.42f * pupil, clip, NO, 0.0024f, (Color){ 18, 12, 22, 255 }); /* pupil */
        fm_ellipse_clipped(mb, &m, 0.22f + dx * 0.7f, 0.36f + dy * 0.7f, 0.17f, 0.15f, clip, NO, 0.0029f, WHITE);              /* highlights */
        fm_ellipse_clipped(mb, &m, -0.32f + dx * 0.7f, -0.30f + dy * 0.7f, 0.08f, 0.07f, clip, NO, 0.0029f, (Color){ 236, 240, 255, 255 });

        /* upper lid, outer corner and lower lash as one connected stroke */
        if (d->lashes) {
            fm_strip(mb, &m, clip, LASH_FEM, COUNT_OF(LASH_FEM), 0.0f, 0.05f, 0.75f, 0.0033f, dark);
            /* flick sweeping out and up from the outer corner */
            const float flick[3][2] = { { 0.72f, 0.92f * lidTop }, { 1.36f, 0.98f * lidTop }, { 1.08f, 0.52f * lidTop } };
            fm_poly(mb, &m, flick, 3, 0.0033f, dark);
        } else {
            fm_strip(mb, &m, clip, LASH_MASC, COUNT_OF(LASH_MASC), 0.0f, 0.05f, 0.75f, 0.0033f, dark);
        }
    }

    /* brow: a tapered arc, sitting closer to the lid when the eye is less open; browAngle tips the
     * inner end down (angry) or up (worried) */
    const float lidRest = fmaxf(lidTop, 0.5f);
    const float browY = 0.23f - 0.04f * (1.0f - lidRest) / 0.24f + f->brow[side];
    const FaceMap bm = face_map(h, sg * 0.38f, browY, ew * 1.05f, eh, sg, d->eyeTilt * 0.5f + d->browTilt + f->browAngle);
    static const float BROW[][2] = { { -0.95f, 0.0f }, { -0.5f, 0.17f }, { 0.0f, 0.25f }, { 0.5f, 0.22f }, { 0.95f, 0.06f } };
    const float browTh[] = { 0.15f, 0.14f, 0.12f, 0.09f, 0.04f };
    float scaled[5];
    for (int i = 0; i < 5; i++) scaled[i] = browTh[i] * lerpf(1.0f, 1.4f, masc);
    fm_strip(mb, &bm, BROW, scaled, 5, 0.0f, -1.5f, 0.5f, 0.0020f, d->brows);
}

/* Mouth: a closed line (a gentle curve, turned up for a smile, down for a frown, tipped to one
 * side for a smirk), or an open mouth: a round O, or a D when it smiles (laughing). */
static void build_mouth(MeshBuilder *mb, const HeadShape *h, const FaceLook *d, const FaceParams *f)
{
    const float fs = h->hh / 0.135f;
    const float c = f->mouthCurve, skew = clampf(f->mouthSkew, -1.0f, 1.0f) * 0.16f;
    const float smileK = clampf((c - 0.08f) / 0.26f, 0.0f, 1.0f);
    const float open = clampf(f->mouthOpen, 0.0f, 1.2f);
    const float halfW = 0.0080f * fs * clampf(f->mouthWidth, 0.3f, 2.2f);
    enum { K = 9 };
    const float tongue = clampf(f->tongue, 0.0f, 1.0f);
    if (tongue > 0.08f) {
        /* out over the lower lip, round at the end, a crease down the middle */
        const Color pink = col_mix(d->lips, (Color){ 224, 108, 120, 255 }, 0.7f);
        const FaceMap m = face_map(h, 0.0f, -0.56f, 0.0080f * fs, 0.0080f * fs, 1.0f, 0.0f);
        const float tx = clampf(f->tongueX, -1.0f, 1.0f) * 0.62f, w = 0.42f, len = 1.25f * tongue;
        float poly[K + 2][2];
        for (int k = 0; k < K; k++) {
            float a = PI * (float)k / (float)(K - 1);
            poly[k][0] = tx + w * cosf(a);
            poly[k][1] = -fmaxf(len - w, 0.0f) - fminf(len, w) * sinf(a);
        }
        poly[K][0] = tx - w;
        poly[K][1] = 0.1f;
        poly[K + 1][0] = tx + w;
        poly[K + 1][1] = 0.1f;
        fm_poly(mb, &m, (const float (*)[2])poly, K + 2, 0.0022f, pink);
        const float crease[2][2] = { { tx, 0.0f }, { tx, -len * 0.62f } };
        const float thin[2] = { 0.07f, 0.04f };
        fm_strip(mb, &m, crease, thin, 2, 6.0f, 0.0f, 0.5f, 0.0026f, col_scale(pink, 0.72f));
    }
    if (open > 0.06f) {
        const FaceMap m = face_map(h, 0.0f, -0.555f - 0.035f * open, halfW, halfW, 1.0f, 0.0f);
        /* clockwise: along the top edge left to right, then back along the bottom */
        float poly[2 * K][2];
        float lowest = 0.0f;
        for (int k = 0; k < K; k++) {
            float x = -1.0f + 2.0f * (float)k / (float)(K - 1);
            float r = sqrtf(fmaxf(0.0f, 1.0f - x * x));
            poly[k][0] = x;
            poly[k][1] = c * x * x + skew * x + open * 0.7f * r * (1.0f - 0.8f * smileK);
            float xb = -x;
            float rb = sqrtf(fmaxf(0.0f, 1.0f - xb * xb));
            poly[K + k][0] = xb;
            poly[K + k][1] = c * xb * xb + skew * xb - open * 2.0f * rb * lerpf(1.0f, 0.75f, smileK);
            lowest = fminf(lowest, poly[K + k][1]);
        }
        fm_poly(mb, &m, (const float (*)[2])poly, 2 * K, 0.0012f, (Color){ 92, 34, 44, 255 });
        fm_ellipse_clipped(mb, &m, 0.0f, lowest * 0.62f, 0.62f, -lowest * 0.32f, (const float (*)[2])poly, 2 * K, 0.0016f,
                           col_mix(d->lips, (Color){ 210, 100, 110, 255 }, 0.6f));   /* tongue */
        return;
    }
    const FaceMap m = face_map(h, 0.0f, -0.55f - 0.005f * smileK, halfW, halfW, 1.0f, 0.0f);
    float pts[K][2], th[K];
    for (int k = 0; k < K; k++) {
        float x = -1.0f + 2.0f * (float)k / (float)(K - 1);
        pts[k][0] = x;
        pts[k][1] = c * x * x + skew * x;
        th[k] = lerpf(0.20f, 0.24f, smileK) * (0.45f + 0.55f * (1.0f - x * x));
    }
    fm_strip(mb, &m, (const float (*)[2])pts, th, K, 0.0f, -8.0f, 0.5f, 0.0012f, col_scale(d->lips, 0.55f));
    const float bite = clampf(f->bite, 0.0f, 1.0f);
    if (bite > 0.08f) {
        /* two front teeth over the lower lip, which bulges out under them */
        const float lip[5][2] = { { -0.62f, -0.30f }, { -0.3f, -0.62f }, { 0.0f, -0.72f }, { 0.3f, -0.62f }, { 0.62f, -0.30f } };
        const float lipTh[5] = { 0.10f * bite, 0.22f * bite, 0.26f * bite, 0.22f * bite, 0.10f * bite };
        fm_strip(mb, &m, lip, lipTh, 5, 0.0f, 4.0f, 0.5f, 0.0014f, col_scale(d->lips, 0.86f));
        for (int k = 0; k < 2; k++) {
            const float x0 = k ? 0.02f : -0.36f, x1 = x0 + 0.34f, y1 = -0.44f * bite;
            const float tooth[4][2] = { { x0, 0.02f }, { x1, 0.02f }, { x1 - 0.03f, y1 }, { x0 + 0.03f, y1 } };
            fm_poly(mb, &m, tooth, 4, 0.0020f, (Color){ 246, 242, 234, 255 });
        }
    }
}

static HeadShape head_from_rig(const FaceRig *r)
{
    HeadShape h;
    h.c = v3(r->c[0], r->c[1], r->c[2]);
    h.hw = r->hw; h.hh = r->hh; h.hd = r->hd;
    h.jaw = r->jaw; h.chin = r->chin; h.chinTaper = r->chinTaper;
    return h;
}

void face_build(const FaceLook *d, const FaceRig *rig, const FaceParams *f, MeshBuilder *mb)
{
    const HeadShape h = head_from_rig(rig);
    const float fs = h.hh / 0.135f;
    mb->curTag = MB_TAG_HEAD;
    build_eye(mb, &h, d, f, 0);
    build_eye(mb, &h, d, f, 1);
    build_mouth(mb, &h, d, f);
    if (f->blush > 0.03f) {
        Color bc = col_mix(d->skin, (Color){ 240, 120, 140, 255 }, 0.45f * clampf(f->blush, 0.0f, 1.6f));
        for (int side = 0; side < 2; side++) {
            float sg = side_sign(side);
            FaceFrame bf = face_frame(&h, sg * 0.46f, -0.32f, 0.0f);
            ff_box(mb, &bf, 0.0f, 0.0f, 0.016f * fs, 0.0055f * fs, 0.0012f, 0.0f, bc);
        }
    }
}
