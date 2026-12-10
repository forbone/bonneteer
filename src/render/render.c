#include "render/render.h"

#include <math.h>
#include <string.h>
#include "character/meshbuilder.h"
#include "core/rng.h"
#include "raymath.h"
#include "rlgl.h"

/* desktop: GLSL 3.30; the browser (Emscripten, WebGL 2): GLSL ES 3.00 */
#ifdef __EMSCRIPTEN__
#define GLSL_HEADER "#version 300 es\nprecision highp float;\nprecision highp int;\n"
#else
#define GLSL_HEADER "#version 330\n"
#endif

static const char *LIT_VS =
    GLSL_HEADER
    "in vec3 vertexPosition;\n"
    "in vec3 vertexNormal;\n"
    "in vec4 vertexColor;\n"
    "uniform mat4 mvp;\n"
    "uniform mat4 matModel;\n"
    "uniform mat4 matNormal;\n"
    "out vec3 fragPos;\n"
    "out vec3 fragNormal;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    fragPos = vec3(matModel * vec4(vertexPosition, 1.0));\n"
    "    fragNormal = normalize(vec3(matNormal * vec4(vertexNormal, 0.0)));\n"
    "    fragColor = vertexColor;\n"
    "    gl_Position = mvp * vec4(vertexPosition, 1.0);\n"
    "}\n";

static const char *LIT_FS =
    GLSL_HEADER
    "in vec3 fragPos;\n"
    "in vec3 fragNormal;\n"
    "in vec4 fragColor;\n"
    "uniform vec4 colDiffuse;\n"
    "uniform vec3 viewPos;\n"
    "uniform float outlineMask;\n"
    "uniform float rimMask;\n"                         /* rim light on (characters) / off (scenery) */
    "uniform vec2 fogParams;\n"                        /* start, range */
    "uniform float ambient;\n"                         /* < 0: no point lights (fully lit) */
    "uniform vec3 ambientTint;\n"                      /* the colour of the light that isn't torches (night: blue) */
    "uniform int lightCount;\n"
    "uniform vec4 lights[16];\n"                       /* xyz position, w radius */
    "uniform vec3 lightColors[16];\n"
    "uniform vec4 cutFrom;\n"                          /* camera position, w = cut radius (0 = off) */
    "uniform vec3 cutTo;\n"                            /* what the camera looks at */
    "layout(location = 0) out vec4 finalColor;\n"
    "layout(location = 1) out vec4 gbuf;\n"            /* albedo + 1/depth for the outline pass */
    "uniform vec3 fogColor;\n"                         /* RENDER_BG_COLOR, or an evening sky */
    "void main() {\n"
    /* cutaway: walls between the camera and the player are cut down to a stub */
    "    if (cutFrom.w > 0.0 && fragPos.y > 0.3) {\n"
    "        vec3 ab = cutTo - cutFrom.xyz;\n"
    "        float t = dot(fragPos - cutFrom.xyz, ab) / dot(ab, ab);\n"
    "        if (t > 0.0 && t < 1.0 && length(fragPos - (cutFrom.xyz + ab * t)) < cutFrom.w) discard;\n"
    "    }\n"
    "    vec3 n = normalize(fragNormal);\n"
    "    if (!gl_FrontFacing) n = -n;\n"                  /* double-sided: always face the viewer */
    "    vec3 albedo = fragColor.rgb * colDiffuse.rgb;\n"
    "    bool emissive = fragColor.a < 0.99;\n"           /* vertex alpha < 1 marks glowing parts (flames) */
    "    vec3 keyDir = normalize(vec3(0.40, 0.80, 0.90));\n"
    "    vec3 rimDir = normalize(vec3(-0.30, 0.35, -1.00));\n"
    "    vec3 v = normalize(viewPos - fragPos);\n"
    "    float ndl = dot(n, keyDir);\n"
    /* cel shading: one hard terminator, cool lilac shadows, a slight gradient inside the light */
    "    float lit = smoothstep(-0.10, -0.03, ndl);\n"
    "    vec3 shadowTint = vec3(0.60, 0.58, 0.76);\n"
    "    vec3 shade = mix(shadowTint, vec3(1.0), lit) * (0.93 + 0.07 * max(ndl, 0.0));\n"
    "    vec3 c = albedo * shade;\n"
    /* thin bright rim from behind, only near the silhouette */
    "    float fres = pow(1.0 - max(dot(n, v), 0.0), 4.0);\n"
    "    float rim = smoothstep(0.35, 0.45, fres) * smoothstep(-0.2, 0.3, dot(n, rimDir));\n"
    "    c += rim * 0.22 * vec3(0.75, 0.82, 1.0) * outlineMask * rimMask;\n"
    /* point lights (torches, lanterns) in soft toon bands, a little stronger on
     * surfaces facing the light */
    "    if (ambient >= 0.0) {\n"
    "        vec3 L = vec3(ambient) * ambientTint;\n"
    "        for (int i = 0; i < 16; i++) {\n"
    "            if (i >= lightCount) break;\n"
    "            vec3 toL = lights[i].xyz - fragPos;\n"
    "            float dist = length(toL);\n"
    "            float f = 1.0 - smoothstep(lights[i].w * 0.12, lights[i].w, dist);\n"
    "            f *= 0.55 + 0.45 * max(dot(n, toL / max(dist, 1e-4)), 0.0);\n"
    "            float q = f * 4.0;\n"
    "            f = (floor(q) + smoothstep(0.0, 0.25, fract(q))) / 4.0;\n"
    "            L += lightColors[i] * f;\n"
    "        }\n"
    "        c *= min(L, vec3(1.4));\n"
    "    }\n"
    "    float d = length(viewPos - fragPos);\n"
    "    float fog = clamp((d - fogParams.x) / fogParams.y, 0.0, 0.85);\n"
    "    if (emissive) { c = albedo * 1.25; fog *= 0.3; }\n"
    "    c = mix(c, fogColor, fog);\n"
    "    finalColor = vec4(c, 1.0);\n"
    "    gbuf = vec4(albedo, gl_FragCoord.w * outlineMask);\n"
    "}\n";

