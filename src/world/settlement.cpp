#include "settlement.hpp"

#include "world_generator.hpp"

// std
#include <algorithm>
#include <cmath>

namespace lve {

namespace {
uint32_t mixHash(int x, int y, int z, int seed) {
  uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
               static_cast<uint32_t>(z) * 2246822519u + static_cast<uint32_t>(seed) * 3266489917u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

struct Rng {
  uint32_t s;
  uint32_t next() {
    s = s * 1664525u + 1013904223u;
    return s >> 8;
  }
  int range(int lo, int hi) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1)); }
  float unit() { return static_cast<float>(next() & 0xFFFF) / 65536.f; }
};

int floorDivide(int a, int b) { return static_cast<int>(std::floor(static_cast<double>(a) / b)); }
float smooth(float e0, float e1, float x) {
  const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
  return t * t * (3.f - 2.f * t);
}
int64_t regionKey(int rx, int rz) { return (static_cast<int64_t>(rx) << 32) ^ static_cast<uint32_t>(rz); }

bool villageBiome(Biome b) {
  switch (b) {
  case Biome::Plains:
  case Biome::Savanna:
  case Biome::Desert:
  case Biome::Taiga:
  case Biome::SnowyTundra:
  case Biome::Forest:
  case Biome::BirchForest:
  case Biome::AutumnForest:
    return true;
  default:
    return false;
  }
}

SettlementStyle styleFor(Biome b) {
  switch (b) {
  case Biome::Desert:
    return SettlementStyle::Sandstone;
  case Biome::Savanna:
    return SettlementStyle::Savanna;
  case Biome::Taiga:
    return SettlementStyle::Spruce;
  case Biome::SnowyTundra:
    return SettlementStyle::Snowy;
  default:
    return SettlementStyle::Oak;
  }
}

// Plot sizes (width along the street, depth away from it).
glm::ivec2 plotSize(BuildingType t, Rng &rng) {
  switch (t) {
  case BuildingType::House: {
    static constexpr glm::ivec2 SIZES[] = {{7, 7}, {7, 9}, {9, 7}, {9, 9}, {9, 11}};
    return SIZES[rng.range(0, 4)];
  }
  case BuildingType::Farm:
    return {13, 9};
  case BuildingType::Smithy:
    return {9, 9};
  case BuildingType::Bakery:
    return {9, 7};
  case BuildingType::GeneralStore:
    return {9, 9};
  case BuildingType::Chapel:
    return {9, 13};
  case BuildingType::TownHall:
    return {11, 11};
  case BuildingType::Well:
    return {5, 5};
  default:
    return {7, 7};
  }
}

// --- Interior furnishing (computed at planning time; the stamp places it, villagers use the spots).
struct Furnisher {
  Building &b;
  int wallTop; // height of the top wall block of the ground storey
  // Interior cells of a storey: plot shrunk by the walls.
  int ix0() const { return b.plot.x0 + 1; }
  int ix1() const { return b.plot.x1 - 1; }
  int iz0() const { return b.plot.z0 + 1; }
  int iz1() const { return b.plot.z1 - 1; }
  bool free(int x, int h, int z) const {
    if (x < ix0() || x > ix1() || z < iz0() || z > iz1())
      return false;
    // Keep the cell inside the door and the path to it clear.
    const glm::ivec2 in = inside();
    if (std::abs(x - in.x) + std::abs(z - in.y) <= 1)
      return false;
    for (const auto &[p, s] : b.interior)
      if (p.x == x && p.z == z && (p.y == h || p.y == h - 1 || p.y == h + 1))
        return false;
    return true;
  }
  // Interior cell right behind the door.
  glm::ivec2 inside() const {
    static constexpr int DX[4] = {0, 0, 1, -1}, DZ[4] = {1, -1, 0, 0};
    return {b.door.x + DX[b.facing], b.door.z + DZ[b.facing]};
  }
  void put(int x, int h, int z, BlockState s) { b.interior.push_back({{x, h, z}, s}); }
  void furniture(int x, int h, int z, Furniture kind, int facing) { put(x, h, z, furnitureState(kind, facing)); }
  // Facing that points away from the nearest wall (into the room).
  int awayFromWall(int x, int z) const {
    const int dN = z - iz0(), dS = iz1() - z, dW = x - ix0(), dE = ix1() - x;
    const int m = std::min({dN, dS, dW, dE});
    if (m == dN)
      return 1; // wall at -Z: face +Z
    if (m == dS)
      return 0;
    if (m == dW)
      return 3;
    return 2;
  }
};

