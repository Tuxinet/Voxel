#version 450

const vec2 OFFSETS[6] =
    vec2[](vec2(-1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(1.0, -1.0),
           vec2(-1.0, 1.0), vec2(1.0, 1.0));

layout(location = 0) out vec2 fragOffset;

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
  vec4 position;
  vec4 color;
  float radius;
}
push;

void main() {
  fragOffset = OFFSETS[gl_VertexIndex];

  // first transform light position to camera space,
  // then apply offset in camera space.
  vec4 lightInCameraSpace = ubo.view * vec4(push.position.xyz, 1.0);
  vec4 positionInCameraSpace =
      lightInCameraSpace + push.radius * vec4(fragOffset, 0.0, 0.0);
  gl_Position = ubo.projection * positionInCameraSpace;
}