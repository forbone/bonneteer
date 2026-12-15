/* meshbuilder.h - builds flat-shaded, vertex-coloured, skinned triangle soups.
 *
 * Every triangle owns its three vertices (no index sharing) so normals can be computed per face
 * after skinning, which gives the faceted low-poly look even while the mesh deforms.
 * Each vertex carries up to 4 bone influences.
 */
#ifndef CHARACTER_MESHBUILDER_H
#define CHARACTER_MESHBUILDER_H

#include <stdbool.h>
#include "raylib.h"

typedef struct Skin {
    unsigned char bone[4];
    float w[4];
} Skin;

Skin skin_one(int bone);
Skin skin_two(int boneA, int boneB, float t);   /* t = 0 -> all A, t = 1 -> all B */
Skin skin_mix(Skin a, Skin b, float t);         /* general blend, keeps the 4 strongest */

/* What a triangle belongs to; used by tools/tests (e.g. the clothing clip test). */
enum {
    MB_TAG_OTHER = 0,
    MB_TAG_BODY,        /* torso, neck and legs, including clothing painted onto them */
    MB_TAG_LIMB,        /* arms and hands */
    MB_TAG_HEAD,        /* head, face, ears, facial hair */
    MB_TAG_HAIR,
    MB_TAG_SHELL0,      /* garment shells around the body: MB_TAG_SHELL0 + i for hem i ... */
    MB_TAG_CAPE = MB_TAG_SHELL0 + 8,
    MB_TAG_CAPELET = MB_TAG_SHELL0 + 9,
};

typedef struct MeshBuilder {
    int count, cap;     /* vertices (count / 3 triangles) */
    Vector3 *pos;
    Color *col;
    Skin *skin;
    unsigned char *tag; /* per vertex */
    unsigned char curTag;
} MeshBuilder;

void mb_init(MeshBuilder *mb);
void mb_free(MeshBuilder *mb);

void mb_tri(MeshBuilder *mb, Vector3 a, Vector3 b, Vector3 c, Color col, Skin sa, Skin sb, Skin sc);
void mb_quad(MeshBuilder *mb, Vector3 a, Vector3 b, Vector3 c, Vector3 d, Color col, Skin s);

/* Grid of rows x cols points (row-major). Optionally wraps around the columns (tubes / lofts).
 * cellCols holds (rows-1) * (wrap ? cols : cols-1) colours, or NULL to use `fallback`. */
void mb_grid(MeshBuilder *mb, const Vector3 *pts, const Skin *skins, int cols, int rows,
             bool wrapCols, const Color *cellCols, Color fallback);
/* Triangle fan closing a ring of n points. */
void mb_cap(MeshBuilder *mb, const Vector3 *ring, const Skin *skins, int n, Color col);
/* Oriented box; ax/ay/az are unit axes, half are half-extents along them. */
void mb_box(MeshBuilder *mb, Vector3 center, Vector3 half, Vector3 ax, Vector3 ay, Vector3 az, Color col, Skin s);
/* Axis-aligned lat/long ellipsoid from the north pole down to latMin (radians, -PI/2 = closed). */
void mb_ellipsoid(MeshBuilder *mb, Vector3 center, Vector3 radii, int segs, int rings, float latMin, Color col, Skin s);

void mb_compute_flat_normals(const float *verts, float *normals, int vertexCount);

/* Smooth normals with a smoothing angle (like a DCC tool's "auto smooth"): each corner averages
 * the normals of the faces that share its position, but only faces within `maxAngleDeg` of its
 * own face. Curved surfaces shade smoothly while sharp creases (boxes, caps) stay hard.
 * The position groups are found once from the bind pose; normals can then be recomputed every
 * frame from the skinned positions. */
typedef struct NormalSmoother {
    int vertexCount, groupCount;
    int *group;         /* per vertex: index of its position group */
    int *start;         /* groupCount + 1 offsets into faces */
    int *faces;         /* triangle indices touching each group */
    float *faceN;       /* scratch: area-weighted face normals */
    float *faceU;       /* scratch: unit face normals */
    float cosLimit;
} NormalSmoother;

void ns_init(NormalSmoother *ns, const Vector3 *bindPos, int vertexCount, float maxAngleDeg);
void ns_free(NormalSmoother *ns);
void ns_compute(NormalSmoother *ns, const float *verts, float *normals);
/* Creates a GPU mesh (non-indexed) with positions, flat normals and colours. */
Mesh mb_to_mesh(const MeshBuilder *mb, bool dynamic);

#endif