// Cells along the interior walls of a storey, in a stable order.
std::vector<glm::ivec2> wallCells(const Furnisher &f) {
  std::vector<glm::ivec2> cells;
  for (int x = f.ix0(); x <= f.ix1(); x++) {
    cells.push_back({x, f.iz0()});
    cells.push_back({x, f.iz1()});
  }
  for (int z = f.iz0() + 1; z <= f.iz1() - 1; z++) {
    cells.push_back({f.ix0(), z});
    cells.push_back({f.ix1(), z});
  }
  return cells;
}

void furnishHouse(Building &b, Rng &rng) {
  Furnisher f{b, b.floor + 4};
  const int h = b.floor + 1;
  auto cells = wallCells(f);
  // Two storeys: a straight stair of full blocks along the -Z interior wall up to the upper floor
  // (floor + 5), with the upper floor cut open above it; bedrooms go upstairs.
  if (b.storeys == 2) {
    for (int i = 0; i < 5; i++)
      f.put(f.ix0() + i, b.floor + 1 + i, f.iz0(), BlockState::PLANKS);
    for (int i = 0; i < 4; i++)
      for (int dz = 0; dz <= 1; dz++)
        f.put(f.ix0() + i, b.floor + 5, f.iz0() + dz, BlockState::AIR);
  }
  const int bedLevel = b.storeys == 2 ? b.floor + 6 : h;
  // Beds: one per resident (1-4), head against a wall.
  const int residents = std::clamp(1 + static_cast<int>((b.plot.width() * b.plot.depth()) / 40) + rng.range(0, 1), 1, 4);
  int beds = 0;
  for (const glm::ivec2 c : cells) {
    if (beds >= residents)
      break;
    const int face = f.awayFromWall(c.x, c.y);
    static constexpr int FX[4] = {0, 0, -1, 1}, FZ[4] = {-1, 1, 0, 0}; // front direction per facing
    const glm::ivec2 foot{c.x + FX[face], c.y + FZ[face]};
    if (!f.free(c.x, bedLevel, c.y) || !f.free(foot.x, bedLevel, foot.y))
      continue;
    if (bedLevel != h && (c.x < f.ix0() + 5 && c.y <= f.iz0() + 1)) // keep the stairwell open
      continue;
    // Bed facing points from head to foot (front of the foot = away from the head).
    f.furniture(c.x, bedLevel, c.y, Furniture::BED_HEAD, face);
    f.furniture(foot.x, bedLevel, foot.y, Furniture::BED_FOOT, face);
    b.spots.push_back({{foot.x, bedLevel, foot.y}, SpotKind::Bed, static_cast<uint8_t>(face)});
    beds++;
  }
  // Kitchen along a wall: counter, stove, fridge, sink.
  const Furniture kitchen[] = {Furniture::KITCHEN_COUNTER, Furniture::STOVE, Furniture::SINK, Furniture::FRIDGE};
  int k = 0;
  for (const glm::ivec2 c : cells) {
    if (k >= 4)
      break;
    if (!f.free(c.x, h, c.y))
      continue;
    f.furniture(c.x, h, c.y, kitchen[k], f.awayFromWall(c.x, c.y));
    if (k == 1) { // the cook stands in front of the stove, facing it
      const int face = f.awayFromWall(c.x, c.y);
      static constexpr int FX[4] = {0, 0, -1, 1}, FZ[4] = {-1, 1, 0, 0};
      b.spots.push_back({{c.x + FX[face], h, c.y + FZ[face]}, SpotKind::Work, static_cast<uint8_t>(face ^ 1)});
    }
    k++;
  }
  // Wardrobe and bookshelf.
  for (const Furniture extra : {Furniture::WARDROBE, Furniture::SOFA}) {
    for (const glm::ivec2 c : cells) {
      if (f.free(c.x, h, c.y)) {
        f.furniture(c.x, h, c.y, extra, f.awayFromWall(c.x, c.y));
        if (extra == Furniture::SOFA)
          b.spots.push_back({{c.x, h, c.y}, SpotKind::Seat, static_cast<uint8_t>(f.awayFromWall(c.x, c.y))});
        break;
      }
    }
  }
  // Dining table with chairs in the middle of the room.
  const int cx = (f.ix0() + f.ix1()) / 2, cz = (f.iz0() + f.iz1()) / 2;
  if (f.free(cx, h, cz)) {
    f.furniture(cx, h, cz, Furniture::TABLE, 0);
    static constexpr int DX[4] = {0, 0, -1, 1}, DZ[4] = {-1, 1, 0, 0};
    static constexpr int FACE_TO_TABLE[4] = {1, 0, 3, 2};
    for (int d = 0; d < 4 && d < residents + 1; d++) {
      const int x = cx + DX[d], z = cz + DZ[d];
      if (f.free(x, h, z)) {
        // A chair's front faces away from its back; the sitter faces the table.
        f.furniture(x, h, z, Furniture::CHAIR, FACE_TO_TABLE[d]);
        b.spots.push_back({{x, h, z}, SpotKind::Seat, static_cast<uint8_t>(FACE_TO_TABLE[d])});
      }
    }
  }
}

