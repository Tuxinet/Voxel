// Ray queries against RtScene (set 3). Needs global_ubo.glsl, chunk_common.glsl, sky.glsl and
// lighting.glsl first.
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

#ifndef RT_SCENE_DECLARED
#define RT_SCENE_DECLARED
layout(set = 3, binding = 0) uniform accelerationStructureEXT scene;
#endif
layout(std430, set = 3, binding = 1) readonly buffer InstanceGeometry { uvec2 instanceGeometry[]; };
layout(set = 3, binding = 2) uniform sampler2DArray rtTextures;
// Light grid (RtScene::buildLightGrid): [0..2] origin, [3..5] cells per axis, [6] emitter data
// offset, [7] emitter count, [8..] per cell (start, count) into the index list; emitters are
// 4 floats (world position of the block centre, block id).
layout(std430, set = 3, binding = 3) readonly buffer LightGrid { uint lightGrid[]; };

// Packed ChunkVertex, 5 words: xy halves, z + tile halves, normalUv|block|fluid|ao, light, tint/2.
// Block id: low 8 bits in byte 1 of word 2, bits 8-10 in bits 5-7 of byte 0 (normalUv).
uint packedVertexBlock(uint word) { return ((word >> 8) & 255u) | (((word >> 5) & 7u) << 8); }
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer VertexWords { uint words[]; };

struct SurfaceHit {
  vec3 position;
  vec3 normal; // facing the ray origin
  vec3 albedo;
  vec4 light; // voxel sky, block r, g, b
  uint block;
  float t;
  bool entity; // a mob
};

// Per instance: vertex addresses of geometry 0..2, then the layer of each geometry (2 bits each:
// 0 solid, 1 cutout, 2 translucent, 3 mob: opaque like solid). Solid/cutout are triangle lists, translucent are quads
// (4 vertices, triangles 0,1,2 / 0,3,1).
VertexWords geometryVertices(uint instance, uint geometry) { return VertexWords(instanceGeometry[instance * 4u + geometry]); }
uint geometryLayer(uint instance, uint geometry) { return (instanceGeometry[instance * 4u + 3u].x >> (2u * geometry)) & 3u; }

uint vertexIndex(uint layer, uint primitive, uint corner) {
  if (layer != 2u)
    return primitive * 3u + corner;
  const uint QUAD[6] = uint[](0u, 1u, 2u, 0u, 3u, 1u);
  return (primitive >> 1u) * 4u + QUAD[(primitive & 1u) * 3u + corner];
}

// Interpolated texture coordinates + tile, and the first vertex's word index (block id, tint).
vec3 hitUvTile(VertexWords v, uint layer, uint primitive, vec2 bary, out uint firstVertex) {
  vec3 w = vec3(1.0 - bary.x - bary.y, bary.x, bary.y);
  vec2 uv = vec2(0.0);
  for (uint i = 0u; i < 3u; i++) {
    uint vb = vertexIndex(layer, primitive, i) * 5u;
    uint nuv = v.words[vb + 2u];
    uv += w[i] * vec2((nuv >> 3) & 1u, (nuv >> 4) & 1u);
  }
  firstVertex = vertexIndex(layer, primitive, 0u) * 5u;
  return vec3(uv, unpackHalf2x16(v.words[firstVertex + 1u]).y);
}

// How a candidate (non-opaque) triangle affects a ray: 0 = passes untouched (cutout hole, fluid),
// 1 = blocks it, 2 = filters it (glass, ice): the light that gets through is `pass`.
// When `fromPlant` is true, crossed-quad plants are skipped so thin foliage never self-shadows
// across its vertical quads (terrain, leaves, buildings, and mobs still shadow it normally).
int classifyCandidate(rayQueryEXT q, out vec3 pass, bool fromPlant) {
  uint instance = rayQueryGetIntersectionInstanceCustomIndexEXT(q, false);
  uint geometry = rayQueryGetIntersectionGeometryIndexEXT(q, false);
  uint layer = geometryLayer(instance, geometry);
  VertexWords v = geometryVertices(instance, geometry);
  uint firstVertex;
  vec3 uvTile = hitUvTile(v, layer, rayQueryGetIntersectionPrimitiveIndexEXT(q, false),
                          rayQueryGetIntersectionBarycentricsEXT(q, false), firstVertex);
  vec4 texel = textureLod(rtTextures, uvTile, 1.0);
  pass = vec3(1.0);
  uint block = packedVertexBlock(v.words[firstVertex + 2u]);
  if (layer != 2u) {
    if (fromPlant && isPlantBlock(block))
      return 0;
    return texel.a >= 0.5 ? 1 : 0;
  }
  Material material = materials[block];
  if (material.emission.w > 0.0)
    return 0; // fluids aren't traced (their surface is shaded in the forward pass)
  vec4 tint = unpackUnorm4x8(v.words[firstVertex + 4u]) * 2.0;
  vec3 colour = texel.rgb * tint.rgb;
  float alpha = texel.a * tint.a;
  if (material.params.w > 0.5) { // stained glass: a colour filter; the frame is opaque
    pass = tint.rgb * (1.0 - texel.a);
    return 2;
  }
  pass = mix(vec3(1.0), colour, alpha); // ice: partly covered by its colour
  return 2;
}

