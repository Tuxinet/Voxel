#version 450
#extension GL_GOOGLE_include_directive : require

// Opaque chunk layers (Solid, Cutout) into the G-buffer; lighting.comp shades them.
#include "global_ubo.glsl"
#include "chunk_common.glsl"

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec3 fragPosWorld;
layout(location = 2) in vec3 fragNormalWorld;
layout(location = 3) in vec2 fragUv;
layout(location = 4) flat in float fragLayer;
layout(location = 5) in float fragFluidDepth;
layout(location = 6) in vec4 fragLight;
layout(location = 7) in float fragAo;
layout(location = 8) flat in uint fragBlock;
layout(location = 9) flat in uint fragNormalIndex;
layout(location = 10) in vec4 fragClip;
layout(location = 11) in vec4 fragPreviousClip;

layout(location = 0) out vec4 outAlbedo; // rgb albedo, a = AO
layout(location = 1) out vec4 outLight;  // sky, block r, g, b light levels
layout(location = 2) out uvec4 outNormal; // normal index, block id
layout(location = 3) out vec4 outMotion;  // xy: screen uv now - last frame, z: last frame's view depth

layout(set = 1, binding = 0) uniform sampler2DArray blockTextures;

// Specialization constant: true for the Cutout pipeline (alpha test).
layout(constant_id = 0) const bool ALPHA_TEST = false;

void main() {
  vec4 base = texture(blockTextures, vec3(fragUv, fragLayer), ubo.dlssParams.x) * fragColor;
  if (ALPHA_TEST) {
    // Mip averaging shrinks alpha, so cutouts would thin out with distance; boost alpha per
    // mip level to keep coverage (Ben Golus' trick).
    float lod = textureQueryLod(blockTextures, fragUv).x + ubo.dlssParams.x;
    if (base.a * (1.0 + max(lod, 0.0) * 0.25) < 0.5)
      discard;
  }
  outAlbedo = vec4(min(base.rgb, vec3(1.0)), fragAo);
  outLight = fragLight;
  outNormal = uvec4(fragNormalIndex | ((fragBlock >> 8) << 3), fragBlock & 255u, encodeOctahedral(normalize(fragNormalWorld)));
  // Subtract the current frame's projection jitter so motion vectors stay jitter-free.
  vec2 now = fragClip.xy / fragClip.w - ubo.jitter.xy, before = fragPreviousClip.xy / fragPreviousClip.w;
  outMotion = vec4((now - before) * 0.5, fragPreviousClip.w, 0.0);
}
