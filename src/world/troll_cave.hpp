#pragma once

// Trollgeir's cave: a big troll lives in a cave dug into some mountains. Planned per
// TROLL_REGION^2 region from the seed alone (WorldGenerator::trollCaveInRegion): the generator
// carves and furnishes it, and MobSim spawns the troll there and walks him in and out of it.
// Vulkan-free.

#include "lve_chunk_size.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cmath>
#include <cstdint>

namespace lve {

struct TrollCave {
  static constexpr int REGION = 448;       // at most one cave per REGION^2 region
  static constexpr int CHANCE_PERCENT = 10; // chance that a mountain region has a troll
  // Room: an ellipse with radii ROOM_RU along the tunnel axis and ROOM_RV across it, a dome up
  // to ROOM_HEIGHT above the floor. Tunnel: TUNNEL_HALF_WIDTH * 2 + 1 wide, TUNNEL_HEIGHT tall.
  static constexpr int ROOM_RU = 13, ROOM_RV = 11, ROOM_HEIGHT = 16;
  static constexpr int TUNNEL_HALF_WIDTH = 3, TUNNEL_HEIGHT = 13;
  static constexpr int MAX_RAMP = 40; // beyond the mouth a ramp steps down (1 per block) to the ground
  static constexpr int MAX_REACH = ROOM_RU + 96 + MAX_RAMP; // furthest block from the centre

  uint64_t key = 0;          // unique per cave (region coordinates)
  glm::ivec2 centre{0};      // room centre (world x, z)
  glm::ivec2 dir{1, 0};      // tunnel direction (cardinal), from the room out to the mouth
  int floor = 0;             // height (upward) of the lowest air layer in room and tunnel
  int mouth = 0;             // distance from the centre to the mouth (where the tunnel leaves the rock)
  int ramp = 1;              // length of the ramp beyond the mouth, down to where it meets the ground
  int portal = 0;            // distance to where the rock last covers the tunnel (the arch); open cut beyond
  float trollHeight = 9.f;   // blocks: 4-6 times a player's 1.8
  uint32_t hash = 0;         // decoration dice

  glm::ivec2 perp() const { return {-dir.y, dir.x}; }
  // Cave-local (u along the tunnel, v across) to world x/z.
  glm::ivec2 cell(int u, int v) const { return centre + dir * u + perp() * v; }
  glm::vec2 point(float u, float v) const {
    return glm::vec2(centre) + glm::vec2(dir) * u + glm::vec2(perp()) * v;
  }
  // World y (-Y up) of the feet of something standing on the cave floor.
  float floorFeetY() const { return static_cast<float>(CHUNK_SIZE_Y - floor) + 0.5f; }
  // Centre line of the tunnel (v at distance u): it winds through the mountain, straight where it
  // leaves the room and over the last blocks before the arch. Shared by the generator and the troll.
  float tunnelV(float u) const {
    auto smooth = [](float a, float b, float x) {
      const float t = std::fmin(1.f, std::fmax(0.f, (x - a) / (b - a)));
      return t * t * (3.f - 2.f * t);
    };
    const float in = smooth(ROOM_RU - 2.f, ROOM_RU + 8.f, u);
    const float out = 1.f - smooth(static_cast<float>(portal) - 10.f, static_cast<float>(portal) - 3.f, u);
    const float p1 = static_cast<float>(hash & 0xffffu) * (6.2831853f / 65535.f);
    const float p2 = static_cast<float>(hash >> 16) * (6.2831853f / 65535.f);
    return (3.4f * std::sin(u * 0.11f + p1) + 1.6f * std::sin(u * 0.27f + p2)) * in * out;
  }
  // Tunnel half width and roof height (above the floor) at u, before the flare at the arch.
  int tunnelHalfWidth(int u) const {
    const float p = static_cast<float>((hash >> 8) & 0xffffu) * (6.2831853f / 65535.f);
    return TUNNEL_HALF_WIDTH + static_cast<int>(std::lround(0.6f + 0.9f * std::sin(static_cast<float>(u) * 0.17f + p)));
  }
  int tunnelRoof(int u) const {
    const float p = static_cast<float>((hash >> 4) & 0xffffu) * (6.2831853f / 65535.f);
    return TUNNEL_HEIGHT + 1 + static_cast<int>(std::lround(1.6f + 1.6f * std::sin(static_cast<float>(u) * 0.13f + p)));
  }

  // Local (u, v) of a world x/z.
  glm::vec2 local(glm::vec2 world) const {
    const glm::vec2 d = world - glm::vec2(centre);
    return {glm::dot(d, glm::vec2(dir)), glm::dot(d, glm::vec2(perp()))};
  }

  // Layout shared by the generator (furniture) and MobSim (where the troll goes).
  static constexpr float FIRE_U = 0.f, FIRE_V = 0.f;
  static constexpr float GRILL_U = -3.f;                     // where he stands to grill, facing +u (reaches the spit)
  static constexpr float BED_U = -9.5f;                       // bed: u -11..-8, v -5..5 (hay)
  static constexpr float PATH_V = -5.f;                       // walks around the fire along v = -5
  static constexpr float SPIT_HEIGHT = 2.1f;                  // spit bar above the floor
};

} // namespace lve