// Light transmitted from origin to origin + dir * maxT: 0 if something opaque is in the way,
// tinted by any glass on the way.
// Instance masks (RtScene): terrain 0x01, mobs 0x02.
const uint MASK_ALL = 0xFFu;
const uint MASK_TERRAIN = 0x01u;

vec3 traceTransmittance(vec3 origin, vec3 dir, float maxT, uint mask, bool fromPlant) {
  rayQueryEXT q;
  rayQueryInitializeEXT(q, scene, gl_RayFlagsTerminateOnFirstHitEXT, mask, origin, 0.0, dir, maxT);
  vec3 transmittance = vec3(1.0);
  while (rayQueryProceedEXT(q)) {
    if (rayQueryGetIntersectionTypeEXT(q, false) != gl_RayQueryCandidateIntersectionTriangleEXT)
      continue;
    vec3 pass;
    int kind = classifyCandidate(q, pass, fromPlant);
    if (kind == 1)
      rayQueryConfirmIntersectionEXT(q);
    else if (kind == 2)
      transmittance *= pass;
  }
  return rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? transmittance : vec3(0.0);
}

vec3 traceTransmittance(vec3 origin, vec3 dir, float maxT, uint mask) {
  return traceTransmittance(origin, dir, maxT, mask, false);
}

vec3 traceTransmittance(vec3 origin, vec3 dir, float maxT) {
  return traceTransmittance(origin, dir, maxT, MASK_ALL, false);
}

float traceVisibility(vec3 origin, vec3 dir, float maxT) {
  vec3 t = traceTransmittance(origin, dir, maxT);
  return dot(t, vec3(1.0 / 3.0));
}

// Fast hardware-only opaque shadow ray (zero software candidate loop): used for secondary GI
// bounces and local water sky-occlusion rays where fine leaf/glass alpha isn't needed.
float traceOpaqueVisibility(vec3 origin, vec3 dir, float maxT) {
  rayQueryEXT q;
  rayQueryInitializeEXT(q, scene, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsCullNoOpaqueEXT, MASK_ALL, origin, 0.0,
                        dir, maxT);
  while (rayQueryProceedEXT(q)) {
  }
  return rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}

