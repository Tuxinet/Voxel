// Ray queries against RtScene (set 3). Needs global_ubo.glsl, chunk_common.glsl, sky.glsl and
// lighting.glsl first.
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

layout(set = 3, binding = 0) uniform accelerationStructureEXT scene;
layout(std430, set = 3, binding = 1) readonly buffer InstanceGeometry { uvec2 instanceGeometry[]; };
layout(set = 3, binding = 2) uniform sampler2DArray rtTextures;

// Packed ChunkVertex, 5 words: xy halves, z + tile halves, normalUv|block|fluid|ao, light, tint/2.
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer VertexWords { uint words[]; };

struct SurfaceHit {
  vec3 position;
  vec3 normal; // facing the ray origin
  vec3 albedo;
  vec4 light; // voxel sky, block r, g, b
  uint block;
  float t;
};

// Per instance: vertex addresses of geometry 0..2, then the layer of each geometry (2 bits each:
// 0 solid, 1 cutout, 2 translucent). Solid/cutout are triangle lists, translucent are quads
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
int classifyCandidate(rayQueryEXT q, out vec3 pass) {
  uint instance = rayQueryGetIntersectionInstanceCustomIndexEXT(q, false);
  uint geometry = rayQueryGetIntersectionGeometryIndexEXT(q, false);
  uint layer = geometryLayer(instance, geometry);
  VertexWords v = geometryVertices(instance, geometry);
  uint firstVertex;
  vec3 uvTile = hitUvTile(v, layer, rayQueryGetIntersectionPrimitiveIndexEXT(q, false),
                          rayQueryGetIntersectionBarycentricsEXT(q, false), firstVertex);
  vec4 texel = textureLod(rtTextures, uvTile, 1.0);
  pass = vec3(1.0);
  if (layer != 2u)
    return texel.a >= 0.5 ? 1 : 0;
  Material material = materials[(v.words[firstVertex + 2u] >> 8) & 255u];
  if (material.emission.w > 0.0)
    return 0; // fluids aren't traced (their surface is shaded in the forward pass)
  vec4 tint = unpackUnorm4x8(v.words[firstVertex + 4u]) * 2.0;
  vec3 colour = texel.rgb * tint.rgb;
  float alpha = texel.a * tint.a;
  if (material.params.w > 0.5) { // stained glass: tinted pane + frame
    colour = tint.rgb * mix(vec3(1.0), texel.rgb, texel.a);
    alpha = mix(tint.a, 1.0, texel.a);
  }
  pass = mix(vec3(1.0), colour, alpha); // a coloured pane passes its colour
  return 2;
}

// Light transmitted from origin to origin + dir * maxT: 0 if something opaque is in the way,
// tinted by any glass on the way.
vec3 traceTransmittance(vec3 origin, vec3 dir, float maxT) {
  rayQueryEXT q;
  rayQueryInitializeEXT(q, scene, gl_RayFlagsTerminateOnFirstHitEXT, 0xFF, origin, 0.0, dir, maxT);
  vec3 transmittance = vec3(1.0);
  while (rayQueryProceedEXT(q)) {
    if (rayQueryGetIntersectionTypeEXT(q, false) != gl_RayQueryCandidateIntersectionTriangleEXT)
      continue;
    vec3 pass;
    int kind = classifyCandidate(q, pass);
    if (kind == 1)
      rayQueryConfirmIntersectionEXT(q);
    else if (kind == 2)
      transmittance *= pass;
  }
  return rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? transmittance : vec3(0.0);
}

float traceVisibility(vec3 origin, vec3 dir, float maxT) {
  vec3 t = traceTransmittance(origin, dir, maxT);
  return dot(t, vec3(1.0 / 3.0));
}

// Closest opaque surface; `transmittance` is the glass filtering between origin and it (or the
// sky if nothing is hit).
bool traceClosest(vec3 origin, vec3 dir, float maxT, out SurfaceHit hit, out vec3 transmittance) {
  rayQueryEXT q;
  rayQueryInitializeEXT(q, scene, gl_RayFlagsNoneEXT, 0xFF, origin, 0.0, dir, maxT);
  // Glass is reported in no particular order: remember it, keep what's in front of the hit.
  const int MAX_PASSES = 8;
  float passT[MAX_PASSES];
  vec3 passes[MAX_PASSES];
  int passCount = 0;
  while (rayQueryProceedEXT(q)) {
    if (rayQueryGetIntersectionTypeEXT(q, false) != gl_RayQueryCandidateIntersectionTriangleEXT)
      continue;
    vec3 pass;
    int kind = classifyCandidate(q, pass);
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
  hit.normal = NORMALS[packedWord & 7u];
  if (dot(hit.normal, dir) > 0.0)
    hit.normal = -hit.normal;
  hit.block = (packedWord >> 8) & 255u;
  hit.light = light;
  // A blurry mip is plenty for indirect light (and cheaper).
  hit.albedo = min(textureLod(rtTextures, vec3(uv, tile), 3.0).rgb * tint.rgb * 2.0, vec3(1.0));
  return true;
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
vec3 directLight(vec3 position, vec3 n, float coneAngle, inout uint rng) {
  vec3 toLight = ubo.lightDirection.xyz;
  vec3 radiance = ubo.lightRadiance.rgb;
  float nDotL = dot(n, toLight);
  if (nDotL <= 0.0 || dot(radiance, radiance) == 0.0)
    return vec3(0.0);
  vec3 dir = coneSample(toLight, coneAngle, rng);
  return radiance * nDotL * traceTransmittance(position + n * 0.002, dir, 1000.0);
}
