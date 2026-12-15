/* clip_test.c - headless check that bodies never poke through garment shells.
 *
 * For many random characters, in the bind pose and at several points of the idle animation (or,
 * with --sit, seated: see check_seated),
 * every torso / leg vertex (MB_TAG_BODY, which includes clothing painted onto the body) is
 * tested against each garment shell (skirts, coat tails, robes, capes, capelets, hoods). A horizontal ray is
 * cast from the body's vertical axis (through the pelvis) through the vertex; if the shell is
 * hit along that ray, the vertex must lie inside the shell's outermost hit. Anything further
 * out is the body showing through the garment.
 *
 *   clip_test [--seeds N] [--start SEED] [--tolerance MM] [--outfit KIND] [--verbose]
 *
 * Exits with 1 if any vertex pokes through by more than the tolerance.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"
#include "raymath.h"
#include "character/animation.h"
#include "character/chargen.h"
#include "character/meshbuilder.h"
#include "character/skeleton.h"

#define MAX_SHELLS 10
#define BIN_SIZE 0.01f
#define BIN_COUNT 260   /* 0 .. 2.6 m */

typedef struct Bins {
    int *start;   /* BIN_COUNT + 1 */
    int *tris;
} Bins;

/* Moller-Trumbore, returns distance along the ray or -1 */
static float ray_tri(Vector3 o, Vector3 d, Vector3 a, Vector3 b, Vector3 c)
{
    Vector3 e1 = Vector3Subtract(b, a), e2 = Vector3Subtract(c, a);
    Vector3 p = Vector3CrossProduct(d, e2);
    float det = Vector3DotProduct(e1, p);
    if (fabsf(det) < 1e-12f) return -1.0f;
    float inv = 1.0f / det;
    Vector3 t = Vector3Subtract(o, a);
    float u = Vector3DotProduct(t, p) * inv;
    if (u < 0.0f || u > 1.0f) return -1.0f;
    Vector3 q = Vector3CrossProduct(t, e1);
    float v = Vector3DotProduct(d, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return -1.0f;
    float dist = Vector3DotProduct(e2, q) * inv;
    return dist > 0.0f ? dist : -1.0f;
}

static int bin_of(float y)
{
    int b = (int)floorf(y / BIN_SIZE);
    return b < 0 ? 0 : (b >= BIN_COUNT ? BIN_COUNT - 1 : b);
}

/* bucket the triangles of one shell by the height bins they span */
static void build_bins(Bins *bins, const Vector3 *p, const unsigned char *tag, int n, unsigned char want)
{
    int *count = calloc(BIN_COUNT + 1, sizeof(int));
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            bins->start = calloc(BIN_COUNT + 1, sizeof(int));
            for (int i = 0; i < BIN_COUNT; i++) bins->start[i + 1] = bins->start[i] + count[i];
            bins->tris = malloc(sizeof(int) * (size_t)(bins->start[BIN_COUNT] + 1));
            memset(count, 0, sizeof(int) * (BIN_COUNT + 1));
        }
        for (int t = 0; t < n / 3; t++) {
            if (tag[t * 3] != want) continue;
            float y0 = fminf(p[t * 3].y, fminf(p[t * 3 + 1].y, p[t * 3 + 2].y));
            float y1 = fmaxf(p[t * 3].y, fmaxf(p[t * 3 + 1].y, p[t * 3 + 2].y));
            for (int b = bin_of(y0); b <= bin_of(y1); b++) {
                if (pass == 0) count[b]++;
                else bins->tris[bins->start[b] + count[b]++] = t;
            }
        }
    }
    free(count);
}

static void free_bins(Bins *b)
{
    free(b->start);
    free(b->tris);
}

typedef struct Result { int bad; float worst; int worstShell; Vector3 worstPos; } Result;

static bool g_detail = false;
static float g_poseTime = 0.0f;   /* for --detail output: < 0 = bind pose */

