#include "villager_sim.hpp"

#include "world/lve_chunk_size.hpp"
#include "world/world_generator.hpp"

// std
#include <algorithm>
#include <cmath>

namespace lve {

namespace {
constexpr int DEAD_DAYS = 3;
float horizontal(glm::vec3 a, glm::vec3 b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); }
} // namespace

Population &VillagerSim::populationFor(const std::shared_ptr<const Settlement> &s) {
  auto &slot = populations[s.get()];
  if (!slot) {
    if (s->kind == SettlementKind::City) {
      std::vector<const TransitRoute *> routes; // build the city's subway timetables first
      transit.routesNear(glm::vec2(s->centre), 800.f, routes);
    }
    slot = std::make_unique<Population>(s, &transit);
  }
  return *slot;
}

glm::vec3 VillagerSim::feetFor(const ResidentState &st) const {
  const float x = st.position.x, z = st.position.z;
  if (st.position.y >= 0.f)
    return {x, static_cast<float>(CHUNK_SIZE_Y) - st.position.y + 0.5f, z};
  // On the ground (village lanes): stand on the topmost solid block.
  const int32_t surface = const_cast<ServerWorld &>(world).surfaceY(static_cast<int32_t>(std::floor(x + 0.5f)),
                                                                    static_cast<int32_t>(std::floor(z + 0.5f)));
  return {x, static_cast<float>(surface) - 0.5f - 0.001f, z};
}

void VillagerSim::clear() {
  active.clear();
  populations.clear();
  openDoors.clear();
}

void VillagerSim::scan(const std::vector<glm::vec3> &players, double now, double dayStart, double dayLength,
                       int64_t day) {
  // Players in world coordinates (x, upward feet height, z).
  std::vector<glm::vec3> pw;
  for (const glm::vec3 p : players)
    pw.push_back({p.x, static_cast<float>(CHUNK_SIZE_Y) - p.y + 0.5f, p.z});
  struct Want {
    float dist;
    Population *pop;
    size_t index;
    uint32_t key;
  };
  std::vector<Want> wanted;
  int budget = 1000; // new plans per scan (routing)
  for (const glm::vec3 p : pw) {
    std::vector<std::shared_ptr<const Settlement>> near;
    world.getGenerator().settlements().overlapping(
        {static_cast<int>(p.x) - 180, static_cast<int>(p.z) - 180, static_cast<int>(p.x) + 180, static_cast<int>(p.z) + 180},
        near);
    for (const auto &s : near) {
      Population &pop = populationFor(s);
      const glm::vec2 at{p.x, p.z};
      for (size_t i = 0; i < pop.residents().size(); i++) {
        const Resident &r = pop.residents()[i];
        if (auto it = dead.find(r.key); it != dead.end() && day - it->second < DEAD_DAYS)
          continue;
        // Cheap filter: anyone whose home, work or leisure place is within reach of the player.
        const bool candidate = glm::length(r.homeXZ - at) < 700.f || (r.work >= 0 && glm::length(r.workXZ - at) < 700.f);
        if (!candidate)
          continue;
        ResidentState st;
        if (!pop.stateAt(i, now, dayStart, dayLength, day, st, budget))
          continue;
        const float h = st.position.y >= 0.f ? st.position.y : p.y;
        const float d = glm::length(glm::vec2(st.position.x, st.position.z) - at);
        const float dy = std::abs(h - p.y);
        if (d < SPAWN_RADIUS && dy < 48.f) {
          // What the player can see first: people on the player's own level (the street, or the
          // floor they're on) and on the move; other storeys are behind floors and walls.
          float score = d + dy * 4.f;
          if (st.building >= 0)
            score += hiddenPenalty(&pop.settlement().buildings[static_cast<size_t>(st.building)].plot,
                                   {p.x, 0.f, p.z});
          if (st.walking || st.riding)
            score *= 0.6f;
          wanted.push_back({score, &pop, i, r.key});
        }
      }
    }
  }
  std::sort(wanted.begin(), wanted.end(), [](const Want &a, const Want &b) { return a.dist < b.dist; });
  if (wanted.size() > MAX_ACTIVE)
    wanted.resize(MAX_ACTIVE);

  // Keep (or add) the wanted; drop the far ones (beyond the despawn radius from every player).
  std::vector<Active> next;
  for (const Want &w : wanted) {
    const uint32_t id = ID_FLAG | (w.key & ~ID_FLAG);
    auto it = std::find_if(active.begin(), active.end(), [id](const Active &a) { return a.id == id; });
    if (it != active.end()) {
      next.push_back(*it);
      continue;
    }
    Active a;
    a.id = id;
    a.pop = w.pop;
    a.index = w.index;
    const Resident &r = w.pop->residents()[w.index];
    a.variant = villagerVariant(r.look, r.role);
    ResidentState st;
    int unlimited = 1;
    w.pop->stateAt(w.index, now, dayStart, dayLength, day, st, unlimited);
    a.feet = feetFor(st);
    a.yaw = st.yaw;
    a.pose = st.pose;
    a.building = st.building;
    next.push_back(a);
  }
  for (const Active &a : active) {
    if (std::any_of(next.begin(), next.end(), [&](const Active &n) { return n.id == a.id; }))
      continue;
    bool near = a.death >= 0.f;
    for (const glm::vec3 p : players)
      near |= horizontal(a.feet, p) < DESPAWN_RADIUS && next.size() < MAX_ACTIVE;
    if (near)
      next.push_back(a);
  }
  active = std::move(next);
}

