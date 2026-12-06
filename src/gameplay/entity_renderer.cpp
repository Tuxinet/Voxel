#include "entity_renderer.hpp"

#include "game/item_types.hpp"
#include "world/block_textures.hpp"
#include "world/lve_block.hpp"

// libs
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>

// std
#include <algorithm>
#include <cmath>

namespace lve {

namespace {

constexpr float UPPER_ARM = 0.3f;
constexpr glm::vec3 FIST_IN_FOREARM{0.f, 0.225f, 0.f};
constexpr glm::vec3 FIST_TARGET{0.06f, -1.33f, 0.38f};
constexpr glm::vec3 FLAME_IN_LIGHTER{0.f, -0.25f, 0.f};

constexpr Face FACE_ORDER[6] = {Face::Top, Face::Bottom, Face::Left, Face::Right, Face::Nose, Face::Tail};

int blockIndex(float c) { return static_cast<int>(std::floor(c + 0.5f)); }
bool isOpaque(BlockState s) { return blockProperties(s).lightOpacity >= 15; }

ChunkVertex packVertex(glm::vec3 p, uint32_t normal, glm::vec2 uv, glm::vec3 tint,
                       BlockState material = BlockState::ENTITY, uint32_t tile = tex::SNOW) {
  ChunkVertex v{};
  v.position[0] = glm::packHalf1x16(p.x);
  v.position[1] = glm::packHalf1x16(p.y);
  v.position[2] = glm::packHalf1x16(p.z);
  v.position[3] = glm::packHalf1x16(static_cast<float>(tile));
  v.normalUv = static_cast<uint8_t>(normal | (uv.x > 0.5f ? 8u : 0u) | (uv.y > 0.5f ? 16u : 0u));
  v.blockId = static_cast<uint8_t>(material);
  v.ao = 3;
  v.light[0] = 255;
  for (int i = 0; i < 3; i++)
    v.tint[i] = static_cast<uint8_t>(std::clamp(tint[i] * 0.5f * 255.f + 0.5f, 0.f, 255.f));
  v.tint[3] = 128;
  return v;
}

void appendBox(std::vector<ChunkVertex> &out, glm::vec3 lo, glm::vec3 hi, glm::vec3 tint,
               BlockState material = BlockState::ENTITY, uint32_t tile = tex::SNOW) {
  for (uint32_t i = 0; i < 6; i++) {
    for (const auto &vert : Block::faceVertices(FACE_ORDER[i])) {
      const glm::vec3 p = lo + (vert.position + 0.5f) * (hi - lo);
      out.push_back(packVertex(p, i, vert.uv, tint, material, tile));
    }
  }
}

void appendBlockBox(std::vector<ChunkVertex> &out, glm::vec3 lo, glm::vec3 hi, BlockState block) {
  const BlockProperties &bp = blockProperties(block);
  const glm::vec3 tint = glm::vec3(bp.tint);
  for (uint32_t i = 0; i < 6; i++) {
    uint32_t tile = bp.side.tile;
    if (FACE_ORDER[i] == Face::Top)
      tile = bp.top.tile;
    else if (FACE_ORDER[i] == Face::Bottom)
      tile = bp.bottom.tile;
    else if (FACE_ORDER[i] == Face::Nose && bp.hasFront)
      tile = bp.front.tile;
    for (const auto &vert : Block::faceVertices(FACE_ORDER[i])) {
      const glm::vec3 p = lo + (vert.position + 0.5f) * (hi - lo);
      out.push_back(packVertex(p, i, vert.uv, tint, BlockState::ENTITY, tile));
    }
  }
}

// BALLEFAR linear colours.
constexpr glm::vec3 SKIN_COLOUR{0.72f, 0.42f, 0.30f};
constexpr glm::vec3 SHIRT{0.50f, 0.035f, 0.03f};
constexpr glm::vec3 SHIRT_STRIPE{0.08f, 0.02f, 0.02f};
constexpr glm::vec3 JEANS{0.045f, 0.08f, 0.22f};
constexpr glm::vec3 BOOTS{0.06f, 0.035f, 0.02f};
constexpr glm::vec3 BEARD{0.16f, 0.075f, 0.03f};
constexpr glm::vec3 EYES{0.01f, 0.01f, 0.01f};
constexpr glm::vec3 CAP{0.04f, 0.16f, 0.05f};
constexpr glm::vec3 COVERALLS{0.035f, 0.10f, 0.26f};
constexpr glm::vec3 WELD_HOOD{0.06f, 0.065f, 0.075f};
constexpr glm::vec3 WELD_VISOR{0.02f, 0.14f, 0.08f};
constexpr glm::vec3 HIVIS_YELLOW{0.82f, 0.68f, 0.04f};
constexpr glm::vec3 HIVIS_STRIPE{0.82f, 0.85f, 0.88f};
constexpr glm::vec3 MECH_CAP{0.58f, 0.05f, 0.04f};
constexpr glm::vec3 WORK_GREY{0.20f, 0.22f, 0.25f};
constexpr glm::vec3 CHROME{0.70f, 0.74f, 0.80f};

// WildBoar linear colours.
constexpr glm::vec3 BOAR_FUR{0.22f, 0.12f, 0.07f};
constexpr glm::vec3 BOAR_DARK{0.11f, 0.06f, 0.035f};
constexpr glm::vec3 BOAR_SNOUT{0.52f, 0.30f, 0.26f};
constexpr glm::vec3 BOAR_TUSK{0.82f, 0.78f, 0.68f};

void bfHeadBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.225f, -0.45f, -0.225f}, o + glm::vec3{0.225f, 0.f, 0.225f}, SKIN_COLOUR);
  appendBox(v, o + glm::vec3{-0.23f, -0.2f, 0.12f}, o + glm::vec3{0.23f, 0.06f, 0.29f}, BEARD);
  appendBox(v, o + glm::vec3{-0.23f, -0.27f, 0.2f}, o + glm::vec3{0.23f, -0.2f, 0.245f}, BEARD);
  appendBox(v, o + glm::vec3{-0.04f, -0.3f, 0.225f}, o + glm::vec3{0.04f, -0.2f, 0.27f}, SKIN_COLOUR);
  appendBox(v, o + glm::vec3{-0.15f, -0.34f, 0.225f}, o + glm::vec3{-0.07f, -0.28f, 0.235f}, EYES);
  appendBox(v, o + glm::vec3{0.07f, -0.34f, 0.225f}, o + glm::vec3{0.15f, -0.28f, 0.235f}, EYES);
  appendBox(v, o + glm::vec3{-0.24f, -0.5f, -0.24f}, o + glm::vec3{0.24f, -0.39f, 0.24f}, CAP);
  appendBox(v, o + glm::vec3{-0.24f, -0.43f, 0.24f}, o + glm::vec3{0.24f, -0.39f, 0.4f}, CAP);
}
void bfBodyBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.26f, -0.65f, -0.13f}, o + glm::vec3{0.26f, 0.f, 0.13f}, SHIRT);
  appendBox(v, o + glm::vec3{-0.265f, -0.4f, -0.135f}, o + glm::vec3{0.265f, -0.35f, 0.135f}, SHIRT_STRIPE);
  appendBox(v, o + glm::vec3{-0.265f, -0.1f, -0.135f}, o + glm::vec3{0.265f, -0.04f, 0.135f}, BOOTS);
}
void bfLegBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.125f, 0.f, -0.125f}, o + glm::vec3{0.125f, 0.58f, 0.125f}, JEANS);
  appendBox(v, o + glm::vec3{-0.13f, 0.58f, -0.13f}, o + glm::vec3{0.13f, 0.7f, 0.16f}, BOOTS);
}
void bfUpperArmBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.1f, -0.05f, -0.1f}, o + glm::vec3{0.1f, UPPER_ARM, 0.1f}, SHIRT);
}
void bfForearmBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.1f, -0.03f, -0.1f}, o + glm::vec3{0.1f, 0.15f, 0.1f}, SHIRT);
  appendBox(v, o + glm::vec3{-0.09f, 0.15f, -0.09f}, o + glm::vec3{0.09f, 0.3f, 0.09f}, SKIN_COLOUR);
}
void bfArmBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.1f, -0.05f, -0.1f}, o + glm::vec3{0.1f, 0.45f, 0.1f}, SHIRT);
  appendBox(v, o + glm::vec3{-0.09f, 0.45f, -0.09f}, o + glm::vec3{0.09f, 0.6f, 0.09f}, SKIN_COLOUR);
}