void furnishShop(Building &b, Furniture shelf, bool oven) {
  Furnisher f{b, b.floor + 4};
  const int h = b.floor + 1;
  // Counter across the room, two cells in from the door side, with a gap at one end.
  static constexpr int DX[4] = {0, 0, 1, -1}, DZ[4] = {1, -1, 0, 0}; // into the room
  const glm::ivec2 in = f.inside();
  const int depth = 2;
  const glm::ivec2 line{in.x + DX[b.facing] * depth, in.y + DZ[b.facing] * depth};
  const bool alongX = b.facing <= 1;
  const int lo = alongX ? f.ix0() : f.iz0(), hi = alongX ? f.ix1() : f.iz1();
  // Counter faces the customers (towards the door).
  static constexpr int TOWARDS_DOOR[4] = {0, 1, 2, 3};
  const int counterFacing = TOWARDS_DOOR[b.facing];
  for (int t = lo; t <= hi - 1; t++) {
    const int x = alongX ? t : line.x, z = alongX ? line.y : t;
    if (!f.free(x, h, z))
      continue;
    const bool mid = t == (lo + hi) / 2;
    f.furniture(x, h, z, mid ? Furniture::CASH_REGISTER : Furniture::SHOP_COUNTER, counterFacing);
    if (mid) {
      // The shopkeeper stands behind the register.
      b.spots.push_back({{x + DX[b.facing], h, z + DZ[b.facing]}, SpotKind::Counter,
                         static_cast<uint8_t>(counterFacing)});
    }
  }
  // Shelves along the back wall (and the side walls behind the counter).
  for (const glm::ivec2 c : wallCells(f)) {
    const int along = (c.x - in.x) * DX[b.facing] + (c.y - in.y) * DZ[b.facing];
    if (along <= depth || !f.free(c.x, h, c.y))
      continue;
    const int face = f.awayFromWall(c.x, c.y);
    if (oven && along > depth + 1 && (c.x + c.y) % 5 == 0) {
      f.put(c.x, h, c.y, BlockState::FURNACE);
      continue;
    }
    f.furniture(c.x, h, c.y, shelf, face);
  }
}

void furnishTownHall(Building &b) {
  Furnisher f{b, b.floor + 4};
  const int h = b.floor + 1;
  for (int x = f.ix0() + 1; x <= f.ix1() - 1; x += 3) {
    for (int z = f.iz0() + 1; z <= f.iz1() - 1; z += 3) {
      if (!f.free(x, h, z) || !f.free(x, h, z + 1))
        continue;
      f.furniture(x, h, z, Furniture::DESK, 1);
      f.furniture(x, h, z + 1, Furniture::OFFICE_CHAIR, 0);
      b.spots.push_back({{x, h, z + 1}, SpotKind::Work, 0});
    }
  }
  for (const glm::ivec2 c : wallCells(f))
    if (f.free(c.x, h, c.y) && (c.x + c.y) % 2 == 0)
      f.put(c.x, h, c.y, BlockState::BOOKSHELF);
}

