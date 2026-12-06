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

  mat4 inverseProjection;
  mat4 previousViewProjection;
  vec4 sunDirection;
  vec4 sunRadiance;
  vec4 moonDirection;
  vec4 moonRadiance;
  vec4 skyZenith;  // w = daylight
  vec4 skyHorizon; // w = star visibility
  vec4 sunsetGlow;
  vec4 ambientUp;
  vec4 ambientDown;
  vec4 viewport;     // width, height, 1/width, 1/height
  vec4 renderParams; // x exposure EV, y bloom strength, z auto exposure, w debug view
  vec4 lightParams;  // x block light intensity, y emissive intensity, z frame counter, w distance fog
  mat4 shadowMatrices[4];
  vec4 cascadeSplits; // view depth where each cascade ends
  vec4 cascadeTexel;  // blocks per shadow texel, per cascade
  vec4 shadowParams;  // x softness (blocks), y enabled, z light fade
  vec4 lightDirection; // the main directional light (sun or moon, whichever is brighter)
  vec4 lightRadiance;
  vec4 jitter;         // xy: NDC jitter added to projection[2].xy, zw: pixel jitter
  vec4 dlssParams;     // x: texture mip LOD bias for upscaling (<= 0), y: seconds since last frame
  vec4 cloudParams;    // x: enabled (0/1), y: coverage (0..1), z: wind speed, w: shadow strength
  vec4 mistParams;     // x: active density (0 = off), y: wind speed, z: max mist height (blocks), w: unused
  vec4 mistMapBounds;  // xy: world XZ origin of texel (0,0), z: 1/worldSpan, w: valid (0/1)
  vec4 weatherParams;  // x: rain 0..1, y: storm 0..1, z: lightning flash in the clouds/sky, w: 1 = main light is a bolt
  vec4 lightningFlash; // xyz: flash centre (in the clouds), w: radius (blocks)
}
ubo;