glm::vec4 entityVoxelLight(LveWorld &world, glm::vec3 pos) {
  const glm::ivec3 cell{blockIndex(pos.x), blockIndex(pos.y), blockIndex(pos.z)};
  float sky = 1.f;
  for (int dy = 1; dy <= 64 && cell.y - dy >= 0; dy++) {
    if (isOpaque(world.getBlock(cell.x, cell.y - dy, cell.z))) {
      sky = 0.08f;
      break;
    }
  }
  glm::vec3 block{0.f};
  for (int dx = -8; dx <= 8; dx += 2) {
    for (int dy = -4; dy <= 4; dy += 2) {
      for (int dz = -8; dz <= 8; dz += 2) {
        const auto &bp = blockProperties(world.getBlock(cell.x + dx, cell.y + dy, cell.z + dz));
        if (bp.emissive) {
          const int dist = std::abs(dx) + std::abs(dy) + std::abs(dz);
          if (dist < 15)
            block = glm::max(block, glm::vec3(bp.lightEmission) / 15.f * ((15.f - dist) / 15.f));
        }
      }
    }
  }
  return {sky, block.r, block.g, block.b};
}

glm::vec3 playerColorForId(uint32_t id) {
  static constexpr std::array<glm::vec3, 6> PALETTE = {{
      {0.06f, 0.34f, 0.56f}, // teal
      {0.12f, 0.48f, 0.14f}, // forest green
      {0.58f, 0.24f, 0.05f}, // orange
      {0.44f, 0.10f, 0.54f}, // purple
      {0.60f, 0.46f, 0.06f}, // gold
      {0.52f, 0.08f, 0.24f}, // crimson
  }};
  return PALETTE[id % PALETTE.size()];
}

glm::vec3 itemDropTint(ItemId id) {
  const ItemDef &d = itemDef(id);
  if (d.category == ItemCategory::Food)
    return {0.85f, 0.35f, 0.25f};
  if (d.category == ItemCategory::Tool || d.category == ItemCategory::Weapon || d.category == ItemCategory::Armor) {
    switch (d.toolTier) {
    case 1: return {0.62f, 0.45f, 0.25f};
    case 2: return {0.50f, 0.52f, 0.54f};
    case 3: return {0.82f, 0.85f, 0.88f};
    case 4: return {0.26f, 0.88f, 0.86f};
    default: return {0.68f, 0.42f, 0.24f};
    }
  }
  switch (id) {
  case ItemId::COAL:
  case ItemId::CHARCOAL: return {0.14f, 0.14f, 0.16f};
  case ItemId::RAW_COPPER:
  case ItemId::COPPER_INGOT: return {0.78f, 0.44f, 0.26f};
  case ItemId::RAW_IRON:
  case ItemId::IRON_INGOT: return {0.82f, 0.84f, 0.86f};
  case ItemId::RAW_GOLD:
  case ItemId::GOLD_INGOT: return {0.94f, 0.78f, 0.18f};
  case ItemId::DIAMOND: return {0.26f, 0.88f, 0.86f};
  case ItemId::EMERALD: return {0.18f, 0.82f, 0.32f};
  case ItemId::RUBY: return {0.86f, 0.14f, 0.22f};
  case ItemId::RED_LIGHTER: return {0.82f, 0.06f, 0.05f};
  case ItemId::GARAGE_WRENCH: return {0.72f, 0.76f, 0.82f};
  default: return {0.65f, 0.48f, 0.32f};
  }
}

} // namespace