// Closest opaque surface; `transmittance` is the glass filtering between origin and it (or the
// sky if nothing is hit). `opaqueOnly` skips non-opaque candidate loops (deep GI bounces).
bool traceClosest(vec3 origin, vec3 dir, float maxT, out SurfaceHit hit, out vec3 transmittance, bool fromPlant,
                  bool opaqueOnly) {
  rayQueryEXT q;
  uint flags = opaqueOnly ? gl_RayFlagsCullNoOpaqueEXT : gl_RayFlagsNoneEXT;
  rayQueryInitializeEXT(q, scene, flags, 0xFF, origin, 0.0, dir, maxT);
  // Glass is reported in no particular order: remember it, keep what's in front of the hit.
  const int MAX_PASSES = 8;
  float passT[MAX_PASSES];
  vec3 passes[MAX_PASSES];
  int passCount = 0;
  while (rayQueryProceedEXT(q)) {
    if (opaqueOnly)
      continue;
    if (rayQueryGetIntersectionTypeEXT(q, false) != gl_RayQueryCandidateIntersectionTriangleEXT)
      continue;
    vec3 pass;
    int kind = classifyCandidate(q, pass, fromPlant);
    if (kind == 1) {
      rayQueryConfirmIntersectionEXT(q);
    } else if (kind == 2 && passCount < MAX_PASSES) {
      passT[passCount] = rayQueryGetIntersectionTEXT(q, false);
      passes[passCount++] = pass;
    }
  }
  bool found = rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT;
  float hitT = found ? rayQueryGetIntersectionTEXT(q, true) : maxT;
  transmittance = vec3(1.0);
  for (int i = 0; i < passCount; i++)
    if (passT[i] < hitT)
      transmittance *= passes[i];
  if (!found)
    return false;

  uint instance = rayQueryGetIntersectionInstanceCustomIndexEXT(q, true);
  uint geometry = rayQueryGetIntersectionGeometryIndexEXT(q, true);
  uint layer = geometryLayer(instance, geometry);
  uint primitive = rayQueryGetIntersectionPrimitiveIndexEXT(q, true);
  vec2 bary = rayQueryGetIntersectionBarycentricsEXT(q, true);
  VertexWords v = geometryVertices(instance, geometry);
  vec3 w = vec3(1.0 - bary.x - bary.y, bary.x, bary.y);
  vec4 light = vec4(0.0), tint = vec4(0.0);
  vec2 uv = vec2(0.0);
  for (uint i = 0u; i < 3u; i++) {
    uint vb = vertexIndex(layer, primitive, i) * 5u;
    uint nuv = v.words[vb + 2u];
    uv += w[i] * vec2((nuv >> 3) & 1u, (nuv >> 4) & 1u);
    light += w[i] * unpackUnorm4x8(v.words[vb + 3u]);
    tint += w[i] * unpackUnorm4x8(v.words[vb + 4u]);
  }
  uint base = vertexIndex(layer, primitive, 0u) * 5u;
  uint packedWord = v.words[base + 2u];
  float tile = unpackHalf2x16(v.words[base + 1u]).y;
  hit.t = hitT;
  hit.position = origin + dir * hit.t;
  hit.block = packedVertexBlock(packedWord);
  // Object space -> world (chunks are only translated; mobs are rotated instances).
  hit.normal = normalize(mat3(rayQueryGetIntersectionObjectToWorldEXT(q, true)) * NORMALS[packedWord & 7u]);
  if (!isPlantBlock(hit.block) && dot(hit.normal, dir) > 0.0)
    hit.normal = -hit.normal;
  hit.entity = layer == 3u;
  hit.light = light;
  // A blurry mip is plenty for indirect light (and cheaper).
  hit.albedo = min(textureLod(rtTextures, vec3(uv, tile), 3.0).rgb * tint.rgb * 2.0, vec3(1.0));
  return true;
}

bool traceClosest(vec3 origin, vec3 dir, float maxT, out SurfaceHit hit, out vec3 transmittance, bool fromPlant) {
  return traceClosest(origin, dir, maxT, hit, transmittance, fromPlant, false);
}

bool traceClosest(vec3 origin, vec3 dir, float maxT, out SurfaceHit hit, out vec3 transmittance) {
  return traceClosest(origin, dir, maxT, hit, transmittance, false, false);
}

// --- Sampling helpers
uint pcg(inout uint state) {
  state = state * 747796405u + 2891336453u;
  uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
  return (word >> 22u) ^ word;
}
float random01(inout uint state) { return float(pcg(state)) / 4294967296.0; }

vec3 cosineSample(vec3 n, inout uint rng) {
  float u = random01(rng), v = random01(rng);
  float r = sqrt(u), phi = 6.2831853 * v;
  vec3 tangent = normalize(abs(n.x) > 0.5 ? cross(n, vec3(0, 1, 0)) : cross(n, vec3(1, 0, 0)));
  vec3 bitangent = cross(n, tangent);
  return normalize(tangent * (r * cos(phi)) + bitangent * (r * sin(phi)) + n * sqrt(max(1.0 - u, 0.0)));
}

// A direction within `angle` radians of `axis` (soft sun shadows).
vec3 coneSample(vec3 axis, float angle, inout uint rng) {
  float cosMax = cos(angle);
  float cosTheta = mix(1.0, cosMax, random01(rng));
  float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
  float phi = 6.2831853 * random01(rng);
  vec3 tangent = normalize(abs(axis.x) > 0.5 ? cross(axis, vec3(0, 1, 0)) : cross(axis, vec3(1, 0, 0)));
  vec3 bitangent = cross(axis, tangent);
  return normalize(tangent * (sinTheta * cos(phi)) + bitangent * (sinTheta * sin(phi)) + axis * cosTheta);
}

