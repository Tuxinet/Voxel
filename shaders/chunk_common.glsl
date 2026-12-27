// Shared by the chunk shaders: block material table (see ChunkRenderSystem::createMaterials).
struct Material {
  vec4 emission; // rgb: emitted radiance as a multiple of the albedo, w: fluid absorption per block
  vec4 params;   // x: animation frames, y: ms per frame, z: 1 = not a full cube (plant, torch), w: 1 = stained glass
  vec4 light;    // rgb: point-light emission (lightEmission / 15), w: 1 = crossed-quad plant (BlockShape::Cross)
};

layout(std430, set = 2, binding = 0) readonly buffer Materials { Material materials[]; };

bool isPlantBlock(uint block) { return materials[block].light.w > 0.5; }

// Normal index table (ChunkVertex::NORMALS); -Y is up.
const vec3 NORMALS[6] = vec3[](vec3(0, -1, 0), vec3(0, 1, 0), vec3(-1, 0, 0), vec3(1, 0, 0), vec3(0, 0, 1),
                               vec3(0, 0, -1));

// G-buffer normal (DeferredRenderer::NORMAL_FORMAT, RGBA8_UINT): x bits 0-2 = normal index, x bits 3-5
// = block id bits 8-10, y = block id bits 0-7; index 7 = custom normal (mobs), octahedral-encoded in z, w.
uint gbufferBlock(uvec4 normalBlock) { return normalBlock.y | (((normalBlock.x >> 3) & 7u) << 8); }
uvec2 encodeOctahedral(vec3 n) {
  n /= abs(n.x) + abs(n.y) + abs(n.z);
  vec2 e = n.z >= 0.0 ? n.xy : (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
  return uvec2(clamp(round((e * 0.5 + 0.5) * 255.0), 0.0, 255.0));
}
vec3 gbufferNormal(uvec4 normalBlock) {
  uint index = normalBlock.x & 7u;
  if (index < 6u)
    return NORMALS[index];
  vec2 e = vec2(normalBlock.zw) / 255.0 * 2.0 - 1.0;
  vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));
  if (n.z < 0.0)
    n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
  return normalize(n);
}

// Block texture with crisp texels up close. The sampler asks for nearest magnification, but with anisotropic
// filtering on, some GPUs (Intel) blend neighbouring texels anyway and smear the pixel art. So the
// coordinate is moved to the texel's middle, except within one screen pixel of its edge, which keeps edges
// smooth. Further away (texels smaller than pixels) it's unchanged. Fragment shaders only.
#define SAMPLE_BLOCK(textures, uv, layer, lodBias)                                                                     \
  textureGrad(textures, vec3(crispUv(uv, vec2(textureSize(textures, 0).xy)), layer), dFdx(uv) * exp2(lodBias),         \
              dFdy(uv) * exp2(lodBias))
#define crispUv(uv, size) crispTexel((uv) * (size), fwidth((uv) * (size))) / (size)
vec2 crispTexel(vec2 texel, vec2 pixelSize) {
  vec2 edge = floor(texel + 0.5);
  return edge + clamp((texel - edge) / clamp(pixelSize, vec2(1e-5), vec2(1.0)), -0.5, 0.5);
}