EntityRenderer::EntityRenderer(LveDevice &device, LveUploadQueue &uploadQueue)
    : device{device}, uploadQueue{uploadQueue} {
  UploadBatch batch;
  auto uploadPart = [&](const std::vector<ChunkVertex> &v) { return ChunkMesh::create(device, v, batch); };

  // --- BALLEFAR ---
  bfLeftLegPivot = {-0.135f, -0.7f, 0.f};
  bfRightLegPivot = {0.135f, -0.7f, 0.f};
  bfLeftArmPivot = {-0.36f, -1.3f, 0.f};
  bfRightArmPivot = {0.36f, -1.3f, 0.f};
  bfHeadPivot = {0.f, -1.35f, 0.f};
  {
    std::vector<ChunkVertex> v;
    bfBodyBoxes(v, {0.f, -0.7f, 0.f});
    bfBody = uploadPart(v);

    v.clear();
    bfHeadBoxes(v, {0.f, 0.f, 0.f});
    bfHead = uploadPart(v);

    v.clear();
    bfLegBoxes(v, {0.f, 0.f, 0.f});
    bfLeftLeg = bfRightLeg = uploadPart(v);

    v.clear();
    bfArmBoxes(v, {0.f, 0.f, 0.f});
    bfLeftArm = uploadPart(v);

    v.clear();
    bfUpperArmBoxes(v, {0.f, 0.f, 0.f});
    bfRightUpperArm = uploadPart(v);

    v.clear();
    bfForearmBoxes(v, {0.f, 0.f, 0.f});
    bfRightForearm = uploadPart(v);

    v.clear();
    appendBox(v, {-0.03f, -0.15f, -0.025f}, {0.03f, 0.01f, 0.025f}, {0.75f, 0.04f, 0.03f});
    appendBox(v, {-0.028f, -0.185f, -0.022f}, {0.028f, -0.15f, 0.022f}, {0.55f, 0.56f, 0.58f});
    bfLighter = uploadPart(v);

    v.clear();
    appendBox(v, {-0.022f, -0.25f, -0.022f}, {0.022f, -0.18f, 0.022f}, {1.f, 0.45f, 0.1f}, BlockState::TORCH, tex::LAVA);
    appendBox(v, {-0.012f, -0.3f, -0.012f}, {0.012f, -0.23f, 0.012f}, {1.f, 0.9f, 0.5f}, BlockState::TORCH, tex::LAVA);
    bfFlame = uploadPart(v);

    v.clear();
    bfBodyBoxes(v, {0.f, -0.7f, 0.f});
    bfHeadBoxes(v, bfHeadPivot);
    bfLegBoxes(v, bfLeftLegPivot);
    bfLegBoxes(v, bfRightLegPivot);
    bfArmBoxes(v, bfLeftArmPivot);
    bfArmBoxes(v, bfRightArmPivot);
    bfRestPose = uploadPart(v);

    // --- Sveise-Ballefar (blue coveralls + dark welding helmet + blue arc torch) ---
    v.clear();
    appendBox(v, {-0.26f, -1.35f, -0.13f}, {0.26f, -0.7f, 0.13f}, COVERALLS);
    appendBox(v, {-0.265f, -0.80f, -0.135f}, {0.265f, -0.74f, 0.135f}, BOOTS); // tool belt
    appendBox(v, {-0.18f, -1.30f, 0.12f}, {-0.10f, -0.95f, 0.145f}, HIVIS_STRIPE); // bib strap
    appendBox(v, {0.10f, -1.30f, 0.12f}, {0.18f, -0.95f, 0.145f}, HIVIS_STRIPE);
    welderBody = uploadPart(v);

    v.clear();
    appendBox(v, {-0.225f, -0.45f, -0.225f}, {0.225f, 0.f, 0.225f}, SKIN_COLOUR);
    appendBox(v, {-0.23f, -0.16f, 0.12f}, {0.23f, 0.06f, 0.28f}, BEARD); // beard peeking below helmet
    appendBox(v, {-0.255f, -0.50f, -0.24f}, {0.255f, -0.10f, 0.285f}, WELD_HOOD); // welding hood
    appendBox(v, {-0.19f, -0.36f, 0.275f}, {0.19f, -0.22f, 0.305f}, WELD_VISOR);  // dark green visor glass
    welderHead = uploadPart(v);

    v.clear();
    appendBox(v, {-0.1f, -0.05f, -0.1f}, {0.1f, 0.45f, 0.1f}, COVERALLS);
    appendBox(v, {-0.095f, 0.45f, -0.095f}, {0.095f, 0.60f, 0.095f}, BOOTS); // welding gloves
    welderArm = uploadPart(v);

    v.clear();
    appendBox(v, {-0.04f, 0.50f, -0.04f}, {0.04f, 0.62f, 0.34f}, WORK_GREY);
    appendBox(v, {-0.025f, 0.52f, 0.32f}, {0.025f, 0.58f, 0.48f}, {0.72f, 0.42f, 0.18f}); // copper nozzle
    welderTorch = uploadPart(v);

    v.clear();
    appendBox(v, {-0.06f, 0.49f, 0.45f}, {0.06f, 0.61f, 0.57f}, {0.35f, 0.78f, 1.0f}, BlockState::GLOW_CRYSTAL, tex::SNOW);
    appendBox(v, {-0.03f, 0.52f, 0.48f}, {0.03f, 0.58f, 0.60f}, {0.95f, 0.98f, 1.0f}, BlockState::GLOW_CRYSTAL, tex::SNOW);
    welderArc = uploadPart(v);
    welderRestPose = bfRestPose;

    // --- Garasje-Ballefar (hi-vis vest + red cap + heavy chrome wrench) ---
    v.clear();
    appendBox(v, {-0.26f, -1.35f, -0.13f}, {0.26f, -0.7f, 0.13f}, HIVIS_YELLOW);
    appendBox(v, {-0.268f, -1.04f, -0.138f}, {0.268f, -0.97f, 0.138f}, HIVIS_STRIPE);
    appendBox(v, {-0.268f, -0.84f, -0.138f}, {0.268f, -0.77f, 0.138f}, HIVIS_STRIPE);
    mechBody = uploadPart(v);

    v.clear();
    appendBox(v, {-0.225f, -0.45f, -0.225f}, {0.225f, 0.f, 0.225f}, SKIN_COLOUR);
    appendBox(v, {-0.23f, -0.2f, 0.12f}, {0.23f, 0.06f, 0.29f}, BEARD);
    appendBox(v, {-0.23f, -0.27f, 0.2f}, {0.23f, -0.2f, 0.245f}, BEARD);
    appendBox(v, {-0.04f, -0.3f, 0.225f}, {0.04f, -0.2f, 0.27f}, SKIN_COLOUR);
    appendBox(v, {-0.15f, -0.34f, 0.225f}, {-0.07f, -0.28f, 0.235f}, EYES);
    appendBox(v, {0.07f, -0.34f, 0.225f}, {0.15f, -0.28f, 0.235f}, EYES);
    appendBox(v, {-0.24f, -0.5f, -0.24f}, {0.24f, -0.39f, 0.24f}, MECH_CAP);
    appendBox(v, {-0.24f, -0.43f, 0.24f}, {0.24f, -0.39f, 0.40f}, MECH_CAP);
    mechHead = uploadPart(v);

    v.clear();
    appendBox(v, {-0.1f, -0.05f, -0.1f}, {0.1f, 0.45f, 0.1f}, WORK_GREY);
    appendBox(v, {-0.09f, 0.45f, -0.09f}, {0.09f, 0.6f, 0.09f}, SKIN_COLOUR);
    mechArm = uploadPart(v);

    v.clear();
    appendBox(v, {-0.03f, 0.50f, -0.05f}, {0.03f, 0.58f, 0.46f}, CHROME);  // shaft
    appendBox(v, {-0.05f, 0.46f, 0.40f}, {0.05f, 0.62f, 0.56f}, CHROME);  // wrench jaw
    appendBox(v, {-0.03f, 0.50f, 0.52f}, {0.03f, 0.58f, 0.57f}, WORK_GREY); // jaw notch
    mechWrench = uploadPart(v);
    mechRestPose = bfRestPose;
  }

  // --- WildBoar ---
  boarHeadPivot = {0.f, -0.58f, 0.44f};
  {
    std::vector<ChunkVertex> v;
    appendBox(v, {-0.28f, -0.78f, -0.44f}, {0.28f, -0.28f, 0.44f}, BOAR_FUR);
    appendBox(v, {-0.06f, -0.82f, -0.34f}, {0.06f, -0.76f, 0.32f}, BOAR_DARK); // ridge
    appendBox(v, {-0.05f, -0.58f, -0.52f}, {0.05f, -0.48f, -0.44f}, BOAR_DARK); // tail
    boarBody = uploadPart(v);

    v.clear();
    appendBox(v, {-0.22f, -0.22f, -0.08f}, {0.22f, 0.18f, 0.30f}, BOAR_FUR);
    appendBox(v, {-0.14f, -0.06f, 0.28f}, {0.14f, 0.12f, 0.42f}, BOAR_SNOUT);
    appendBox(v, {-0.18f, 0.04f, 0.30f}, {-0.13f, 0.11f, 0.40f}, BOAR_TUSK);
    appendBox(v, {0.13f, 0.04f, 0.30f}, {0.18f, 0.11f, 0.40f}, BOAR_TUSK);
    appendBox(v, {-0.17f, -0.14f, 0.29f}, {-0.10f, -0.08f, 0.31f}, EYES);
    appendBox(v, {0.10f, -0.14f, 0.29f}, {0.17f, -0.08f, 0.31f}, EYES);
    appendBox(v, {-0.22f, -0.30f, 0.02f}, {-0.12f, -0.20f, 0.12f}, BOAR_DARK); // ears
    appendBox(v, {0.12f, -0.30f, 0.02f}, {0.22f, -0.20f, 0.12f}, BOAR_DARK);
    boarHead = uploadPart(v);

    v.clear();
    appendBox(v, {-0.09f, 0.f, -0.09f}, {0.09f, 0.24f, 0.09f}, BOAR_FUR);
    appendBox(v, {-0.095f, 0.24f, -0.095f}, {0.095f, 0.32f, 0.095f}, BOAR_DARK);
    boarLeg = uploadPart(v);

    v.clear();
    appendBox(v, {-0.28f, -0.78f, -0.44f}, {0.28f, -0.28f, 0.44f}, BOAR_FUR);
    appendBox(v, {-0.22f, -0.80f, 0.36f}, {0.22f, -0.40f, 0.74f}, BOAR_FUR);
    boarRestPose = uploadPart(v);
  }

  // --- Remote Player Avatar (bright torso/arms so per-player tint colours shirt cleanly) ---
  {
    std::vector<ChunkVertex> v;
    appendBox(v, {-0.24f, -0.68f, -0.12f}, {0.24f, 0.f, 0.12f}, {0.95f, 0.95f, 0.95f});
    plBody = uploadPart(v);

    v.clear();
    appendBox(v, {-0.22f, -0.44f, -0.22f}, {0.22f, 0.f, 0.22f}, SKIN_COLOUR);
    appendBox(v, {-0.23f, -0.46f, -0.23f}, {0.23f, -0.34f, 0.23f}, {0.16f, 0.10f, 0.05f}); // hair
    appendBox(v, {-0.14f, -0.28f, 0.22f}, {-0.06f, -0.22f, 0.23f}, EYES);
    appendBox(v, {0.06f, -0.28f, 0.22f}, {0.14f, -0.22f, 0.23f}, EYES);
    plHead = uploadPart(v);

    v.clear();
    appendBox(v, {-0.11f, 0.f, -0.11f}, {0.11f, 0.68f, 0.11f}, JEANS);
    plLeg = uploadPart(v);

    v.clear();
    appendBox(v, {-0.095f, -0.04f, -0.095f}, {0.095f, 0.38f, 0.095f}, {0.95f, 0.95f, 0.95f});
    appendBox(v, {-0.09f, 0.38f, -0.09f}, {0.09f, 0.62f, 0.09f}, SKIN_COLOUR);
    plArm = uploadPart(v);

    v.clear();
    appendBox(v, {-0.24f, -1.38f, -0.12f}, {0.24f, -0.7f, 0.12f}, {0.3f, 0.5f, 0.7f});
    appendBox(v, {-0.22f, -1.82f, -0.22f}, {0.22f, -1.38f, 0.22f}, SKIN_COLOUR);
    appendBox(v, {-0.22f, -0.7f, -0.11f}, {0.22f, 0.f, 0.11f}, JEANS);
    plRestPose = uploadPart(v);
  }

  // --- Oak Boat (hull + bench + gunwales + oars) ---
  {
    auto appendBoatHull = [](std::vector<ChunkVertex> &v) {
      const glm::vec3 wood{1.f, 1.f, 1.f};
      const glm::vec3 trim{0.72f, 0.72f, 0.72f};
      // Bottom floor slab
      appendBox(v, {-0.62f, -0.14f, -0.90f}, {0.62f, 0.0f, 0.90f}, wood, BlockState::ENTITY, tex::PLANKS);
      // Left & right side walls
      appendBox(v, {-0.68f, -0.48f, -0.84f}, {-0.54f, -0.12f, 0.84f}, wood, BlockState::ENTITY, tex::PLANKS);
      appendBox(v, {0.54f, -0.48f, -0.84f}, {0.68f, -0.12f, 0.84f}, wood, BlockState::ENTITY, tex::PLANKS);
      // Bow (front, +Z) & stern (back, -Z) walls
      appendBox(v, {-0.60f, -0.50f, 0.78f}, {0.60f, -0.12f, 0.96f}, trim, BlockState::ENTITY, tex::PLANKS);
      appendBox(v, {-0.60f, -0.48f, -0.96f}, {0.60f, -0.12f, -0.78f}, trim, BlockState::ENTITY, tex::PLANKS);
      // Bench seat inside
      appendBox(v, {-0.54f, -0.28f, -0.22f}, {0.54f, -0.20f, 0.14f}, trim, BlockState::ENTITY, tex::PLANKS);
    };
    std::vector<ChunkVertex> v;
    appendBoatHull(v);
    boatHull = uploadPart(v);
    boatRestPose = boatHull;

    // Single oar in local oar space: pivot at oarlock (0,0,0), extends along +X outward into water.
    v.clear();
    appendBox(v, {-0.26f, -0.04f, -0.04f}, {0.72f, 0.04f, 0.04f}, {0.9f, 0.9f, 0.9f}, BlockState::ENTITY, tex::BIRCH_PLANKS);
    appendBox(v, {0.66f, -0.08f, -0.03f}, {1.06f, 0.08f, 0.03f}, {0.78f, 0.78f, 0.78f}, BlockState::ENTITY, tex::PLANKS);
    boatOar = uploadPart(v);
  }

  uploadQueue.submit(std::move(batch));
}

