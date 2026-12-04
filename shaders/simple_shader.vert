#version 450

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec3 normal;
layout(location = 3) in vec2 uv;
// Unused here; declared so the shared vertex layout is fully consumed.
layout(location = 4) in vec3 tex;
layout(location = 5) in float fluidDepth;

layout(location = 0) out vec3 fragColor;
layout(location = 1) out vec3 fragPosWorld;
layout(location = 2) out vec3 fragNormalWorld;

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

const float AMBIENT = 0.02;

void main() {
  vec4 positionWorld = push.modelMatrix * vec4(position, 1.0);

  gl_Position = ubo.projection * ubo.view * positionWorld;

  fragNormalWorld = normalize(mat3(push.normalMatrix) * normal);
  fragPosWorld = positionWorld.xyz;
  fragColor = color.rgb;
}