// The primary surface of a G-buffer pixel for ray tracing (needs chunk_common.glsl and
// rt_pass.glsl): position just off the surface, normal facing the camera. False for sky.
bool primarySurface(ivec2 pixel, out vec3 position, out vec3 n, out uvec4 normalBlock) {
  float depth = texelFetch(gDepth, pixel, 0).r;
  if (depth >= 1.0)
    return false;
  float viewDepth;
  position = reconstruct(pixel, depth, viewDepth);
  normalBlock = texelFetch(gNormal, pixel, 0);
  n = gbufferNormal(normalBlock);
  vec3 cameraPos = ubo.invView[3].xyz;
  if (dot(n, cameraPos - position) < 0.0)
    n = -n; // plants are seen from both sides
  // Positions rebuilt from depth are off by up to a few hundredths of a block far away, enough
  // to start rays inside the block (black faces). Cube faces lie exactly on half-integer planes,
  // so snap onto the face plane along the normal (not plants/torches/mobs: not on block faces).
  if (materials[normalBlock.y].params.z < 0.5) {
    vec3 axis = abs(n);
    vec3 snapped = round(position - 0.5) + 0.5;
    position = mix(position, snapped, axis);
  }
  position += n * 0.002; // off the surface
  return true;
}
