// ReSTIR for block light (emitters from the light grid) at primary surfaces. Needs rt_common.glsl
// (light grid, traceTransmittance), rt_pass.glsl (reservoir images) and chunk_common.glsl.
//
// A reservoir holds one chosen light y plus the running weight sum, the number of candidates it
// represents (M) and its contribution weight W = wSum / (M * target(y)). The target is the
// light's unshadowed contribution (luminance) at the surface, so lights are kept by how much they
// would light the pixel; visibility is only tested when shading (one shadow ray).

struct Reservoir {
  vec4 light; // xyz block centre, w block id
  float weightSum;
  float count; // M
  float W;
};

Reservoir emptyReservoir() { return Reservoir(vec4(0.0), 0.0, 0.0, 0.0); }

// Unshadowed light from an emitter block at a surface point (as emitterLight weighs it).
vec3 emitterContribution(vec4 light, vec3 position, vec3 n, out vec3 dir, out float distance) {
  vec3 toLight = light.xyz - position;
  float distanceSquared = dot(toLight, toLight);
  distance = sqrt(distanceSquared);
  dir = toLight / max(distance, 1e-4);
  float cosine = dot(n, dir);
  if (cosine <= 0.0 || distance < 0.3 || distance >= LIGHT_RANGE)
    return vec3(0.0);
  float window = 1.0 - pow(distance / LIGHT_RANGE, 4.0);
  vec3 intensity = materials[uint(light.w + 0.5)].light.rgb * EMITTER_INTENSITY * ubo.lightParams.x;
  return intensity * cosine * window * window / max(distanceSquared, 0.5);
}

float targetOf(vec4 light, vec3 position, vec3 n) {
  vec3 dir;
  float distance;
  return luminance(emitterContribution(light, position, n, dir, distance));
}

// The light grid cell containing a point: its slice of the index list.
bool gridCell(vec3 position, out uint start, out uint count) {
  ivec3 origin = ivec3(lightGrid[0], lightGrid[1], lightGrid[2]);
  ivec3 cells = ivec3(lightGrid[3], lightGrid[4], lightGrid[5]);
  ivec3 cell = ivec3(floor((position - vec3(origin)) / float(GRID_CELL)));
  start = 0u;
  count = 0u;
  if (any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, cells)))
    return false;
  uint cellIndex = uint((cell.x * cells.y + cell.y) * cells.z + cell.z);
  start = lightGrid[8u + 2u * cellIndex];
  count = lightGrid[9u + 2u * cellIndex];
  return count > 0u;
}

vec4 gridLight(uint start, uint i) {
  uint base = lightGrid[6] + 4u * lightGrid[start + i];
  return vec4(uintBitsToFloat(lightGrid[base]), uintBitsToFloat(lightGrid[base + 1u]),
              uintBitsToFloat(lightGrid[base + 2u]), uintBitsToFloat(lightGrid[base + 3u]));
}

// Is this light still listed near the point (not broken/removed since it was picked)?
bool lightStillThere(vec4 light, vec3 position) {
  uint start, count;
  if (!gridCell(position, start, count))
    return false;
  for (uint i = 0u; i < min(count, 256u); i++) {
    vec4 l = gridLight(start, i);
    if (all(lessThan(abs(l - light), vec4(0.01))))
      return true;
  }
  return false;
}

// Streaming RIS update: adds a candidate with resampling weight `weight` representing `count`
// samples.
void addCandidate(inout Reservoir r, vec4 light, float weight, float count, inout uint rng) {
  r.weightSum += weight;
  r.count += count;
  if (weight > 0.0 && random01(rng) * r.weightSum < weight)
    r.light = light;
}

void finalizeReservoir(inout Reservoir r, vec3 position, vec3 n) {
  float target = targetOf(r.light, position, n);
  r.W = (target > 0.0 && r.count > 0.0) ? r.weightSum / (r.count * target) : 0.0;
}

// Fresh candidates from the point's light grid cell (uniform picks, up to 8).
Reservoir initialReservoir(vec3 position, vec3 n, inout uint rng) {
  Reservoir r = emptyReservoir();
  uint start, count;
  if (!gridCell(position, start, count))
    return r;
  const uint MAX_CANDIDATES = 8u;
  bool all = count <= MAX_CANDIDATES;
  uint candidates = min(count, MAX_CANDIDATES);
  for (uint i = 0u; i < candidates; i++) {
    uint pick = all ? i : min(uint(random01(rng) * float(count)), count - 1u);
    vec4 light = gridLight(start, pick);
    // weight = target / source pdf (1 / count); each candidate counts as one sample of that pdf.
    addCandidate(r, light, targetOf(light, position, n) * float(count), 1.0, rng);
  }
  if (all) // every light looked at exactly once: the M = count candidates are the whole cell
    r.count = float(count);
  finalizeReservoir(r, position, n);
  return r;
}

// Merges another reservoir (from last frame or a neighbour), re-weighted for this point.
void mergeReservoir(inout Reservoir r, Reservoir other, vec3 position, vec3 n, inout uint rng) {
  if (other.count <= 0.0 || other.W <= 0.0)
    return;
  addCandidate(r, other.light, targetOf(other.light, position, n) * other.W * other.count, other.count, rng);
}

Reservoir packedReservoir(vec4 light, vec4 data) { return Reservoir(light, data.x, data.y, data.z); }

// Shades the final reservoir of a pixel: the chosen light, one shadow ray, weighted by W.
vec3 restirLight(ivec2 pixel, vec3 position, vec3 n, bool fromPlant) {
  Reservoir r = packedReservoir(imageLoad(reservoirLightCur, pixel), imageLoad(reservoirDataCur, pixel));
  if (r.W <= 0.0)
    return vec3(0.0);
  vec3 dir;
  float distance;
  vec3 contribution = emitterContribution(r.light, position, n, dir, distance);
  if (dot(contribution, contribution) <= 0.0)
    return vec3(0.0);
  vec3 visible = traceTransmittance(position, dir, max(distance - 0.9, 0.0), MASK_ALL, fromPlant);
  return contribution * visible * r.W;
}
