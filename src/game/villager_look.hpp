#pragma once

// Villager roles and appearance, shared by the server (which encodes them into
// MobSnapshot::variant) and the client renderer (which turns them into colours).

#include <glm/glm.hpp>

#include <cstdint>

namespace lve {

enum class VillagerRole : uint8_t {
  Unemployed,
  Retired,
  Shopkeeper,
  OfficeWorker,
  Farmer,
  Smith,
  Teacher,
  Worker, // factory, warehouse
  Clergy,
  Clerk,  // town hall, station and terminal counters
  Pilot,  // airport (hangars, control tower)
  Chef,   // cafes, bakeries
  Count
};

enum class VillagerPose : uint8_t { Stand, Sit, Lie };

// variant = look seed (bits 0-23) | role << 24.
inline uint32_t villagerVariant(uint32_t lookSeed, VillagerRole role) {
  return (lookSeed & 0xFFFFFFu) | (static_cast<uint32_t>(role) << 24);
}
inline VillagerRole villagerRole(uint32_t variant) {
  const uint32_t r = variant >> 24;
  return r < static_cast<uint32_t>(VillagerRole::Count) ? static_cast<VillagerRole>(r) : VillagerRole::Unemployed;
}

struct VillagerColours {
  glm::vec3 skin, hair, shirt, trousers, shoes;
  bool hat = false;
  glm::vec3 hatColour{0.f};
};

// Linear colours.
inline VillagerColours villagerColours(uint32_t variant) {
  static constexpr glm::vec3 SKINS[5] = {{0.80f, 0.55f, 0.42f}, {0.68f, 0.43f, 0.30f}, {0.50f, 0.30f, 0.19f},
                                         {0.30f, 0.17f, 0.10f}, {0.86f, 0.66f, 0.52f}};
  static constexpr glm::vec3 HAIRS[6] = {{0.05f, 0.03f, 0.02f}, {0.20f, 0.10f, 0.04f}, {0.55f, 0.36f, 0.12f},
                                         {0.60f, 0.20f, 0.05f}, {0.55f, 0.55f, 0.55f}, {0.02f, 0.02f, 0.02f}};
  static constexpr glm::vec3 SHIRTS[10] = {{0.60f, 0.06f, 0.05f}, {0.06f, 0.20f, 0.55f}, {0.08f, 0.40f, 0.12f},
                                           {0.80f, 0.62f, 0.10f}, {0.45f, 0.10f, 0.45f}, {0.85f, 0.85f, 0.82f},
                                           {0.10f, 0.45f, 0.50f}, {0.70f, 0.30f, 0.05f}, {0.30f, 0.30f, 0.32f},
                                           {0.85f, 0.40f, 0.55f}};
  static constexpr glm::vec3 TROUSERS[5] = {{0.045f, 0.08f, 0.22f}, {0.12f, 0.12f, 0.13f}, {0.35f, 0.28f, 0.18f},
                                            {0.05f, 0.05f, 0.06f}, {0.20f, 0.25f, 0.15f}};
  const uint32_t s = variant & 0xFFFFFFu;
  VillagerColours c;
  c.skin = SKINS[s % 5];
  c.hair = (villagerRole(variant) == VillagerRole::Retired) ? glm::vec3{0.62f} : HAIRS[(s >> 3) % 6];
  c.shirt = SHIRTS[(s >> 6) % 10];
  c.trousers = TROUSERS[(s >> 10) % 5];
  c.shoes = {0.05f, 0.035f, 0.025f};
  switch (villagerRole(variant)) {
  case VillagerRole::OfficeWorker:
  case VillagerRole::Clerk:
    c.shirt = (s >> 13) % 2 ? glm::vec3{0.06f, 0.07f, 0.10f} : glm::vec3{0.15f, 0.15f, 0.17f}; // suits
    c.trousers = c.shirt;
    break;
  case VillagerRole::Chef:
    c.shirt = {0.90f, 0.90f, 0.88f};
    c.hat = true;
    c.hatColour = {0.92f, 0.92f, 0.90f};
    break;
  case VillagerRole::Farmer:
    c.trousers = {0.12f, 0.20f, 0.40f}; // overalls
    c.hat = true;
    c.hatColour = {0.70f, 0.58f, 0.25f}; // straw hat
    break;
  case VillagerRole::Smith:
  case VillagerRole::Worker:
    c.shirt = {0.82f, 0.62f, 0.05f}; // hi-vis
    c.hat = villagerRole(variant) == VillagerRole::Worker;
    c.hatColour = {0.85f, 0.70f, 0.05f}; // hard hat
    break;
  case VillagerRole::Pilot:
    c.shirt = {0.85f, 0.86f, 0.88f};
    c.trousers = {0.05f, 0.06f, 0.12f};
    c.hat = true;
    c.hatColour = {0.05f, 0.06f, 0.12f};
    break;
  case VillagerRole::Clergy:
    c.shirt = {0.03f, 0.03f, 0.03f};
    c.trousers = c.shirt;
    break;
  case VillagerRole::Shopkeeper:
    c.trousers = {0.25f, 0.15f, 0.08f}; // apron
    break;
  default:
    break;
  }
  return c;
}

} // namespace lve
