/* render.h - shared rendering bits: the toon shader, the outline pass and simple scene props. */
#ifndef RENDER_RENDER_H
#define RENDER_RENDER_H

#include <stdbool.h>
#include <stdint.h>
#include "raylib.h"

#define RENDER_BG_COLOR (Color){ 18, 17, 24, 255 }

/* Vertex-coloured, flat-shaded toon shader: one hard light/shadow terminator with cool shadows,
 * a thin rim light and fog. Besides the colour it writes albedo + 1/depth to a second render
 * target, which the composite pass turns into ink outlines. */
Shader render_load_lit_shader(void);
void render_set_view_pos(Shader shader, Vector3 viewPos);
/* Whether meshes drawn next get outlines (characters yes, the floor no). */
void render_set_outlined(Shader litShader, bool outlined);

/* Fog toward RENDER_BG_COLOR: starts `start` metres from the camera, full after start + range. */
void render_set_fog(Shader litShader, float start, float range);
/* What the fog fades to (RENDER_BG_COLOR unless set: an evening sky). */
void render_set_fog_color(Shader litShader, Color c);
/* Point lights. ambient < 0 turns lighting off (everything fully lit, as in the character
 * viewer); otherwise surfaces get ambient + the sum of the lights, in soft toon bands. */
#define RENDER_MAX_LIGHTS 16
void render_set_lights(Shader litShader, float ambient, const Vector4 *posRadius, const Vector3 *colors, int count);
/* The colour the ambient light is multiplied by (white by day; blue at night). */
void render_set_ambient_tint(Shader sh, Vector3 tint);
/* Discards anything above 0.3 m within `radius` of the segment from -> to (walls in front of
 * the player). Turn it on only for meshes that should be cut. */
void render_set_cutaway(Shader litShader, bool on, Vector3 from, Vector3 to, float radius);
/* The rim light suits rounded things (characters); on big flat faces seen edge-on it lights the
 * whole face at once, so scenery turns it off. */
void render_set_rim(Shader litShader, bool on);
/* Character-viewer defaults: default fog, no lights, no cutaway, rim light on. */
void render_reset_scene_params(Shader litShader);

/* Off-screen target rendered at `ssaa` times the window resolution: colour + G-buffer + depth. */
typedef struct RenderTargetMRT {
    unsigned int fbo, color, gbuf, depth;
    int width, height, ssaa;
} RenderTargetMRT;

RenderTargetMRT render_target_load(int width, int height, int ssaa);
void render_target_unload(RenderTargetMRT *t);
/* Binds the target and clears it. Inside, the G-buffer is written only between
 * render_gbuffer_writes(true) and (false); draw anything that uses raylib's default shader
 * (alpha-blended shadows, debug lines) with it off. */
void render_target_begin(const RenderTargetMRT *t, Color clear);
void render_gbuffer_writes(bool on);
void render_target_end(void);

/* Downsamples the target to the screen and draws the outlines. Call inside BeginDrawing().
 * depthEdge: relative 1/depth curvature that counts as an edge (lower = more lines). */
Shader render_load_composite_shader(void);
void render_composite(const RenderTargetMRT *t, Shader composite, float depthEdge);

/* Uneven stone-tile floor centred on the origin (top surface at y <= 0). */
Mesh render_make_floor(int tilesX, int tilesZ, float tileSize, uint32_t seed);
/* Soft dark disc (vertex alpha) to draw under characters with the default material. */
Mesh render_make_blob_shadow(float radius);

#endif
