#version 450
#extension GL_GOOGLE_include_directive : require

#include "chunk_common.glsl"

// Alpha-tested shadow casters (leaves, plants, glass): holes let light through.
layout(location = 0) in vec2 fragUv;
layout(location = 1) flat in float fragLayer;

layout(set = 1, binding = 0) uniform sampler2DArray blockTextures;

void main() {
  float alpha = SAMPLE_BLOCK(blockTextures, fragUv, fragLayer, 0.0).a;
  float lod = textureQueryLod(blockTextures, fragUv).x;
  if (alpha * (1.0 + max(lod, 0.0) * 0.25) < 0.5)
    discard;
}