// Direct sun + moon light on a surface (one shadow ray toward whichever is up).
vec3 directLight(vec3 position, vec3 n, float coneAngle, inout uint rng, bool fromPlant, bool fastOpaque) {
  vec3 toLight = ubo.lightDirection.xyz;
  vec3 radiance = ubo.lightRadiance.rgb;
  float nDotL = dot(n, toLight);
  if (nDotL <= 0.0 || dot(radiance, radiance) == 0.0)
    return vec3(0.0);
  vec3 dir = coneSample(toLight, coneAngle, rng);
  float cloud = cloudShadowFactor(position, toLight);
  if (fastOpaque)
    return radiance * (nDotL * cloud * traceOpaqueVisibility(position + n * 0.002, dir, 512.0));
  return radiance * (nDotL * cloud) * traceTransmittance(position + n * 0.002, dir, 1000.0, MASK_ALL, fromPlant);
}

vec3 directLight(vec3 position, vec3 n, float coneAngle, inout uint rng, bool fromPlant) {
  return directLight(position, n, coneAngle, rng, fromPlant, false);
}

vec3 directLight(vec3 position, vec3 n, float coneAngle, inout uint rng) {
  return directLight(position, n, coneAngle, rng, false, false);
}

// --- Block light from emitters (torches, lava, crystals...): point lights at block centres,
// shadowed by a ray. Candidates come from the light grid cell of the shading point (emitters
// within LIGHT_RANGE); one is picked by resampled importance sampling (RIS) among up to 8,
// weighted by its unshadowed contribution, which gives an unbiased estimate of their sum.
const float EMITTER_INTENSITY = 7.0; // point-light intensity per unit of lightEmission / 15
const float LIGHT_RANGE = 16.0;      // RtScene::LIGHT_RANGE; lights fade to 0 there
const int GRID_CELL = 8;             // RtScene::CELL

const int GRID_COLUMN_CELLS = 4;     // RtScene::COLUMN_CELLS

// The light grid cell containing a point: its slice of the index list. Sparse layout
// (RtScene::buildLightGrid): header [0..2] origin, [3] columns along x, [4] cells along y,
// [5] columns along z, [6] emitter data offset, [7] emitter count; then one word per column of
// GRID_COLUMN_CELLS^2 cells (0 = no light reaches it, else the offset of its cells as (start,
// count) pairs, ordered x, y, z).
bool lightGridCell(vec3 position, out uint start, out uint count) {
  start = 0u;
  count = 0u;
  ivec3 origin = ivec3(lightGrid[0], lightGrid[1], lightGrid[2]);
  ivec3 dims = ivec3(lightGrid[3], lightGrid[4], lightGrid[5]);
  ivec3 cell = ivec3(floor((position - vec3(origin)) / float(GRID_CELL)));
  if (any(lessThan(cell, ivec3(0))) || cell.y >= dims.y)
    return false;
  ivec2 column = cell.xz / GRID_COLUMN_CELLS;
  if (column.x >= dims.x || column.y >= dims.z)
    return false;
  uint block = lightGrid[8u + uint(column.x * dims.z + column.y)];
  if (block == 0u)
    return false;
  ivec2 local = cell.xz - column * GRID_COLUMN_CELLS;
  uint index = block + 2u * uint((local.x * dims.y + cell.y) * GRID_COLUMN_CELLS + local.y);
  start = lightGrid[index];
  count = lightGrid[index + 1u];
  return count > 0u;
}