void VillagerSim::update(float dt, const std::vector<glm::vec3> &players, double now, double dayStart,
                         double dayLength, int64_t day, std::vector<std::pair<glm::ivec3, BlockState>> &edits) {
  scanTimer -= dt;
  if (scanTimer <= 0.f) {
    scanTimer = 0.5f;
    scan(players, now, dayStart, dayLength, day);
  }

  // Follow the plans.
  std::vector<std::tuple<int, int, int>> doorsWanted;
  for (Active &a : active) {
    a.hurt = std::max(0.f, a.hurt - dt);
    if (a.death >= 0.f) {
      a.death += dt;
      continue;
    }
    ResidentState st;
    int budget = 1;
    if (!a.pop->stateAt(a.index, now, dayStart, dayLength, day, st, budget))
      continue;
    const glm::vec3 target = feetFor(st);
    const float moved = horizontal(target, a.feet);
    a.feet = target;
    if (st.walking && moved > 1e-3f)
      a.walkPhase += moved * 2.4f;
    a.yaw = st.yaw;
    a.pose = st.pose;
    a.activity = st.activity;
    a.building = st.building;
    for (const glm::ivec3 &door : st.nearbyDoors)
      doorsWanted.push_back({door.x, door.y, door.z});
  }
  active.erase(std::remove_if(active.begin(), active.end(), [](const Active &a) { return a.death > 1.6f; }),
               active.end());

  // Doors: open when someone is about to walk through, close a few seconds after.
  auto setDoor = [&](int x, int height, int z, bool open) {
    const int y = CHUNK_SIZE_Y - height;
    const BlockState bottom = world.getBlock(x, y, z);
    if (!isDoor(bottom) || isDoorTop(bottom) || isDoorOpen(bottom) == open)
      return;
    const BlockState top = world.getBlock(x, y - 1, z);
    const BlockState nb = doorToggle(bottom);
    world.setBlock({x, y, z}, nb);
    edits.push_back({{x, y, z}, nb});
    if (isDoor(top)) {
      const BlockState nt = doorToggle(top);
      world.setBlock({x, y - 1, z}, nt);
      edits.push_back({{x, y - 1, z}, nt});
    }
  };
  for (const auto &d : doorsWanted) {
    auto [it, inserted] = openDoors.try_emplace(d, 3.f);
    it->second = 3.f;
    if (inserted)
      setDoor(std::get<0>(d), std::get<1>(d), std::get<2>(d), true);
  }
  for (auto it = openDoors.begin(); it != openDoors.end();) {
    it->second -= dt;
    if (it->second <= 0.f) {
      setDoor(std::get<0>(it->first), std::get<1>(it->first), std::get<2>(it->first), false);
      it = openDoors.erase(it);
    } else {
      ++it;
    }
  }
}

