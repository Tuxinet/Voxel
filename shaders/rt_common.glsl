// Ray queries against RtScene (set 3). Needs global_ubo.glsl, chunk_common.glsl, sky.glsl and
// lighting.glsl first.
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

layout(set = 3, binding = 0) uniform accelerationStructureEXT scene;
layout(std430, set = 3, binding = 1) readonly buffer InstanceGeometry { uvec4 instanceGeometry[]; };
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

VertexWords geometryVertices(uint instance, uint geometry) {
  uvec4 g = instanceGeometry[instance];
  return VertexWords(geometry == 0u ? g.xy : g.zw);
}

// Texture coordinates + tile of a triangle point.
vec3 hitUvTile(VertexWords v, uint primitive, vec2 bary) {
  uint base = primitive * 15u;
  vec3 w = vec3(1.0 - bary.x - bary.y, bary.x, bary.y);
  vec2 uv = vec2(0.0);
  for (int i = 0; i < 3; i++) {
    uint nuv = v.words[base + uint(i) * 5u + 2u];
    uv += w[i] * vec2((nuv >> 3) & 1u, (nuv >> 4) & 1u);
  }
  float tile = unpackHalf2x16(v.words[base + 1u]).y;
  return vec3(uv, tile);
}

// Alpha test for non-opaque (cutout) candidates.
bool candidateOpaque(rayQueryEXT q) {
  uint instance = rayQueryGetIntersectionInstanceCustomIndexEXT(q, false);
  uint geometry = rayQueryGetIntersectionGeometryIndexEXT(q, false);
  uint primitive = rayQueryGetIntersectionPrimitiveIndexEXT(q, false);
  vec2 bary = rayQueryGetIntersectionBarycentricsEXT(q, false);
  vec3 uvTile = hitUvTile(geometryVertices(instance, geometry), primitive, bary);
  return textureLod(rtTextures, uvTile, 1.0).a >= 0.5;
}

// 1 if nothing blocks origin -> origin + dir * maxT.
float traceVisibility(vec3 origin, vec3 dir, float maxT) {
  rayQueryEXT q;
  rayQueryInitializeEXT(q, scene, gl_RayFlagsTerminateOnFirstHitEXT, 0xFF, origin, 0.0, dir, maxT);
  while (rayQueryProceedEXT(q)) {
    if (rayQueryGetIntersectionTypeEXT(q, false) == gl_RayQueryCandidateIntersectionTriangleEXT && candidateOpaque(q))
      rayQueryConfirmIntersectionEXT(q);
  }
  return rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}

bool traceClosest(vec3 origin, vec3 dir, float maxT, out SurfaceHit hit) {
  rayQueryEXT q;
  rayQueryInitializeEXT(q, scene, gl_RayFlagsNoneEXT, 0xFF, origin, 0.0, dir, maxT);
  while (rayQueryProceedEXT(q)) {
    if (rayQueryGetIntersectionTypeEXT(q, false) == gl_RayQueryCandidateIntersectionTriangleEXT && candidateOpaque(q))
      rayQueryConfirmIntersectionEXT(q);
  }
  if (rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT)
    return false;

  uint instance = rayQueryGetIntersectionInstanceCustomIndexEXT(q, true);
  uint geometry = rayQueryGetIntersectionGeometryIndexEXT(q, true);
  uint primitive = rayQueryGetIntersectionPrimitiveIndexEXT(q, true);
  vec2 bary = rayQueryGetIntersectionBarycentricsEXT(q, true);
  VertexWords v = geometryVertices(instance, geometry);
  uint base = primitive * 15u;
  vec3 w = vec3(1.0 - bary.x - bary.y, bary.x, bary.y);
  vec4 light = vec4(0.0), tint = vec4(0.0);
  vec2 uv = vec2(0.0);
  for (int i = 0; i < 3; i++) {
    uint vb = base + uint(i) * 5u;
    uint nuv = v.words[vb + 2u];
    uv += w[i] * vec2((nuv >> 3) & 1u, (nuv >> 4) & 1u);
    light += w[i] * unpackUnorm4x8(v.words[vb + 3u]);
    tint += w[i] * unpackUnorm4x8(v.words[vb + 4u]);
  }
  uint packedWord = v.words[base + 2u];
  float tile = unpackHalf2x16(v.words[base + 1u]).y;
  hit.t = rayQueryGetIntersectionTEXT(q, true);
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
  bool sunUp = ubo.sunDirection.y < 0.0;
  vec3 toLight = sunUp ? ubo.sunDirection.xyz : ubo.moonDirection.xyz;
  vec3 radiance = sunUp ? ubo.sunRadiance.rgb : ubo.moonRadiance.rgb;
  float nDotL = dot(n, toLight);
  if (nDotL <= 0.0 || dot(radiance, radiance) == 0.0)
    return vec3(0.0);
  vec3 dir = coneSample(toLight, coneAngle, rng);
  return radiance * nDotL * traceVisibility(position + n * 0.002, dir, 1000.0);
}
