#version 450
#extension GL_GOOGLE_include_directive : require

#include "global_ubo.glsl"
#include "chunk_common.glsl"

// Packed ChunkVertex (chunk_mesh.hpp).
layout(location = 0) in vec4 positionTile; // chunk-local xyz, w = texture tile
layout(location = 1) in uvec4 packed;      // normal index | u << 3 | v << 4, block id, fluid depth x4, AO 0..3
layout(location = 2) in vec4 light;        // smooth sky, block r, g, b light (0..1)
layout(location = 3) in vec4 tint;         // RGBA / 2

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec3 fragPosWorld;
layout(location = 2) out vec3 fragNormalWorld;
layout(location = 3) out vec2 fragUv;
layout(location = 4) flat out float fragLayer;
layout(location = 5) out float fragFluidDepth; // fluids: blocks of fluid behind the surface, else < 0
layout(location = 6) out vec4 fragLight;
layout(location = 7) out float fragAo;
layout(location = 8) flat out uint fragBlock;
layout(location = 9) flat out uint fragNormalIndex;

layout(push_constant) uniform Push {
  mat4 modelMatrix;
  mat4 normalMatrix;
}
push;

void main() {
  vec4 positionWorld = push.modelMatrix * vec4(positionTile.xyz, 1.0);
  gl_Position = ubo.projection * ubo.view * positionWorld;

  uint block = packed.y;
  Material material = materials[block];
  fragNormalIndex = packed.x & 7u;
  fragNormalWorld = NORMALS[fragNormalIndex];
  fragPosWorld = positionWorld.xyz;
  fragColor = tint * 2.0;
  fragUv = vec2((packed.x >> 3) & 1u, (packed.x >> 4) & 1u);
  fragFluidDepth = material.emission.w > 0.0 ? float(packed.z) * 0.25 : -1.0;
  fragLight = light;
  fragAo = float(packed.w) / 3.0;
  fragBlock = block;

  // Animated textures are consecutive tiles; pick the current frame.
  float frames = material.params.x, frameMs = material.params.y;
  float frame = 0.0;
  if (frames > 1.0 && frameMs > 0.0) {
    frame = mod(floor(ubo.time * 1000.0 / frameMs), frames);
  }
  fragLayer = positionTile.w + frame;
}
