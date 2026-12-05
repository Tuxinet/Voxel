// Set 1 of the RT lighting passes (DeferredRenderer). history/geometry "Prev"/"Cur" swap every
// frame (two descriptor sets).
layout(set = 1, binding = 0) uniform sampler2D gAlbedo;
layout(set = 1, binding = 1) uniform sampler2D gLight;
layout(set = 1, binding = 2) uniform usampler2D gNormal;
layout(set = 1, binding = 3) uniform sampler2D gDepth;
layout(set = 1, binding = 4, rgba16f) uniform image2D hdrOut;
layout(set = 1, binding = 5, rgba16f) uniform image2D rawLight;      // noisy demodulated light
layout(set = 1, binding = 6, rgba16f) uniform image2D historyPrev;   // rgb light, a = sample count
layout(set = 1, binding = 7, rgba16f) uniform image2D historyCur;
layout(set = 1, binding = 8, rgba32f) uniform image2D geometryPrev;  // x view depth (< 0 sky), y normal index
layout(set = 1, binding = 9, rgba32f) uniform image2D geometryCur;
layout(set = 1, binding = 10, rgba16f) uniform image2D filterA;
layout(set = 1, binding = 11, rgba16f) uniform image2D filterB;
layout(set = 1, binding = 12) uniform sampler2D gMotion; // xy: uv now - last frame, z: last frame's view depth
// Luminance moments (x: mean, y: mean of squares) and the variance of the accumulated light (z).
layout(set = 1, binding = 13, rgba16f) uniform image2D momentsPrev;
layout(set = 1, binding = 14, rgba16f) uniform image2D momentsCur;

float luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

layout(push_constant) uniform Push {
  int mode;       // trace: 0 hybrid, 1 path traced
  int bounces;    // path traced
  int samples;    // path traced, per pixel per frame
  int iteration;  // a-trous iteration
  float alphaMin; // temporal: minimum blend weight of the new sample (0 = accumulate forever)
  int reset;      // temporal: drop history
  int source;     // resolve: 0 history, 1 filterB
  float sunCone;  // radians, soft sun shadows
}
push;

bool insideViewport(ivec2 p) { return all(greaterThanEqual(p, ivec2(0))) && all(lessThan(p, ivec2(ubo.viewport.xy))); }

// World position and view depth of a G-buffer pixel.
vec3 reconstruct(ivec2 pixel, float depth, out float viewDepth) {
  vec2 uv = (vec2(pixel) + 0.5) * ubo.viewport.zw;
  vec4 viewPos = ubo.inverseProjection * vec4(uv * 2.0 - 1.0, depth, 1.0);
  viewPos /= viewPos.w;
  viewDepth = viewPos.z;
  return (ubo.invView * vec4(viewPos.xyz, 1.0)).xyz;
}
