#version 450

// Shadow casters: chunk geometry into a shadow cascade (push.modelMatrix = light viewProj * model).
layout(location = 0) in vec4 positionTile;
layout(location = 1) in uvec4 packed;
layout(location = 2) in vec4 light; // unused (declared so every vertex attribute is consumed)
layout(location = 3) in vec4 tint;  // unused

layout(location = 0) out vec2 fragUv;
layout(location = 1) flat out float fragLayer;

layout(push_constant) uniform Push {
  mat4 modelMatrix;
  mat4 normalMatrix;
}
push;

void main() {
  gl_Position = push.modelMatrix * vec4(positionTile.xyz, 1.0);
  fragUv = vec2((packed.x >> 3) & 1u, (packed.x >> 4) & 1u);
  fragLayer = positionTile.w;
}