static int g_outlineLoc = -1;
static int g_fogLoc = -1, g_ambientLoc = -1, g_lightCountLoc = -1, g_lightsLoc = -1, g_lightColorsLoc = -1;
static int g_cutFromLoc = -1, g_cutToLoc = -1, g_rimLoc = -1, g_fogColorLoc = -1, g_tintLoc = -1;

Shader render_load_lit_shader(void)
{
    Shader sh = LoadShaderFromMemory(LIT_VS, LIT_FS);
    sh.locs[SHADER_LOC_MATRIX_MODEL] = GetShaderLocation(sh, "matModel");
    sh.locs[SHADER_LOC_MATRIX_NORMAL] = GetShaderLocation(sh, "matNormal");
    sh.locs[SHADER_LOC_VECTOR_VIEW] = GetShaderLocation(sh, "viewPos");
    g_outlineLoc = GetShaderLocation(sh, "outlineMask");
    g_fogLoc = GetShaderLocation(sh, "fogParams");
    g_ambientLoc = GetShaderLocation(sh, "ambient");
    g_tintLoc = GetShaderLocation(sh, "ambientTint");
    g_lightCountLoc = GetShaderLocation(sh, "lightCount");
    g_lightsLoc = GetShaderLocation(sh, "lights");
    g_lightColorsLoc = GetShaderLocation(sh, "lightColors");
    g_cutFromLoc = GetShaderLocation(sh, "cutFrom");
    g_cutToLoc = GetShaderLocation(sh, "cutTo");
    g_rimLoc = GetShaderLocation(sh, "rimMask");
    g_fogColorLoc = GetShaderLocation(sh, "fogColor");
    render_set_outlined(sh, true);
    render_reset_scene_params(sh);
    return sh;
}

void render_set_fog(Shader sh, float start, float range)
{
    float v[2] = { start, range };
    SetShaderValue(sh, g_fogLoc, v, SHADER_UNIFORM_VEC2);
}

void render_set_fog_color(Shader sh, Color c)
{
    float v[3] = { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f };
    SetShaderValue(sh, g_fogColorLoc, v, SHADER_UNIFORM_VEC3);
}

void render_set_lights(Shader sh, float ambient, const Vector4 *lights, const Vector3 *colors, int count)
{
    if (count > RENDER_MAX_LIGHTS) count = RENDER_MAX_LIGHTS;
    if (count < 0) count = 0;
    SetShaderValue(sh, g_ambientLoc, &ambient, SHADER_UNIFORM_FLOAT);
    SetShaderValue(sh, g_lightCountLoc, &count, SHADER_UNIFORM_INT);
    if (count > 0) {
        SetShaderValueV(sh, g_lightsLoc, lights, SHADER_UNIFORM_VEC4, count);
        SetShaderValueV(sh, g_lightColorsLoc, colors, SHADER_UNIFORM_VEC3, count);
    }
}

void render_set_ambient_tint(Shader sh, Vector3 tint)
{
    SetShaderValue(sh, g_tintLoc, &tint, SHADER_UNIFORM_VEC3);
}

