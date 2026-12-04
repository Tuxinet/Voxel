#version 450

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color; // tint, alpha = opacity
layout(location = 2) in vec3 normal;
layout(location = 3) in vec2 uv;
layout(location = 4) in vec3 tex; // (first tile, frame count, ms per frame)
layout(location = 5) in float fluidDepth; // fluids: depth behind the vertex in blocks, else < 0

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec3 fragPosWorld;
layout(location = 2) out vec3 fragNormalWorld;
layout(location = 3) out vec2 fragUv;
layout(location = 4) flat out float fragLayer;
layout(location = 5) out float fragFluidDepth;

struct PointLight {
  vec4 position; // ignore w
  vec4 color;    // w is intensity
};

layout(set = 0, binding = 0) uniform GlobalUbo {
  mat4 projection;
  mat4 view;
  mat4 invView;
  vec4 sunPosition;
  vec4 sunColor;
  vec4 ambientLightColor;
  PointLight pointLights[10];
  int numLights;
  float time;
  vec4 fogColor;
  vec4 fogParams;
  vec4 skyColor;
}
ubo;

layout(push_constant) uniform Push {
  mat4 modelMatrix;
  mat4 normalMatrix;
}
push;

void main() {
  vec4 positionWorld = push.modelMatrix * vec4(position, 1.0);
  gl_Position = ubo.projection * ubo.view * positionWorld;

  fragNormalWorld = normalize(mat3(push.normalMatrix) * normal);
  fragPosWorld = positionWorld.xyz;
  fragColor = color;
  fragUv = uv;
  fragFluidDepth = fluidDepth;

  // Animated textures are consecutive tiles; pick the current frame.
  float frame = 0.0;
  if (tex.y > 1.0 && tex.z > 0.0) {
    frame = mod(floor(ubo.time * 1000.0 / tex.z), tex.y);
  }
  fragLayer = tex.x + frame;
}
