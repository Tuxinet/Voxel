// Global per-frame uniforms (must match GlobalUbo in lve_frame_info.hpp).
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