vec3 emitterLight(vec3 position, vec3 n, inout uint rng, bool fromPlant) {
  uint start, count;
  if (!lightGridCell(position, start, count))
    return vec3(0.0);
  uint emitterOffset = lightGrid[6];

  const uint MAX_CANDIDATES = 8u;
  uint candidates = min(count, MAX_CANDIDATES);
  bool all = count <= MAX_CANDIDATES; // few lights: look at every one once
  float weightSum = 0.0, chosenTarget = 0.0, chosenDistance = 0.0;
  vec3 chosenContribution = vec3(0.0), chosenDir = vec3(0.0);
  for (uint i = 0u; i < candidates; i++) {
    uint pick = all ? i : min(uint(random01(rng) * float(count)), count - 1u);
    uint base = emitterOffset + 4u * lightGrid[start + pick];
    vec3 lightPos = vec3(uintBitsToFloat(lightGrid[base]), uintBitsToFloat(lightGrid[base + 1u]),
                         uintBitsToFloat(lightGrid[base + 2u]));
    uint block = uint(uintBitsToFloat(lightGrid[base + 3u]));
    vec3 toLight = lightPos - position;
    float distanceSquared = dot(toLight, toLight);
    float distance = sqrt(distanceSquared);
    vec3 dir = toLight / max(distance, 1e-4);
    float cosine = dot(n, dir);
    if (cosine <= 0.0 || distance < 0.3 || distance >= LIGHT_RANGE)
      continue;
    float window = 1.0 - pow(distance / LIGHT_RANGE, 4.0);
    vec3 intensity = materials[block].light.rgb * EMITTER_INTENSITY * ubo.lightParams.x;
    vec3 contribution = intensity * cosine * window * window / max(distanceSquared, 0.5);
    float target = dot(contribution, vec3(0.2126, 0.7152, 0.0722));
    // RIS weight = target / source pdf (uniform over the cell's list).
    float weight = all ? target : target * float(count);
    weightSum += weight;
    if (weight > 0.0 && random01(rng) * weightSum < weight) {
      chosenTarget = target;
      chosenContribution = contribution;
      chosenDir = dir;
      chosenDistance = distance;
    }
  }
  if (chosenTarget <= 0.0)
    return vec3(0.0);
  // Stop short of the emitter's own block (the ray would enter it before reaching the centre).
  vec3 visible = traceTransmittance(position, chosenDir, max(chosenDistance - 0.9, 0.0), MASK_ALL, fromPlant);
  float normalisation = all ? weightSum : weightSum / float(candidates);
  return chosenContribution * visible / chosenTarget * normalisation;
}

vec3 emitterLight(vec3 position, vec3 n, inout uint rng) { return emitterLight(position, n, rng, false); }

// Dynamic point lights (ubo.pointLights: mobs' lighter flames): one picked by RIS among all of
// them (they're few), one shadow ray. Unbiased estimate of their sum.
// onMob: the shaded point is on a mob, whose own model mustn't shadow the light it carries (the
// lighter sits right in front of the beard); everything else is shadowed by mobs too.
vec3 dynamicLight(vec3 position, vec3 n, inout uint rng, bool onMob, bool fromPlant) {
  float weightSum = 0.0, chosenTarget = 0.0, chosenDistance = 0.0;
  vec3 chosenContribution = vec3(0.0), chosenDir = vec3(0.0);
  for (int i = 0; i < ubo.numLights; i++) {
    vec3 toLight = ubo.pointLights[i].position.xyz - position;
    float d2 = dot(toLight, toLight);
    float d = sqrt(d2);
    vec3 dir = toLight / max(d, 1e-4);
    float cosine = dot(n, dir);
    if (cosine <= 0.0 || d >= DYNAMIC_LIGHT_RANGE)
      continue;
    float window = 1.0 - pow(d / DYNAMIC_LIGHT_RANGE, 4.0);
    vec3 contribution = ubo.pointLights[i].color.rgb * cosine * window * window / max(d2, 0.25);
    float target = dot(contribution, vec3(0.2126, 0.7152, 0.0722));
    weightSum += target;
    if (target > 0.0 && random01(rng) * weightSum < target) {
      chosenTarget = target;
      chosenContribution = contribution;
      chosenDir = dir;
      chosenDistance = d;
    }
  }
  if (chosenTarget <= 0.0)
    return vec3(0.0);
  vec3 visible = traceTransmittance(position, chosenDir, max(chosenDistance - 0.05, 0.0),
                                    onMob ? MASK_TERRAIN : MASK_ALL, fromPlant);
  return chosenContribution * visible / chosenTarget * weightSum;
}

// All ray-traced light from blocks and carried lights.
vec3 localLight(vec3 position, vec3 n, inout uint rng, bool onMob, bool fromPlant) {
  return emitterLight(position, n, rng, fromPlant) + dynamicLight(position, n, rng, onMob, fromPlant);
}

vec3 localLight(vec3 position, vec3 n, inout uint rng, bool onMob) {
  return localLight(position, n, rng, onMob, false);
}