void furnishChapel(Building &b) {
  Furnisher f{b, b.floor + 6};
  const int h = b.floor + 1;
  static constexpr int DX[4] = {0, 0, 1, -1}, DZ[4] = {1, -1, 0, 0}; // into the room
  const glm::ivec2 in = f.inside();
  // Altar at the far end, benches in rows facing it.
  const bool alongX = b.facing >= 2;
  const int len = alongX ? b.plot.width() - 2 : b.plot.depth() - 2;
  const glm::ivec2 far{in.x + DX[b.facing] * (len - 1), in.y + DZ[b.facing] * (len - 1)};
  f.put(far.x, h, far.y, BlockState::MARBLE);
  f.put(far.x, h + 1, far.y, BlockState::GOLD_BLOCK);
  b.spots.push_back({{far.x - DX[b.facing], h, far.y - DZ[b.facing]}, SpotKind::Work,
                     static_cast<uint8_t>(b.facing)});
  static constexpr int TOWARDS_DOOR[4] = {0, 1, 2, 3};
  for (int row = 2; row < len - 2; row += 2) {
    const glm::ivec2 c{in.x + DX[b.facing] * row, in.y + DZ[b.facing] * row};
    for (int side : {-2, -1, 1, 2}) {
      const int x = c.x + (alongX ? 0 : side), z = c.y + (alongX ? side : 0);
      if (!f.free(x, h, z))
        continue;
      // Bench backs towards the door; sitters face the altar (away from the door).
      const int face = TOWARDS_DOOR[b.facing] ^ 1;
      f.furniture(x, h, z, Furniture::BENCH, face);
      b.spots.push_back({{x, h, z}, SpotKind::Seat, static_cast<uint8_t>(face)});
    }
  }
}

void furnishSmithy(Building &b) {
  Furnisher f{b, b.floor + 4};
  const int h = b.floor + 1;
  int placed = 0;
  for (const glm::ivec2 c : wallCells(f)) {
    if (!f.free(c.x, h, c.y))
      continue;
    static constexpr BlockState KIT[] = {BlockState::FURNACE, BlockState::FURNACE, BlockState::CRAFTING_TABLE,
                                         BlockState::IRON_BLOCK, BlockState::CHEST};
    if (placed < 5) {
      f.put(c.x, h, c.y, KIT[placed]);
      if (placed == 3) { // the anvil-ish iron block: the smith works in front of it
        const int face = f.awayFromWall(c.x, c.y);
        static constexpr int FX[4] = {0, 0, -1, 1}, FZ[4] = {-1, 1, 0, 0};
        b.spots.push_back({{c.x + FX[face], h, c.y + FZ[face]}, SpotKind::Work, static_cast<uint8_t>(face ^ 1)});
      }
    }
    placed++;
  }
}
} // namespace

const char *buildingTypeName(BuildingType type) {
  static constexpr const char *NAMES[] = {
      "House",  "Farm",        "Smithy",   "Bakery",    "General store", "Chapel",       "Town hall",
      "Well",   "Apartments",  "Townhouse", "Office tower", "Shop",       "Market hall",  "Cinema",
      "School", "Warehouse",   "Factory",  "Park",      "Plaza",         "Train station", "Airport terminal",
      "Hangar", "Control tower"};
  static_assert(std::size(NAMES) == static_cast<size_t>(BuildingType::Count));
  return NAMES[static_cast<int>(type)];
}

void Settlement::buildIndex() {
  gridX0 = bounds.x0;
  gridZ0 = bounds.z0;
  gridW = bounds.width() / CELL + 1;
  gridH = bounds.depth() / CELL + 1;
  cellBuildings.assign(static_cast<size_t>(gridW) * gridH, {});
  cellRoads.assign(static_cast<size_t>(gridW) * gridH, {});
  auto add = [&](std::vector<std::vector<uint16_t>> &cells, const IRect &r, size_t index) {
    for (int cx = std::max(0, (r.x0 - gridX0) / CELL); cx <= std::min(gridW - 1, (r.x1 - gridX0) / CELL); cx++)
      for (int cz = std::max(0, (r.z0 - gridZ0) / CELL); cz <= std::min(gridH - 1, (r.z1 - gridZ0) / CELL); cz++)
        cells[static_cast<size_t>(cx) * gridH + cz].push_back(static_cast<uint16_t>(index));
  };
  for (size_t i = 0; i < buildings.size(); i++)
    add(cellBuildings, buildings[i].plot, i);
  for (size_t i = 0; i < roads.size(); i++)
    add(cellRoads, roads[i].rect(), i);
}

