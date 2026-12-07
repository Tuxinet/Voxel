#include "entity_renderer.hpp"

#include "game/item_types.hpp"
#include "game/villager_look.hpp"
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
  v.setNormalUvBlock(normal, uv, static_cast<uint32_t>(material));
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

// Pogo-Dogo linear colours.
constexpr glm::vec3 DOG_FUR{0.52f, 0.30f, 0.10f};
constexpr glm::vec3 DOG_LIGHT{0.86f, 0.78f, 0.62f};
constexpr glm::vec3 DOG_DARK{0.16f, 0.08f, 0.03f};
constexpr glm::vec3 DOG_NOSE{0.02f, 0.015f, 0.015f};
constexpr glm::vec3 DOG_TONGUE{0.85f, 0.22f, 0.28f};
constexpr glm::vec3 COLLAR{0.06f, 0.20f, 0.70f};
constexpr glm::vec3 POGO_RED{0.70f, 0.04f, 0.03f};
constexpr glm::vec3 RUBBER{0.03f, 0.03f, 0.035f};

// Pogo-Dogo model (feet = the stick's tip at the origin, -Y up, facing +z). The dog stands on the
// foot pegs behind the stick, front paws on the handlebar.
constexpr float POGO_SPRING_TOP = -0.36f; // spring from the rubber foot (-0.06) up to here
constexpr float POGO_TRAVEL = 0.18f;      // how far the stick's upper part sinks at full squash
constexpr glm::vec3 DOG_NECK{0.f, -1.0f, -0.15f};
constexpr glm::vec3 DOG_TAIL{0.f, -0.58f, -0.31f};
constexpr glm::vec3 DOG_EAR_L{-0.13f, -0.24f, -0.02f}; // in head space
constexpr glm::vec3 DOG_EAR_R{0.13f, -0.24f, -0.02f};

// Pogo-Dogo boxes go through this: the ray-traced copies are inset (shrunk on every side) so
// shadow rays leaving the raster surface don't hit the dog's own coplanar RT faces (acne streaks).
float pogoInset = 0.f;
void pogoBox(std::vector<ChunkVertex> &v, glm::vec3 lo, glm::vec3 hi, glm::vec3 tint) {
  const glm::vec3 in = glm::min(glm::vec3(pogoInset), (hi - lo) * 0.25f);
  appendBox(v, lo + in, hi - in, tint);
}

void pogoFootBoxes(std::vector<ChunkVertex> &v) {
  pogoBox(v, {-0.045f, -0.07f, -0.045f}, {0.045f, 0.f, 0.045f}, RUBBER);
  pogoBox(v, {-0.025f, -0.12f, -0.025f}, {0.025f, -0.06f, 0.025f}, CHROME);
}
void pogoSpringBoxes(std::vector<ChunkVertex> &v) {
  // Coils: alternating wide chrome rings and the thin rod inside.
  pogoBox(v, {-0.02f, POGO_SPRING_TOP + 0.004f, -0.02f}, {0.02f, -0.065f, 0.02f}, WORK_GREY);
  for (int i = 0; i < 5; i++) {
    const float y0 = -0.06f - (i + 0.25f) * 0.06f;
    pogoBox(v, {-0.055f, y0 - 0.025f, -0.055f}, {0.055f, y0, 0.055f}, CHROME);
  }
}
void pogoUpperBoxes(std::vector<ChunkVertex> &v) {
  pogoBox(v, {-0.05f, -1.015f, -0.05f}, {0.05f, POGO_SPRING_TOP, 0.05f}, POGO_RED);        // tube
  pogoBox(v, {-0.055f, -0.48f, -0.055f}, {0.055f, POGO_SPRING_TOP - 0.006f, 0.055f}, WORK_GREY); // collar
  pogoBox(v, {-0.22f, -0.43f, -0.035f}, {0.22f, -0.39f, 0.035f}, WORK_GREY);              // peg bar
  pogoBox(v, {-0.23f, -0.445f, -0.07f}, {-0.09f, -0.425f, 0.05f}, RUBBER);                // peg pads
  pogoBox(v, {0.09f, -0.445f, -0.07f}, {0.23f, -0.425f, 0.05f}, RUBBER);
  pogoBox(v, {-0.24f, -1.04f, -0.025f}, {0.24f, -1.0f, 0.025f}, CHROME);                  // handlebar
  pogoBox(v, {-0.27f, -1.05f, -0.035f}, {-0.16f, -0.99f, 0.035f}, RUBBER);                // grips
  pogoBox(v, {0.16f, -1.05f, -0.035f}, {0.27f, -0.99f, 0.035f}, RUBBER);
}
void dogBodyBoxes(std::vector<ChunkVertex> &v) {
  pogoBox(v, {-0.14f, -1.0f, -0.32f}, {0.14f, -0.5f, -0.08f}, DOG_FUR);         // torso, sitting up
  pogoBox(v, {-0.09f, -0.92f, -0.09f}, {0.09f, -0.6f, -0.065f}, DOG_LIGHT);     // chest
  pogoBox(v, {-0.145f, -1.02f, -0.29f}, {0.145f, -0.96f, -0.06f}, COLLAR);      // collar
  pogoBox(v, {-0.025f, -0.985f, -0.065f}, {0.025f, -0.945f, -0.045f}, HIVIS_YELLOW); // tag
  for (const float x : {-0.12f, 0.12f}) {
    const float s = x < 0.f ? -1.f : 1.f;
    pogoBox(v, {x - 0.06f, -0.66f, -0.30f}, {x + 0.06f, -0.48f, -0.10f}, DOG_FUR);   // thigh
    pogoBox(v, {x - 0.045f, -0.52f, -0.16f}, {x + 0.045f, -0.458f, -0.04f}, DOG_FUR); // hock
    pogoBox(v, {x - 0.052f, -0.478f, -0.085f}, {x + 0.052f, -0.449f, 0.04f}, DOG_LIGHT); // paw on the peg
    // Front leg from the shoulder to the grip.
    pogoBox(v, {x - 0.045f, -0.955f, -0.14f}, {x + 0.045f, -0.88f, -0.03f}, DOG_FUR);
    pogoBox(v, {s * 0.13f - 0.042f, -1.06f, -0.06f}, {s * 0.13f + 0.042f, -0.935f, 0.025f}, DOG_FUR);
    pogoBox(v, {s * 0.21f - 0.053f, -1.083f, -0.048f}, {s * 0.21f + 0.053f, -1.028f, 0.052f}, DOG_LIGHT);
  }
}
void dogHeadBoxes(std::vector<ChunkVertex> &v) {
  pogoBox(v, {-0.13f, -0.28f, -0.12f}, {0.13f, 0.f, 0.14f}, DOG_FUR);
  pogoBox(v, {-0.075f, -0.13f, 0.13f}, {0.075f, -0.01f, 0.30f}, DOG_LIGHT);  // muzzle
  pogoBox(v, {-0.035f, -0.14f, 0.29f}, {0.035f, -0.08f, 0.32f}, DOG_NOSE);   // nose
  pogoBox(v, {-0.035f, -0.02f, 0.2f}, {0.035f, 0.07f, 0.26f}, DOG_TONGUE);   // tongue out
  pogoBox(v, {-0.10f, -0.2f, 0.13f}, {-0.045f, -0.145f, 0.15f}, EYES);
  pogoBox(v, {0.045f, -0.2f, 0.13f}, {0.10f, -0.145f, 0.15f}, EYES);
  pogoBox(v, {-0.06f, -0.29f, -0.02f}, {0.06f, -0.27f, 0.1f}, DOG_LIGHT);    // blaze on the forehead
}
void dogEarBoxes(std::vector<ChunkVertex> &v) {
  // Floppy ear hanging from its pivot (top of the head side).
  pogoBox(v, {-0.03f, -0.03f, -0.07f}, {0.03f, 0.2f, 0.07f}, DOG_DARK);
}
void dogTailBoxes(std::vector<ChunkVertex> &v) {
  pogoBox(v, {-0.035f, -0.03f, -0.16f}, {0.035f, 0.03f, 0.f}, DOG_FUR);
  pogoBox(v, {-0.03f, -0.2f, -0.2f}, {0.03f, -0.02f, -0.12f}, DOG_FUR);
  pogoBox(v, {-0.032f, -0.26f, -0.205f}, {0.032f, -0.19f, -0.135f}, DOG_LIGHT);
}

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