std::vector<MobSnapshot> VillagerSim::snapshots() const {
  std::vector<MobSnapshot> out;
  out.reserve(active.size());
  for (const Active &a : active) {
    MobSnapshot m;
    m.id = a.id;
    m.kind = MobKind::Villager;
    m.feet = a.feet;
    m.yaw = a.yaw;
    m.walkPhase = a.walkPhase;
    m.hurtTimer = a.hurt;
    m.deathTimer = a.death;
    m.health = a.health;
    m.variant = a.variant;
    m.pose = static_cast<uint8_t>(a.pose);
    out.push_back(m);
  }
  return out;
}

std::vector<const IRect *> VillagerSim::indoorPlots() const {
  std::vector<const IRect *> out;
  out.reserve(active.size());
  for (const Active &a : active)
    out.push_back(a.building >= 0 ? &a.pop->settlement().buildings[static_cast<size_t>(a.building)].plot : nullptr);
  return out;
}

std::optional<std::pair<uint32_t, float>> VillagerSim::raycast(glm::vec3 origin, glm::vec3 direction,
                                                               float maxDistance) const {
  direction = glm::normalize(direction);
  std::optional<std::pair<uint32_t, float>> best;
  for (const Active &a : active) {
    if (a.death >= 0.f)
      continue;
    const float height = a.pose == VillagerPose::Stand ? 1.8f : 1.1f;
    const float hw = a.pose == VillagerPose::Lie ? 0.9f : 0.35f;
    const glm::vec3 lo{a.feet.x - hw, a.feet.y - height, a.feet.z - hw}, hi{a.feet.x + hw, a.feet.y, a.feet.z + hw};
    float t0 = 0.f, t1 = maxDistance;
    bool hit = true;
    for (int k = 0; k < 3 && hit; k++) {
      if (std::abs(direction[k]) < 1e-6f) {
        hit = origin[k] >= lo[k] && origin[k] <= hi[k];
        continue;
      }
      float a0 = (lo[k] - origin[k]) / direction[k], a1 = (hi[k] - origin[k]) / direction[k];
      if (a0 > a1)
        std::swap(a0, a1);
      t0 = std::max(t0, a0);
      t1 = std::min(t1, a1);
      hit = t0 <= t1;
    }
    if (hit && (!best || t0 < best->second))
      best = {{a.id, t0}};
  }
  return best;
}

bool VillagerSim::hit(uint32_t id, glm::vec3, float damage, int64_t day) {
  for (Active &a : active) {
    if (a.id != id || a.death >= 0.f)
      continue;
    a.health -= damage;
    a.hurt = 0.5f;
    if (a.health <= 0.f) {
      a.death = 0.f;
      dead[a.pop->residents()[a.index].key] = day;
    }
    return true;
  }
  return false;
}

std::optional<VillagerSim::Info> VillagerSim::info(uint32_t id) const {
  for (const Active &a : active) {
    if (a.id != id || a.death >= 0.f)
      continue;
    const Resident &r = a.pop->residents()[a.index];
    Info info;
    info.settlement = a.pop->settlementShared();
    info.residentKey = r.key;
    info.feet = a.feet;
    if (r.work >= 0) {
      const Building &b = a.pop->settlement().buildings[static_cast<size_t>(r.work)];
      info.building = r.work;
      info.shop = b.shop;
      info.buildingType = b.type;
      const Spot &spot = b.spots[r.workSpot];
      // At the counter: working, and standing on the counter spot.
      const glm::vec3 spotFeet{static_cast<float>(spot.pos.x), static_cast<float>(CHUNK_SIZE_Y) - spot.pos.y + 0.5f,
                               static_cast<float>(spot.pos.z)};
      info.atCounter = spot.kind == SpotKind::Counter && a.activity == ResidentState::Activity::Working &&
                       glm::length(spotFeet - a.feet) < 0.6f;
    }
    return info;
  }
  return std::nullopt;
}

} // namespace lve