static Result check_pose(const Vector3 *p, const unsigned char *tag, int n, Vector3 axis, float tol)
{
    Result r = { 0, 0.0f, -1, { 0 } };
    Bins bins[MAX_SHELLS];
    bool present[MAX_SHELLS] = { 0 };
    for (int i = 0; i < n; i++) {
        int s = (int)tag[i] - MB_TAG_SHELL0;
        if (s >= 0 && s < MAX_SHELLS) present[s] = true;
    }
    for (int s = 0; s < MAX_SHELLS; s++) if (present[s]) build_bins(&bins[s], p, tag, n, (unsigned char)(MB_TAG_SHELL0 + s));

    for (int i = 0; i < n; i++) {
        if (tag[i] != MB_TAG_BODY) continue;
        Vector3 v = p[i];
        Vector3 o = { axis.x, v.y, axis.z };
        Vector3 d = { v.x - o.x, 0.0f, v.z - o.z };
        float rad = sqrtf(d.x * d.x + d.z * d.z);
        if (rad < 1e-4f) continue;
        d.x /= rad; d.z /= rad;
        int b = bin_of(v.y);
        for (int s = 0; s < MAX_SHELLS; s++) {
            if (!present[s]) continue;
            float far = -1.0f;
            for (int k = bins[s].start[b]; k < bins[s].start[b + 1]; k++) {
                int t = bins[s].tris[k];
                float h = ray_tri(o, d, p[t * 3], p[t * 3 + 1], p[t * 3 + 2]);
                if (h > far) far = h;
            }
            if (far < 0.0f) continue;   /* the shell doesn't cover this direction (e.g. open coat front) */
            float pen = rad - far;
            if (pen > tol) {
                if (g_detail) {
                    float ang = atan2f(d.z, d.x) * RAD2DEG;
                    printf("   %-11s y=%.3f  angle=%4.0f (90=front)  r=%.3f  shell=%.3f  pen=%.1fmm\n",
                           g_poseTime < 0.0f ? "bind" : TextFormat("idle t=%.1f", g_poseTime), v.y, ang, rad, far, pen * 1000.0f);
                }
                r.bad++;
                if (pen > r.worst) { r.worst = pen; r.worstShell = s; r.worstPos = v; }
            }
        }
    }
    for (int s = 0; s < MAX_SHELLS; s++) if (present[s]) free_bins(&bins[s]);
    return r;
}

/* Seated (--sit): the thighs are level, so the ray from the pelvis axis means nothing. Instead
 * each thigh vertex is tested along the ray out from its thigh bone (the hip-knee segment): where
 * a garment shell is hit along it, the vertex must be inside that hit. A ray that meets no shell
 * is fine (the lap of a short skirt, say, doesn't reach the knee). */
static Result check_seated(const MeshBuilder *mb, const Vector3 *p, const Matrix *world, float tol)
{
    Result r = { 0, 0.0f, -1, { 0 } };
    for (int i = 0; i < mb->count; i++) {
        if (mb->tag[i] != MB_TAG_BODY) continue;
        const Skin *sk = &mb->skin[i];
        int bone = -1;
        for (int j = 0; j < 4; j++)
            if (sk->w[j] > 0.6f && (sk->bone[j] == BONE_THIGH_L || sk->bone[j] == BONE_THIGH_R)) bone = sk->bone[j];
        if (bone < 0) continue;
        Vector3 hip = Vector3Transform(Vector3Zero(), world[bone]), knee = Vector3Transform(Vector3Zero(), world[bone + 1]);
        Vector3 v = p[i], ab = Vector3Subtract(knee, hip);
        float t = Clamp(Vector3DotProduct(Vector3Subtract(v, hip), ab) / Vector3DotProduct(ab, ab), 0.0f, 1.0f);
        if (t < 0.15f || t > 0.9f) continue;   /* the hip and knee joints themselves fold the skin */
        Vector3 o = Vector3Add(hip, Vector3Scale(ab, t)), d = Vector3Subtract(v, o);
        float rad = Vector3Length(d);
        if (rad < 1e-4f) continue;
        d = Vector3Scale(d, 1.0f / rad);
        for (int s = 0; s < MAX_SHELLS; s++) {
            float far = -1.0f;
            for (int k = 0; k + 2 < mb->count; k += 3) {
                if (mb->tag[k] != MB_TAG_SHELL0 + s) continue;
                float h = ray_tri(o, d, p[k], p[k + 1], p[k + 2]);
                if (h > 0.0f && h < 0.4f && h > far) far = h;
            }
            if (far < 0.0f) continue;
            float pen = rad - far;
            if (pen > tol) {
                if (g_detail)
                    printf("   %s thigh t=%.2f  dir (%.2f, %.2f, %.2f)  r=%.3f  shell %d at %.3f  pen=%.1fmm\n", bone == BONE_THIGH_L ? "left" : "right", t,
                           d.x, d.y, d.z, rad, s, far, pen * 1000.0f);
                r.bad++;
                if (pen > r.worst) { r.worst = pen; r.worstShell = s; r.worstPos = v; }
            }
        }
    }
    return r;
}

static void skin_positions(const MeshBuilder *mb, const Matrix *skinMat, Vector3 *out)
{
    for (int i = 0; i < mb->count; i++) {
        Vector3 acc = { 0 };
        for (int j = 0; j < 4; j++) {
            float w = mb->skin[i].w[j];
            if (w <= 0.0f) continue;
            acc = Vector3Add(acc, Vector3Scale(Vector3Transform(mb->pos[i], skinMat[mb->skin[i].bone[j]]), w));
        }
        out[i] = acc;
    }
}

static const char *shell_name(const CharacterDesc *d, int s)
{
    if (s + MB_TAG_SHELL0 == MB_TAG_CAPE) return "cape";
    if (s + MB_TAG_SHELL0 == MB_TAG_CAPELET) return d->outfit.hood ? "hood" : "capelet";
    if (s < d->outfit.hemCount) {
        const Hem *h = &d->outfit.hems[s];
        if (h->fromWaist) return h->pleats ? "pleated skirt" : "skirt";
        return h->openFront > 0.01f ? "coat tails" : (h->len > 0.8f ? "robe" : "tunic hem");
    }
    return "?";
}