// Trollgeir: modelled 9 blocks tall (TROLL_MODEL_HEIGHT), scaled to each troll's height.
constexpr float TROLL_MODEL_HEIGHT = 9.f;
constexpr glm::vec3 TROLL_SKIN{0.16f, 0.19f, 0.10f};
constexpr glm::vec3 TROLL_SKIN_DARK{0.10f, 0.12f, 0.06f};
constexpr glm::vec3 TROLL_NOSE{0.22f, 0.20f, 0.10f};
constexpr glm::vec3 TROLL_HAIR{0.07f, 0.05f, 0.03f};
constexpr glm::vec3 TROLL_EYE{0.70f, 0.52f, 0.05f};
constexpr glm::vec3 TROLL_TUSK{0.80f, 0.74f, 0.58f};
constexpr glm::vec3 TROLL_FUR{0.26f, 0.15f, 0.07f};
constexpr glm::vec3 TROLL_BELT{0.08f, 0.05f, 0.025f};
constexpr glm::vec3 GREIN_WOOD{0.19f, 0.11f, 0.05f};
constexpr glm::vec3 GREIN_BARK{0.10f, 0.065f, 0.035f};
constexpr glm::vec3 GREIN_LEAVES{0.07f, 0.20f, 0.04f};
constexpr glm::vec3 TROLL_LEG_PIVOT{0.62f, -3.0f, 0.f};   // x mirrored for the left leg
constexpr glm::vec3 TROLL_ARM_PIVOT{1.75f, -6.1f, 0.1f};  // x mirrored for the left arm
constexpr glm::vec3 TROLL_HEAD_PIVOT{0.f, -6.45f, 0.45f};
constexpr glm::vec3 TROLL_HAND{0.f, 3.85f, 0.05f};        // in the arm's frame
constexpr float TROLL_GRILL_DISTANCE = TrollCave::FIRE_U - TrollCave::GRILL_U; // fire, in front of him

void trollBodyBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-1.25f, -3.6f, -0.75f}, o + glm::vec3{1.25f, -2.75f, 0.75f}, TROLL_FUR); // loin pelt
  appendBox(v, o + glm::vec3{-0.6f, -2.8f, 0.5f}, o + glm::vec3{0.6f, -2.2f, 0.78f}, TROLL_FUR);      // front flap
  appendBox(v, o + glm::vec3{-1.3f, -6.5f, -0.75f}, o + glm::vec3{1.3f, -3.5f, 0.8f}, TROLL_SKIN);    // torso
  appendBox(v, o + glm::vec3{-1.0f, -4.9f, 0.8f}, o + glm::vec3{1.0f, -3.6f, 1.15f}, TROLL_SKIN);     // belly
  appendBox(v, o + glm::vec3{-1.32f, -3.78f, -0.8f}, o + glm::vec3{1.32f, -3.5f, 0.85f}, TROLL_BELT); // belt
  appendBox(v, o + glm::vec3{-1.55f, -6.7f, -0.8f}, o + glm::vec3{1.55f, -5.8f, 0.6f}, TROLL_SKIN);   // shoulders
  appendBox(v, o + glm::vec3{-0.9f, -6.95f, -1.05f}, o + glm::vec3{0.9f, -6.0f, -0.3f}, TROLL_SKIN_DARK); // hunch
  appendBox(v, o + glm::vec3{-0.5f, -7.05f, -1.0f}, o + glm::vec3{0.5f, -6.8f, -0.5f}, TROLL_HAIR);
  appendBox(v, o + glm::vec3{-0.35f, -5.6f, 0.78f}, o + glm::vec3{0.35f, -5.0f, 0.86f}, TROLL_HAIR);  // chest hair
}
void trollHeadBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.85f, -2.3f, -0.7f}, o + glm::vec3{0.85f, 0.f, 0.9f}, TROLL_SKIN);
  appendBox(v, o + glm::vec3{-0.28f, -1.35f, 0.9f}, o + glm::vec3{0.28f, -0.65f, 1.7f}, TROLL_NOSE);  // the nose
  appendBox(v, o + glm::vec3{-0.36f, -0.95f, 1.3f}, o + glm::vec3{0.36f, -0.5f, 1.8f}, TROLL_NOSE);
  appendBox(v, o + glm::vec3{-0.82f, -1.8f, 0.85f}, o + glm::vec3{0.82f, -1.62f, 1.02f}, TROLL_SKIN_DARK); // brow
  for (const float s : {-1.f, 1.f}) {
    appendBox(v, o + glm::vec3{s > 0 ? 0.24f : -0.56f, -1.6f, 0.9f}, o + glm::vec3{s > 0 ? 0.56f : -0.24f, -1.32f, 0.95f},
              TROLL_EYE);
    appendBox(v, o + glm::vec3{s > 0 ? 0.34f : -0.46f, -1.55f, 0.95f}, o + glm::vec3{s > 0 ? 0.46f : -0.34f, -1.37f, 0.97f},
              EYES);
    appendBox(v, o + glm::vec3{s > 0 ? 0.85f : -1.18f, -1.65f, -0.1f}, o + glm::vec3{s > 0 ? 1.18f : -0.85f, -0.85f, 0.28f},
              TROLL_SKIN_DARK); // ears
    appendBox(v, o + glm::vec3{s > 0 ? 0.32f : -0.5f, -0.62f, 0.86f}, o + glm::vec3{s > 0 ? 0.5f : -0.32f, -0.25f, 1.02f},
              TROLL_TUSK); // tusks over the lip
  }
  appendBox(v, o + glm::vec3{-0.78f, -0.38f, 0.35f}, o + glm::vec3{0.78f, 0.12f, 1.0f}, TROLL_SKIN_DARK); // underbite jaw
  appendBox(v, o + glm::vec3{-0.55f, -2.65f, -0.55f}, o + glm::vec3{0.55f, -2.25f, 0.35f}, TROLL_HAIR);   // tuft
  appendBox(v, o + glm::vec3{-0.12f, -2.95f, -0.2f}, o + glm::vec3{0.12f, -2.6f, 0.05f}, TROLL_HAIR);
}
void trollLegBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.5f, 0.f, -0.5f}, o + glm::vec3{0.5f, 2.7f, 0.55f}, TROLL_SKIN);
  appendBox(v, o + glm::vec3{-0.55f, 2.7f, -0.55f}, o + glm::vec3{0.55f, 3.0f, 0.95f}, TROLL_SKIN_DARK); // big feet
  appendBox(v, o + glm::vec3{-0.5f, 0.f, -0.52f}, o + glm::vec3{0.5f, 0.55f, 0.57f}, TROLL_FUR);        // pelt edge
}
void trollArmBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.42f, -0.3f, -0.42f}, o + glm::vec3{0.42f, 2.6f, 0.42f}, TROLL_SKIN);
  appendBox(v, o + glm::vec3{-0.48f, 2.6f, -0.48f}, o + glm::vec3{0.48f, 3.6f, 0.48f}, TROLL_SKIN);
  appendBox(v, o + glm::vec3{-0.5f, 3.6f, -0.42f}, o + glm::vec3{0.5f, 4.1f, 0.55f}, TROLL_SKIN_DARK); // fist
}
// Geirs grein: a gnarly branch, thicker towards the far end, with a couple of leafy twigs. In the
// hand's frame, pointing forward (+Z).
void greinBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.2f, -0.2f, -1.2f}, o + glm::vec3{0.2f, 0.2f, 3.4f}, GREIN_WOOD);
  appendBox(v, o + glm::vec3{-0.33f, -0.33f, 3.3f}, o + glm::vec3{0.33f, 0.33f, 5.3f}, GREIN_WOOD);
  appendBox(v, o + glm::vec3{-0.26f, -0.3f, 1.4f}, o + glm::vec3{0.24f, 0.26f, 1.75f}, GREIN_BARK); // knots
  appendBox(v, o + glm::vec3{-0.38f, -0.36f, 4.4f}, o + glm::vec3{0.36f, 0.4f, 4.8f}, GREIN_BARK);
  appendBox(v, o + glm::vec3{-0.12f, 0.2f, -1.25f}, o + glm::vec3{0.14f, 0.28f, -0.6f}, GREIN_BARK);
  appendBox(v, o + glm::vec3{0.12f, -1.05f, 2.2f}, o + glm::vec3{0.27f, -0.18f, 2.36f}, GREIN_WOOD); // twig up
  appendBox(v, o + glm::vec3{-0.05f, -1.45f, 1.95f}, o + glm::vec3{0.5f, -0.95f, 2.6f}, GREIN_LEAVES);
  appendBox(v, o + glm::vec3{-1.0f, -0.08f, 3.9f}, o + glm::vec3{-0.3f, 0.06f, 4.05f}, GREIN_WOOD); // twig out
  appendBox(v, o + glm::vec3{-1.4f, -0.3f, 3.7f}, o + glm::vec3{-0.9f, 0.15f, 4.3f}, GREIN_LEAVES);
}
// Rotation taking +Z to `d` (unit).
glm::mat4 alignZ(glm::vec3 d) {
  const glm::vec3 from{0.f, 0.f, 1.f};
  const float c = glm::dot(from, d);
  if (c < -0.9999f)
    return glm::rotate(glm::mat4(1.f), glm::pi<float>(), glm::vec3{0.f, 1.f, 0.f});
  const glm::vec3 axis = glm::cross(from, d);
  return glm::mat4_cast(glm::normalize(glm::quat(1.f + c, axis.x, axis.y, axis.z)));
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

  // --- Trollgeir + his grill ---
  {
    std::vector<ChunkVertex> v;
    trollBodyBoxes(v, {0.f, 0.f, 0.f});
    trollBody = uploadPart(v);
    v.clear();
    trollHeadBoxes(v, {0.f, 0.f, 0.f});
    trollHead = uploadPart(v);
    v.clear();
    trollLegBoxes(v, {0.f, 0.f, 0.f});
    trollLeg = uploadPart(v);
    v.clear();
    trollArmBoxes(v, {0.f, 0.f, 0.f});
    trollArm = uploadPart(v);
    v.clear();
    greinBoxes(v, {0.f, 0.f, 0.f});
    trollGrein = uploadPart(v);
    v.clear();
    trollBodyBoxes(v, {0.f, 0.f, 0.f});
    trollHeadBoxes(v, TROLL_HEAD_PIVOT);
    for (const float s : {-1.f, 1.f}) {
      trollLegBoxes(v, TROLL_LEG_PIVOT * glm::vec3{s, 1.f, 1.f});
      trollArmBoxes(v, TROLL_ARM_PIVOT * glm::vec3{s, 1.f, 1.f});
    }
    trollRestPose = uploadPart(v);

    v.clear(); // a roast leg on the bone (in the hand's frame)
    appendBox(v, {-0.09f, -0.09f, -0.3f}, {0.09f, 0.09f, 0.9f}, TROLL_TUSK);
    appendBox(v, {-0.3f, -0.3f, 0.45f}, {0.3f, 0.3f, 1.25f}, {0.30f, 0.12f, 0.04f});
    trollDrumstick = uploadPart(v);

    v.clear(); // the spit across the fire (along x), with a crank at +x
    appendBox(v, {-2.6f, -0.06f, -0.06f}, {2.6f, 0.06f, 0.06f}, {0.42f, 0.42f, 0.44f}, BlockState::STEEL, tex::STEEL);
    appendBox(v, {2.5f, -0.06f, -0.06f}, {2.6f, 0.45f, 0.06f}, {0.42f, 0.42f, 0.44f}, BlockState::STEEL, tex::STEEL);
    appendBox(v, {2.5f, 0.4f, -0.06f}, {2.95f, 0.5f, 0.06f}, GREIN_WOOD);
    spitBar = uploadPart(v);

    v.clear(); // flames on top of the campfire (emissive, like the lighter's)
    appendBox(v, {-0.42f, -0.55f, -0.3f}, {0.38f, 0.f, 0.32f}, {1.f, 0.42f, 0.08f}, BlockState::TORCH, tex::LAVA);
    appendBox(v, {-0.25f, -0.95f, -0.18f}, {0.22f, -0.4f, 0.2f}, {1.f, 0.62f, 0.15f}, BlockState::TORCH, tex::LAVA);
    appendBox(v, {-0.12f, -1.25f, -0.1f}, {0.1f, -0.85f, 0.1f}, {1.f, 0.88f, 0.45f}, BlockState::TORCH, tex::LAVA);
    grillFlame = uploadPart(v);

    v.clear();
    appendBox(v, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, {1.f, 1.f, 1.f});
    smokePuff = uploadPart(v);

    v.clear(); // a twisted rope along +z, unit length
    appendBox(v, {-0.05f, -0.05f, 0.f}, {0.05f, 0.05f, 1.f}, {0.30f, 0.24f, 0.12f});
    dragRope = uploadPart(v);
  }

  // --- Pogo-Dogo ---
  {
    std::vector<ChunkVertex> v;
    pogoFootBoxes(v);
    pogoFoot = uploadPart(v);
    v.clear();
    pogoSpringBoxes(v);
    pogoSpring = uploadPart(v);
    v.clear();
    pogoUpperBoxes(v);
    pogoUpper = uploadPart(v);
    v.clear();
    dogBodyBoxes(v);
    dogBody = uploadPart(v);
    v.clear();
    dogHeadBoxes(v);
    dogHead = uploadPart(v);
    v.clear();
    dogEarBoxes(v);
    dogEar = uploadPart(v);
    v.clear();
    dogTailBoxes(v);
    dogTail = uploadPart(v);

    pogoInset = 0.012f;
    v.clear();
    pogoUpperBoxes(v);
    pogoUpperRt = uploadPart(v);
    v.clear();
    dogBodyBoxes(v);
    dogBodyRt = uploadPart(v);
    v.clear();
    dogHeadBoxes(v);
    dogHeadRt = uploadPart(v);
    pogoInset = 0.f;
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

  // --- Villager (white parts tinted per resident with villagerColours(variant)) ---
  {
    constexpr glm::vec3 WHITE{1.f, 1.f, 1.f};
    std::vector<ChunkVertex> v;
    appendBox(v, {-0.24f, -0.68f, -0.12f}, {0.24f, 0.f, 0.12f}, WHITE);
    vilBody = uploadPart(v);

    v.clear();
    appendBox(v, {-0.22f, -0.44f, -0.22f}, {0.22f, 0.f, 0.22f}, WHITE);
    appendBox(v, {-0.04f, -0.22f, 0.22f}, {0.04f, -0.12f, 0.26f}, {0.92f, 0.92f, 0.92f}); // nose
    appendBox(v, {-0.14f, -0.28f, 0.22f}, {-0.06f, -0.22f, 0.23f}, EYES);                 // dark eyes survive tint
    appendBox(v, {0.06f, -0.28f, 0.22f}, {0.14f, -0.22f, 0.23f}, EYES);
    vilHead = uploadPart(v);

    v.clear();
    appendBox(v, {-0.232f, -0.465f, -0.232f}, {0.232f, -0.34f, 0.232f}, WHITE);
    appendBox(v, {-0.232f, -0.34f, -0.232f}, {0.232f, -0.16f, -0.14f}, WHITE);
    vilHair = uploadPart(v);

    v.clear();
    appendBox(v, {-0.25f, -0.54f, -0.25f}, {0.25f, -0.42f, 0.25f}, WHITE);
    appendBox(v, {-0.30f, -0.43f, -0.30f}, {0.30f, -0.39f, 0.30f}, WHITE);
    vilHat = uploadPart(v);

    v.clear();
    appendBox(v, {-0.11f, 0.f, -0.11f}, {0.11f, 0.56f, 0.11f}, WHITE);
    appendBox(v, {-0.115f, 0.56f, -0.115f}, {0.115f, 0.68f, 0.145f}, {0.18f, 0.15f, 0.12f}); // shoes
    vilLeg = uploadPart(v);

    v.clear();
    appendBox(v, {-0.095f, -0.04f, -0.095f}, {0.095f, 0.42f, 0.095f}, WHITE);
    vilArm = uploadPart(v);

    v.clear();
    appendBox(v, {-0.09f, 0.42f, -0.09f}, {0.09f, 0.62f, 0.09f}, WHITE);
    vilHand = uploadPart(v);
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

  // --- Transit Vehicles (origin = car floor front, -Y up, +Z forward, car spans z in [-carLength, 0]) ---
  {
    // 1. Subway Car (3 wide x 9 long x 3 tall, hollow interior with doors, windows & benches)
    std::vector<ChunkVertex> v;
    const glm::vec3 silver{0.68f, 0.71f, 0.75f};
    const glm::vec3 metroBlue{0.06f, 0.24f, 0.58f};
    const glm::vec3 darkSteel{0.14f, 0.15f, 0.18f};
    const glm::vec3 seatBlue{0.08f, 0.28f, 0.62f};
    const glm::vec3 floorGrey{0.22f, 0.23f, 0.26f};
    const glm::vec3 warmLight{1.0f, 0.92f, 0.75f};
    const glm::vec3 redLight{0.95f, 0.10f, 0.08f};

    appendBox(v, {-1.46f, -0.14f, -8.96f}, {1.46f, 0.0f, -0.04f}, floorGrey);          // floor
    appendBox(v, {-1.48f, -2.98f, -8.98f}, {1.48f, -2.84f, -0.02f}, silver);           // roof
    appendBox(v, {-0.85f, -3.10f, -6.2f}, {0.85f, -2.98f, -2.8f}, darkSteel);          // HVAC box
    appendBox(v, {-0.20f, -2.84f, -7.8f}, {0.20f, -2.76f, -1.2f}, warmLight, BlockState::LAMP_GLOW, tex::SNOW);

    // Side walls (doorways open at z in [-3.0,-1.7] and [-7.3,-6.0])
    for (float sx : {-1.f, 1.f}) {
      const float x0 = sx < 0.f ? -1.50f : 1.36f;
      const float x1 = sx < 0.f ? -1.36f : 1.50f;
      // Upper header above windows & doors
      appendBox(v, {x0, -2.84f, -8.96f}, {x1, -2.30f, -0.04f}, silver);
      // Lower body panels between doors
      for (auto [z0, z1] : {std::pair{-8.96f, -7.30f}, {-6.00f, -3.00f}, {-1.70f, -0.04f}}) {
        appendBox(v, {x0, -0.92f, z0}, {x1, -0.14f, z1}, silver);
        appendBox(v, {x0, -1.14f, z0}, {x1, -0.92f, z1}, metroBlue); // accent stripe
      }
      // Window pillars
      for (float zp : {-8.96f, -7.55f, -6.00f, -4.65f, -3.25f, -1.70f, -0.29f})
        appendBox(v, {x0, -2.30f, zp}, {x1, -1.14f, zp + 0.25f}, silver);
      // Interior longitudinal bench between doors
      const float bx0 = sx < 0.f ? -1.34f : 0.86f;
      const float bx1 = sx < 0.f ? -0.86f : 1.34f;
      appendBox(v, {bx0, -0.52f, -5.85f}, {bx1, -0.14f, -3.15f}, seatBlue);
    }
    // Front & rear bulkheads with cab windshields
    for (float z0 : {-0.18f, -9.00f}) {
      const float z1 = z0 + 0.18f;
      appendBox(v, {-1.50f, -1.15f, z0}, {1.50f, -0.06f, z1}, darkSteel);
      appendBox(v, {-1.50f, -2.84f, z0}, {1.50f, -2.30f, z1}, metroBlue);
      appendBox(v, {-1.50f, -2.30f, z0}, {-1.12f, -1.15f, z1}, silver);
      appendBox(v, {1.12f, -2.30f, z0}, {1.50f, -1.15f, z1}, silver);
    }
    // Headlights (front) & taillights (rear)
    appendBox(v, {-1.25f, -0.82f, -0.02f}, {-0.88f, -0.58f, 0.05f}, warmLight, BlockState::LAMP_GLOW, tex::SNOW);
    appendBox(v, {0.88f, -0.82f, -0.02f}, {1.25f, -0.58f, 0.05f}, warmLight, BlockState::LAMP_GLOW, tex::SNOW);
    appendBox(v, {-1.25f, -0.82f, -9.05f}, {-0.88f, -0.60f, -8.98f}, redLight, BlockState::LAMP_GLOW, tex::SNOW);
    appendBox(v, {0.88f, -0.82f, -9.05f}, {1.25f, -0.60f, -8.98f}, redLight, BlockState::LAMP_GLOW, tex::SNOW);
    subwayCar = uploadPart(v);

    // 2. Intercity Express Train (3 wide x 12 long x 3.4 tall; lead car + passenger coach)
    auto buildTrainCar = [&](bool isLead) {
      std::vector<ChunkVertex> tv;
      const glm::vec3 bodyWhite{0.86f, 0.87f, 0.89f};
      const glm::vec3 expressRed{0.68f, 0.06f, 0.07f};
      const glm::vec3 seatBurgundy{0.42f, 0.08f, 0.12f};

      appendBox(tv, {-1.46f, -0.18f, -11.95f}, {1.46f, 0.0f, -0.05f}, floorGrey); // floor
      appendBox(tv, {-1.48f, -3.40f, -11.98f}, {1.48f, -3.22f, -0.02f}, bodyWhite);
      appendBox(tv, {-0.22f, -3.22f, -10.8f}, {0.22f, -3.14f, -1.2f}, warmLight, BlockState::LAMP_GLOW, tex::SNOW);

      for (float sx : {-1.f, 1.f}) {
        const float x0 = sx < 0.f ? -1.50f : 1.36f;
        const float x1 = sx < 0.f ? -1.36f : 1.50f;
        appendBox(tv, {x0, -3.22f, -11.96f}, {x1, -2.55f, -0.04f}, bodyWhite);
        // Side lower body (door openings at [-1.7,-0.5] and [-11.5,-10.3])
        for (auto [z0, z1] : {std::pair{-11.96f, -11.50f}, {-10.30f, -1.70f}, {-0.50f, -0.04f}}) {
          appendBox(tv, {x0, -0.96f, z0}, {x1, -0.18f, z1}, bodyWhite);
          appendBox(tv, {x0, -1.22f, z0}, {x1, -0.96f, z1}, expressRed);
        }
        // Window pillars
        for (float zp : {-11.96f, -10.30f, -8.30f, -6.15f, -4.00f, -1.95f, -0.29f})
          appendBox(tv, {x0, -2.55f, zp}, {x1, -1.22f, zp + 0.25f}, bodyWhite);
        // Interior transverse seats (leaving central aisle)
        const float bx0 = sx < 0.f ? -1.34f : 0.62f;
        const float bx1 = sx < 0.f ? -0.62f : 1.34f;
        for (float sz = -9.6f; sz <= -2.4f; sz += 2.2f) {
          appendBox(tv, {bx0, -0.58f, sz - 0.35f}, {bx1, -0.18f, sz + 0.35f}, seatBurgundy);
          appendBox(tv, {bx0, -1.18f, sz - 0.35f}, {bx1, -0.58f, sz - 0.18f}, seatBurgundy);
        }
      }
      // Rear bulkhead
      appendBox(tv, {-1.50f, -1.22f, -12.00f}, {1.50f, -0.06f, -11.82f}, darkSteel);
      appendBox(tv, {-1.50f, -3.22f, -12.00f}, {1.50f, -2.55f, -11.82f}, expressRed);
      appendBox(tv, {-1.50f, -2.55f, -12.00f}, {-0.65f, -1.22f, -11.82f}, bodyWhite);
      appendBox(tv, {0.65f, -2.55f, -12.00f}, {1.50f, -1.22f, -11.82f}, bodyWhite);
      // Front end
      if (isLead) {
        appendBox(tv, {-1.48f, -1.32f, -0.18f}, {1.48f, -0.08f, 0.85f}, bodyWhite);
        appendBox(tv, {-1.49f, -1.10f, -0.02f}, {1.49f, -0.82f, 0.87f}, expressRed);
        appendBox(tv, {-1.30f, -1.05f, 0.85f}, {1.30f, -0.16f, 1.45f}, bodyWhite); // nose tip
        appendBox(tv, {-1.48f, -3.22f, -0.18f}, {1.48f, -2.62f, 0.30f}, bodyWhite);
        appendBox(tv, {-1.48f, -2.62f, -0.18f}, {-1.16f, -1.32f, 0.24f}, darkSteel);
        appendBox(tv, {1.16f, -2.62f, -0.18f}, {1.48f, -1.32f, 0.24f}, darkSteel);
        appendBox(tv, {-1.10f, -0.85f, 1.38f}, {-0.72f, -0.58f, 1.50f}, warmLight, BlockState::LAMP_GLOW, tex::SNOW);
        appendBox(tv, {0.72f, -0.85f, 1.38f}, {1.10f, -0.58f, 1.50f}, warmLight, BlockState::LAMP_GLOW, tex::SNOW);
      } else {
        appendBox(tv, {-1.50f, -1.22f, -0.18f}, {1.50f, -0.06f, 0.0f}, darkSteel);
        appendBox(tv, {-1.50f, -3.22f, -0.18f}, {1.50f, -2.55f, 0.0f}, expressRed);
        appendBox(tv, {-1.50f, -2.55f, -0.18f}, {-0.65f, -1.22f, 0.0f}, bodyWhite);
        appendBox(tv, {0.65f, -2.55f, -0.18f}, {1.50f, -1.22f, 0.0f}, bodyWhite);
      }
      return uploadPart(tv);
    };
    trainLead = buildTrainCar(true);
    trainCoach = buildTrainCar(false);

    // 3. Airliner (~22 long fuselage, 4 wide cabin with interior, swept wings, engines, tail fin)
    std::vector<ChunkVertex> pv;
    const glm::vec3 planeWhite{0.90f, 0.91f, 0.93f};
    const glm::vec3 airBlue{0.05f, 0.20f, 0.56f};
    const glm::vec3 wingGrey{0.64f, 0.67f, 0.72f};
    const glm::vec3 engineDark{0.18f, 0.20f, 0.24f};
    const glm::vec3 tyreBlack{0.06f, 0.06f, 0.07f};
    const glm::vec3 greenNav{0.10f, 0.90f, 0.20f};

    // Cabin floor & ceiling (z in [-20.5, -1.2])
    appendBox(pv, {-1.92f, -0.36f, -20.5f}, {1.92f, -0.18f, -1.2f}, floorGrey);
    appendBox(pv, {-1.86f, -3.60f, -20.5f}, {1.86f, -3.38f, -1.2f}, planeWhite);
    appendBox(pv, {-0.26f, -3.38f, -19.5f}, {0.26f, -3.30f, -2.2f}, warmLight, BlockState::LAMP_GLOW, tex::SNOW);

    // Cabin sidewalls with windows & boarding door (door open at left x=-2, z in [-3.4, -1.8])
    for (float sx : {-1.f, 1.f}) {
      const float x0 = sx < 0.f ? -2.00f : 1.84f;
      const float x1 = sx < 0.f ? -1.84f : 2.00f;
      appendBox(pv, {x0, -3.38f, -20.5f}, {x1, -2.42f, -1.2f}, planeWhite);
      if (sx < 0.f) {
        appendBox(pv, {x0, -1.42f, -20.5f}, {x1, -0.36f, -3.4f}, planeWhite);
        appendBox(pv, {x0, -1.56f, -20.5f}, {x1, -1.36f, -3.4f}, airBlue);
        appendBox(pv, {x0, -1.42f, -1.8f}, {x1, -0.36f, -1.2f}, planeWhite);
      } else {
        appendBox(pv, {x0, -1.42f, -20.5f}, {x1, -0.36f, -1.2f}, planeWhite);
        appendBox(pv, {x0, -1.56f, -20.5f}, {x1, -1.36f, -1.2f}, airBlue);
      }
      for (float zp = -20.5f; zp <= -1.4f; zp += 2.2f) {
        if (sx < 0.f && zp > -3.5f && zp < -1.7f)
          continue; // boarding doorway
        appendBox(pv, {x0, -2.42f, zp}, {x1, -1.42f, zp + 0.70f}, planeWhite);
      }
      // Passenger seat rows
      const float bx0 = sx < 0.f ? -1.80f : 0.72f;
      const float bx1 = sx < 0.f ? -0.72f : 1.80f;
      for (float sz = -19.0f; sz <= -4.4f; sz += 2.1f) {
        appendBox(pv, {bx0, -0.82f, sz - 0.38f}, {bx1, -0.36f, sz + 0.38f}, airBlue);
        appendBox(pv, {bx0, -1.48f, sz - 0.38f}, {bx1, -0.82f, sz - 0.20f}, airBlue);
      }
    }

    // Cockpit & tapered nose cone (z in [-1.2, +2.8])
    appendBox(pv, {-1.80f, -1.55f, -1.2f}, {1.80f, -0.22f, 0.8f}, planeWhite);
    appendBox(pv, {-1.35f, -1.40f, 0.8f}, {1.35f, -0.35f, 2.0f}, planeWhite);
    appendBox(pv, {-0.80f, -1.20f, 2.0f}, {0.80f, -0.50f, 2.8f}, airBlue);
    appendBox(pv, {-1.70f, -3.40f, -1.2f}, {1.70f, -2.62f, 0.4f}, planeWhite);
    appendBox(pv, {-1.70f, -2.62f, -1.2f}, {-1.30f, -1.55f, 0.2f}, planeWhite);
    appendBox(pv, {1.30f, -2.62f, -1.2f}, {1.70f, -1.55f, 0.2f}, planeWhite);
    appendBox(pv, {-0.14f, -2.62f, 0.1f}, {0.14f, -1.55f, 0.4f}, darkSteel); // windshield divider

    // Rear tail cone, vertical fin, and horizontal stabilizers
    appendBox(pv, {-1.55f, -3.20f, -22.2f}, {1.55f, -0.45f, -20.5f}, planeWhite);
    appendBox(pv, {-0.22f, -7.20f, -22.2f}, {0.22f, -3.15f, -18.2f}, airBlue);       // vertical stabilizer
    appendBox(pv, {-5.80f, -3.05f, -22.0f}, {5.80f, -2.75f, -19.6f}, wingGrey);      // horizontal tail

    // Swept main wings (3 stepped sections each side out to +-13.5)
    for (float sx : {-1.f, 1.f}) {
      auto wingSeg = [&](float r0, float r1, float z0, float z1) {
        const float x0 = sx > 0.f ? r0 : -r1;
        const float x1 = sx > 0.f ? r1 : -r0;
        appendBox(pv, {x0, -1.00f, z0}, {x1, -0.68f, z1}, wingGrey);
      };
      wingSeg(1.95f, 6.2f, -12.8f, -7.8f);
      wingSeg(6.2f, 10.2f, -13.8f, -9.6f);
      wingSeg(10.2f, 13.5f, -14.6f, -11.4f);
      // Wingtip nav light (port red, starboard green)
      const float wx0 = sx > 0.f ? 13.5f : -13.8f;
      const float wx1 = sx > 0.f ? 13.8f : -13.5f;
      appendBox(pv, {wx0, -1.05f, -14.2f}, {wx1, -0.68f, -13.5f}, sx > 0.f ? greenNav : redLight,
                BlockState::LAMP_GLOW, tex::SNOW);
      // Under-wing jet engine nacelle
      const float ex0 = sx > 0.f ? 4.4f : -6.0f;
      const float ex1 = sx > 0.f ? 6.0f : -4.4f;
      // (hangs from the wing, clear of the ground: wheels end at y = 0, +y is down)
      appendBox(pv, {ex0, -0.68f, -11.6f}, {ex1, -0.06f, -8.2f}, engineDark);
      appendBox(pv, {ex0 + 0.15f, -0.56f, -8.2f}, {ex1 - 0.15f, -0.16f, -7.95f}, silver);
    }
    // Landing gear wheels
    appendBox(pv, {-0.30f, -0.36f, -2.0f}, {0.30f, 0.0f, -1.2f}, tyreBlack);
    appendBox(pv, {-1.95f, -0.36f, -11.8f}, {-1.30f, 0.0f, -10.8f}, tyreBlack);
    appendBox(pv, {1.30f, -0.36f, -11.8f}, {1.95f, 0.0f, -10.8f}, tyreBlack);
    planeMesh = uploadPart(pv);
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
    float hw = MobSim::widthOf(m) * 0.55f;
    float height = MobSim::heightOf(m);
    if (m.kind == MobKind::Trollgeir && static_cast<TrollPose>(m.pose & 7) == TrollPose::Sleep) {
      hw = height * 0.5f; // lying on his bed
      height = 2.f;
    }
    if (m.kind == MobKind::Villager) {
      const auto pose = static_cast<VillagerPose>(m.pose);
      if (pose == VillagerPose::Sit)
        height = 1.3f;
      else if (pose == VillagerPose::Lie) {
        height = 1.1f;
        hw = 0.9f;
      }
    }
    const glm::vec3 lo{m.feet.x - hw, m.feet.y - height, m.feet.z - hw};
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
                           const std::vector<BoatSnapshot> &boats, TransitNetwork *transit, double transitTime,
                           glm::vec2 viewerXZ, std::vector<EntityDraw> &drawsOut,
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
    const glm::vec4 light =
        entityVoxelLight(world, m.feet - glm::vec3{0.f, std::min(MobSim::heightOf(m) * 0.5f, 2.f), 0.f});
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
    } else if (m.kind == MobKind::Villager) {
      const VillagerColours col = villagerColours(m.variant);
      const auto pose = static_cast<VillagerPose>(m.pose);
      glm::mat4 vRoot = root;
      float leftLegAngle = swing;
      float rightLegAngle = -swing;
      float armSwing = swing;
      if (pose == VillagerPose::Sit) {
        vRoot = glm::translate(glm::mat4(1.f), m.feet + glm::vec3{0.f, 0.13f, 0.f}) *
                glm::rotate(glm::mat4(1.f), m.yaw, glm::vec3{0.f, 1.f, 0.f});
        if (m.deathTimer >= 0.f) {
          const float fall = std::min(m.deathTimer / 0.45f, 1.f);
          vRoot = glm::rotate(vRoot, fall * glm::half_pi<float>(), glm::vec3{0.f, 0.f, 1.f});
        }
        leftLegAngle = rightLegAngle = 1.45f;
        armSwing = 0.f;
      } else if (pose == VillagerPose::Lie) {
        vRoot = glm::translate(glm::mat4(1.f), m.feet) *
                glm::rotate(glm::mat4(1.f), m.yaw, glm::vec3{0.f, 1.f, 0.f}) *
                glm::translate(glm::mat4(1.f), {0.f, -0.56f, 0.4f}) *
                glm::rotate(glm::mat4(1.f), glm::half_pi<float>(), glm::vec3{1.f, 0.f, 0.f});
        leftLegAngle = rightLegAngle = 0.f;
        armSwing = 0.f;
      }
      const glm::vec4 shirtTint = glm::vec4(col.shirt, 1.f) * tint;
      const glm::vec4 trouserTint = glm::vec4(col.trousers, 1.f) * tint;
      const glm::vec4 skinTint = glm::vec4(col.skin, 1.f) * tint;
      const glm::vec4 hairTint = glm::vec4(col.hair, 1.f) * tint;
      const float distSq = glm::dot(glm::vec2(m.feet.x, m.feet.z) - viewerXZ, glm::vec2(m.feet.x, m.feet.z) - viewerXZ);

      emitPart(baseKey + 0, vilBody, vRoot * glm::translate(glm::mat4(1.f), {0.f, -0.68f, 0.f}), light, shirtTint);
      const glm::mat4 headM = vRoot * glm::translate(glm::mat4(1.f), {0.f, -1.36f, 0.f}) *
                              glm::rotate(glm::mat4(1.f), m.headYaw, glm::vec3{0.f, 1.f, 0.f});
      emitPart(baseKey + 1, vilHead, headM, light, skinTint);
      if (distSq < 52.f * 52.f) {
        emitPart(baseKey + 2, vilHair, headM, light, hairTint);
        if (col.hat)
          emitPart(baseKey + 3, vilHat, headM, light, glm::vec4(col.hatColour, 1.f) * tint);
      }
      emitPart(baseKey + 4, vilLeg,
               vRoot * glm::translate(glm::mat4(1.f), {-0.12f, -0.68f, 0.f}) *
                   glm::rotate(glm::mat4(1.f), leftLegAngle, glm::vec3{1.f, 0.f, 0.f}),
               light, trouserTint);
      emitPart(baseKey + 5, vilLeg,
               vRoot * glm::translate(glm::mat4(1.f), {0.12f, -0.68f, 0.f}) *
                   glm::rotate(glm::mat4(1.f), rightLegAngle, glm::vec3{1.f, 0.f, 0.f}),
               light, trouserTint);
      if (distSq < 52.f * 52.f) {
        const glm::mat4 lArm = vRoot * glm::translate(glm::mat4(1.f), {-0.34f, -1.32f, 0.f}) *
                               glm::rotate(glm::mat4(1.f), -armSwing, glm::vec3{1.f, 0.f, 0.f});
        const glm::mat4 rArm = vRoot * glm::translate(glm::mat4(1.f), {0.34f, -1.32f, 0.f}) *
                               glm::rotate(glm::mat4(1.f), armSwing, glm::vec3{1.f, 0.f, 0.f});
        emitPart(baseKey + 6, vilArm, lArm, light, shirtTint);
        emitPart(baseKey + 7, vilHand, lArm, light, skinTint);
        emitPart(baseKey + 8, vilArm, rArm, light, shirtTint);
        emitPart(baseKey + 9, vilHand, rArm, light, skinTint);
      }
      if (plRestPose && distSq < 80.f * 80.f)
        instancesOut.push_back(EntityInstance{plRestPose, vRoot});
    } else if (m.kind == MobKind::Trollgeir) {
      // Trollgeir: the model is 9 blocks tall; `root` is unscaled (props like the spit, the fire
      // and his prey keep their size), `body` scales him to his height.
      const float height = MobSim::heightOf(m);
      const float s = height / TROLL_MODEL_HEIGHT;
      const auto pose = static_cast<TrollPose>(m.pose & 7);
      const bool carrying = (m.pose & TROLL_CARRYING) != 0;
      const float done = static_cast<float>(m.pose >> 4) / 15.f;
      const glm::mat4 scaleM = glm::scale(glm::mat4(1.f), glm::vec3{s});
      glm::mat4 body = root * scaleM;
      if (pose == TrollPose::Sleep && m.deathTimer < 0.f) {
        // On his back on the hay, head towards the pillow end; slow breathing.
        const float breathe = 1.f + 0.025f * std::sin(clock * 1.3f + m.id);
        body = glm::translate(glm::mat4(1.f), m.feet) * glm::rotate(glm::mat4(1.f), m.yaw, glm::vec3{0.f, 1.f, 0.f}) *
               glm::translate(glm::mat4(1.f), {0.f, -0.78f * s, height * 0.5f}) *
               glm::rotate(glm::mat4(1.f), glm::half_pi<float>(), glm::vec3{1.f, 0.f, 0.f}) * scaleM *
               glm::scale(glm::mat4(1.f), {1.f, 1.f, breathe});
      }
      // His long legs swing slower than a person's.
      const float tSwing = std::sin(m.walkPhase * 0.45f / s) * 0.42f * blendAmplitude(baseKey, m.walkPhase);
      const bool still = pose != TrollPose::Stand;
      const float legSwing = still ? 0.f : tSwing;

      // Right arm: grein held forward; a swing goes up over his head and smashes down.
      float rightArm = 0.25f + legSwing * 0.3f;
      if (m.lighterRaise > 0.f) {
        const float p = 1.f - m.lighterRaise;
        rightArm = p < 0.25f ? glm::mix(rightArm, -2.9f, p / 0.25f) : glm::mix(-2.9f, 0.45f, std::min(1.f, (p - 0.25f) / 0.45f));
      }
      float leftArm = -legSwing * 0.6f;
      if (carrying)
        leftArm = -0.42f; // hand back, dragging the rope
      if (pose == TrollPose::Grill) {
        rightArm = 0.85f + 0.12f * std::sin(clock * 2.2f + m.id); // turning the spit
        leftArm = 0.7f;
      } else if (pose == TrollPose::Feast) {
        rightArm = 1.75f + 0.3f * std::sin(clock * 1.7f + m.id); // munching
        leftArm = 0.35f;
      } else if (pose == TrollPose::Sleep) {
        rightArm = leftArm = 0.f;
      }
      const glm::vec3 lArmPivot = TROLL_ARM_PIVOT * glm::vec3{-1.f, 1.f, 1.f};
      const glm::vec3 lLegPivot = TROLL_LEG_PIVOT * glm::vec3{-1.f, 1.f, 1.f};
      const glm::mat4 rArmM = body * glm::translate(glm::mat4(1.f), TROLL_ARM_PIVOT) *
                              glm::rotate(glm::mat4(1.f), rightArm, glm::vec3{1.f, 0.f, 0.f}) *
                              glm::rotate(glm::mat4(1.f), -0.12f, glm::vec3{0.f, 0.f, 1.f});
      const glm::mat4 lArmM = body * glm::translate(glm::mat4(1.f), lArmPivot) *
                              glm::rotate(glm::mat4(1.f), leftArm, glm::vec3{1.f, 0.f, 0.f}) *
                              glm::rotate(glm::mat4(1.f), 0.12f, glm::vec3{0.f, 0.f, 1.f});
      const float nod = pose == TrollPose::Sleep ? 0.f : (pose == TrollPose::Grill ? 0.35f : 0.08f);
      emitPart(baseKey + 0, trollBody, body, light, tint);
      emitPart(baseKey + 1, trollHead,
               body * glm::translate(glm::mat4(1.f), TROLL_HEAD_PIVOT) *
                   glm::rotate(glm::mat4(1.f), m.headYaw, glm::vec3{0.f, 1.f, 0.f}) *
                   glm::rotate(glm::mat4(1.f), nod, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      emitPart(baseKey + 2, trollLeg,
               body * glm::translate(glm::mat4(1.f), lLegPivot) * glm::rotate(glm::mat4(1.f), legSwing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      emitPart(baseKey + 3, trollLeg,
               body * glm::translate(glm::mat4(1.f), TROLL_LEG_PIVOT) *
                   glm::rotate(glm::mat4(1.f), -legSwing, glm::vec3{1.f, 0.f, 0.f}),
               light, tint);
      emitPart(baseKey + 4, trollArm, lArmM, light, tint);
      emitPart(baseKey + 5, trollArm, rArmM, light, tint);

      const bool atFire = pose == TrollPose::Grill || pose == TrollPose::Feast;
      if (atFire || pose == TrollPose::Sleep) {
        // Grein put down: leaning against him (grilling) / lying beside the bed (asleep).
        glm::mat4 g = atFire ? root * glm::translate(glm::mat4(1.f), {2.4f * s, -1.25f * s, -0.4f * s}) *
                                   glm::rotate(glm::mat4(1.f), 0.15f, glm::vec3{0.f, 0.f, 1.f}) *
                                   glm::rotate(glm::mat4(1.f), glm::half_pi<float>(), glm::vec3{1.f, 0.f, 0.f}) * scaleM
                             : glm::translate(glm::mat4(1.f), m.feet) *
                                   glm::rotate(glm::mat4(1.f), m.yaw, glm::vec3{0.f, 1.f, 0.f}) *
                                   glm::translate(glm::mat4(1.f), {-2.6f, 0.75f, 0.f}) * scaleM;
        emitPart(baseKey + 6, trollGrein, g, light, tint);
      } else if (m.deathTimer < 0.f) {
        emitPart(baseKey + 6, trollGrein,
                 rArmM * glm::translate(glm::mat4(1.f), TROLL_HAND) * glm::rotate(glm::mat4(1.f), 0.3f, glm::vec3{1.f, 0.f, 0.f}),
                 light, tint);
      }
      if (pose == TrollPose::Feast)
        emitPart(baseKey + 7, trollDrumstick,
                 rArmM * glm::translate(glm::mat4(1.f), TROLL_HAND) * glm::rotate(glm::mat4(1.f), -0.9f, glm::vec3{1.f, 0.f, 0.f}),
                 light, tint);

      if (carrying) {
        // The boar on its side on the ground behind him, on a rope from his left fist.
        const glm::vec3 hand = glm::vec3(lArmM * glm::vec4(TROLL_HAND, 1.f));
        const float wobble = 0.12f * std::sin(clock * 2.6f + m.id);
        const glm::mat4 boarM = root * glm::translate(glm::mat4(1.f), {-1.6f * s, -0.27f, -(height * 0.17f + 2.4f)}) *
                                glm::rotate(glm::mat4(1.f), glm::pi<float>() + wobble, glm::vec3{0.f, 1.f, 0.f}) *
                                glm::rotate(glm::mat4(1.f), glm::half_pi<float>(), glm::vec3{0.f, 0.f, 1.f}) *
                                glm::translate(glm::mat4(1.f), {0.f, 0.53f, 0.f});
        emitPart(baseKey + 8, boarBody, boarM, light, tint);
        emitPart(baseKey + 9, boarHead, boarM * glm::translate(glm::mat4(1.f), boarHeadPivot), light, tint);
        for (int i = 0; i < 4; i++) {
          static constexpr glm::vec3 LEGS[4] = {
              {-0.18f, -0.32f, 0.28f}, {0.18f, -0.32f, 0.28f}, {-0.18f, -0.32f, -0.28f}, {0.18f, -0.32f, -0.28f}};
          emitPart(baseKey + 10 + i, boarLeg, boarM * glm::translate(glm::mat4(1.f), LEGS[i]), light, tint);
        }
        const glm::vec3 tied = glm::vec3(boarM * glm::vec4{0.f, -0.45f, -0.5f, 1.f}); // hind legs
        const glm::vec3 d = tied - hand;
        const float len = glm::length(d);
        if (len > 1e-3f)
          emitPart(baseKey + 14, dragRope,
                   glm::translate(glm::mat4(1.f), hand) * alignZ(d / len) * glm::scale(glm::mat4(1.f), {1.f, 1.f, len}),
                   light, tint);
      }

      if (atFire) {
        // The spit over the campfire in front of him: flames, the roast turning, smoke rising.
        const glm::mat4 fire = root * glm::translate(glm::mat4(1.f), {0.f, 0.f, TROLL_GRILL_DISTANCE});
        const glm::mat4 spit = fire * glm::translate(glm::mat4(1.f), {0.f, -TrollCave::SPIT_HEIGHT, 0.f});
        const glm::vec4 bright{1.f, 1.f, 1.f, 1.f};
        emitPart(baseKey + 16, spitBar, spit * glm::rotate(glm::mat4(1.f), clock * 0.9f, glm::vec3{1.f, 0.f, 0.f}), light,
                 glm::vec4{1.f});
        const float flick = 0.85f + 0.15f * std::sin(clock * 17.f + m.id) * std::sin(clock * 7.3f);
        emitPart(baseKey + 17, grillFlame,
                 fire * glm::translate(glm::mat4(1.f), {0.f, -1.0f, 0.f}) * glm::scale(glm::mat4(1.f), {1.f, flick, 1.f}),
                 light, bright);
        emitPart(baseKey + 18, grillFlame,
                 fire * glm::translate(glm::mat4(1.f), {0.15f, -1.0f, 0.1f}) *
                     glm::rotate(glm::mat4(1.f), 0.8f, glm::vec3{0.f, 1.f, 0.f}) *
                     glm::scale(glm::mat4(1.f), {0.7f, 1.7f - flick, 0.7f}),
                 light, bright);
        const glm::vec3 firePos = glm::vec3(fire * glm::vec4{0.f, -1.5f, 0.f, 1.f});
        lightsOut.push_back(Light{firePos, glm::vec3{1.f, 0.5f, 0.16f} * (0.9f * flick)});
        if (pose == TrollPose::Grill) {
          // Raw pink to crackling brown.
          const glm::vec3 roast = glm::mix(glm::vec3{2.3f, 1.25f, 1.25f}, glm::vec3{1.25f, 0.8f, 0.42f}, done);
          const glm::vec4 roastTint = glm::vec4(roast, 1.f) * tint;
          const glm::mat4 boarM = spit * glm::rotate(glm::mat4(1.f), clock * 0.9f, glm::vec3{1.f, 0.f, 0.f}) *
                                  glm::rotate(glm::mat4(1.f), glm::half_pi<float>(), glm::vec3{0.f, 1.f, 0.f}) *
                                  glm::translate(glm::mat4(1.f), {0.f, 0.53f, 0.f});
          emitPart(baseKey + 19, boarBody, boarM, light, roastTint);
          emitPart(baseKey + 20, boarHead, boarM * glm::translate(glm::mat4(1.f), boarHeadPivot), light, roastTint);
          for (int i = 0; i < 4; i++) {
            static constexpr glm::vec3 LEGS[4] = {
                {-0.18f, -0.4f, 0.3f}, {0.18f, -0.4f, 0.3f}, {-0.18f, -0.4f, -0.3f}, {0.18f, -0.4f, -0.3f}};
            emitPart(baseKey + 21 + i, boarLeg,
                     boarM * glm::translate(glm::mat4(1.f), LEGS[i]) *
                         glm::rotate(glm::mat4(1.f), i < 2 ? 1.3f : -1.3f, glm::vec3{1.f, 0.f, 0.f}),
                     light, roastTint);
          }
        }
        // Smoke puffs drifting up from the fire, growing and fading (smaller) near the top.
        const int puffs = pose == TrollPose::Grill ? 8 : 4;
        for (int i = 0; i < puffs; i++) {
          const float t = std::fmod(clock * 0.22f + static_cast<float>(i) / puffs, 1.f);
          const float size = (0.35f + 0.9f * t) * (1.f - 0.6f * t * t);
          const float drift = static_cast<float>(i) * 2.399f;
          const glm::vec3 p{0.35f * std::sin(drift + clock * 0.4f) + 0.6f * t, -2.5f - t * 7.f,
                            0.35f * std::cos(drift + clock * 0.3f)};
          const float grey = 0.10f + 0.12f * t;
          emitPart(baseKey + 32 + i, smokePuff,
                   fire * glm::translate(glm::mat4(1.f), p) *
                       glm::rotate(glm::mat4(1.f), drift + clock * 0.2f, glm::vec3{0.f, 1.f, 0.f}) *
                       glm::scale(glm::mat4(1.f), glm::vec3{size}),
                   light, glm::vec4{grey, grey, grey * 1.05f, 1.f});
        }
      }
      if (trollRestPose)
        instancesOut.push_back(EntityInstance{trollRestPose, body});
    } else if (m.kind == MobKind::PogoDogo) {
      // The whole rig tilts about the stick's tip: forward lean (into the hop) and a little roll
      // wobble; the spring squashes on landings and everything above it sinks with it.
      const float squash = std::clamp(m.lighterRaise, 0.f, 1.f);
      const float wobble = m.deathTimer < 0.f ? std::sin(m.walkPhase * 0.5f) * 0.06f : 0.f;
      // Frontflip: one forward turn about the middle of the dog, finished just before landing.
      glm::mat4 flip(1.f);
      if (m.pose > 0 && m.deathTimer < 0.f) {
        const float q = std::clamp((m.pose - 1) / 254.f * 1.12f, 0.f, 1.f);
        constexpr glm::vec3 FLIP_PIVOT{0.f, -0.75f, 0.f};
        flip = glm::translate(glm::mat4(1.f), FLIP_PIVOT) *
               glm::rotate(glm::mat4(1.f), -glm::two_pi<float>() * (q * q * (3.f - 2.f * q)), glm::vec3{1.f, 0.f, 0.f}) *
               glm::translate(glm::mat4(1.f), -FLIP_PIVOT);
      }
      const glm::mat4 rig = root * flip * glm::rotate(glm::mat4(1.f), -m.lean, glm::vec3{1.f, 0.f, 0.f}) *
                            glm::rotate(glm::mat4(1.f), wobble, glm::vec3{0.f, 0.f, 1.f});
      emitPart(baseKey + 0, pogoFoot, rig, light, tint);
      const float springLen = -0.06f - POGO_SPRING_TOP;
      const float springScale = (springLen - POGO_TRAVEL * squash) / springLen;
      emitPart(baseKey + 1, pogoSpring,
               rig * glm::translate(glm::mat4(1.f), {0.f, -0.06f, 0.f}) *
                   glm::scale(glm::mat4(1.f), {1.f, springScale, 1.f}) *
                   glm::translate(glm::mat4(1.f), {0.f, 0.06f, 0.f}),
               light, tint);
      const glm::mat4 upper = rig * glm::translate(glm::mat4(1.f), {0.f, POGO_TRAVEL * squash, 0.f});
      emitPart(baseKey + 2, pogoUpper, upper, light, tint);
      // The dog crouches a bit more than the stick sinks, and leans into the push.
      constexpr glm::vec3 HIP{0.f, -0.5f, -0.2f};
      const glm::mat4 body = upper * glm::translate(glm::mat4(1.f), glm::vec3{0.f, 0.05f * squash, 0.f} + HIP) *
                             glm::rotate(glm::mat4(1.f), -0.12f * squash, glm::vec3{1.f, 0.f, 0.f}) *
                             glm::translate(glm::mat4(1.f), -HIP);
      emitPart(baseKey + 3, dogBody, body, light, tint);
      const glm::mat4 head = body * glm::translate(glm::mat4(1.f), DOG_NECK) *
                             glm::rotate(glm::mat4(1.f), m.headYaw, glm::vec3{0.f, 1.f, 0.f}) *
                             glm::rotate(glm::mat4(1.f), -0.25f * squash, glm::vec3{1.f, 0.f, 0.f}); // nods on landing
      emitPart(baseKey + 4, dogHead, head, light, tint);
      // Ears flap up in the air and flop down on landing.
      const float flap = 0.25f + 0.3f * std::sin(m.walkPhase) * (1.f - squash) - 0.2f * squash;
      emitPart(baseKey + 5, dogEar,
               head * glm::translate(glm::mat4(1.f), DOG_EAR_L) *
                   glm::rotate(glm::mat4(1.f), flap, glm::vec3{0.f, 0.f, 1.f}),
               light, tint);
      emitPart(baseKey + 6, dogEar,
               head * glm::translate(glm::mat4(1.f), DOG_EAR_R) *
                   glm::rotate(glm::mat4(1.f), -flap, glm::vec3{0.f, 0.f, 1.f}),
               light, tint);
      const float wag = std::sin(m.walkPhase * 2.3f) * 0.6f;
      emitPart(baseKey + 7, dogTail,
               body * glm::translate(glm::mat4(1.f), DOG_TAIL) *
                   glm::rotate(glm::mat4(1.f), wag, glm::vec3{0.f, 1.f, 0.f}),
               light, tint);
      // Ray tracing gets the posed parts too (inset copies: a rest-pose mesh, or one exactly on the
      // raster surfaces, would shadow them in streaks).
      if (pogoUpperRt) {
        instancesOut.push_back(EntityInstance{pogoUpperRt, upper});
        instancesOut.push_back(EntityInstance{dogBodyRt, body});
        instancesOut.push_back(EntityInstance{dogHeadRt, head});
      }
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

  // --- Transit Vehicles: Subways, Intercity Trains, Planes (tag = 5) ---
  if (transit) {
    std::vector<VehiclePose> nearVehicles;
    transit->vehiclesNear(viewerXZ, 400.f, transitTime, nearVehicles);
    for (const VehiclePose &vp : nearVehicles) {
      const TransitRoute *rt = transit->route(vp.routeKey);
      if (!rt)
        continue;
      for (int c = 0; c < vp.cars; c++) {
        const glm::mat4 carM = TransitNetwork::carTransform(*rt, vp, c);
        const glm::vec3 samplePos = glm::vec3(carM * glm::vec4(0.f, -1.5f, -vp.carLength * 0.5f, 1.f));
        glm::vec4 light = entityVoxelLight(world, samplePos);
        if (vp.kind == VehicleKind::Subway)
          light = glm::max(light, glm::vec4{0.f, 0.55f, 0.52f, 0.45f}); // interior cabin lighting
        std::shared_ptr<ChunkMesh> mesh;
        if (vp.kind == VehicleKind::Subway)
          mesh = subwayCar;
        else if (vp.kind == VehicleKind::Train)
          mesh = (c == 0) ? trainLead : trainCoach;
        else
          mesh = planeMesh;
        if (!mesh)
          continue;
        // Stable unique motion-vector key per (routeKey, vehicle, car).
        const uint64_t routeHash = (vp.routeKey ^ (vp.routeKey >> 29)) & 0xFFFFFFFFFFFFull;
        const uint64_t key = (5ull << 56) | ((routeHash & 0xFFFFFFFFFFull) << 16) |
                             ((static_cast<uint64_t>(vp.vehicle) & 0xFFull) << 8) | (static_cast<uint64_t>(c) & 0xFFull);
        emitPart(key, mesh, carM, light, {1.f, 1.f, 1.f, 1.f});
        instancesOut.push_back(EntityInstance{mesh, carM});
      }
    }
  }

  previousTransforms = std::move(nextHistory);
  animBlends = std::move(nextBlends);
}

} // namespace lve
