// Shared by the chunk shaders: block material table (see ChunkRenderSystem::createMaterials).
struct Material {
  vec4 emission; // rgb: emitted radiance as a multiple of the albedo, w: fluid absorption per block
  vec4 params;   // x: animation frames, y: ms per frame, z: 1 = not a full cube (plant, torch), w: 1 = stained glass
  vec4 light;    // rgb: point-light emission (lightEmission / 15) for ray-traced block light
};

layout(std430, set = 2, binding = 0) readonly buffer Materials { Material materials[]; };

// Normal index table (ChunkVertex::NORMALS); -Y is up.
const vec3 NORMALS[6] = vec3[](vec3(0, -1, 0), vec3(0, 1, 0), vec3(-1, 0, 0), vec3(1, 0, 0), vec3(0, 0, 1),
                               vec3(0, 0, -1));