int main(int argc, char **argv)
{
    int seeds = 300;
    unsigned start = 1;
    float tolMM = 2.0f;
    int outfit = -1;
    bool verbose = false, sit = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seeds") && i + 1 < argc) seeds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--start") && i + 1 < argc) start = (unsigned)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--tolerance") && i + 1 < argc) tolMM = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--outfit") && i + 1 < argc) outfit = atoi(argv[++i]);   /* every character in this outfit kind */
        else if (!strcmp(argv[i], "--verbose")) verbose = true;
        else if (!strcmp(argv[i], "--detail")) g_detail = true;   /* list every offending vertex */
        else if (!strcmp(argv[i], "--sit")) sit = true;           /* seated instead (thighs level, shins down) */
    }
    const float tol = tolMM * 0.001f;
    /* bind pose, then the idle animation sampled across its loop */
    const float poseTimes[] = { -1.0f, 0.0f, 0.7f, 1.4f, 2.1f, 2.8f, 3.5f };
    const int nPoses = (int)(sizeof poseTimes / sizeof poseTimes[0]);

    int failed = 0, checked = 0;
    float worstAll = 0.0f;
    for (int k = 0; k < seeds; k++) {
        unsigned seed = start + (unsigned)k;
        CharacterDesc d;
        chargen_random_outfit(seed, -1, outfit, &d);
        if (d.outfit.hemCount == 0 && !d.outfit.cape && !d.outfit.capelet && !d.outfit.hood) continue;   /* nothing to clip through */
        Skeleton sk;
        MeshBuilder mb;
        mb_init(&mb);
        chargen_build(&d, &sk, &mb);
        Vector3 *p = malloc(sizeof(Vector3) * (size_t)mb.count);
        checked++;

        Animator anim;
        animator_init(&anim, anim_idle());
        Pose pose;
        pose_identity(&pose);
        float animTime = 0.0f;
        Result worst = { 0, 0.0f, -1, { 0 } };
        float worstTime = 0.0f;
        int totalBad = 0;
        for (int pi = 0; pi < (sit ? 2 : nPoses); pi++) {
            Matrix world[MAX_BONES], skinMat[MAX_BONES];
            if (sit) {
                /* knees together, then a little apart */
                float apart = pi == 0 ? 0.0f : 9.0f;
                pose_identity(&pose);
                pose.local[BONE_THIGH_L].r = quat_from_euler_deg(-88.0f, 0.0f, -apart);
                pose.local[BONE_THIGH_R].r = quat_from_euler_deg(-88.0f, 0.0f, apart);
                pose.local[BONE_SHIN_L].r = quat_from_euler_deg(85.0f, 0.0f, 0.0f);
                pose.local[BONE_SHIN_R].r = quat_from_euler_deg(85.0f, 0.0f, 0.0f);
                skeleton_compute(&sk, &pose, world, skinMat);
                skin_positions(&mb, skinMat, p);
                Result r = check_seated(&mb, p, world, tol);
                totalBad += r.bad;
                if (r.worst > worst.worst) { worst = r; worstTime = (float)pi; }
                continue;
            }
            if (poseTimes[pi] < 0.0f) {
                pose_identity(&pose);
            } else {
                float dt = poseTimes[pi] - animTime;
                animator_update(&anim, dt, &pose);
                animTime = poseTimes[pi];
            }
            skeleton_compute(&sk, &pose, world, skinMat);
            skin_positions(&mb, skinMat, p);
            Vector3 axis = Vector3Transform(Vector3Zero(), world[BONE_PELVIS]);
            g_poseTime = poseTimes[pi];
            Result r = check_pose(p, mb.tag, mb.count, axis, tol);
            totalBad += r.bad;
            if (r.worst > worst.worst) { worst = r; worstTime = poseTimes[pi]; }
        }
        worst.bad = totalBad;
        if (worst.bad > 0) {
            failed++;
            if (worst.worst > worstAll) worstAll = worst.worst;
            char outfit[256];
            chargen_outfit_summary(&d.outfit, outfit, sizeof outfit);
            printf("seed %-6u %4d verts poke through, worst %.1f mm through the %s at y=%.2f (%s) - %s: %s\n",
                   seed, worst.bad, worst.worst * 1000.0f, shell_name(&d, worst.worstShell), worst.worstPos.y,
                   sit ? (worstTime > 0.5f ? "seated, knees apart" : "seated") : worstTime < 0.0f ? "bind pose" : TextFormat("idle t=%.1f", worstTime),
                   chargen_outfit_name(d.outfit.kind), outfit);
        } else if (verbose) {
            printf("seed %-6u ok\n", seed);
        }
        free(p);
        mb_free(&mb);
    }
    printf("\n%d of %d characters with skirts/coats/capes clip (tolerance %.1f mm, worst %.1f mm)\n",
           failed, checked, tolMM, worstAll * 1000.0f);
    return failed ? 1 : 0;
}
