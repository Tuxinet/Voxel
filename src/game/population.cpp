#include "population.hpp"

// std
#include <algorithm>
#include <cmath>
#include <map>
#include <queue>

namespace lve {

namespace {
uint32_t hashOf(uint32_t a, uint32_t b, uint32_t c) {
  uint32_t h = a * 374761393u + b * 668265263u + c * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

bool residential(BuildingType t) {
  return t == BuildingType::House || t == BuildingType::Apartment || t == BuildingType::Townhouse;
}

VillagerRole roleFor(const Building &b, const Spot &spot) {
  if (spot.kind == SpotKind::Counter) {
    switch (b.type) {
    case BuildingType::Tower:
    case BuildingType::TrainStation:
    case BuildingType::Terminal:
    case BuildingType::TownHall:
      return VillagerRole::Clerk;
    case BuildingType::Bakery:
      return VillagerRole::Chef;
    case BuildingType::Shop:
      return (b.shop == ShopKind::Cafe || b.shop == ShopKind::Bakery) ? VillagerRole::Chef : VillagerRole::Shopkeeper;
    default:
      return VillagerRole::Shopkeeper;
    }
  }
  switch (b.type) {
  case BuildingType::Tower:
    return VillagerRole::OfficeWorker;
  case BuildingType::School:
    return VillagerRole::Teacher;
  case BuildingType::Smithy:
    return VillagerRole::Smith;
  case BuildingType::Farm:
    return VillagerRole::Farmer;
  case BuildingType::Chapel:
    return VillagerRole::Clergy;
  case BuildingType::TownHall:
    return VillagerRole::Clerk;
  case BuildingType::Hangar:
  case BuildingType::ControlTower:
    return VillagerRole::Pilot;
  default:
    return VillagerRole::Worker;
  }
}

// Model forward is +Z; facing 0 N (-Z), 1 S (+Z), 2 W (-X), 3 E (+X).
float yawFor(int facing) {
  static constexpr float YAW[4] = {3.14159265f, 0.f, -1.5707963f, 1.5707963f};
  return YAW[facing & 3];
}

VillagerPose poseFor(const Building &b, const Spot &spot) {
  switch (spot.kind) {
  case SpotKind::Bed:
    return VillagerPose::Lie;
  case SpotKind::Seat:
    return VillagerPose::Sit;
  case SpotKind::Work:
    return (b.type == BuildingType::Tower || b.type == BuildingType::TownHall ||
            b.type == BuildingType::ControlTower)
               ? VillagerPose::Sit
               : VillagerPose::Stand;
  default:
    return VillagerPose::Stand;
  }
}

glm::vec3 spotPos(const Spot &s) {
  return {static_cast<float>(s.pos.x), static_cast<float>(s.pos.y), static_cast<float>(s.pos.z)};
}
} // namespace

// --- WalkPath ---
void WalkPath::add(glm::vec3 p) {
  if (!points.empty() && glm::length(points.back() - p) < 1e-3f)
    return;
  points.push_back(p);
}
void WalkPath::append(const WalkPath &o) {
  for (const glm::vec3 p : o.points)
    add(p);
  doors.insert(doors.end(), o.doors.begin(), o.doors.end());
}
void WalkPath::finish() {
  cumulative.assign(points.size(), 0.f);
  for (size_t i = 1; i < points.size(); i++) {
    // Height steps of "on the ground" points (negative) don't add length.
    glm::vec3 a = points[i - 1], b = points[i];
    if (a.y < 0.f || b.y < 0.f)
      a.y = b.y = 0.f;
    cumulative[i] = cumulative[i - 1] + glm::length(b - a);
  }
  length = cumulative.empty() ? 0.f : cumulative.back();
}
glm::vec3 WalkPath::at(float distance, glm::vec3 *direction) const {
  if (points.empty())
    return glm::vec3{0.f};
  if (points.size() == 1 || distance <= 0.f) {
    if (direction && points.size() > 1)
      *direction = glm::normalize(points[1] - points[0] + glm::vec3{1e-4f, 0.f, 0.f});
    return points.front();
  }
  if (distance >= length) {
    if (direction)
      *direction = glm::normalize(points.back() - points[points.size() - 2] + glm::vec3{1e-4f, 0.f, 0.f});
    return points.back();
  }
  size_t seg = std::upper_bound(cumulative.begin(), cumulative.end(), distance) - cumulative.begin();
  seg = std::clamp<size_t>(seg, 1, points.size() - 1) - 1;
  const float len = cumulative[seg + 1] - cumulative[seg];
  const float t = len > 0.f ? (distance - cumulative[seg]) / len : 0.f;
  glm::vec3 a = points[seg], b = points[seg + 1];
  if (direction)
    *direction = glm::normalize(glm::vec3{b.x - a.x, 0.f, b.z - a.z} + glm::vec3{1e-4f, 0.f, 0.f});
  if (a.y < 0.f || b.y < 0.f) { // on the ground: the caller resolves the height
    const glm::vec3 p = a + (b - a) * t;
    return {p.x, -1.f, p.z};
  }
  return a + (b - a) * t;
}

// --- Population ---
Population::Population(std::shared_ptr<const Settlement> settlement, TransitNetwork *transitNetwork)
    : s{std::move(settlement)}, transit{transitNetwork} {
  buildStreetGraph();
  const Settlement &st = *s;

  // Residents: one per bed.
  for (size_t bi = 0; bi < st.buildings.size(); bi++) {
    const Building &b = st.buildings[bi];
    for (size_t si = 0; si < b.spots.size(); si++) {
      if (b.spots[si].kind != SpotKind::Bed)
        continue;
      Resident r;
      r.key = hashOf(st.seed, static_cast<uint32_t>(bi), static_cast<uint32_t>(si));
      r.home = static_cast<uint16_t>(bi);
      r.homeSpot = static_cast<uint16_t>(si);
      r.homeXZ = {static_cast<float>(b.door.x), static_cast<float>(b.door.z)};
      r.look = hashOf(r.key, 17, 4);
      r.role = (r.key % 100) < 12 ? VillagerRole::Retired : VillagerRole::Unemployed;
      r.wake = 6.f + static_cast<float>(r.key % 150) / 100.f;
      r.bedtime = 22.f + static_cast<float>((r.key >> 8) % 150) / 100.f;
      r.speed = 2.1f + static_cast<float>((r.key >> 16) % 50) / 100.f; // brisk: game days are short
      people.push_back(r);
    }
  }

  // Jobs: counters first (shops must open), then everything else; each goes to the nearest
  // unemployed resident (grid search).
  struct Job {
    int building, spot;
    bool counter;
  };
  std::vector<Job> jobs;
  for (size_t bi = 0; bi < st.buildings.size(); bi++) {
    const Building &b = st.buildings[bi];
    for (size_t si = 0; si < b.spots.size(); si++) {
      const Spot &sp = b.spots[si];
      if (sp.kind == SpotKind::Counter || (sp.kind == SpotKind::Work && !residential(b.type) && b.type != BuildingType::Shop))
        jobs.push_back({static_cast<int>(bi), static_cast<int>(si), sp.kind == SpotKind::Counter});
    }
  }
  std::stable_sort(jobs.begin(), jobs.end(), [](const Job &a, const Job &b) { return a.counter > b.counter; });
  // Subway station exits (line, sidewalk position) for commuter matching.
  std::vector<std::pair<int, glm::vec2>> stationExits;
  for (size_t line = 0; line < st.subwayAxes.size(); line++)
    for (int k = 0; k < 5; k++) {
      const auto &station = st.stations[line * 5 + k];
      stationExits.push_back({static_cast<int>(line), {static_cast<float>(station.exit.x), static_cast<float>(station.exit.y)}});
    }
  static constexpr int CELL = 64; // static: MSVC won't use a non-captured local in the lambda
  std::map<std::pair<int, int>, std::vector<size_t>> grid;
  auto cellOf = [](glm::vec2 p) {
    return std::pair<int, int>{static_cast<int>(std::floor(p.x / CELL)), static_cast<int>(std::floor(p.y / CELL))};
  };
  for (size_t i = 0; i < people.size(); i++)
    if (people[i].role == VillagerRole::Unemployed)
      grid[cellOf(people[i].homeXZ)].push_back(i);
  for (const Job &job : jobs) {
    const Building &b = st.buildings[static_cast<size_t>(job.building)];
    const glm::vec2 at{static_cast<float>(b.door.x), static_cast<float>(b.door.z)};
    // In cities about a third of the jobs go to someone living across town (they commute by
    // subway); the rest to the nearest neighbour.
    // In cities some jobs near a subway station go to someone living near another station of the
    // same line (they commute by subway); the rest to the nearest neighbour.
    glm::vec2 searchFrom = at;
    int maxRing = 4; // nearest within ~256 blocks (a feasible walk); further jobs stay vacant
    const uint32_t jh = hashOf(st.seed, static_cast<uint32_t>(job.building), static_cast<uint32_t>(job.spot));
    if (st.kind == SettlementKind::City && jh % 100 < 55 && !stationExits.empty()) {
      size_t nearest = SIZE_MAX;
      float nd = 90.f;
      for (size_t e = 0; e < stationExits.size(); e++) {
        const float d = glm::length(stationExits[e].second - at);
        if (d < nd) {
          nd = d;
          nearest = e;
        }
      }
      if (nearest != SIZE_MAX) {
        const int line = stationExits[nearest].first;
        std::vector<size_t> others;
        for (size_t e = 0; e < stationExits.size(); e++)
          if (stationExits[e].first == line && glm::length(stationExits[e].second - stationExits[nearest].second) > 200.f)
            others.push_back(e);
        if (!others.empty()) {
          searchFrom = stationExits[others[(jh >> 8) % others.size()]].second;
          maxRing = 1; // live within ~100 blocks of that station
        }
      }
    }
    const auto [cx, cz] = cellOf(searchFrom);
    size_t found = SIZE_MAX;
    for (int ring = 0; ring <= maxRing && found == SIZE_MAX; ring++) {
      float best = 1e30f;
      for (int dx = -ring; dx <= ring; dx++)
        for (int dz = -ring; dz <= ring; dz++) {
          if (std::max(std::abs(dx), std::abs(dz)) != ring)
            continue;
          auto it = grid.find({cx + dx, cz + dz});
          if (it == grid.end())
            continue;
          for (size_t idx : it->second) {
            const float d = glm::length(people[idx].homeXZ - searchFrom);
            if (people[idx].work < 0 && d < best) {
              best = d;
              found = idx;
            }
          }
        }
    }
    if (found == SIZE_MAX)
      continue;
    Resident &r = people[found];
    r.work = job.building;
    r.workSpot = static_cast<uint16_t>(job.spot);
    r.workXZ = at;
    r.role = roleFor(b, b.spots[static_cast<size_t>(job.spot)]);
    const float jitter = static_cast<float>((r.key >> 4) % 50) / 100.f - 0.25f;
    switch (r.role) {
    case VillagerRole::Farmer:
      r.workStart = 6.5f + jitter;
      r.workEnd = 17.5f;
      break;
    case VillagerRole::Shopkeeper:
    case VillagerRole::Chef:
      r.workStart = 7.75f + jitter * 0.5f;
      r.workEnd = 18.f;
      break;
    case VillagerRole::Teacher:
      r.workStart = 7.9f + jitter * 0.3f;
      r.workEnd = 15.5f;
      break;
    case VillagerRole::Worker:
    case VillagerRole::Smith:
      r.workStart = 7.f + jitter;
      r.workEnd = 15.5f + jitter;
      break;
    default:
      r.workStart = 8.75f + jitter;
      r.workEnd = 17.f + jitter;
      break;
    }
    // Remove from the grid.
    auto &bucket = grid[cellOf(r.homeXZ)];
    bucket.erase(std::remove(bucket.begin(), bucket.end(), found), bucket.end());
  }

  // Leisure: the nearest of a few places people like to go to.
  std::vector<int> leisure;
  for (size_t bi = 0; bi < st.buildings.size(); bi++) {
    const BuildingType t = st.buildings[bi].type;
    if (t == BuildingType::Park || t == BuildingType::Plaza || t == BuildingType::Chapel || t == BuildingType::Cinema ||
        t == BuildingType::Well || (t == BuildingType::Shop && st.buildings[bi].shop == ShopKind::Cafe))
      leisure.push_back(static_cast<int>(bi));
  }
  std::vector<int> shops; // with a counter to buy at
  for (size_t bi = 0; bi < st.buildings.size(); bi++) {
    const Building &b = st.buildings[bi];
    if (b.type == BuildingType::Bakery || b.type == BuildingType::GeneralStore || b.type == BuildingType::Smithy ||
        b.type == BuildingType::Shop || b.type == BuildingType::MarketHall)
      for (const Spot &sp : b.spots)
        if (sp.kind == SpotKind::Counter) {
          shops.push_back(static_cast<int>(bi));
          break;
        }
  }
  for (Resident &r : people) {
    // Lunch: the nearest café, park or plaza within a short walk of work (the hash spreads people
    // over places at similar distances).
    if (r.work >= 0) {
      float bestLunch = 140.f;
      for (int bi : leisure) {
        const BuildingType t = st.buildings[static_cast<size_t>(bi)].type;
        if (t != BuildingType::Park && t != BuildingType::Plaza && t != BuildingType::Shop && t != BuildingType::Well)
          continue;
        const Building &b = st.buildings[static_cast<size_t>(bi)];
        const float d = glm::length(glm::vec2(b.door.x, b.door.z) - r.workXZ) + static_cast<float>((r.key ^ bi) % 41);
        if (d < bestLunch) {
          bestLunch = d;
          r.lunch = bi;
        }
      }
    }
    // Errands: one of the shops within reach of home.
    float bestShop = 260.f;
    for (int bi : shops) {
      const Building &b = st.buildings[static_cast<size_t>(bi)];
      if (static_cast<int>(bi) == r.work)
        continue;
      const float d = glm::length(glm::vec2(b.door.x, b.door.z) - r.homeXZ) + static_cast<float>((r.key * 31u ^ bi) % 120);
      if (d < bestShop) {
        bestShop = d;
        r.errand = bi;
      }
    }
  }
  for (Resident &r : people) {
    float best = 1e30f;
    for (int bi : leisure) {
      const Building &b = st.buildings[static_cast<size_t>(bi)];
      const float d = glm::length(glm::vec2(b.door.x, b.door.z) - r.homeXZ) + static_cast<float>((r.key ^ bi) % 97);
      if (d < best) {
        best = d;
        r.leisure = bi;
      }
    }
  }
  plans.resize(people.size());
}

void Population::buildStreetGraph() {
  const auto &roads = s->roads;
  roadNodes.assign(roads.size(), {});
  std::map<std::pair<int, int>, int> index;
  auto node = [&](int x, int z) {
    auto [it, inserted] = index.try_emplace({x, z}, static_cast<int>(nodes.size()));
    if (inserted)
      nodes.push_back({{static_cast<float>(x), static_cast<float>(z)}, {0.f, 0.f}, {}});
    return it->second;
  };
  auto alongX = [&](const Road &r) { return r.a.y == r.b.y; };
  for (size_t i = 0; i < roads.size(); i++) {
    roadNodes[i].push_back(node(roads[i].a.x, roads[i].a.y));
    roadNodes[i].push_back(node(roads[i].b.x, roads[i].b.y));
  }
  for (size_t i = 0; i < roads.size(); i++)
    for (size_t j = 0; j < roads.size(); j++) {
      if (i == j || !alongX(roads[i]) || alongX(roads[j]))
        continue;
      const Road &rx = roads[i], &rz = roads[j];
      const int x = rz.a.x, z = rx.a.y;
      if (x >= std::min(rx.a.x, rx.b.x) && x <= std::max(rx.a.x, rx.b.x) && z >= std::min(rz.a.y, rz.b.y) &&
          z <= std::max(rz.a.y, rz.b.y)) {
        const int n = node(x, z);
        roadNodes[i].push_back(n);
        roadNodes[j].push_back(n);
      }
    }
  const bool city = s->kind == SettlementKind::City;
  for (size_t i = 0; i < roads.size(); i++) {
    auto &list = roadNodes[i];
    const bool ax = alongX(roads[i]);
    std::sort(list.begin(), list.end(), [&](int a, int b) { return ax ? nodes[a].p.x < nodes[b].p.x : nodes[a].p.y < nodes[b].p.y; });
    list.erase(std::unique(list.begin(), list.end()), list.end());
    const float side = city ? static_cast<float>(roads[i].halfWidth - 1) : 0.f;
    for (size_t k = 0; k < list.size(); k++) {
      StreetNode &n = nodes[static_cast<size_t>(list[k])];
      if (ax)
        n.offset.y = std::max(n.offset.y, side);
      else
        n.offset.x = std::max(n.offset.x, side);
      if (k > 0) {
        const float d = glm::length(nodes[static_cast<size_t>(list[k])].p - nodes[static_cast<size_t>(list[k - 1])].p);
        nodes[static_cast<size_t>(list[k])].edges.push_back({list[k - 1], d});
        nodes[static_cast<size_t>(list[k - 1])].edges.push_back({list[k], d});
      }
    }
  }
}

Population::RoadPoint Population::nearestRoadPoint(glm::vec2 p) const {
  RoadPoint best{-1, p};
  float bestD = 1e30f;
  for (size_t i = 0; i < s->roads.size(); i++) {
    const Road &r = s->roads[i];
    const glm::vec2 a{static_cast<float>(r.a.x), static_cast<float>(r.a.y)}, b{static_cast<float>(r.b.x), static_cast<float>(r.b.y)};
    const glm::vec2 q{std::clamp(p.x, std::min(a.x, b.x), std::max(a.x, b.x)),
                      std::clamp(p.y, std::min(a.y, b.y), std::max(a.y, b.y))};
    const float d = glm::length(q - p);
    if (d < bestD) {
      bestD = d;
      best = {static_cast<int>(i), q};
    }
  }
  return best;
}

float Population::streetHeight() const { return s->kind == SettlementKind::City ? static_cast<float>(s->level + 1) : -1.f; }

glm::vec3 Population::withSidewalk(const RoadPoint &rp) const {
  const Road &r = s->roads[static_cast<size_t>(rp.road)];
  const float side = s->kind == SettlementKind::City ? static_cast<float>(r.halfWidth - 1) : 0.f;
  const bool ax = r.a.y == r.b.y;
  return {rp.p.x + (ax ? 0.f : side), streetHeight(), rp.p.y + (ax ? side : 0.f)};
}

bool Population::streetRoute(glm::vec2 from, glm::vec2 to, WalkPath &out) const {
  const RoadPoint a = nearestRoadPoint(from), b = nearestRoadPoint(to);
  if (a.road < 0 || b.road < 0) {
    out.add({to.x, streetHeight(), to.y});
    return false;
  }
  // Dijkstra over the street graph plus two virtual nodes (start, goal) on their roads.
  const int N = static_cast<int>(nodes.size()), S = N, G = N + 1;
  auto along = [&](int road, glm::vec2 p) {
    const Road &r = s->roads[static_cast<size_t>(road)];
    return r.a.y == r.b.y ? p.x : p.y;
  };
  auto attach = [&](const RoadPoint &rp) {
    std::vector<std::pair<int, float>> e;
    const auto &list = roadNodes[static_cast<size_t>(rp.road)];
    const float t = along(rp.road, rp.p);
    int below = -1, above = -1;
    for (int n : list) {
      const float tn = along(rp.road, nodes[static_cast<size_t>(n)].p);
      if (tn <= t)
        below = n;
      if (tn >= t && above < 0)
        above = n;
    }
    for (int n : {below, above})
      if (n >= 0)
        e.push_back({n, glm::length(nodes[static_cast<size_t>(n)].p - rp.p)});
    return e;
  };
  const auto startEdges = attach(a), goalEdges = attach(b);
  std::vector<float> dist(static_cast<size_t>(N + 2), 1e30f);
  std::vector<int> prev(static_cast<size_t>(N + 2), -1);
  using QE = std::pair<float, int>;
  std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
  dist[static_cast<size_t>(S)] = 0.f;
  q.push({0.f, S});
  while (!q.empty()) {
    const auto [d, u] = q.top();
    q.pop();
    if (d > dist[static_cast<size_t>(u)])
      continue;
    if (u == G)
      break;
    std::vector<std::pair<int, float>> edges;
    if (u == S) {
      edges = startEdges;
      if (a.road == b.road)
        edges.push_back({G, glm::length(a.p - b.p)});
    } else {
      edges = nodes[static_cast<size_t>(u)].edges;
      for (const auto &[n, w] : goalEdges)
        if (n == u)
          edges.push_back({G, w});
    }
    for (const auto &[v, w] : edges) {
      const float nd = d + w;
      if (nd < dist[static_cast<size_t>(v)]) {
        dist[static_cast<size_t>(v)] = nd;
        prev[static_cast<size_t>(v)] = u;
        q.push({nd, v});
      }
    }
  }
  std::vector<int> chain;
  for (int v = G; v >= 0 && v != S; v = prev[static_cast<size_t>(v)])
    chain.push_back(v);
  std::reverse(chain.begin(), chain.end());
  const float h = streetHeight();
  out.add({from.x, h, from.y});
  out.add(withSidewalk(a));
  for (int v : chain) {
    if (v == G)
      break;
    const StreetNode &n = nodes[static_cast<size_t>(v)];
    out.add({n.p.x + n.offset.x, h, n.p.y + n.offset.y});
  }
  out.add(withSidewalk(b));
  out.add({to.x, h, to.y});
  return true;
}

const Population::IndoorGrid &Population::indoorGrid(int building, int storey) const {
  const uint32_t key = (static_cast<uint32_t>(building) << 8) | static_cast<uint32_t>(storey & 0xFF);
  if (auto it = grids.find(key); it != grids.end())
    return it->second;
  const Building &b = s->buildings[static_cast<size_t>(building)];
  IndoorGrid g;
  g.area = b.plot.grown(-1);
  g.feet = buildingStoreyFeet(b, storey);
  g.blocked.assign(static_cast<size_t>(std::max(0, g.area.width())) * static_cast<size_t>(std::max(0, g.area.depth())), 0);
  auto mark = [&g](int x, int z) {
    if (g.area.contains(x, z))
      g.blocked[static_cast<size_t>(x - g.area.x0) * g.area.depth() + (z - g.area.z0)] = 1;
  };
  // Solid blocks at feet or head height block a cell; a hole in the floor (air at the slab)
  // does too.
  auto consider = [&](int x, int h, int z, BlockState state) {
    if ((h == g.feet || h == g.feet + 1) && blockProperties(state).solid)
      mark(x, z);
    else if (h == g.feet - 1 && state == BlockState::AIR)
      mark(x, z);
  };
  if (b.procedural) {
    auto noSpot = [](const Spot &) {};
    cityInterior(*s, b, storey, consider, noSpot);
    if (storey > 0)
      cityInterior(*s, b, storey - 1, consider, noSpot); // its stairs cut the holes in this floor
  } else {
    for (const auto &[pos, state] : b.interior)
      consider(pos.x, pos.y, pos.z, state);
  }
  return grids.emplace(key, std::move(g)).first->second;
}

std::vector<glm::ivec2> Population::indoorPath(const IndoorGrid &grid, glm::ivec2 from, glm::ivec2 to) const {
  if (!grid.area.contains(from.x, from.y) || !grid.area.contains(to.x, to.y))
    return {};
  const int W = grid.area.width(), D = grid.area.depth();
  auto index = [&](glm::ivec2 c) { return static_cast<size_t>(c.x - grid.area.x0) * D + (c.y - grid.area.z0); };
  // The start and goal may be on furniture (a chair, a bed): allowed.
  auto open = [&](glm::ivec2 c) { return c == from || c == to || !grid.isBlocked(c.x, c.y); };
  std::vector<int> prev(static_cast<size_t>(W) * D, -1);
  std::vector<glm::ivec2> queue{from};
  prev[index(from)] = static_cast<int>(index(from));
  static constexpr glm::ivec2 STEPS[8] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
  for (size_t head = 0; head < queue.size(); head++) {
    const glm::ivec2 c = queue[head];
    if (c == to)
      break;
    for (const glm::ivec2 d : STEPS) {
      const glm::ivec2 n = c + d;
      if (!grid.area.contains(n.x, n.y) || prev[index(n)] >= 0 || !open(n))
        continue;
      if (d.x != 0 && d.y != 0 && (!open({c.x + d.x, c.y}) || !open({c.x, c.y + d.y})))
        continue; // no cutting corners past furniture
      prev[index(n)] = static_cast<int>(index(c));
      queue.push_back(n);
    }
  }
  if (prev[index(to)] < 0)
    return {};
  std::vector<glm::ivec2> cells;
  for (size_t i = index(to);; i = static_cast<size_t>(prev[i])) {
    cells.push_back({grid.area.x0 + static_cast<int>(i) / D, grid.area.z0 + static_cast<int>(i) % D});
    if (static_cast<int>(i) == prev[i])
      break;
  }
  std::reverse(cells.begin(), cells.end());
  // Keep only the turns.
  std::vector<glm::ivec2> out;
  for (size_t i = 0; i < cells.size(); i++) {
    if (i > 0 && i + 1 < cells.size() && cells[i] - cells[i - 1] == cells[i + 1] - cells[i])
      continue;
    out.push_back(cells[i]);
  }
  return out;
}

WalkPath Population::indoor(int building, const Spot &spot, bool leaving) const {
  // From the spot to the doorstep (reversed when arriving): through the rooms around the
  // furniture, down the stairs flight by flight, out through the door.
  const Building &b = s->buildings[static_cast<size_t>(building)];
  WalkPath p;
  const float ground = static_cast<float>(b.floor + 1);
  static constexpr int IN_X[4] = {0, 0, 1, -1}, IN_Z[4] = {1, -1, 0, 0};
  const glm::ivec2 inside{b.door.x + IN_X[b.facing & 3], b.door.z + IN_Z[b.facing & 3]};
  const glm::ivec2 out = buildingDoorstep(b);
  const bool walled = b.type != BuildingType::Farm && b.type != BuildingType::Well && b.type != BuildingType::Park &&
                      b.type != BuildingType::Plaza;
  auto addCells = [&p](const std::vector<glm::ivec2> &cells, float feet) {
    for (const glm::ivec2 c : cells)
      p.add({static_cast<float>(c.x), feet, static_cast<float>(c.y)});
  };
  p.add(spotPos(spot));
  const int storey = walled ? buildingStorey(b, spot.pos.y) : -1;
  bool routed = false;
  if (storey >= 0) {
    const glm::ivec2 at{spot.pos.x, spot.pos.z};
    if (storey == 0) {
      const auto cells = indoorPath(indoorGrid(building, 0), at, inside);
      if (!cells.empty()) {
        addCells(cells, ground);
        routed = true;
      }
    } else {
      const std::vector<glm::ivec3> climb = buildingStairClimb(b, 0, storey);
      const auto top = indoorPath(indoorGrid(building, storey), at, {climb.back().x, climb.back().z});
      const auto bottom = indoorPath(indoorGrid(building, 0), {climb.front().x, climb.front().z}, inside);
      if (!top.empty() && !bottom.empty()) {
        addCells(top, static_cast<float>(spot.pos.y));
        for (auto it = climb.rbegin(); it != climb.rend(); ++it)
          p.add(glm::vec3(*it));
        addCells(bottom, ground);
        routed = true;
      }
    }
  }
  if (!routed) {
    // No walls (farm, park) or no way found: straight to the door.
    if (spot.pos.y > b.floor + 1) {
      const glm::ivec2 st = buildingStairs(b);
      p.add({static_cast<float>(st.x), static_cast<float>(spot.pos.y), static_cast<float>(st.y)});
      p.add({static_cast<float>(st.x), ground, static_cast<float>(st.y)});
    }
    p.add({static_cast<float>(inside.x), ground, static_cast<float>(inside.y)});
  }
  p.add({static_cast<float>(b.door.x), ground, static_cast<float>(b.door.z)});
  p.add({static_cast<float>(out.x), s->kind == SettlementKind::City ? ground : -1.f, static_cast<float>(out.y)});
  p.doors.push_back(b.door);
  if (!leaving)
    std::reverse(p.points.begin(), p.points.end());
  return p;
}

std::shared_ptr<const Population::Trip> Population::trip(int from, int to) {
  const uint32_t key = (static_cast<uint32_t>(from) << 16) | static_cast<uint32_t>(to);
  if (auto it = trips.find(key); it != trips.end())
    return it->second;
  auto t = std::make_shared<Trip>();
  const Building &A = s->buildings[static_cast<size_t>(from)], &B = s->buildings[static_cast<size_t>(to)];
  const glm::ivec2 da = buildingDoorstep(A), db = buildingDoorstep(B);
  const glm::vec2 pa{static_cast<float>(da.x), static_cast<float>(da.y)}, pb{static_cast<float>(db.x), static_cast<float>(db.y)};
  streetRoute(pa, pb, t->streets);
  t->streets.finish();

  // Long city trips: the subway, if a line has stations near both ends.
  if (s->kind == SettlementKind::City && t->streets.length > 320.f && s->stations.size() >= 10 && transit) {
    struct Choice {
      float walk = 1e30f;
      int line = -1, from = 0, to = 0;
    } best;
    const glm::ivec2 c = s->centre;
    auto exitOf = [&](int line, int k, int side) {
      const int along = (k - 2) * 256;
      const auto &st = s->stations[static_cast<size_t>(line * 5 + k)];
      const int rise = s->level - st.floor;
      const auto [alongX, offset] = s->subwayAxes[static_cast<size_t>(line)];
      const int a = along + 21 + rise, across = side * 6 + offset;
      return alongX ? glm::vec2{static_cast<float>(c.x + a), static_cast<float>(c.y + across)}
                    : glm::vec2{static_cast<float>(c.x + across), static_cast<float>(c.y + a)};
    };
    for (int line = 0; line < static_cast<int>(s->subwayAxes.size()); line++) {
      int ka = 0, kb = 0;
      float da2 = 1e30f, db2 = 1e30f;
      for (int k = 0; k < 5; k++) {
        const float d1 = glm::length(exitOf(line, k, -1) - pa), d2 = glm::length(exitOf(line, k, -1) - pb);
        if (d1 < da2) {
          da2 = d1;
          ka = k;
        }
        if (d2 < db2) {
          db2 = d2;
          kb = k;
        }
      }
      if (ka != kb && (da2 + db2) * 1.2f < best.walk) {
        best.walk = (da2 + db2) * 1.2f;
        best.line = line;
        best.from = ka;
        best.to = kb;
      }
    }
    if (best.line >= 0 && best.walk + 60.f < t->streets.length) {
      const int line = best.line;
      const bool outbound = best.to > best.from;
      const int side = outbound ? -1 : 1;
      const float dirSign = outbound ? 1.f : -1.f;
      const auto [lineAlongX, lineOffset] = s->subwayAxes[static_cast<size_t>(line)];
      auto world = [&, lineAlongX = lineAlongX, lineOffset = lineOffset](float along, float across, float h) {
        across += static_cast<float>(lineOffset);
        return lineAlongX ? glm::vec3{static_cast<float>(c.x) + along, h, static_cast<float>(c.y) + across}
                          : glm::vec3{static_cast<float>(c.x) + across, h, static_cast<float>(c.y) + along};
      };
      auto platformLeg = [&](int k, bool down, WalkPath &p) {
        const auto &st = s->stations[static_cast<size_t>(line * 5 + k)];
        const float along = static_cast<float>((k - 2) * 256);
        const int rise = s->level - st.floor;
        const float top = static_cast<float>(s->level + 1), platform = static_cast<float>(st.floor + 1);
        std::vector<glm::vec3> pts = {
            world(along + 21.f + static_cast<float>(rise), side * 6.f, top), // sidewalk at the stair top
            world(along + 20.f + static_cast<float>(rise) - 1.f, side * 6.f, top),
            world(along + 20.f, side * 6.f, platform + 1.f), // bottom step
            world(along + 18.f, side * 5.f, platform),
            world(along - dirSign * 12.f, side * 5.f, platform)};
        if (!down)
          std::reverse(pts.begin(), pts.end());
        for (const glm::vec3 q : pts)
          p.add(q);
      };
      Trip sub;
      sub.subway = true;
      sub.routeKey = TransitNetwork::subwayKey(*s, line);
      sub.fromStop = outbound ? best.from : 5 + (4 - best.from);
      sub.toStop = outbound ? best.to : 5 + (4 - best.to);
      const glm::vec2 exitA = exitOf(line, best.from, side), exitB = exitOf(line, best.to, side);
      streetRoute(pa, exitA, sub.streets);
      platformLeg(best.from, true, sub.streets);
      sub.streets.finish();
      sub.waitPoint = sub.streets.points.back();
      platformLeg(best.to, false, sub.afterRide);
      streetRoute(exitB, pb, sub.afterRide);
      sub.afterRide.finish();
      *t = std::move(sub);
    }
  }
  trips[key] = t;
  return t;
}

Population::Segment Population::spotSegment(int building, const Spot &spot, double t0, double t1,
                                            ResidentState::Activity a) const {
  Segment seg;
  seg.kind = Segment::Kind::Spot;
  seg.t0 = t0;
  seg.t1 = t1;
  seg.pos = spotPos(spot);
  seg.yaw = yawFor(spot.facing);
  const Building &b = s->buildings[static_cast<size_t>(building)];
  seg.pose = poseFor(b, spot);
  seg.activity = a;
  if (b.type != BuildingType::Park && b.type != BuildingType::Plaza && b.type != BuildingType::Farm &&
      b.type != BuildingType::Well)
    seg.building = building;
  return seg;
}

double Population::tripDuration(size_t i, int from, const Spot *fromSpot, int to, const Spot *toSpot, double t) {
  // Same legs as addTrip, so departures are timed to arrive on time.
  const Resident &r = people[i];
  const auto tr = trip(from, to);
  WalkPath first;
  if (fromSpot)
    first.append(indoor(from, *fromSpot, true));
  first.append(tr->streets);
  first.finish();
  WalkPath last;
  last.append(tr->afterRide);
  if (toSpot)
    last.append(indoor(to, *toSpot, false));
  last.finish();
  const TransitRoute *route = tr->subway && transit ? transit->route(tr->routeKey) : nullptr;
  if (!route)
    return (first.length + last.length) / r.speed;
  const double atPlatform = t + first.length / r.speed;
  return (route->nextDeparture(atPlatform + 3.0, tr->fromStop) - t) + route->travelTime(tr->fromStop, tr->toStop) +
         route->dwell * 0.4 + last.length / r.speed;
}

double Population::addTrip(size_t i, int from, const Spot *fromSpot, int to, const Spot *toSpot, double t, Plan &plan,
                           ResidentState::Activity activity) {
  const Resident &r = people[i];
  const auto tr = trip(from, to);
  auto walk = std::make_shared<WalkPath>();
  if (fromSpot)
    walk->append(indoor(from, *fromSpot, true));
  walk->append(tr->streets);
  const TransitRoute *route = tr->subway && transit ? transit->route(tr->routeKey) : nullptr;
  if (!tr->subway || !route) {
    if (tr->subway)
      walk->append(tr->afterRide); // no timetable (yet): walk the whole way
    if (toSpot)
      walk->append(indoor(to, *toSpot, false));
    walk->finish();
    Segment seg;
    seg.kind = Segment::Kind::Walk;
    seg.t0 = t;
    seg.t1 = t + walk->length / r.speed;
    seg.path = walk;
    seg.speed = r.speed;
    seg.activity = activity;
    plan.segments.push_back(seg);
    return seg.t1;
  }
  walk->finish();
  Segment w1;
  w1.kind = Segment::Kind::Walk;
  w1.t0 = t;
  w1.t1 = t + walk->length / r.speed;
  w1.path = walk;
  w1.speed = r.speed;
  w1.activity = activity;
  plan.segments.push_back(w1);
  int vehicle = 0;
  const double dep = route->nextDeparture(w1.t1 + 3.0, tr->fromStop, &vehicle);
  const double board = std::max(w1.t1, dep - route->dwell * 0.6);
  Segment wait;
  wait.kind = Segment::Kind::Wait;
  wait.t0 = w1.t1;
  wait.t1 = board;
  wait.pos = tr->waitPoint;
  wait.activity = activity;
  plan.segments.push_back(wait);
  Segment ride;
  ride.kind = Segment::Kind::Ride;
  ride.t0 = board;
  ride.t1 = dep + route->travelTime(tr->fromStop, tr->toStop) + route->dwell * 0.4;
  ride.routeKey = tr->routeKey;
  ride.vehicle = vehicle;
  ride.rideOffset = 2.f + static_cast<float>(r.key % 24);
  ride.rideSide = static_cast<float>(static_cast<int>((r.key >> 5) % 3) - 1) * 0.8f;
  ride.activity = activity;
  plan.segments.push_back(ride);
  auto walk2 = std::make_shared<WalkPath>();
  walk2->append(tr->afterRide);
  if (toSpot)
    walk2->append(indoor(to, *toSpot, false));
  walk2->finish();
  Segment w2;
  w2.kind = Segment::Kind::Walk;
  w2.t0 = ride.t1;
  w2.t1 = ride.t1 + walk2->length / r.speed;
  w2.path = walk2;
  w2.speed = r.speed;
  w2.activity = activity;
  plan.segments.push_back(w2);
  return w2.t1;
}

bool Population::visitSpot(size_t i, int place, int64_t day, uint32_t salt, Spot &out) const {
  const Resident &r = people[i];
  const Building &b = s->buildings[static_cast<size_t>(place)];
  const uint32_t h = hashOf(r.key, static_cast<uint32_t>(day), salt);
  // Shops: stand across a counter from the shopkeeper (a free floor cell in front of it).
  std::vector<const Spot *> counters, seats;
  for (const Spot &sp : b.spots) {
    if (sp.kind == SpotKind::Counter)
      counters.push_back(&sp);
    else if (sp.kind == SpotKind::Seat)
      seats.push_back(&sp);
  }
  const bool shop = b.type != BuildingType::Park && b.type != BuildingType::Plaza && b.type != BuildingType::Well &&
                    !(b.type == BuildingType::Shop && b.shop == ShopKind::Cafe) && b.type != BuildingType::Chapel &&
                    b.type != BuildingType::Cinema;
  if (shop && !counters.empty()) {
    static constexpr int FX[4] = {0, 0, -1, 1}, FZ[4] = {-1, 1, 0, 0};
    const Spot &c = *counters[h % counters.size()];
    const int storey = buildingStorey(b, c.pos.y);
    if (storey < 0)
      return false;
    const IndoorGrid &grid = indoorGrid(place, storey);
    const int side = static_cast<int>((h >> 8) % 3) - 1;
    for (int k = 0; k < 3; k++) {
      const int lateral = ((side + k + 1) % 3) - 1;
      const glm::ivec3 p = c.pos + glm::ivec3{FX[c.facing] * 2 + FZ[c.facing] * lateral, 0, FZ[c.facing] * 2 + FX[c.facing] * lateral};
      if (!grid.isBlocked(p.x, p.z)) {
        out = {p, SpotKind::Work, static_cast<uint8_t>(c.facing ^ 1)};
        return true;
      }
    }
    return false;
  }
  if (!seats.empty()) {
    out = *seats[h % seats.size()];
    return true;
  }
  // Open places: a spot somewhere on the ground.
  const int w = std::max(1, b.plot.width() - 4), d = std::max(1, b.plot.depth() - 4);
  out.pos = {b.plot.x0 + 2 + static_cast<int>(h % static_cast<uint32_t>(w)), b.floor + 1,
             b.plot.z0 + 2 + static_cast<int>((h >> 8) % static_cast<uint32_t>(d))};
  out.kind = SpotKind::Work;
  out.facing = static_cast<uint8_t>((h >> 16) & 3);
  if (s->kind == SettlementKind::Village)
    out.pos.y = -1; // on the ground
  return true;
}

double Population::addVisit(size_t i, int from, const Spot *fromSpot, int place, const Spot &spot, double start,
                            double until, int backTo, const Spot *backSpot, Plan &plan, ResidentState::Activity a) {
  const Resident &r = people[i];
  const double arrive = addTrip(i, from, fromSpot, place, &spot, start, plan, a);
  Segment there = spotSegment(place, spot, arrive, std::max(until, arrive + plan.dayLength * 0.01), a);
  if (spot.kind != SpotKind::Seat)
    there.pose = VillagerPose::Stand;
  plan.segments.push_back(there);
  (void)r;
  return addTrip(i, place, &spot, backTo, backSpot, there.t1, plan, a);
}

void Population::buildPlan(size_t i, double dayStart, double dayLength, int64_t day, Plan &plan) {
  plan.segments.clear();
  plan.day = day;
  plan.dayStart = dayStart;
  plan.dayLength = dayLength;
  const Resident &r = people[i];
  auto T = [&](double hours) { return dayStart + hours / 24.0 * dayLength; };
  const Building &home = s->buildings[r.home];
  const Spot &bed = home.spots[r.homeSpot];
  // Somewhere to sit at home: the nearest seat (or kitchen) to the bed on the same floor.
  const Spot *seat = &bed;
  float bestSeat = 1e30f;
  for (const Spot &sp : home.spots) {
    if (sp.kind == SpotKind::Bed || sp.pos.y != bed.pos.y)
      continue;
    const float d = glm::length(glm::vec3(sp.pos - bed.pos));
    if (d < bestSeat) {
      bestSeat = d;
      seat = &sp;
    }
  }
  const bool weekend = (day % 7 + 7) % 7 >= 5;
  bool works = r.work >= 0 && !weekend;
  double wake = r.wake + (weekend ? 1.5 : 0.0);
  // Long commutes: get up earlier (never before 4:30); too long: work from home today.
  double commute = 0.0;
  if (works) {
    const Building &job = s->buildings[static_cast<size_t>(r.work)];
    commute = tripDuration(i, r.home, seat, r.work, &job.spots[r.workSpot], T(r.workStart) - 600.0);
    const double leaveHour = r.workStart - commute / dayLength * 24.0;
    works = commute < dayLength * 0.35 && leaveHour >= 3.5;
    if (works)
      wake = std::clamp(std::min(wake, leaveHour - 0.4), 3.1, wake);
  }
  plan.segments.push_back(spotSegment(r.home, bed, T(-2.0), T(wake), ResidentState::Activity::Sleeping));
  double t = T(wake);

  if (works) {
    const Building &job = s->buildings[static_cast<size_t>(r.work)];
    const Spot &workSpot = job.spots[r.workSpot];
    const double dur = commute;
    {
      const double leave = std::max(t + dayLength * 0.01, T(r.workStart) - dur);
      plan.segments.push_back(spotSegment(r.home, *seat, t, leave, ResidentState::Activity::Home));
      const double arrive = addTrip(i, r.home, seat, r.work, &workSpot, leave, plan, ResidentState::Activity::Commuting);
      const double end = std::max(arrive + dayLength * 0.05, T(r.workEnd));
      // Lunch break: out to a café, park or plaza nearby on most days (the rest eat at work).
      double at = arrive;
      Spot lunchSpot{};
      const double hourLen = dayLength / 24.0;
      const uint32_t dayKey = static_cast<uint32_t>(day);
      if (r.lunch >= 0 && hashOf(r.key, dayKey, 31) % 10 < 7 && visitSpot(i, r.lunch, day, 32, lunchSpot)) {
        const double lunchStart = T(11.6 + (hashOf(r.key, dayKey, 33) % 1000) / 1000.0 * 1.4);
        const double oneWay = tripDuration(i, r.work, &workSpot, r.lunch, &lunchSpot, lunchStart);
        const double stay = hourLen * 0.5;
        if (oneWay < hourLen * 0.6 && lunchStart > arrive + hourLen * 0.5 && lunchStart + 2.0 * oneWay + stay < end - hourLen) {
          plan.segments.push_back(spotSegment(r.work, workSpot, at, lunchStart, ResidentState::Activity::Working));
          at = addVisit(i, r.work, &workSpot, r.lunch, lunchSpot, lunchStart, lunchStart + oneWay + stay, r.work,
                        &workSpot, plan, ResidentState::Activity::Leisure);
        }
      }
      plan.segments.push_back(spotSegment(r.work, workSpot, at, end, ResidentState::Activity::Working));
      t = addTrip(i, r.work, &workSpot, r.home, seat, end, plan, ResidentState::Activity::Commuting);
    }
  }

  // Daytime errands: the retired and unemployed most days, workers on weekend mornings.
  const double hourLen = dayLength / 24.0;
  const uint32_t dayKey = static_cast<uint32_t>(day);
  if (r.errand >= 0 && (r.work < 0 ? hashOf(r.key, dayKey, 21) % 10 < 7 : (weekend && hashOf(r.key, dayKey, 21) % 2 == 0))) {
    Spot at{};
    if (visitSpot(i, r.errand, day, 22, at)) {
      const double start = std::max(t + hourLen * 0.3, T(9.5 + (hashOf(r.key, dayKey, 23) % 1000) / 1000.0 * (works ? 1.0 : 4.0)));
      const double stay = hourLen * (0.4 + (hashOf(r.key, dayKey, 24) % 100) / 100.0 * 0.8);
      const double oneWay = tripDuration(i, r.home, seat, r.errand, &at, start);
      if (oneWay < hourLen * 3.0 && start + 2.0 * oneWay + stay < T(weekend ? 13.0 : 17.0)) {
        plan.segments.push_back(spotSegment(r.home, *seat, t, start, ResidentState::Activity::Home));
        t = addVisit(i, r.home, seat, r.errand, at, start, start + oneWay + stay, r.home, seat, plan,
                     ResidentState::Activity::Leisure);
      }
    }
  }

  // Leisure: weekends, the unemployed and retired, and some evenings.
  const bool outing = r.leisure >= 0 && (weekend || r.work < 0 || hashOf(r.key, dayKey, 9) % 3 == 0);
  if (outing) {
    Spot at{};
    // Spread the evening: some go out right after dinner, some later.
    const double eveningStart = 18.2 + (hashOf(r.key, dayKey, 25) % 1000) / 1000.0 * 1.6;
    const double start = std::max(t + dayLength * 0.02, T(weekend ? 11.0 + (hashOf(r.key, dayKey, 25) % 1000) / 1000.0 * 3.0
                                                                   : eveningStart));
    const double back = T(weekend ? 16.0 + (hashOf(r.key, dayKey, 26) % 1000) / 1000.0 * 2.0
                                  : 20.2 + (hashOf(r.key, dayKey, 26) % 1000) / 1000.0 * 1.5);
    if (start < back - dayLength * 0.04 && visitSpot(i, r.leisure, day, 3, at)) {
      plan.segments.push_back(spotSegment(r.home, *seat, t, start, ResidentState::Activity::Home));
      t = addVisit(i, r.home, seat, r.leisure, at, start, back, r.home, seat, plan, ResidentState::Activity::Leisure);
    }
  }
  const double bedtime = std::max(t + dayLength * 0.01, T(r.bedtime));
  plan.segments.push_back(spotSegment(r.home, *seat, t, bedtime, ResidentState::Activity::Home));
  plan.segments.push_back(spotSegment(r.home, bed, bedtime, T(26.0), ResidentState::Activity::Sleeping));
}

bool Population::stateAt(size_t i, double now, double dayStart, double dayLength, int64_t day, ResidentState &out,
                         int &planBudget) {
  auto &plan = plans[i];
  // A plan is valid for its day (and day length). It's evaluated on its own timeline: its
  // anchor (the transit time of 0:00 when it was built) plus how far into the day it is now.
  // So a paused or drifting time of day doesn't invalidate plans, and rides stay consistent.
  if (!plan || plan->day != day || std::abs(plan->dayLength - dayLength) > dayLength * 0.01) {
    if (planBudget <= 0)
      return false;
    planBudget--;
    if (!plan)
      plan = std::make_unique<Plan>();
    buildPlan(i, dayStart, dayLength, day, *plan);
  }
  now = plan->dayStart + (now - dayStart);
  const auto &segs = plan->segments;
  const Segment *seg = &segs.back();
  for (const Segment &sg : segs)
    if (now >= sg.t0 && now < sg.t1) {
      seg = &sg;
      break;
    }
  if (now < segs.front().t0)
    seg = &segs.front();
  out = ResidentState{};
  out.activity = seg->activity;
  switch (seg->kind) {
  case Segment::Kind::Spot:
    out.position = seg->pos;
    out.yaw = seg->yaw;
    out.pose = seg->pose;
    out.building = seg->building;
    break;
  case Segment::Kind::Wait:
    out.position = seg->pos;
    out.yaw = 0.f;
    break;
  case Segment::Kind::Walk: {
    glm::vec3 dir{0.f, 0.f, 1.f};
    const float d = static_cast<float>((now - seg->t0) * seg->speed);
    out.position = seg->path->at(d, &dir);
    out.yaw = std::atan2(dir.x, dir.z);
    out.walking = d < seg->path->length;
    for (const glm::ivec3 &door : seg->path->doors)
      if (std::abs(door.x - out.position.x) <= 2.5f && std::abs(door.z - out.position.z) <= 2.5f)
        out.nearbyDoors.push_back(door);
    break;
  }
  case Segment::Kind::Ride: {
    out.riding = true;
    out.routeKey = seg->routeKey;
    out.vehicle = seg->vehicle;
    out.rideOffset = seg->rideOffset;
    out.rideSide = seg->rideSide;
    out.pose = VillagerPose::Sit;
    const TransitRoute *route = transit ? transit->route(seg->routeKey) : nullptr;
    if (route) {
      const VehiclePose vp = TransitNetwork::pose(*route, seg->vehicle, now);
      glm::vec3 dir;
      const glm::vec3 p = route->positionAt(vp.distance - seg->rideOffset, &dir);
      const glm::vec3 side{-dir.z, 0.f, dir.x};
      out.position = p + side * seg->rideSide;
      out.yaw = std::atan2(side.x, side.z);
    }
    break;
  }
  }
  return true;
}

} // namespace lve
