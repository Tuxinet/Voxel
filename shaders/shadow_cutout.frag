#version 450

// Alpha-tested shadow casters (leaves, plants, glass): holes let light through.
layout(location = 0) in vec2 fragUv;
layout(location = 1) flat in float fragLayer;

layout(set = 1, binding = 0) uniform sampler2DArray blockTextures;

void main() {
  float alpha = texture(blockTextures, vec3(fragUv, fragLayer)).a;
  float lod = textureQueryLod(blockTextures, fragUv).x;
  if (alpha * (1.0 + max(lod, 0.0) * 0.25) < 0.5)
    discard;
}