std::shared_ptr<ChunkMesh> EntityRenderer::dropMeshFor(ItemId id) {
  auto it = dropMeshes.find(id);
  if (it != dropMeshes.end())
    return it->second;

  std::vector<ChunkVertex> verts;
  const ItemDef &def = itemDef(id);
  if (def.placesBlock != BlockState::AIR) {
    appendBlockBox(verts, {-0.14f, -0.14f, -0.14f}, {0.14f, 0.14f, 0.14f}, def.placesBlock);
  } else {
    appendBox(verts, {-0.14f, -0.14f, -0.04f}, {0.14f, 0.14f, 0.04f}, itemDropTint(id));
  }
  UploadBatch batch;
  auto mesh = ChunkMesh::create(device, verts, batch);
  uploadQueue.submit(std::move(batch));
  dropMeshes[id] = mesh;
  return mesh;
}

std::optional<std::pair<uint32_t, float>> EntityRenderer::raycastMobs(const std::vector<MobSnapshot> &mobs,
                                                                      glm::vec3 origin, glm::vec3 direction,
                                                                      float maxDistance) {
  direction = glm::normalize(direction);
  std::optional<std::pair<uint32_t, float>> best;
  for (const auto &m : mobs) {
    if (m.deathTimer >= 0.f)
      continue;
    const float hw = MobSim::widthOf(m.kind) * 0.55f;
    const glm::vec3 lo{m.feet.x - hw, m.feet.y - MobSim::heightOf(m.kind), m.feet.z - hw};
    const glm::vec3 hi{m.feet.x + hw, m.feet.y, m.feet.z + hw};
    float tmin = 0.f, tmax = maxDistance;
    bool hit = true;
    for (int a = 0; a < 3; a++) {
      if (std::abs(direction[a]) < 1e-6f) {
        if (origin[a] < lo[a] || origin[a] > hi[a]) {
          hit = false;
          break;
        }
      } else {
        float t1 = (lo[a] - origin[a]) / direction[a];
        float t2 = (hi[a] - origin[a]) / direction[a];
        if (t1 > t2)
          std::swap(t1, t2);
        tmin = std::max(tmin, t1);
        tmax = std::min(tmax, t2);
        if (tmin > tmax) {
          hit = false;
          break;
        }
      }
    }
    if (hit && (!best || tmin < best->second))
      best = {m.id, tmin};
  }
  return best;
}

