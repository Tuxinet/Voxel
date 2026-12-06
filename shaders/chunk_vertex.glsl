// Body of chunk.vert / mob.vert (mob.vert defines ENTITY).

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

layout(location = 10) out vec4 fragClip;         // this frame's clip position
layout(location = 11) out vec4 fragPreviousClip; // last frame's (motion vectors)

layout(push_constant) uniform Push {
  mat4 modelMatrix;
  mat4 normalMatrix;
  mat4 previousModelMatrix;
}
push;

void main() {
  // Mobs (ENTITY): any rotation, so normals are rotated and stored as "custom" (index 7, see
  // gbufferNormal); light and a colour multiplier come from the spare normalMatrix columns.
  vec4 positionWorld = push.modelMatrix * vec4(positionTile.xyz, 1.0);
  gl_Position = ubo.projection * ubo.view * positionWorld;
  fragClip = gl_Position;
  fragPreviousClip = ubo.previousViewProjection * (push.previousModelMatrix * vec4(positionTile.xyz, 1.0));

  uint block = packed.y | (((packed.x >> 5) & 7u) << 8); // 11-bit block id (ChunkVertex::setNormalUvBlock)
  Material material = materials[block];
#ifdef ENTITY
  fragNormalIndex = 7u;
  fragNormalWorld = normalize(mat3(push.modelMatrix) * NORMALS[packed.x & 7u]);
#else
  fragNormalIndex = packed.x & 7u;
  fragNormalWorld = NORMALS[fragNormalIndex];
#endif
  fragPosWorld = positionWorld.xyz;
  fragColor = tint * 2.0;
#ifdef ENTITY
  fragColor *= push.normalMatrix[2];
#endif
  fragUv = vec2((packed.x >> 3) & 1u, (packed.x >> 4) & 1u);
  fragFluidDepth = material.emission.w > 0.0 ? float(packed.z) * 0.25 : -1.0;
#ifdef ENTITY
  fragLight = push.normalMatrix[3];
#else
  fragLight = light;
#endif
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