std::shared_ptr<const Settlement> SettlementIndex::villageInRegion(int rx, int rz) const {
  // Per-thread memo of the last few regions (lookups happen per column, from several workers).
  struct Entry {
    const SettlementIndex *index = nullptr;
    int64_t key = 0;
    std::shared_ptr<const Settlement> village;
  };
  thread_local std::array<Entry, 4> recent{};
  thread_local size_t nextSlot = 0;
  const int64_t key = regionKey(rx, rz);
  for (const Entry &e : recent)
    if (e.index == this && e.key == key)
      return e.village;

  std::shared_ptr<const Settlement> village;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (auto it = villages.find(key); it != villages.end())
      village = it->second;
    else {
      village = planVillage(rx, rz); // deterministic, so a racing duplicate plan is harmless
      if (villages.size() > 4096)
        villages.clear();
      villages[key] = village;
    }
  }
  recent[nextSlot] = {this, key, village};
  nextSlot = (nextSlot + 1) % recent.size();
  return village;
}

void SettlementIndex::overlapping(const IRect &area, std::vector<std::shared_ptr<const Settlement>> &out) const {
  out.clear();
  // Cities (only their own region can reach this far).
  {
    const int cx0 = floorDivide(area.x0, CITY_REGION), cx1 = floorDivide(area.x1, CITY_REGION);
    const int cz0 = floorDivide(area.z0, CITY_REGION), cz1 = floorDivide(area.z1, CITY_REGION);
    for (int rx = cx0; rx <= cx1; rx++)
      for (int rz = cz0; rz <= cz1; rz++) {
        const CitySite *site = citySite(rx, rz);
        if (!site)
          continue;
        const IRect reach{site->centre.x - CITY_REACH, site->centre.y - CITY_REACH, site->centre.x + CITY_REACH,
                          site->centre.y + CITY_REACH};
        if (!reach.overlaps(area))
          continue;
        if (auto city = cityInRegion(rx, rz); city && city->bounds.overlaps(area))
          out.push_back(std::move(city));
      }
  }
  const int rx0 = floorDivide(area.x0, VILLAGE_REGION), rx1 = floorDivide(area.x1, VILLAGE_REGION);
  const int rz0 = floorDivide(area.z0, VILLAGE_REGION), rz1 = floorDivide(area.z1, VILLAGE_REGION);
  for (int rx = rx0; rx <= rx1; rx++)
    for (int rz = rz0; rz <= rz1; rz++)
      if (auto v = villageInRegion(rx, rz); v && v->bounds.overlaps(area))
        out.push_back(std::move(v));
}

SettlementGrade SettlementIndex::gradeAt(int x, int z, const TerrainShape &natural) const {
  SettlementGrade g;
  // Cities: the core, airport and stations are flat at street level (natural water stays water:
  // rivers become canals with quays, the sea a waterfront); a 64-block skirt blends back.
  if (const CitySite *site = citySite(floorDivide(x, CITY_REGION), floorDivide(z, CITY_REGION));
      site && std::abs(x - site->centre.x) <= CITY_REACH && std::abs(z - site->centre.y) <= CITY_REACH) {
    const auto city = cityInRegion(floorDivide(x, CITY_REGION), floorDivide(z, CITY_REGION));
    if (city && city->bounds.contains(x, z)) {
      int d = city->core.distance(x, z);
      d = std::min(d, city->airport.width() > 0 ? city->airport.distance(x, z) : d);
      for (const auto &t : city->terminals)
        d = std::min(d, t.platform.distance(x, z));
      g.settled = d <= 8 ? 2 : 0;
      const bool water = natural.baseHeight < SEA_LEVEL - 0.5f || natural.riverness > 0.35f;
      if (!water) {
        g.weight = 1.f - smooth(0.f, 64.f, static_cast<float>(d));
        g.height = static_cast<float>(city->level) + 0.5f;
      }
      return g;
    }
  }
  const auto village = villageInRegion(floorDivide(x, VILLAGE_REGION), floorDivide(z, VILLAGE_REGION));
  if (!village || !village->bounds.contains(x, z))
    return g;
  // Plots are flattened to their floor; the skirt blends back to the natural terrain.
  village->forBuildingsNear(x, z, 8, [&](const Building &b) {
    const int d = b.plot.distance(x, z);
    const float w = 1.f - smooth(2.f, 8.f, static_cast<float>(d));
    if (w > g.weight) {
      g.weight = w;
      g.height = static_cast<float>(b.floor) + 0.5f;
    }
    if (d <= 6)
      g.settled = true;
  });
  if (!g.settled)
    village->forRoadsNear(x, z, 3, [&](const Road &r) {
      if (r.rect().distance(x, z) <= 2)
        g.settled = true;
    });
  return g;
}