glm::mat4 EntityRenderer::mobRootTransform(const MobSnapshot &m) const {
  glm::mat4 root = glm::translate(glm::mat4(1.f), m.feet);
  root = glm::rotate(root, m.yaw, glm::vec3{0.f, 1.f, 0.f});
  if (m.deathTimer >= 0.f) {
    const float fall = std::min(m.deathTimer / 0.45f, 1.f);
    root = glm::rotate(root, fall * glm::half_pi<float>(), glm::vec3{0.f, 0.f, 1.f});
  }
  return root;
}

EntityRenderer::ArmPose EntityRenderer::ballefarRightArmPose(float swing, float raise) const {
  const glm::quat walkUpper = glm::angleAxis(swing, glm::vec3{1.f, 0.f, 0.f});
  const glm::quat walkFore(1.f, 0.f, 0.f, 0.f);
  if (raise <= 1e-4f) {
    const glm::mat4 upper = glm::translate(glm::mat4(1.f), bfRightArmPivot) * glm::mat4_cast(walkUpper);
    const glm::mat4 fore = upper * glm::translate(glm::mat4(1.f), {0.f, UPPER_ARM, 0.f});
    return {upper, fore, fore * glm::translate(glm::mat4(1.f), FIST_IN_FOREARM)};
  }

  const glm::vec3 d = FIST_TARGET - bfRightArmPivot;
  const float l1 = UPPER_ARM, l2 = glm::length(FIST_IN_FOREARM);
  const float dist = std::clamp(glm::length(d), std::abs(l1 - l2) + 1e-3f, l1 + l2 - 1e-3f);
  const glm::vec3 dir = glm::normalize(d);
  const float cosA = std::clamp((l1 * l1 + dist * dist - l2 * l2) / (2.f * l1 * dist), -1.f, 1.f);
  const float sinA = std::sqrt(std::max(0.f, 1.f - cosA * cosA));
  glm::vec3 pole = glm::normalize(glm::vec3{0.55f, 0.35f, 0.75f});
  pole = glm::normalize(pole - dir * glm::dot(pole, dir));
  const glm::vec3 elbow = bfRightArmPivot + (dir * cosA + pole * sinA) * l1;
  const glm::vec3 uDir = glm::normalize(elbow - bfRightArmPivot);
  const glm::vec3 fDir = glm::normalize(FIST_TARGET - elbow);

  auto alignY = [](glm::vec3 targetDir) {
    const glm::vec3 from{0.f, 1.f, 0.f};
    const float d = glm::dot(from, targetDir);
    if (d < -0.9999f)
      return glm::angleAxis(glm::pi<float>(), glm::vec3{1.f, 0.f, 0.f});
    const glm::vec3 c = glm::cross(from, targetDir);
    return glm::normalize(glm::quat(1.f + d, c.x, c.y, c.z));
  };
  const glm::quat qUpper = glm::slerp(walkUpper, alignY(uDir), raise);
  const glm::quat qForeWorld = glm::slerp(walkUpper * walkFore, alignY(fDir), raise);
  const glm::quat qForeLocal = glm::inverse(qUpper) * qForeWorld;

  const glm::mat4 upper = glm::translate(glm::mat4(1.f), bfRightArmPivot) * glm::mat4_cast(qUpper);
  const glm::mat4 fore = upper * glm::translate(glm::mat4(1.f), {0.f, UPPER_ARM, 0.f}) * glm::mat4_cast(qForeLocal);
  const glm::vec3 fistModel = glm::vec3(fore * glm::vec4(FIST_IN_FOREARM, 1.f));
  const glm::mat4 lighter =
      glm::translate(glm::mat4(1.f), fistModel) * glm::rotate(glm::mat4(1.f), -0.18f, glm::vec3{1.f, 0.f, 0.f});
  return {upper, fore, lighter};
}