void render_set_cutaway(Shader sh, bool on, Vector3 from, Vector3 to, float radius)
{
    float f[4] = { from.x, from.y, from.z, on ? radius : 0.0f };
    SetShaderValue(sh, g_cutFromLoc, f, SHADER_UNIFORM_VEC4);
    SetShaderValue(sh, g_cutToLoc, &to, SHADER_UNIFORM_VEC3);
}

void render_set_rim(Shader sh, bool on)
{
    float v = on ? 1.0f : 0.0f;
    SetShaderValue(sh, g_rimLoc, &v, SHADER_UNIFORM_FLOAT);
}

void render_reset_scene_params(Shader sh)
{
    render_set_rim(sh, true);
    render_set_fog(sh, 6.0f, 10.0f);
    render_set_fog_color(sh, RENDER_BG_COLOR);
    render_set_lights(sh, -1.0f, NULL, NULL, 0);
    render_set_ambient_tint(sh, (Vector3){ 1.0f, 1.0f, 1.0f });
    render_set_cutaway(sh, false, (Vector3){ 0 }, (Vector3){ 0, 1, 0 }, 0.0f);
}

void render_set_outlined(Shader sh, bool outlined)
{
    float v = outlined ? 1.0f : 0.0f;
    SetShaderValue(sh, g_outlineLoc, &v, SHADER_UNIFORM_FLOAT);
}

/* ------------------------------------------------------------------ outline target & composite */

static const char *COMP_FS =
    GLSL_HEADER
    "in vec2 fragTexCoord;\n"
    "in vec4 fragColor;\n"
    "uniform sampler2D texture0;\n"   /* scene colour at SSAA resolution */
    "uniform sampler2D gbuf;\n"       /* albedo.rgb, 1/depth (0 = not outlined) */
    "uniform int ssaa;\n"
    "uniform float depthEdge;\n"
    "out vec4 finalColor;\n"
    "float edge_at(ivec2 p) {\n"
    "    vec4 c = texelFetch(gbuf, p, 0);\n"
    "    vec4 nb[4];\n"
    "    nb[0] = texelFetch(gbuf, p + ivec2(-ssaa, 0), 0);\n"
    "    nb[1] = texelFetch(gbuf, p + ivec2( ssaa, 0), 0);\n"
    "    nb[2] = texelFetch(gbuf, p + ivec2(0, -ssaa), 0);\n"
    "    nb[3] = texelFetch(gbuf, p + ivec2(0,  ssaa), 0);\n"
    /* background next to an outlined surface: the outer half of the silhouette line */
    "    float near = max(max(nb[0].a, nb[1].a), max(nb[2].a, nb[3].a));\n"
    /* lines thin out with distance (1/depth is in .a), so far-off clutter doesn't turn to grit */
    "    float fade = 1.0 - 0.7 * smoothstep(22.0, 55.0, 1.0 / max(max(c.a, near), 1e-4));\n"
    "    if (c.a <= 0.0) return near > 0.0 ? fade : 0.0;\n"
    /* 1/depth is affine across a flat triangle in screen space, so its Laplacian is ~0 on
     * faces and spikes at silhouettes and where one part passes in front of another */
    "    float lap = abs(nb[0].a + nb[1].a + nb[2].a + nb[3].a - 4.0 * c.a) / c.a;\n"
    "    float e = smoothstep(depthEdge, depthEdge * 2.0, lap);\n"
    /* colour boundaries (hems, cuffs, hair against skin) get a lighter line */
    "    float da = 0.0;\n"
    "    for (int i = 0; i < 4; i++) if (nb[i].a > 0.0) da = max(da, length(c.rgb - nb[i].rgb));\n"
    "    e = max(e, smoothstep(0.30, 0.45, da) * 0.55);\n"
    "    return e * fade;\n"
    "}\n"
    "void main() {\n"
    "    ivec2 base = ivec2(gl_FragCoord.xy) * ssaa;\n"
    "    vec3 acc = vec3(0.0);\n"
    "    for (int y = 0; y < ssaa; y++) for (int x = 0; x < ssaa; x++) {\n"
    "        ivec2 p = base + ivec2(x, y);\n"
    "        vec3 c = texelFetch(texture0, p, 0).rgb;\n"
    "        float e = edge_at(p);\n"
    "        acc += mix(c, c * vec3(0.22, 0.20, 0.30), e);\n"
    "    }\n"
    "    finalColor = vec4(acc / float(ssaa * ssaa), 1.0);\n"
    "}\n";

