#pragma once

// Server-side villagers: the residents of settlements near players, "materialised" as mobs that
// follow their daily plans (population.hpp). Residents far from every player exist only as
// their plans; nothing is simulated for them. Killed residents stay away for a few days.

#include "game/mob_sim.hpp"
#include "game/population.hpp"
#include "game/transit.hpp"
#include "world/server_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace lve {

class VillagerSim {
public:
  static constexpr uint32_t ID_FLAG = 0x80000000u; // villager mob ids have the top bit set
  static constexpr float SPAWN_RADIUS = 110.f;
  static constexpr float DESPAWN_RADIUS = 130.f;
  static constexpr size_t MAX_ACTIVE = 500;

  VillagerSim(ServerWorld &world, TransitNetwork &transit) : world{world}, transit{transit} {}

  // `players`: chunk-local feet of the players in this dimension. `now` transit clock, `dayStart`
  // transit time of 0:00 today, `dayLength` seconds per game day, `day` today's index. Door
  // openings/closings are applied to the world and appended to `edits` (for broadcasting).
  void update(float dt, const std::vector<glm::vec3> &players, double now, double dayStart, double dayLength,
              int64_t day, std::vector<std::pair<glm::ivec3, BlockState>> &edits);

  std::vector<MobSnapshot> snapshots() const;
  // Per snapshot (same order): the footprint of the building the villager is inside, or nullptr
  // outdoors. People indoors are hidden from a player who isn't in that building, so they rank
  // behind the ones out on the street when the nearest few are picked.
  std::vector<const IRect *> indoorPlots() const;
  static constexpr float INDOOR_PENALTY = 48.f;
  static float hiddenPenalty(const IRect *plot, glm::vec3 playerFeet) {
    return plot && !plot->grown(1).contains(static_cast<int>(std::floor(playerFeet.x + 0.5f)),
                                            static_cast<int>(std::floor(playerFeet.z + 0.5f)))
               ? INDOOR_PENALTY
               : 0.f;
  }
  std::optional<std::pair<uint32_t, float>> raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance) const;
  // Hits villager `id`; returns true if it was a living villager.
  bool hit(uint32_t id, glm::vec3 from, float damage, int64_t day);

  // What a villager is doing (for trading): its building and whether it's at its counter.
  struct Info {
    std::shared_ptr<const Settlement> settlement;
    int building = -1;
    ShopKind shop = ShopKind::None;
    BuildingType buildingType = BuildingType::House;
    bool atCounter = false;
    uint32_t residentKey = 0;
    glm::vec3 feet{0.f};
  };
  std::optional<Info> info(uint32_t id) const;

  // Persistence: residents that died recently (key -> day of death).
  const std::unordered_map<uint32_t, int64_t> &deadResidents() const { return dead; }
  void restoreDead(const std::unordered_map<uint32_t, int64_t> &d) { dead = d; }
  void clear();
  size_t activeCount() const { return active.size(); }

private:
  struct Active {
    uint32_t id = 0;
    Population *pop = nullptr;
    size_t index = 0;
    glm::vec3 feet{0.f}; // chunk-local, -Y up
    float yaw = 0.f;
    float walkPhase = 0.f;
    float hurt = 0.f;
    float death = -1.f;
    float health = 8.f;
    VillagerPose pose = VillagerPose::Stand;
    uint32_t variant = 0;
    ResidentState::Activity activity = ResidentState::Activity::Home;
    int building = -1; // indoors in this building of pop's settlement
  };

  Population &populationFor(const std::shared_ptr<const Settlement> &s);
  glm::vec3 feetFor(const ResidentState &st) const; // chunk-local
  void scan(const std::vector<glm::vec3> &players, double now, double dayStart, double dayLength, int64_t day);

  ServerWorld &world;
  TransitNetwork &transit;
  std::map<const Settlement *, std::unique_ptr<Population>> populations;
  std::vector<Active> active;
  std::unordered_map<uint32_t, int64_t> dead;
  std::map<std::tuple<int, int, int>, float> openDoors; // bottom door cell -> seconds until closing
  float scanTimer = 0.f;
};

} // namespace lve