void EntityRenderer::build(LveWorld &world, const std::vector<MobSnapshot> &mobs,
                           const std::vector<RemotePlayerSnapshot> &players, const std::vector<DroppedItem> &drops,
                           const std::vector<BoatSnapshot> &boats, std::vector<EntityDraw> &drawsOut,
                           std::vector<EntityInstance> &instancesOut, std::vector<Light> &lightsOut) {
  std::map<uint64_t, glm::mat4> nextHistory;
  std::map<uint64_t, AnimBlend> nextBlends;
  const float dt = std::clamp(lastDt, 1e-4f, 0.1f);

  // Smoothly ramps animation amplitude to 1 while `phase` is advancing and decays back to 0 when stopped.
  auto blendAmplitude = [&](uint64_t key, float phase) -> float {
    AnimBlend st{};
    if (auto it = animBlends.find(key); it != animBlends.end()) {
      st = it->second;
      const bool moving = std::abs(phase - st.lastPhase) > 1e-4f;
      if (moving)
        st.amp += (1.f - st.amp) * (1.f - std::exp(-14.f * dt));
      else
        st.amp *= std::exp(-10.f * dt);
      if (st.amp < 1e-3f)
        st.amp = 0.f;
    }
    st.lastPhase = phase;
    nextBlends[key] = st;
    return st.amp;
  };

  auto emitPart = [&](uint64_t key, const std::shared_ptr<ChunkMesh> &mesh, const glm::mat4 &model, glm::vec4 light,
                      glm::vec4 tint) {
    if (!mesh)
      return;
    glm::mat4 prev = model;
    if (auto it = previousTransforms.find(key); it != previousTransforms.end())
      prev = it->second;
    nextHistory[key] = model;
    drawsOut.push_back(EntityDraw{mesh, model, prev, light, tint});
  };

  // --- Mobs (tag = 1) ---
  for (const auto &m : mobs) {
    const glm::mat4 root = mobRootTransform(m);
    const glm::vec4 light = entityVoxelLight(world, m.feet - glm::vec3{0.f, MobSim::heightOf(m.kind) * 0.5f, 0.f});
    const glm::vec4 tint = m.hurtTimer > 0.f ? glm::vec4{1.8f, 0.45f, 0.45f, 1.f} : glm::vec4{1.f};
    const uint64_t baseKey = (1ull << 56) | (static_cast<uint64_t>(m.id) << 8);
    const float swing = std::sin(m.walkPhase) * 0.55f * blendAmplitude(baseKey, m.walkPhase);

    if (m.kind == MobKind::Ballefar) {
      emitPart(baseKey + 0, bfBody, root, light, tint);
      const glm::mat4 headM = root * glm::translate(glm::mat4(1.f), bfHeadPivot) *
                              glm::rotate(glm::mat4(1.f), m.headYaw, glm::vec3{0.f, 1.f, 0.f});
      emitPart(baseKey + 1, bfHead, headM, light, tint);
      emitPart(baseKey + 2, bfLeftLeg,
               root * glm::translate(glm::mat4(1.f), bfLeftLegPivot) *
                   glm::rotate(glm::mat4(1.f), swing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      emitPart(baseKey + 3, bfRightLeg,
               root * glm::translate(glm::mat4(1.f), bfRightLegPivot) *
                   glm::rotate(glm::mat4(1.f), -swing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      emitPart(baseKey + 4, bfLeftArm,
               root * glm::translate(glm::mat4(1.f), bfLeftArmPivot) *
                   glm::rotate(glm::mat4(1.f), -swing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      const ArmPose arm = ballefarRightArmPose(swing, m.lighterRaise);
      emitPart(baseKey + 5, bfRightUpperArm, root * arm.upper, light, tint);
      emitPart(baseKey + 6, bfRightForearm, root * arm.fore, light, tint);
      if (m.lighterRaise > 0.05f) {
        const glm::mat4 lm = root * arm.lighter;
        emitPart(baseKey + 7, bfLighter, lm, light, tint);
        const float flicker = 0.88f + 0.12f * std::sin(clock * 23.f + m.id * 7.f);
        emitPart(baseKey + 8, bfFlame, lm, light, {1.f, 1.f, 1.f, 1.f});
        const glm::vec3 flamePos = glm::vec3(lm * glm::vec4(FLAME_IN_LIGHTER, 1.f));
        lightsOut.push_back(Light{flamePos, glm::vec3{1.0f, 0.55f, 0.18f} * (0.35f * m.lighterRaise * flicker)});
      }
      if (bfRestPose)
        instancesOut.push_back(EntityInstance{bfRestPose, root});
    } else if (m.kind == MobKind::BallefarWelder) {
      emitPart(baseKey + 0, welderBody, root, light, tint);
      const glm::mat4 headM = root * glm::translate(glm::mat4(1.f), bfHeadPivot) *
                              glm::rotate(glm::mat4(1.f), m.headYaw, glm::vec3{0.f, 1.f, 0.f});
      emitPart(baseKey + 1, welderHead, headM, light, tint);
      emitPart(baseKey + 2, bfLeftLeg,
               root * glm::translate(glm::mat4(1.f), bfLeftLegPivot) *
                   glm::rotate(glm::mat4(1.f), swing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      emitPart(baseKey + 3, bfRightLeg,
               root * glm::translate(glm::mat4(1.f), bfRightLegPivot) *
                   glm::rotate(glm::mat4(1.f), -swing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      emitPart(baseKey + 4, welderArm,
               root * glm::translate(glm::mat4(1.f), bfLeftArmPivot) *
                   glm::rotate(glm::mat4(1.f), -swing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      const float weldRaise = -1.25f * m.lighterRaise + swing * (1.f - m.lighterRaise);
      const glm::mat4 rArm = root * glm::translate(glm::mat4(1.f), bfRightArmPivot) *
                             glm::rotate(glm::mat4(1.f), weldRaise, glm::vec3{1.f, 0.f, 0.f});
      emitPart(baseKey + 5, welderArm, rArm, light, tint);
      emitPart(baseKey + 6, welderTorch, rArm, light, tint);
      if (m.lighterRaise > 0.1f) {
        // Staccato welding spark flicker!
        const float pulse = std::sin(clock * 43.f + m.id * 5.f) * std::sin(clock * 19.f + m.id * 11.f);
        const float arcOn = pulse > -0.25f ? (0.65f + 0.35f * std::abs(pulse)) : 0.12f;
        emitPart(baseKey + 7, welderArc, rArm, light, {1.f, 1.f, 1.f, 1.f});
        const glm::vec3 arcPos = glm::vec3(rArm * glm::vec4{0.f, 0.55f, 0.54f, 1.f});
        lightsOut.push_back(Light{arcPos, glm::vec3{0.32f, 0.72f, 1.0f} * (0.85f * m.lighterRaise * arcOn)});
      }
      if (welderRestPose)
        instancesOut.push_back(EntityInstance{welderRestPose, root});
    } else if (m.kind == MobKind::BallefarMechanic) {
      emitPart(baseKey + 0, mechBody, root, light, tint);
      const glm::mat4 headM = root * glm::translate(glm::mat4(1.f), bfHeadPivot) *
                              glm::rotate(glm::mat4(1.f), m.headYaw, glm::vec3{0.f, 1.f, 0.f});
      emitPart(baseKey + 1, mechHead, headM, light, tint);
      emitPart(baseKey + 2, bfLeftLeg,
               root * glm::translate(glm::mat4(1.f), bfLeftLegPivot) *
                   glm::rotate(glm::mat4(1.f), swing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      emitPart(baseKey + 3, bfRightLeg,
               root * glm::translate(glm::mat4(1.f), bfRightLegPivot) *
                   glm::rotate(glm::mat4(1.f), -swing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      emitPart(baseKey + 4, mechArm,
               root * glm::translate(glm::mat4(1.f), bfLeftArmPivot) *
                   glm::rotate(glm::mat4(1.f), -swing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      const float wrenchAngle = swing * (1.f - m.lighterRaise) - (0.35f + m.lighterRaise * 1.65f);
      const glm::mat4 rArm = root * glm::translate(glm::mat4(1.f), bfRightArmPivot) *
                             glm::rotate(glm::mat4(1.f), wrenchAngle, glm::vec3{1.f, 0.f, 0.f});
      emitPart(baseKey + 5, mechArm, rArm, light, tint);
      emitPart(baseKey + 6, mechWrench, rArm, light, tint);
      if (mechRestPose)
        instancesOut.push_back(EntityInstance{mechRestPose, root});
    } else {
      // WildBoar
      emitPart(baseKey + 0, boarBody, root, light, tint);
      emitPart(baseKey + 1, boarHead, root * glm::translate(glm::mat4(1.f), boarHeadPivot), light, tint);
      static constexpr glm::vec3 LEG_OFFS[4] = {
          {-0.18f, -0.32f, 0.28f}, {0.18f, -0.32f, 0.28f}, {-0.18f, -0.32f, -0.28f}, {0.18f, -0.32f, -0.28f}};
      for (int i = 0; i < 4; i++) {
        const float s = (i == 0 || i == 3) ? swing : -swing;
        emitPart(baseKey + 2 + i, boarLeg,
                 root * glm::translate(glm::mat4(1.f), LEG_OFFS[i]) *
                     glm::rotate(glm::mat4(1.f), s, glm::vec3{1.f, 0.f, 0.f}),
                 light, tint);
      }
      if (boarRestPose)
        instancesOut.push_back(EntityInstance{boarRestPose, root});
    }
  }

  // --- Remote Players (tag = 2) ---
  for (const auto &rp : players) {
    if (rp.dead)
      continue;
    bool seatedInBoat = false;
    for (const auto &b : boats) {
      if (b.riderPlayerId == rp.id) {
        seatedInBoat = true;
        break;
      }
    }
    const glm::vec3 drawFeet = seatedInBoat ? (rp.feet + glm::vec3{0.f, 0.34f, 0.f}) : rp.feet;
    const glm::mat4 root =
        glm::translate(glm::mat4(1.f), drawFeet) * glm::rotate(glm::mat4(1.f), rp.yaw, glm::vec3{0.f, 1.f, 0.f});
    const glm::vec4 light = entityVoxelLight(world, rp.feet - glm::vec3{0.f, 1.f, 0.f});
    const glm::vec3 shirtTint = playerColorForId(rp.id);
    const glm::vec4 hurtMul = rp.hurtTimer > 0.f ? glm::vec4{1.8f, 0.45f, 0.45f, 1.f} : glm::vec4{1.f};
    const glm::vec4 shirtCol = glm::vec4(shirtTint, 1.f) * hurtMul;
    const uint64_t baseKey = (2ull << 56) | (static_cast<uint64_t>(rp.id) << 8);
    const float swing = seatedInBoat ? 0.f : (std::sin(rp.walkPhase) * 0.55f * blendAmplitude(baseKey, rp.walkPhase));
    const float leftLegAngle = seatedInBoat ? 1.35f : swing;
    const float rightLegAngle = seatedInBoat ? 1.35f : -swing;

    emitPart(baseKey + 0, plBody, root * glm::translate(glm::mat4(1.f), {0.f, -0.68f, 0.f}), light, shirtCol);
    const glm::mat4 headM = root * glm::translate(glm::mat4(1.f), {0.f, -1.36f, 0.f}) *
                            glm::rotate(glm::mat4(1.f), rp.pitch, glm::vec3{1.f, 0.f, 0.f});
    emitPart(baseKey + 1, plHead, headM, light, hurtMul);
    emitPart(baseKey + 2, plLeg,
             root * glm::translate(glm::mat4(1.f), {-0.12f, -0.68f, 0.f}) *
                 glm::rotate(glm::mat4(1.f), leftLegAngle, glm::vec3{1.f, 0.f, 0.f}),
             light, hurtMul);
    emitPart(baseKey + 3, plLeg,
             root * glm::translate(glm::mat4(1.f), {0.12f, -0.68f, 0.f}) *
                 glm::rotate(glm::mat4(1.f), rightLegAngle, glm::vec3{1.f, 0.f, 0.f}),
             light, hurtMul);
    emitPart(baseKey + 4, plArm,
             root * glm::translate(glm::mat4(1.f), {-0.34f, -1.32f, 0.f}) *
                 glm::rotate(glm::mat4(1.f), -swing, glm::vec3{1.f, 0.f, 0.f}),
             light, shirtCol);
    emitPart(baseKey + 5, plArm,
             root * glm::translate(glm::mat4(1.f), {0.34f, -1.32f, 0.f}) *
                 glm::rotate(glm::mat4(1.f), swing, glm::vec3{1.f, 0.f, 0.f}),
             light, shirtCol);
    if (plRestPose)
      instancesOut.push_back(EntityInstance{plRestPose, root});
  }

  // --- 3D Dropped Items (tag = 3) ---
  for (const auto &d : drops) {
    if (d.stack.empty())
      continue;
    const float bob = std::sin(clock * 3.f + static_cast<float>(d.id) * 1.7f) * 0.06f;
    const float spin = clock * 1.6f + static_cast<float>(d.id);
    const glm::mat4 model = glm::translate(glm::mat4(1.f), d.pos + glm::vec3{0.f, -0.1f + bob, 0.f}) *
                            glm::rotate(glm::mat4(1.f), spin, glm::vec3{0.f, 1.f, 0.f});
    const glm::vec4 light = entityVoxelLight(world, d.pos);
    const uint64_t key = (3ull << 56) | static_cast<uint64_t>(d.id);
    emitPart(key, dropMeshFor(d.stack.id), model, light, {1.f, 1.f, 1.f, 1.f});
  }

  // --- Boats (tag = 4) ---
  for (const auto &b : boats) {
    const float waveBob = std::sin(clock * 2.2f + static_cast<float>(b.id) * 1.3f) * 0.025f;
    const glm::mat4 root = glm::translate(glm::mat4(1.f), b.pos + glm::vec3{0.f, waveBob, 0.f}) *
                           glm::rotate(glm::mat4(1.f), b.yaw, glm::vec3{0.f, 1.f, 0.f});
    const glm::vec4 light = entityVoxelLight(world, b.pos - glm::vec3{0.f, 0.4f, 0.f});
    const glm::vec4 tint = b.hurtTimer > 0.f ? glm::vec4{1.6f, 0.55f, 0.55f, 1.f} : glm::vec4{1.f};
    const uint64_t baseKey = (4ull << 56) | (static_cast<uint64_t>(b.id) << 8);

    emitPart(baseKey + 0, boatHull, root, light, tint);
    // Animated left & right oars sweeping forward/back and settling smoothly when parked.
    const float oarAmp = blendAmplitude(baseKey, b.paddlePhase);
    const float sweep = std::sin(b.paddlePhase) * 0.55f * oarAmp;
    const float dip = 0.28f + std::cos(b.paddlePhase) * 0.16f * oarAmp;
    const glm::mat4 rightOar = root * glm::translate(glm::mat4(1.f), {0.64f, -0.44f, 0.08f}) *
                               glm::rotate(glm::mat4(1.f), sweep, glm::vec3{0.f, 1.f, 0.f}) *
                               glm::rotate(glm::mat4(1.f), dip, glm::vec3{0.f, 0.f, 1.f});
    const glm::mat4 leftOar = root * glm::translate(glm::mat4(1.f), {-0.64f, -0.44f, 0.08f}) *
                              glm::rotate(glm::mat4(1.f), glm::pi<float>() - sweep, glm::vec3{0.f, 1.f, 0.f}) *
                              glm::rotate(glm::mat4(1.f), dip, glm::vec3{0.f, 0.f, 1.f});
    emitPart(baseKey + 1, boatOar, rightOar, light, tint);
    emitPart(baseKey + 2, boatOar, leftOar, light, tint);
    if (boatRestPose)
      instancesOut.push_back(EntityInstance{boatRestPose, root});
  }

  previousTransforms = std::move(nextHistory);
  animBlends = std::move(nextBlends);
}

} // namespace lve