static int g_compGbufLoc = -1, g_compSsaaLoc = -1, g_compDepthEdgeLoc = -1;

Shader render_load_composite_shader(void)
{
    Shader sh = LoadShaderFromMemory(NULL, COMP_FS);
    g_compGbufLoc = GetShaderLocation(sh, "gbuf");
    g_compSsaaLoc = GetShaderLocation(sh, "ssaa");
    g_compDepthEdgeLoc = GetShaderLocation(sh, "depthEdge");
    return sh;
}

RenderTargetMRT render_target_load(int width, int height, int ssaa)
{
    RenderTargetMRT t = { 0 };
    t.width = width;
    t.height = height;
    t.ssaa = ssaa;
    int w = width * ssaa, h = height * ssaa;
    t.fbo = rlLoadFramebuffer();
    t.color = rlLoadTexture(NULL, w, h, RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    t.gbuf = rlLoadTexture(NULL, w, h, RL_PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, 1);
    /* read with texelFetch only; float textures with linear filtering are incomplete on GLES */
    rlTextureParameters(t.gbuf, RL_TEXTURE_MIN_FILTER, RL_TEXTURE_FILTER_NEAREST);
    rlTextureParameters(t.gbuf, RL_TEXTURE_MAG_FILTER, RL_TEXTURE_FILTER_NEAREST);
    t.depth = rlLoadTextureDepth(w, h, true);
    rlFramebufferAttach(t.fbo, t.color, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(t.fbo, t.gbuf, RL_ATTACHMENT_COLOR_CHANNEL1, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(t.fbo, t.depth, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_RENDERBUFFER, 0);
    if (!rlFramebufferComplete(t.fbo)) TraceLog(LOG_WARNING, "RENDER: outline framebuffer is incomplete");
    return t;
}

void render_target_unload(RenderTargetMRT *t)
{
    if (!t->fbo) return;
    rlUnloadFramebuffer(t->fbo);   /* also frees the attached textures and renderbuffer */
    memset(t, 0, sizeof *t);
}

static RenderTexture2D as_render_texture(const RenderTargetMRT *t)
{
    RenderTexture2D rt = { 0 };
    int w = t->width * t->ssaa, h = t->height * t->ssaa;
    rt.id = t->fbo;
    rt.texture = (Texture2D){ t->color, w, h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
    rt.depth = (Texture2D){ t->depth, w, h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
    return rt;
}

void render_target_begin(const RenderTargetMRT *t, Color clear)
{
    BeginTextureMode(as_render_texture(t));
    rlActiveDrawBuffers(2);
    clear.a = 0;   /* clears the G-buffer's 1/depth to 0 ("nothing to outline") */
    ClearBackground(clear);
}

void render_gbuffer_writes(bool on)
{
    rlDrawRenderBatchActive();
    rlActiveDrawBuffers(on ? 2 : 1);
    /* blending would also apply to the G-buffer, so the outlined (opaque) pass draws without it */
    if (on) rlDisableColorBlend(); else rlEnableColorBlend();
}

void render_target_end(void)
{
    render_gbuffer_writes(false);
    EndTextureMode();
}

void render_composite(const RenderTargetMRT *t, Shader comp, float depthEdge)
{
    RenderTexture2D rt = as_render_texture(t);
    Texture2D g = { t->gbuf, rt.texture.width, rt.texture.height, 1, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32 };
    BeginShaderMode(comp);
    SetShaderValueTexture(comp, g_compGbufLoc, g);
    SetShaderValue(comp, g_compSsaaLoc, &t->ssaa, SHADER_UNIFORM_INT);
    SetShaderValue(comp, g_compDepthEdgeLoc, &depthEdge, SHADER_UNIFORM_FLOAT);
    /* the shader addresses texels by gl_FragCoord, so the quad only has to cover the screen */
    DrawTexturePro(rt.texture, (Rectangle){ 0, 0, (float)rt.texture.width, (float)rt.texture.height },
                   (Rectangle){ 0, 0, (float)t->width, (float)t->height }, (Vector2){ 0, 0 }, 0.0f, WHITE);
    EndShaderMode();
}

void render_set_view_pos(Shader sh, Vector3 p)
{
    SetShaderValue(sh, sh.locs[SHADER_LOC_VECTOR_VIEW], &p, SHADER_UNIFORM_VEC3);
}

Mesh render_make_floor(int nx, int nz, float tile, uint32_t seed)
{
    MeshBuilder mb;
    mb_init(&mb);
    Rng r;
    rng_seed(&r, seed);
    Skin s = skin_one(0);

    const float x0 = -nx * tile * 0.5f, z0 = -nz * tile * 0.5f;
    const float gap = 0.022f, bevel = 0.025f, base = -0.05f;
    const Color mortar = { 30, 28, 30, 255 };

    /* mortar bed */
    mb_quad(&mb, (Vector3){ x0, -0.035f, z0 }, (Vector3){ x0, -0.035f, z0 + nz * tile },
            (Vector3){ x0 + nx * tile, -0.035f, z0 + nz * tile }, (Vector3){ x0 + nx * tile, -0.035f, z0 }, mortar, s);

    for (int i = 0; i < nx; i++) {
        for (int j = 0; j < nz; j++) {
            float ax = x0 + i * tile + gap, bx = x0 + (i + 1) * tile - gap;
            float az = z0 + j * tile + gap, bz = z0 + (j + 1) * tile - gap;
            float h = -rng_range(&r, 0.0f, 0.012f);
            float k = rng_range(&r, 0.75f, 1.15f);
            Color top = { (unsigned char)(84 * k), (unsigned char)(80 * k), (unsigned char)(78 * k), 255 };
            if (rng_chance(&r, 0.2f)) top = (Color){ (unsigned char)(92 * k), (unsigned char)(82 * k), (unsigned char)(68 * k), 255 };
            Color edge = { (unsigned char)(top.r * 0.8f), (unsigned char)(top.g * 0.8f), (unsigned char)(top.b * 0.8f), 255 };

            float hy[4];
            for (int c = 0; c < 4; c++) hy[c] = h + rng_range(&r, -0.004f, 0.0f);
            Vector3 t[4] = {
                { ax + bevel, hy[0], az + bevel }, { ax + bevel, hy[1], bz - bevel },
                { bx - bevel, hy[2], bz - bevel }, { bx - bevel, hy[3], az + bevel },
            };
            float oy = h - 0.014f;
            Vector3 o[4] = { { ax, oy, az }, { ax, oy, bz }, { bx, oy, bz }, { bx, oy, az } };
            Vector3 g[4] = { { ax, base, az }, { ax, base, bz }, { bx, base, bz }, { bx, base, az } };

            mb_quad(&mb, t[0], t[1], t[2], t[3], top, s);
            for (int e = 0; e < 4; e++) {
                int f = (e + 1) % 4;
                mb_quad(&mb, o[e], o[f], t[f], t[e], edge, s);
                mb_quad(&mb, g[e], g[f], o[f], o[e], mortar, s);
            }
        }
    }
    Mesh m = mb_to_mesh(&mb, false);
    mb_free(&mb);
    return m;
}

Mesh render_make_blob_shadow(float radius)
{
    const int segs = 24;
    /* inner solid disc + outer fading ring */
    const int tris = segs * 3;
    Mesh m = { 0 };
    m.vertexCount = tris * 3;
    m.triangleCount = tris;
    m.vertices = MemAlloc(sizeof(float) * 3 * (unsigned)m.vertexCount);
    m.normals = MemAlloc(sizeof(float) * 3 * (unsigned)m.vertexCount);
    m.texcoords = MemAlloc(sizeof(float) * 2 * (unsigned)m.vertexCount);
    m.colors = MemAlloc(4 * (unsigned)m.vertexCount);

    int v = 0;
    const unsigned char inner = 120;
    const float ri = radius * 0.45f;
#define PUSH(px, pz, a) do { m.vertices[v*3] = (px); m.vertices[v*3+1] = 0.0f; m.vertices[v*3+2] = (pz); \
        m.normals[v*3] = 0; m.normals[v*3+1] = 1; m.normals[v*3+2] = 0; \
        m.colors[v*4] = 0; m.colors[v*4+1] = 0; m.colors[v*4+2] = 0; m.colors[v*4+3] = (a); v++; } while (0)
    for (int i = 0; i < segs; i++) {
        float a0 = 2.0f * PI * i / segs, a1 = 2.0f * PI * (i + 1) / segs;
        float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
        PUSH(0.0f, 0.0f, inner);
        PUSH(c1 * ri, s1 * ri, inner);
        PUSH(c0 * ri, s0 * ri, inner);

        PUSH(c0 * ri, s0 * ri, inner);
        PUSH(c1 * ri, s1 * ri, inner);
        PUSH(c1 * radius, s1 * radius, 0);

        PUSH(c0 * ri, s0 * ri, inner);
        PUSH(c1 * radius, s1 * radius, 0);
        PUSH(c0 * radius, s0 * radius, 0);
    }
#undef PUSH
    UploadMesh(&m, false);
    return m;
}