std::shared_ptr<const Settlement> SettlementIndex::planVillage(int rx, int rz) const {
  const int seed = generator.getSeed();
  Rng rng{mixHash(rx, 5309, rz, seed)};
  if (rng.unit() > 0.8f)
    return nullptr;
  const int span = VILLAGE_REGION - 2 * VILLAGE_MARGIN;
  const glm::ivec2 centre{rx * VILLAGE_REGION + VILLAGE_MARGIN + rng.range(0, span),
                          rz * VILLAGE_REGION + VILLAGE_MARGIN + rng.range(0, span)};
  const ColumnInfo centreInfo = generator.describeNaturalColumn(centre.x, centre.y);
  if (!villageBiome(centreInfo.biome) || centreInfo.shape.baseHeight < SEA_LEVEL + 3 ||
      centreInfo.shape.baseHeight > 150.f)
    return nullptr;
  // Mostly dry, fairly gentle ground around the centre.
  int wet = 0, samples = 0;
  float lo = 1e9f, hi = -1e9f;
  for (int dx = -96; dx <= 96; dx += 24)
    for (int dz = -96; dz <= 96; dz += 24) {
      const ColumnInfo c = generator.describeNaturalColumn(centre.x + dx, centre.y + dz);
      samples++;
      if (c.shape.baseHeight < SEA_LEVEL + 1 || c.shape.riverness > 0.2f || c.shape.lakeEdge < 4.f) {
        wet++;
        continue;
      }
      lo = std::min(lo, c.shape.baseHeight);
      hi = std::max(hi, c.shape.baseHeight);
    }
  if (wet * 4 > samples || hi - lo > 32.f)
    return nullptr;

  auto village = std::make_shared<Settlement>();
  Settlement &v = *village;
  v.kind = SettlementKind::Village;
  v.style = styleFor(centreInfo.biome);
  v.seed = mixHash(rx, 77, rz, seed);
  v.centre = centre;

  // Natural ground height (rounded) for plot placement; plots need even, dry ground.
  auto natural = [&](int x, int z) { return generator.describeNaturalColumn(x, z); };

  // --- Streets: a main street of 2-4 segments with sideways jogs (so it winds a little), and
  // side lanes branching off at right angles.
  const bool mainAlongX = rng.unit() < 0.5f;
  auto along = [&](int a, int across) { return mainAlongX ? glm::ivec2{a, across} : glm::ivec2{across, a}; };
  const int mainCentreA = mainAlongX ? centre.x : centre.y;
  const int mainAcross0 = mainAlongX ? centre.y : centre.x;
  const int segments = rng.range(2, 4);
  const int segLen = rng.range(34, 52);
  int a = mainCentreA - segments * segLen / 2, across = mainAcross0;
  std::vector<std::pair<glm::ivec2, glm::ivec2>> mainSegs;
  for (int s = 0; s < segments; s++) {
    const glm::ivec2 p0 = along(a, across), p1 = along(a + segLen, across);
    v.roads.push_back({p0, p1, 1});
    mainSegs.push_back({p0, p1});
    a += segLen;
    if (s + 1 < segments) {
      const int jog = rng.range(-6, 6);
      if (jog != 0) {
        v.roads.push_back({along(a, across), along(a, across + jog), 1});
        across += jog;
      }
    }
  }
  const int lanes = rng.range(2, 4);
  for (int l = 0; l < lanes; l++) {
    const auto &[s0, s1] = mainSegs[static_cast<size_t>(rng.range(0, static_cast<int>(mainSegs.size()) - 1))];
    const float t = 0.25f + 0.5f * rng.unit();
    const glm::ivec2 from{s0.x + static_cast<int>((s1.x - s0.x) * t), s0.y + static_cast<int>((s1.y - s0.y) * t)};
    const int dir = rng.unit() < 0.5f ? -1 : 1;
    const int len = rng.range(26, 56);
    const glm::ivec2 to = mainAlongX ? glm::ivec2{from.x, from.y + dir * len} : glm::ivec2{from.x + dir * len, from.y};
    v.roads.push_back({from, to, 1});
  }

  // --- Plots along both sides of every street. A bag of required buildings first, then houses
  // (with a couple of farms).
  std::vector<BuildingType> bag = {BuildingType::Well, BuildingType::TownHall, BuildingType::Smithy,
                                   BuildingType::Bakery, BuildingType::GeneralStore, BuildingType::Chapel,
                                   BuildingType::Farm, BuildingType::Farm};
  const int target = rng.range(14, 28);
  size_t bagIndex = 0;
  auto nextType = [&]() {
    if (bagIndex < bag.size())
      return bag[bagIndex++];
    return rng.unit() < 0.15f ? BuildingType::Farm : BuildingType::House;
  };
  auto plotOk = [&](const IRect &plot, int &floorOut) {
    for (const Road &r : v.roads)
      if (plot.overlaps(r.rect(), 0))
        return false;
    for (const Building &b : v.buildings)
      if (plot.overlaps(b.plot, 2))
        return false;
    float pl = 1e9f, ph = -1e9f, sum = 0.f;
    int n = 0;
    for (int x = plot.x0; x <= plot.x1; x += std::max(1, (plot.width() - 1) / 2))
      for (int z = plot.z0; z <= plot.z1; z += std::max(1, (plot.depth() - 1) / 2)) {
        const ColumnInfo c = natural(x, z);
        if (c.shape.baseHeight < SEA_LEVEL + 1.5f || c.shape.riverness > 0.05f || c.shape.lakeEdge < 6.f ||
            c.shape.amplitude > 9.f)
          return false;
        pl = std::min(pl, c.shape.baseHeight);
        ph = std::max(ph, c.shape.baseHeight);
        sum += c.shape.baseHeight;
        n++;
      }
    if (ph - pl > 5.f)
      return false;
    floorOut = static_cast<int>(std::floor(sum / static_cast<float>(n)));
    return true;
  };

  // Each street side: walk along it and try plots.
  const size_t streetCount = v.roads.size();
  for (size_t ri = 0; ri < streetCount && static_cast<int>(v.buildings.size()) < target; ri++) {
    const Road road = v.roads[ri];
    const bool alongXRoad = road.a.y == road.b.y;
    const int s0 = alongXRoad ? std::min(road.a.x, road.b.x) : std::min(road.a.y, road.b.y);
    const int s1 = alongXRoad ? std::max(road.a.x, road.b.x) : std::max(road.a.y, road.b.y);
    const int line = alongXRoad ? road.a.y : road.a.x;
    if (s1 - s0 < 12)
      continue;
    for (int side : {-1, 1}) {
      int s = s0 + rng.range(1, 4);
      while (s < s1 - 4 && static_cast<int>(v.buildings.size()) < target) {
        const BuildingType type = nextType();
        const glm::ivec2 size = plotSize(type, rng);
        const int w = size.x, d = size.y;
        const int gap = 2; // front yard between the road edge and the wall
        IRect plot;
        int facing;
        if (alongXRoad) {
          const int zNear = side < 0 ? line - road.halfWidth - gap : line + road.halfWidth + gap;
          plot = side < 0 ? IRect{s, zNear - d + 1, s + w - 1, zNear} : IRect{s, zNear, s + w - 1, zNear + d - 1};
          facing = side < 0 ? 1 : 0; // door towards the road
        } else {
          const int xNear = side < 0 ? line - road.halfWidth - gap : line + road.halfWidth + gap;
          plot = side < 0 ? IRect{xNear - d + 1, s, xNear, s + w - 1} : IRect{xNear, s, xNear + d - 1, s + w - 1};
          facing = side < 0 ? 3 : 2;
        }
        int floor = 0;
        if (plotOk(plot, floor)) {
          Building b;
          b.type = type;
          b.plot = plot;
          b.floor = floor;
          b.facing = facing;
          b.seed = rng.next();
          b.storeys = (type == BuildingType::House && w >= 9 && rng.unit() < 0.35f) ? 2 : 1;
          // Door in the middle of the street-side wall.
          const int mx = (plot.x0 + plot.x1) / 2, mz = (plot.z0 + plot.z1) / 2;
          switch (facing) {
          case 0:
            b.door = {mx, floor + 1, plot.z0};
            break;
          case 1:
            b.door = {mx, floor + 1, plot.z1};
            break;
          case 2:
            b.door = {plot.x0, floor + 1, mz};
            break;
          default:
            b.door = {plot.x1, floor + 1, mz};
            break;
          }
          v.buildings.push_back(std::move(b));
          s += w + rng.range(2, 5);
        } else {
          if (bagIndex > 0 && bagIndex <= bag.size() && type == bag[bagIndex - 1])
            bagIndex--; // retry the required building at the next spot
          s += 3;
        }
      }
    }
  }
  if (v.buildings.size() < 8)
    return nullptr; // the ground didn't allow a real village

  // Interiors and spots.
  for (Building &b : v.buildings) {
    Rng brng{b.seed};
    switch (b.type) {
    case BuildingType::House:
      furnishHouse(b, brng);
      break;
    case BuildingType::Bakery:
      furnishShop(b, Furniture::GOODS_SHELF, true);
      break;
    case BuildingType::GeneralStore:
      furnishShop(b, Furniture::GOODS_SHELF, false);
      break;
    case BuildingType::TownHall:
      furnishTownHall(b);
      break;
    case BuildingType::Chapel:
      furnishChapel(b);
      break;
    case BuildingType::Smithy:
      furnishSmithy(b);
      break;
    case BuildingType::Farm:
      // Farmers work the middle of the field.
      b.spots.push_back({{(b.plot.x0 + b.plot.x1) / 2, b.floor + 1, b.plot.z0 + 1}, SpotKind::Work, 1});
      break;
    default:
      break;
    }
  }

  // Street lamps every ~14 blocks along the roads, on alternating sides, where nothing stands.
  for (const Road &r : v.roads) {
    const bool alongXRoad = r.a.y == r.b.y;
    const int s0 = alongXRoad ? std::min(r.a.x, r.b.x) : std::min(r.a.y, r.b.y);
    const int s1 = alongXRoad ? std::max(r.a.x, r.b.x) : std::max(r.a.y, r.b.y);
    int side = 1;
    for (int s = s0 + 4; s <= s1 - 2; s += 14) {
      const int off = (r.halfWidth + 1) * side;
      const glm::ivec2 p = alongXRoad ? glm::ivec2{s, r.a.y + off} : glm::ivec2{r.a.x + off, s};
      bool blocked = false;
      for (const Building &b : v.buildings)
        blocked |= b.plot.grown(1).contains(p.x, p.y);
      for (const Road &o : v.roads)
        blocked |= o.rect().contains(p.x, p.y);
      if (!blocked)
        v.lamps.push_back(p);
      side = -side;
    }
  }

  // Bounds: everything plus the grading skirt.
  IRect b{centre.x, centre.y, centre.x, centre.y};
  auto grow = [&b](const IRect &r) {
    b.x0 = std::min(b.x0, r.x0);
    b.z0 = std::min(b.z0, r.z0);
    b.x1 = std::max(b.x1, r.x1);
    b.z1 = std::max(b.z1, r.z1);
  };
  for (const Building &bd : v.buildings)
    grow(bd.plot);
  for (const Road &r : v.roads)
    grow(r.rect());
  v.bounds = b.grown(10);
  v.buildIndex();
  return village;
}

} // namespace lve
