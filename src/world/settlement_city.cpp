// Cities: siting, layout (street grid, districts, buildings, subway, intercity stations, airport),
// intercity rail planning, and the per-floor procedural interiors of city buildings.

#include "settlement.hpp"

#include "world_generator.hpp"

// std
#include <algorithm>
#include <cmath>

namespace lve {

namespace {
uint32_t hashOf(int x, int y, int z, int seed) {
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
int64_t key(int a, int b) { return (static_cast<int64_t>(a) << 32) ^ static_cast<uint32_t>(b); }

constexpr int AVENUE_STEP = 128;
constexpr int AVENUE_HALF = 6; // 13 wide: 9 of road + 2 of sidewalk each side
constexpr int STREET_HALF = 4; // 9 wide: 5 of road + 2 of sidewalk each side
constexpr int STATION_DEPTH_A = 14; // subway line along x: rail height = level - this
constexpr int STATION_DEPTH_B = 24; // line along z, below the first
constexpr int GROUND_STOREY = 5;    // floor to floor, ground storey of shops/towers/halls
constexpr int UPPER_STOREY = 4;

// Unit direction for a side (0 N -Z, 1 S +Z, 2 W -X, 3 E +X).
glm::ivec2 sideDir(int side) {
  static constexpr glm::ivec2 D[4] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
  return D[side & 3];
}
bool groundStoreyTall(BuildingType t) {
  switch (t) {
  case BuildingType::Tower:
  case BuildingType::Shop:
  case BuildingType::School:
  case BuildingType::TrainStation:
  case BuildingType::Terminal:
    return true;
  default:
    return false;
  }
}
// Single-storey halls with a tall ground floor.
int hallHeight(BuildingType t) {
  switch (t) {
  case BuildingType::MarketHall:
  case BuildingType::Cinema:
  case BuildingType::Warehouse:
  case BuildingType::Factory:
  case BuildingType::TrainStation:
  case BuildingType::Terminal:
    return 9;
  case BuildingType::Hangar:
    return 16;
  default:
    return 0;
  }
}
} // namespace

const char *shopKindName(ShopKind kind) {
  static constexpr const char *NAMES[] = {"None",     "Bakery",  "Butcher",   "Greengrocer", "Toolsmith",
                                          "Armorer",  "Clothing", "Bookstore", "Florist",     "Jeweler",
                                          "Hardware", "Cafe",    "General store"};
  static_assert(std::size(NAMES) == static_cast<size_t>(ShopKind::Count));
  return NAMES[static_cast<int>(kind)];
}

// --- Transit lines ---
float TransitLine::length() const {
  float total = 0.f;
  for (size_t i = 1; i < points.size(); i++)
    total += glm::length(glm::vec2(points[i].x - points[i - 1].x, points[i].z - points[i - 1].z));
  return total;
}

glm::vec3 TransitLine::at(float distance, glm::vec3 *direction) const {
  if (points.empty())
    return glm::vec3{0.f};
  for (size_t i = 1; i < points.size(); i++) {
    const glm::vec3 a = points[i - 1], b = points[i];
    const float len = glm::length(glm::vec2(b.x - a.x, b.z - a.z));
    if (distance <= len || i + 1 == points.size()) {
      const float t = len > 0.f ? std::clamp(distance / len, 0.f, 1.f) : 0.f;
      if (direction)
        *direction = len > 0.f ? glm::normalize(glm::vec3(b.x - a.x, 0.f, b.z - a.z)) : glm::vec3{1.f, 0.f, 0.f};
      return a + (b - a) * t;
    }
    distance -= len;
  }
  return points.back();
}

float RailLine::heightAt(float distance) const {
  if (profile.empty())
    return 0.f;
  const float f = std::clamp(distance / static_cast<float>(RAIL_STEP), 0.f, static_cast<float>(profile.size() - 1));
  const size_t i = static_cast<size_t>(f);
  const float t = f - static_cast<float>(i);
  return i + 1 < profile.size() ? profile[i] + (profile[i + 1] - profile[i]) * t : profile[i];
}

// --- Storeys and procedural interiors ---
int cityStoreyCount(const Building &b) { return std::max(1, b.storeys); }

int cityStoreyBase(const Building &b, int storey) {
  if (storey <= 0)
    return b.floor;
  if (const int hall = hallHeight(b.type); hall > 0)
    return b.floor + hall;
  const int ground = groundStoreyTall(b.type) ? GROUND_STOREY : UPPER_STOREY;
  return b.floor + ground + UPPER_STOREY * (storey - 1);
}

namespace {
// Interior frame of a building: inner rect, door side, and helpers in "door space" (u across the
// door wall, v away from it), so layouts can be written once for every orientation.
struct Frame {
  IRect in; // interior cells (inside the walls)
  int side; // door side
  int w() const { return side <= 1 ? in.width() : in.depth(); }  // along the door wall
  int d() const { return side <= 1 ? in.depth() : in.width(); }  // away from it
  // (u, v) -> world x/z; v = 0 is the row next to the door wall.
  glm::ivec2 world(int u, int v) const {
    switch (side) {
    case 0:
      return {in.x0 + u, in.z0 + v};
    case 1:
      return {in.x1 - u, in.z1 - v};
    case 2:
      return {in.x0 + v, in.z1 - u};
    default:
      return {in.x1 - v, in.z0 + u};
    }
  }
  // Facing (block state facing) for "front towards the door" / "towards the back".
  int towardsDoor() const { return side; }
  int towardsBack() const { return side ^ 1; }
  // Facing pointing along +u.
  int alongU() const {
    static constexpr int F[4] = {3, 2, 0, 1};
    return F[side];
  }
  int againstU() const { return alongU() ^ 1; }
};

Frame frameOf(const Building &b) { return {b.plot.grown(-1), b.facing}; }

struct Emitter {
  const Frame &f;
  int h; // height of the first air cell of the storey (floor + 1)
  const std::function<void(int, int, int, BlockState)> &emit;
  const std::function<void(const Spot &)> &spot;
  void put(int u, int v, BlockState s, int dy = 0) const {
    const glm::ivec2 p = f.world(u, v);
    emit(p.x, h + dy, p.y, s);
  }
  void furn(int u, int v, Furniture k, int facing, int dy = 0) const { put(u, v, furnitureState(k, facing), dy); }
  void addSpot(int u, int v, SpotKind kind, int facing) const {
    const glm::ivec2 p = f.world(u, v);
    spot({{p.x, h, p.y}, kind, static_cast<uint8_t>(facing)});
  }
};

// Stairwell in the back-left corner, 2 rows x (storey height + 1): flights alternate rows so the
// stairs zigzag up every storey. Returns true for cells it occupies (keep furniture out).
bool inStairwell(const Frame &f, int u, int v) { return u <= 6 && v >= f.d() - 2; }

void stairs(const Settlement &, const Building &b, int storey, const Emitter &e) {
  if (storey + 1 >= cityStoreyCount(b))
    return;
  const Frame &f = e.f;
  const int h = cityStoreyBase(b, storey + 1) - cityStoreyBase(b, storey); // rise
  const bool even = storey % 2 == 0;
  const int row = even ? f.d() - 1 : f.d() - 2;
  for (int i = 0; i < h; i++) {
    const int u = even ? 1 + i : h - 1 - i + 1;
    e.put(u, row, BlockState::CONCRETE, i);
    for (int a = 1; a <= 3; a++) // headroom (cuts the slab above where needed)
      e.put(u, row, BlockState::AIR, i + a);
  }
}

void lamps(const Building &b, int storey, const Emitter &e) {
  const Frame &f = e.f;
  const int slab = cityStoreyBase(b, storey + 1) - cityStoreyBase(b, storey) - 1; // relative to h
  for (int u = 3; u < f.w() - 1; u += 6)
    for (int v = 2; v < f.d() - 1; v += 6)
      if (!inStairwell(f, u, v))
        e.put(u, v, BlockState::LAMP_GLOW, slab);
}

void officeFloor(const Emitter &e) {
  const Frame &f = e.f;
  for (int u = 2; u < f.w() - 2; u += 3)
    for (int v = 2; v + 1 < f.d() - 1; v += 4) {
      if (inStairwell(f, u, v) || inStairwell(f, u, v + 1))
        continue;
      e.furn(u, v, Furniture::DESK, f.towardsBack());
      e.furn(u, v, Furniture::COMPUTER, f.towardsBack(), 1);
      e.furn(u, v + 1, Furniture::OFFICE_CHAIR, f.towardsDoor());
      e.addSpot(u, v + 1, SpotKind::Work, f.towardsDoor());
    }
  e.furn(0, 0, Furniture::PLANTER, 0);
  e.furn(f.w() - 1, 0, Furniture::PLANTER, 0);
}

void lobby(const Emitter &e) {
  const Frame &f = e.f;
  const int mid = f.w() / 2;
  for (int u = mid - 2; u <= mid + 2; u++)
    e.furn(u, 3, u == mid ? Furniture::CASH_REGISTER : Furniture::SHOP_COUNTER, f.towardsDoor());
  e.addSpot(mid, 4, SpotKind::Counter, f.towardsDoor());
  for (int v = 1; v < f.d() - 3; v += 2) {
    e.furn(0, v, Furniture::SOFA, f.alongU());
    e.furn(f.w() - 1, v, Furniture::SOFA, f.againstU());
    e.addSpot(0, v, SpotKind::Seat, f.alongU());
  }
  e.furn(1, 0, Furniture::PLANTER, 0);
  e.furn(f.w() - 2, 0, Furniture::PLANTER, 0);
}

// Apartment units 6 wide along the door wall on both sides of a corridor (v = middle).
void apartmentFloor(const Emitter &e, bool groundFloor) {
  const Frame &f = e.f;
  const int corridor = f.d() / 2;
  for (int u = 0; u < f.w(); u++) {
    // Corridor walls with a doorway per unit; partition walls between units.
    for (int side : {-1, 1}) {
      const int wallV = corridor + (side < 0 ? -1 : 1);
      if (wallV <= 0 || wallV >= f.d() - 1)
        continue;
      const bool doorway = u % 6 == 3; // the cell inside it (row vIn) stays free
      if (!doorway && !inStairwell(f, u, wallV))
        for (int dy = 0; dy < 3; dy++)
          e.put(u, wallV, BlockState::PLASTER, dy);
    }
    if (u % 6 == 5)
      for (int v = 0; v < f.d(); v++)
        if (std::abs(v - corridor) > 1 && !inStairwell(f, u, v))
          for (int dy = 0; dy < 3; dy++)
            e.put(u, v, BlockState::PLASTER, dy);
  }
  // Furnish each unit (front units: v < corridor - 1, back units: v > corridor + 1).
  for (int unit = 0; unit * 6 + 4 < f.w(); unit++) {
    const int u0 = unit * 6;
    for (int side : {-1, 1}) {
      if (groundFloor && side < 0 && u0 <= f.w() / 2 && u0 + 6 > f.w() / 2 - 2)
        continue; // entrance hall by the door
      const int vWall = side < 0 ? 0 : f.d() - 1;          // outer wall row
      const int vIn = side < 0 ? corridor - 2 : corridor + 2; // row next to the corridor
      if ((side < 0 && vIn < 1) || (side > 0 && vIn > f.d() - 2))
        continue;
      bool blocked = false;
      for (int u = u0; u < u0 + 5; u++)
        blocked |= inStairwell(f, u, vWall) || inStairwell(f, u, vIn);
      if (blocked)
        continue;
      const int out = side < 0 ? f.towardsDoor() : f.towardsBack(); // facing towards the outer wall
      const int in = out ^ 1;
      // Bed: head against the outer wall.
      e.furn(u0, vWall, Furniture::BED_HEAD, in);
      e.furn(u0, vWall + (side < 0 ? 1 : -1), Furniture::BED_FOOT, in);
      e.addSpot(u0, vWall + (side < 0 ? 1 : -1), SpotKind::Bed, in);
      // Second bed in wide units.
      if (std::abs(vIn - vWall) >= 3) {
        e.furn(u0 + 1, vWall, Furniture::BED_HEAD, in);
        e.furn(u0 + 1, vWall + (side < 0 ? 1 : -1), Furniture::BED_FOOT, in);
        e.addSpot(u0 + 1, vWall + (side < 0 ? 1 : -1), SpotKind::Bed, in);
      }
      e.furn(u0 + 4, vWall, Furniture::KITCHEN_COUNTER, in);
      e.furn(u0 + 3, vWall, Furniture::STOVE, in);
      e.furn(u0 + 4, vIn, Furniture::FRIDGE, f.againstU());
      e.addSpot(u0 + 3, vWall + (side < 0 ? 1 : -1), SpotKind::Work, out);
      e.furn(u0 + 2, vIn, Furniture::TABLE, 0);
      e.furn(u0 + 1, vIn, Furniture::CHAIR, f.alongU());
      e.addSpot(u0 + 1, vIn, SpotKind::Seat, f.alongU());
      e.furn(u0, vIn, Furniture::WARDROBE, f.alongU());
      e.furn(u0 + 4, vWall + (side < 0 ? 1 : -1), Furniture::TV, f.againstU());
    }
  }
}

void shopFloor(const Building &b, const Emitter &e) {
  const Frame &f = e.f;
  if (b.shop == ShopKind::Cafe) {
    for (int u = 1; u < f.w() - 1; u += 3)
      for (int v = 1; v < f.d() - 3; v += 3) {
        if (inStairwell(f, u, v))
          continue;
        e.furn(u, v, Furniture::CAFE_TABLE, 0);
        e.furn(u - 1, v, Furniture::CHAIR, f.alongU());
        e.furn(u + 1, v, Furniture::CHAIR, f.againstU());
        e.addSpot(u - 1, v, SpotKind::Seat, f.alongU());
      }
  }
  // Counter across the room near the back, register in the middle, shopkeeper behind it.
  const int counterV = std::max(2, f.d() - 4);
  for (int u = 1; u < f.w() - 1; u++)
    if (!inStairwell(f, u, counterV))
      e.furn(u, counterV, u == f.w() / 2 ? Furniture::CASH_REGISTER : Furniture::SHOP_COUNTER, f.towardsDoor());
  e.addSpot(f.w() / 2, counterV + 1, SpotKind::Counter, f.towardsDoor());
  if (b.shop != ShopKind::Cafe) {
    // Shelves along the side walls (customers' side).
    for (int v = 1; v < counterV - 1; v++) {
      e.furn(0, v, Furniture::GOODS_SHELF, f.alongU());
      e.furn(f.w() - 1, v, Furniture::GOODS_SHELF, f.againstU());
    }
  }
  // Stock room behind the counter.
  for (int u = 2; u < f.w() - 2; u += 2)
    if (!inStairwell(f, u, f.d() - 1))
      e.put(u, f.d() - 1, BlockState::CARDBOARD_BOX);
}

void hall(const Building &b, const Emitter &e) {
  const Frame &f = e.f;
  switch (b.type) {
  case BuildingType::MarketHall:
    for (int v = 2; v < f.d() - 2; v += 4)
      for (int u = 2; u < f.w() - 2; u += 6) {
        for (int k = 0; k < 4 && u + k < f.w() - 1; k++)
          e.furn(u + k, v, Furniture::SHOP_COUNTER, f.towardsDoor());
        for (int k = 0; k < 4 && u + k < f.w() - 1; k++)
          e.furn(u + k, v + 2, Furniture::GOODS_SHELF, f.towardsDoor());
        e.addSpot(u + 1, v + 1, SpotKind::Counter, f.towardsDoor());
      }
    break;
  case BuildingType::Cinema:
    for (int u = 0; u < f.w(); u++)
      for (int dy = 1; dy < 7; dy++)
        e.put(u, f.d() - 1, BlockState::CONCRETE_BLACK, dy);
    for (int u = 1; u < f.w() - 1; u++)
      e.furn(u, f.d() - 2, Furniture::TV, f.towardsDoor(), 2);
    for (int v = 2; v < f.d() - 5; v += 2)
      for (int u = 1; u < f.w() - 1; u++) {
        if (u == f.w() / 2)
          continue; // aisle
        e.furn(u, v, Furniture::CINEMA_SEAT, f.towardsBack());
        if (u % 3 == 0)
          e.addSpot(u, v, SpotKind::Seat, f.towardsBack());
      }
    break;
  case BuildingType::Warehouse:
    for (int u = 1; u < f.w() - 1; u++)
      for (int v = 2; v < f.d() - 1; v++)
        if (u % 4 != 0 && v % 5 != 0) {
          const int stack = static_cast<int>(hashOf(u, v, 0, static_cast<int>(b.seed)) % 4);
          for (int dy = 0; dy < stack; dy++)
            e.put(u, v, u % 7 == 3 ? BlockState::OIL_DRUM : BlockState::CARDBOARD_BOX, dy);
        }
    e.addSpot(f.w() / 2, 1, SpotKind::Work, f.towardsBack());
    break;
  case BuildingType::Factory:
    for (int u = 2; u < f.w() - 2; u += 4)
      for (int v = 2; v < f.d() - 2; v += 4) {
        e.put(u, v, BlockState::IRON_BLOCK);
        e.put(u, v, BlockState::STEEL, 1);
        e.put(u + 1, v, BlockState::FURNACE);
        e.addSpot(u, v + 1, SpotKind::Work, f.towardsDoor());
      }
    break;
  case BuildingType::TrainStation:
  case BuildingType::Terminal: {
    // Waiting hall: counters by the door, rows of seats, gates towards the back (platforms/gates).
    for (int u = 1; u < f.w() - 1; u += 5) {
      e.furn(u, 2, Furniture::SHOP_COUNTER, f.towardsDoor());
      e.furn(u + 1, 2, Furniture::CASH_REGISTER, f.towardsDoor());
      e.addSpot(u + 1, 3, SpotKind::Counter, f.towardsDoor());
    }
    const Furniture seat = b.type == BuildingType::Terminal ? Furniture::PLANE_SEAT : Furniture::TRAIN_SEAT;
    for (int v = 6; v < f.d() - 4; v += 3)
      for (int u = 2; u < f.w() - 2; u++)
        if (u % 6 != 0) {
          e.furn(u, v, seat, f.towardsDoor());
          if (u % 4 == 1)
            e.addSpot(u, v, SpotKind::Seat, f.towardsDoor());
        }
    for (int u = 1; u < f.w() - 1; u++)
      if (u % 3 != 0)
        e.furn(u, f.d() - 2, Furniture::TICKET_GATE, f.towardsBack());
    break;
  }
  case BuildingType::Hangar:
    e.addSpot(f.w() / 2, f.d() / 2, SpotKind::Work, f.towardsDoor());
    for (int u = 1; u < f.w() - 1; u += 5)
      e.put(u, f.d() - 1, BlockState::OIL_DRUM);
    break;
  default:
    break;
  }
}

void schoolFloor(const Emitter &e) {
  const Frame &f = e.f;
  for (int u = 1; u < f.w() - 1; u++)
    for (int dy = 1; dy < 3; dy++)
      e.put(u, f.d() - 1, BlockState::CONCRETE_GREEN, dy); // blackboard
  e.furn(f.w() / 2, f.d() - 3, Furniture::DESK, f.towardsDoor());
  e.addSpot(f.w() / 2, f.d() - 2, SpotKind::Work, f.towardsDoor());
  for (int v = 2; v < f.d() - 5; v += 2)
    for (int u = 1; u < f.w() - 1; u += 2) {
      if (inStairwell(f, u, v) || inStairwell(f, u, v - 1))
        continue;
      e.furn(u, v, Furniture::DESK, f.towardsDoor());
      e.furn(u, v - 1, Furniture::CHAIR, f.towardsBack());
    }
}

void townhouseFloor(const Building &, int storey, const Emitter &e) {
  const Frame &f = e.f;
  if (storey == 0) {
    e.furn(0, f.d() - 1, Furniture::KITCHEN_COUNTER, f.towardsDoor());
    e.furn(1, f.d() - 1, Furniture::STOVE, f.towardsDoor());
    e.addSpot(1, f.d() - 2, SpotKind::Work, f.towardsBack());
    e.furn(f.w() - 1, f.d() - 1, Furniture::FRIDGE, f.towardsDoor());
    e.furn(f.w() / 2, f.d() / 2, Furniture::TABLE, 0);
    e.furn(f.w() / 2, f.d() / 2 + 1, Furniture::CHAIR, f.towardsDoor());
    e.addSpot(f.w() / 2, f.d() / 2 + 1, SpotKind::Seat, f.towardsDoor());
    e.furn(f.w() - 1, 1, Furniture::SOFA, f.againstU());
    e.furn(0, 1, Furniture::TV, f.alongU());
  } else {
    for (int k = 0; k < 2; k++) {
      const int u = k == 0 ? f.w() - 1 : f.w() - 3;
      e.furn(u, 0, Furniture::BED_HEAD, f.towardsBack());
      e.furn(u, 1, Furniture::BED_FOOT, f.towardsBack());
      e.addSpot(u, 1, SpotKind::Bed, f.towardsBack());
    }
    e.furn(0, 0, Furniture::WARDROBE, f.towardsBack());
    e.furn(f.w() / 2, f.d() - 3, Furniture::BATHTUB, f.towardsDoor());
    e.furn(0, f.d() - 3, Furniture::TOILET, f.alongU());
    e.furn(1, f.d() - 3, Furniture::SINK, f.towardsDoor());
  }
}
} // namespace

glm::ivec2 buildingStairs(const Building &b) {
  if (!b.procedural)
    return {b.plot.x0 + 1, b.plot.z0 + 1}; // village houses: the stair along the -Z wall starts here
  const Frame f = frameOf(b);
  return f.world(1, f.d() - 1);
}

int buildingStoreyFeet(const Building &b, int storey) {
  if (b.procedural)
    return cityStoreyBase(b, storey) + 1;
  return b.floor + 1 + 5 * storey; // villages: 5-block storeys (furnishHouse)
}

int buildingStorey(const Building &b, int feetHeight) {
  const int storeys = b.procedural ? cityStoreyCount(b) : b.storeys;
  for (int k = 0; k < storeys; k++)
    if (buildingStoreyFeet(b, k) == feetHeight)
      return k;
  return -1;
}

std::vector<glm::ivec3> buildingStairClimb(const Building &b, int from, int to) {
  std::vector<glm::ivec3> out;
  if (!b.procedural) {
    // Village houses: one straight flight of 5 steps along the -Z interior wall (furnishHouse).
    const int x0 = b.plot.x0 + 1, z0 = b.plot.z0 + 1;
    out.push_back({x0, b.floor + 1, z0 + 1}); // floor beside the first step
    for (int i = 0; i < 5; i++)
      out.push_back({x0 + i, b.floor + 2 + i, z0});
    out.push_back({x0 + 5, b.floor + 6, z0}); // upper floor after the top step
    return out;
  }
  // Cities: flights alternate between the two back rows of the stairwell (stairs()); step i of
  // the flight from storey s is a block at base(s) + 1 + i, so feet stand at base(s) + 2 + i and
  // the top step is flush with the next floor.
  const Frame f = frameOf(b);
  for (int storey = from; storey < to; storey++) {
    const int base = cityStoreyBase(b, storey);
    const int h = cityStoreyBase(b, storey + 1) - base;
    const bool even = storey % 2 == 0;
    const int row = even ? f.d() - 1 : f.d() - 2;
    auto at = [&](int u, int feet) {
      const glm::ivec2 p = f.world(u, row);
      return glm::ivec3{p.x, feet, p.y};
    };
    out.push_back(at(even ? 0 : h + 1, base + 1)); // floor before the first step
    for (int i = 0; i < h; i++)
      out.push_back(at(even ? 1 + i : h - i, base + 2 + i));
    out.push_back(at(even ? h + 1 : 0, base + h + 1)); // floor after the top step
  }
  return out;
}

glm::ivec2 buildingDoorstep(const Building &b) {
  static constexpr int OUT_X[4] = {0, 0, -1, 1}, OUT_Z[4] = {-1, 1, 0, 0};
  return {b.door.x + OUT_X[b.facing & 3], b.door.z + OUT_Z[b.facing & 3]};
}

void cityInterior(const Settlement &s, const Building &b, int storey,
                  const std::function<void(int, int, int, BlockState)> &emit,
                  const std::function<void(const Spot &)> &spot) {
  const Frame f = frameOf(b);
  if (f.in.width() < 3 || f.in.depth() < 3)
    return;
  const Emitter e{f, cityStoreyBase(b, storey) + 1, emit, spot};
  if (b.type != BuildingType::Hangar && b.type != BuildingType::ControlTower)
    lamps(b, storey, e);
  switch (b.type) {
  case BuildingType::Tower:
    if (storey == 0)
      lobby(e);
    else
      officeFloor(e);
    break;
  case BuildingType::Apartment:
    apartmentFloor(e, storey == 0);
    break;
  case BuildingType::Shop:
    if (storey == 0)
      shopFloor(b, e);
    else
      apartmentFloor(e, false);
    break;
  case BuildingType::School:
    schoolFloor(e);
    break;
  case BuildingType::Townhouse:
    townhouseFloor(b, storey, e);
    break;
  case BuildingType::ControlTower:
    if (storey + 1 == cityStoreyCount(b)) {
      e.furn(1, 1, Furniture::DESK, f.towardsDoor());
      e.furn(1, 1, Furniture::COMPUTER, f.towardsDoor(), 1);
      e.furn(1, 2, Furniture::OFFICE_CHAIR, f.towardsBack());
      e.addSpot(1, 2, SpotKind::Work, f.towardsDoor());
    }
    break;
  default:
    hall(b, e);
    break;
  }
  stairs(s, b, storey, e);
}

// --- Siting ---
const SettlementIndex::CitySite *SettlementIndex::citySite(int rx, int rz) const {
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (auto it = sites.find(key(rx, rz)); it != sites.end())
      return it->second.get();
  }
  std::unique_ptr<CitySite> site;
  [&] {
    const int seed = generator.getSeed();
    Rng rng{hashOf(rx, 9001, rz, seed)};
    if (rng.unit() > 0.6f)
      return;
    const int span = CITY_REGION - 2 * CITY_MARGIN;
    // A few candidate centres; take the first that works.
    for (int attempt = 0; attempt < 4 && !site; attempt++) {
      const glm::ivec2 c{rx * CITY_REGION + CITY_MARGIN + rng.range(0, span),
                         rz * CITY_REGION + CITY_MARGIN + rng.range(0, span)};
      int land = 0, mountains = 0, n = 0;
      std::vector<float> heights;
      for (int dx = -700; dx <= 700; dx += 70)
        for (int dz = -700; dz <= 700; dz += 70) {
          const ColumnInfo info = generator.describeNaturalColumn(c.x + dx, c.y + dz);
          n++;
          if (info.biome == Biome::Mountains)
            mountains++;
          if (info.shape.baseHeight > SEA_LEVEL + 1.f || info.shape.riverness > 0.3f) {
            land++;
            if (info.shape.riverness < 0.3f)
              heights.push_back(info.shape.baseHeight);
          }
        }
      if (land * 100 < n * 85 || mountains * 100 > n * 15 || heights.size() < 50)
        continue;
      std::sort(heights.begin(), heights.end());
      const float median = heights[heights.size() / 2];
      if (heights[heights.size() * 9 / 10] - heights[heights.size() / 10] > 45.f)
        continue;
      site = std::make_unique<CitySite>(CitySite{c, std::clamp(static_cast<int>(median), SEA_LEVEL + 4, 140)});
    }
  }();
  std::lock_guard<std::mutex> lock(mutex);
  auto &slot = sites[key(rx, rz)];
  if (!slot)
    slot = std::move(site);
  return slot.get();
}

std::vector<glm::ivec2> SettlementIndex::cityNeighbours(int rx, int rz) const {
  const CitySite *self = citySite(rx, rz);
  std::vector<glm::ivec2> out;
  if (!self)
    return out;
  std::vector<std::pair<float, glm::ivec2>> found;
  for (int dx = -2; dx <= 2; dx++)
    for (int dz = -2; dz <= 2; dz++) {
      if (dx == 0 && dz == 0)
        continue;
      if (const CitySite *o = citySite(rx + dx, rz + dz))
        found.push_back({glm::length(glm::vec2(o->centre - self->centre)), {rx + dx, rz + dz}});
    }
  std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
    return a.first < b.first || (a.first == b.first && (a.second.x < b.second.x ||
                                                         (a.second.x == b.second.x && a.second.y < b.second.y)));
  });
  for (size_t i = 0; i < found.size() && i < 2; i++)
    out.push_back(found[i].second);
  return out;
}

namespace {
// Side of a city facing another city (dominant axis of the vector between them).
int sideTowards(glm::ivec2 from, glm::ivec2 to) {
  const glm::ivec2 d = to - from;
  if (std::abs(d.x) >= std::abs(d.y))
    return d.x >= 0 ? 3 : 2;
  return d.y >= 0 ? 1 : 0;
}
constexpr int TERMINAL_IN = 12;   // station building starts this far outside the core edge
constexpr int TERMINAL_LEN = 72;  // along the track
constexpr int TERMINAL_HALF = 14; // across the track
// The intercity track leaves the city on its central axis, this far from the centre.
int trackStartOffset() { return SettlementIndex::CITY_HALF + TERMINAL_IN + TERMINAL_LEN + 4; }
} // namespace

std::vector<glm::ivec2> SettlementIndex::cityPartners(int rx, int rz) const {
  std::vector<glm::ivec2> partners;
  if (!citySite(rx, rz))
    return partners;
  partners = cityNeighbours(rx, rz);
  for (int dx = -2; dx <= 2; dx++)
    for (int dz = -2; dz <= 2; dz++) {
      if ((dx == 0 && dz == 0) || !citySite(rx + dx, rz + dz))
        continue;
      const glm::ivec2 o{rx + dx, rz + dz};
      if (std::find(partners.begin(), partners.end(), o) != partners.end())
        continue;
      const auto theirs = cityNeighbours(o.x, o.y);
      if (std::find(theirs.begin(), theirs.end(), glm::ivec2{rx, rz}) != theirs.end())
        partners.push_back(o);
    }
  std::sort(partners.begin(), partners.end(),
            [](glm::ivec2 a, glm::ivec2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
  return partners;
}

int SettlementIndex::railLane(int rx, int rz, glm::ivec2 other) const {
  const CitySite *self = citySite(rx, rz), *o = citySite(other.x, other.y);
  if (!self || !o)
    return 0;
  const int side = sideTowards(self->centre, o->centre);
  int lane = 0;
  for (const glm::ivec2 p : cityPartners(rx, rz)) {
    if (p == other)
      break;
    if (const CitySite *ps = citySite(p.x, p.y); ps && sideTowards(self->centre, ps->centre) == side)
      lane++;
  }
  return std::min(lane, 1);
}

int SettlementIndex::railLanes(int rx, int rz, int side) const {
  const CitySite *self = citySite(rx, rz);
  int n = 0;
  for (const glm::ivec2 p : cityPartners(rx, rz))
    if (const CitySite *ps = citySite(p.x, p.y); self && ps && sideTowards(self->centre, ps->centre) == side)
      n++;
  return std::clamp(n, 1, 2);
}

int SettlementIndex::partnerIndex(int rx, int rz, glm::ivec2 other) const {
  const auto partners = cityPartners(rx, rz);
  const auto it = std::find(partners.begin(), partners.end(), other);
  return it == partners.end() ? 0 : static_cast<int>(it - partners.begin());
}

std::shared_ptr<const RailLine> SettlementIndex::planRail(int ax, int az, int bx, int bz) const {
  const CitySite *A = citySite(ax, az), *B = citySite(bx, bz);
  if (!A || !B)
    return nullptr;
  const int sideA = sideTowards(A->centre, B->centre), sideB = sideTowards(B->centre, A->centre);
  auto acrossOf = [](int side) {
    const glm::ivec2 d = sideDir(side);
    return glm::ivec2{std::abs(d.y), std::abs(d.x)};
  };
  const int laneA = railLane(ax, az, {bx, bz}), laneB = railLane(bx, bz, {ax, az});
  const glm::ivec2 startA = A->centre + sideDir(sideA) * trackStartOffset() +
                            acrossOf(sideA) * (Settlement::RailTerminal::RAIL_LANE_STEP * laneA);
  const glm::ivec2 startB = B->centre + sideDir(sideB) * trackStartOffset() +
                            acrossOf(sideB) * (Settlement::RailTerminal::RAIL_LANE_STEP * laneB);
  auto line = std::make_shared<RailLine>();
  line->line.kind = TransitLine::Kind::Intercity;
  line->line.id = hashOf(ax * 7 + bx, az * 7 + bz, 31, generator.getSeed());
  // Z-shaped route: out along the shared axis to the midpoint, across, and in.
  std::vector<glm::ivec2> pts{startA};
  if (sideA >= 2) { // x axis
    const int mx = (startA.x + startB.x) / 2;
    pts.push_back({mx, startA.y});
    pts.push_back({mx, startB.y});
  } else {
    const int mz = (startA.y + startB.y) / 2;
    pts.push_back({startA.x, mz});
    pts.push_back({startB.x, mz});
  }
  pts.push_back(startB);
  // Height profile: smoothed terrain (water counts as sea level + 4), eased into the cities'
  // street levels (+1: rails sit on ballast at street level), grade-limited.
  std::vector<float> raw;
  float total = 0.f;
  for (size_t i = 1; i < pts.size(); i++)
    total += glm::length(glm::vec2(pts[i] - pts[i - 1]));
  for (size_t i = 0; i < pts.size(); i++)
    line->line.points.push_back({static_cast<float>(pts[i].x), 0.f, static_cast<float>(pts[i].y)});
  const int samples = static_cast<int>(total / RailLine::RAIL_STEP) + 1;
  for (int i = 0; i < samples; i++) {
    const glm::vec3 p = line->line.at(static_cast<float>(i * RailLine::RAIL_STEP));
    const ColumnInfo c = generator.describeNaturalColumn(static_cast<int>(p.x), static_cast<int>(p.z));
    raw.push_back(std::max(c.shape.baseHeight, static_cast<float>(SEA_LEVEL) + 4.f));
  }
  std::vector<float> smooth(raw.size());
  const int window = 12;
  for (int i = 0; i < samples; i++) {
    float sum = 0.f;
    int n = 0;
    for (int k = std::max(0, i - window); k <= std::min(samples - 1, i + window); k++, n++)
      sum += raw[k];
    smooth[i] = sum / static_cast<float>(n);
  }
  const float levelA = static_cast<float>(A->level + 1), levelB = static_cast<float>(B->level + 1);
  for (int i = 0; i < samples; i++) {
    const float dA = static_cast<float>(i * RailLine::RAIL_STEP), dB = total - dA;
    const float wA = 1.f - std::clamp(dA / 500.f, 0.f, 1.f), wB = 1.f - std::clamp(dB / 500.f, 0.f, 1.f);
    smooth[i] = smooth[i] * (1.f - std::max(wA, wB)) + (wA > wB ? levelA : levelB) * std::max(wA, wB);
  }
  // Grade limit (1 in 24) both ways, ends pinned.
  smooth.front() = levelA;
  smooth.back() = levelB;
  const float maxStep = static_cast<float>(RailLine::RAIL_STEP) / 24.f;
  for (int i = 1; i < samples; i++)
    smooth[i] = std::clamp(smooth[i], smooth[i - 1] - maxStep, smooth[i - 1] + maxStep);
  for (int i = samples - 2; i >= 0; i--)
    smooth[i] = std::clamp(smooth[i], smooth[i + 1] - maxStep, smooth[i + 1] + maxStep);
  line->profile = smooth;
  // Point heights and stops (the two stations).
  float acc = 0.f;
  for (size_t i = 0; i < line->line.points.size(); i++) {
    if (i > 0)
      acc += glm::length(glm::vec2(line->line.points[i].x - line->line.points[i - 1].x,
                                   line->line.points[i].z - line->line.points[i - 1].z));
    line->line.points[i].y = line->heightAt(acc);
  }
  line->line.stops = {0.f, total};
  IRect r{pts[0].x, pts[0].y, pts[0].x, pts[0].y};
  for (const glm::ivec2 p : pts) {
    r.x0 = std::min(r.x0, p.x);
    r.z0 = std::min(r.z0, p.y);
    r.x1 = std::max(r.x1, p.x);
    r.z1 = std::max(r.z1, p.y);
  }
  line->bounds = r.grown(8);
  return line;
}

void SettlementIndex::railLines(const IRect &area, std::vector<std::shared_ptr<const RailLine>> &out) const {
  out.clear();
  auto fd = [](int a) { return static_cast<int>(std::floor(static_cast<double>(a) / CITY_REGION)); };
  const int rx0 = fd(area.x0) - 2, rx1 = fd(area.x1) + 2, rz0 = fd(area.z0) - 2, rz1 = fd(area.z1) + 2;
  for (int rx = rx0; rx <= rx1; rx++)
    for (int rz = rz0; rz <= rz1; rz++) {
      if (!citySite(rx, rz))
        continue;
      std::vector<std::shared_ptr<const RailLine>> lines;
      railLinesOfCity(rx, rz, lines);
      for (auto &l : lines)
        if (l->bounds.overlaps(area) && std::find(out.begin(), out.end(), l) == out.end())
          out.push_back(l);
    }
}

void SettlementIndex::railLinesOfCity(int rx, int rz, std::vector<std::shared_ptr<const RailLine>> &out) const {
  out.clear();
  if (!citySite(rx, rz))
    return;
  // Linked if either city picks the other as one of its nearest neighbours.
  for (const glm::ivec2 o : cityPartners(rx, rz)) {
    // Canonical order so both cities share one line object.
    const bool selfFirst = rx < o.x || (rx == o.x && rz < o.y);
    const glm::ivec2 a = selfFirst ? glm::ivec2{rx, rz} : o, b = selfFirst ? o : glm::ivec2{rx, rz};
    const int64_t k = key(a.x * 65536 + a.y, b.x * 65536 + b.y);
    std::shared_ptr<const RailLine> line;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (auto it = rails.find(k); it != rails.end())
        line = it->second;
    }
    if (!line) {
      line = planRail(a.x, a.y, b.x, b.y);
      std::lock_guard<std::mutex> lock(mutex);
      rails[k] = line;
    }
    if (line)
      out.push_back(line);
  }
}

std::shared_ptr<const Settlement> SettlementIndex::cityInRegion(int rx, int rz) const {
  const CitySite *site = citySite(rx, rz);
  if (!site)
    return nullptr;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (auto it = cities.find(key(rx, rz)); it != cities.end())
      return it->second;
  }
  auto city = planCity(rx, rz, *site);
  std::lock_guard<std::mutex> lock(mutex);
  auto &slot = cities[key(rx, rz)];
  if (!slot)
    slot = city;
  return slot;
}

// --- Layout ---
std::shared_ptr<const Settlement> SettlementIndex::planCity(int rx, int rz, const CitySite &site) const {
  const int seed = generator.getSeed();
  auto city = std::make_shared<Settlement>();
  Settlement &s = *city;
  s.kind = SettlementKind::City;
  s.seed = hashOf(rx, 4040, rz, seed);
  s.centre = site.centre;
  s.level = site.level;
  const glm::ivec2 c = site.centre;
  const int L = site.level;
  s.core = {c.x - CITY_HALF, c.y - CITY_HALF, c.x + CITY_HALF, c.y + CITY_HALF};
  Rng rng{s.seed};

  // Which sides have intercity stations (towards neighbours); the airport takes a free side and
  // industry the side opposite it.
  std::vector<int> stationSides;
  for (const glm::ivec2 o : cityNeighbours(rx, rz)) {
    if (const CitySite *other = citySite(o.x, o.y)) {
      const int side = sideTowards(c, other->centre);
      if (std::find(stationSides.begin(), stationSides.end(), side) == stationSides.end())
        stationSides.push_back(side);
    }
  }
  // Partners that picked us also get a station.
  for (int dx = -2; dx <= 2; dx++)
    for (int dz = -2; dz <= 2; dz++) {
      if (dx == 0 && dz == 0)
        continue;
      const CitySite *o = citySite(rx + dx, rz + dz);
      if (!o)
        continue;
      const auto theirs = cityNeighbours(rx + dx, rz + dz);
      if (std::find(theirs.begin(), theirs.end(), glm::ivec2{rx, rz}) != theirs.end()) {
        const int side = sideTowards(c, o->centre);
        if (std::find(stationSides.begin(), stationSides.end(), side) == stationSides.end())
          stationSides.push_back(side);
      }
    }
  int airportSide = 1;
  for (int side : {1, 0, 3, 2})
    if (std::find(stationSides.begin(), stationSides.end(), side) == stationSides.end()) {
      airportSide = side;
      break;
    }
  const int industrySide = airportSide ^ 1;

  // --- Street grid: avenues every 128, two streets between.
  std::vector<std::pair<int, int>> lines; // offset from centre, half width
  for (int i = -4; i <= 4; i++) {
    lines.push_back({i * AVENUE_STEP, AVENUE_HALF});
    if (i < 4) {
      lines.push_back({i * AVENUE_STEP + 43, STREET_HALF});
      lines.push_back({i * AVENUE_STEP + 85, STREET_HALF});
    }
  }
  // --- Merged blocks: inside each avenue cell (3x3 blocks), some neighbouring blocks are joined
  // into one bigger lot (parks, squares, big buildings) and the streets between them dropped.
  // Avenues are never dropped (subway lines and stations run under them). The choice is a pure
  // function of the city seed and the cell, so it varies from cell to cell and city to city.
  const int nb = static_cast<int>(lines.size()) - 1; // blocks per axis (3 per avenue cell)
  std::vector<int> group(static_cast<size_t>(nb * nb));
  for (int i = 0; i < nb * nb; i++)
    group[static_cast<size_t>(i)] = i; // block (ix, iz) = ix * nb + iz; a group is named by its first block
  auto groupOf = [&](int ix, int iz) { return group[static_cast<size_t>(ix * nb + iz)]; };
  auto blockOffset = [&](int i) { // block centre offset from the city centre (same for x and z)
    return (lines[static_cast<size_t>(i)].first + lines[static_cast<size_t>(i) + 1].first) / 2;
  };
  auto centralParkBlock = [&](int ix, int iz) {
    const int bx = blockOffset(ix), bz = blockOffset(iz);
    return bx > AVENUE_STEP && bx < 2 * AVENUE_STEP && bz < -AVENUE_STEP && bz > -2 * AVENUE_STEP;
  };
  for (int ax = 0; ax * 3 < nb; ax++)
    for (int az = 0; az * 3 < nb; az++) {
      Rng mr{hashOf(ax, 6161, az, static_cast<int>(s.seed))};
      std::vector<IRect> merges; // in local block coordinates 0..2
      if (centralParkBlock(ax * 3 + 1, az * 3 + 1)) {
        merges.push_back({0, 0, 2, 2}); // the central park is one big park
      } else {
        const float roll = mr.unit();
        const bool alongX = mr.unit() < 0.5f;
        auto oriented = [&](int w, int d) { // w x d blocks at a random place in the cell
          if (!alongX)
            std::swap(w, d);
          const int x0 = mr.range(0, 3 - w), z0 = mr.range(0, 3 - d);
          return IRect{x0, z0, x0 + w - 1, z0 + d - 1};
        };
        if (roll < 0.04f) {
          merges.push_back({0, 0, 2, 2});
        } else if (roll < 0.11f) {
          merges.push_back(oriented(3, 2));
        } else if (roll < 0.22f) {
          merges.push_back(oriented(2, 2));
        } else if (roll < 0.31f) {
          merges.push_back(oriented(3, 1));
        } else if (roll < 0.50f) {
          merges.push_back(oriented(2, 1));
          if (mr.unit() < 0.35f) // sometimes a second pair elsewhere in the cell
            merges.push_back(mr.unit() < 0.5f ? oriented(2, 1) : oriented(1, 2));
        }
      }
      for (const IRect &m : merges) {
        bool free = true;
        for (int ix = m.x0; ix <= m.x1; ix++)
          for (int iz = m.z0; iz <= m.z1; iz++)
            free &= groupOf(ax * 3 + ix, az * 3 + iz) == (ax * 3 + ix) * nb + az * 3 + iz;
        if (!free)
          continue;
        const int root = (ax * 3 + m.x0) * nb + az * 3 + m.z0;
        for (int ix = m.x0; ix <= m.x1; ix++)
          for (int iz = m.z0; iz <= m.z1; iz++)
            group[static_cast<size_t>((ax * 3 + ix) * nb + az * 3 + iz)] = root;
      }
    }

  // Roads: avenues run the whole core; streets are split into segments between crossings and
  // skip the stretches between two blocks of the same group.
  for (int l = 0; l <= nb; l++) {
    const auto [off, hw] = lines[static_cast<size_t>(l)];
    const RoadKind kind = hw == AVENUE_HALF ? RoadKind::Avenue : RoadKind::Street;
    if (kind == RoadKind::Avenue || l == 0 || l == nb) {
      s.roads.push_back({{c.x + off, c.y - CITY_HALF}, {c.x + off, c.y + CITY_HALF}, hw, kind, L});
      s.roads.push_back({{c.x - CITY_HALF, c.y + off}, {c.x + CITY_HALF, c.y + off}, hw, kind, L});
      continue;
    }
    for (bool alongZ : {true, false}) {
      // The road at line l separates blocks l - 1 and l across it; span i runs beside block row i.
      int start = 0;
      bool open = false;
      for (int i = 0; i <= nb; i++) {
        const bool keep = i < nb && (alongZ ? groupOf(l - 1, i) != groupOf(l, i) : groupOf(i, l - 1) != groupOf(i, l));
        if (keep && !open) {
          start = i;
          open = true;
        } else if (!keep && open) {
          open = false;
          const int a = start == 0 ? -CITY_HALF : lines[static_cast<size_t>(start)].first;
          const int b = i == nb ? CITY_HALF : lines[static_cast<size_t>(i)].first;
          if (alongZ)
            s.roads.push_back({{c.x + off, c.y + a}, {c.x + off, c.y + b}, hw, kind, L});
          else
            s.roads.push_back({{c.x + a, c.y + off}, {c.x + b, c.y + off}, hw, kind, L});
        }
      }
    }
  }

  // Natural-water test for a rect (blocks on rivers/sea become waterfront parks).
  auto wet = [&](const IRect &r) {
    for (int x = r.x0; x <= r.x1; x += std::max(1, r.width() / 3))
      for (int z = r.z0; z <= r.z1; z += std::max(1, r.depth() / 3)) {
        const ColumnInfo info = generator.describeNaturalColumn(x, z);
        if (info.shape.baseHeight < SEA_LEVEL || info.shape.riverness > 0.3f)
          return true;
      }
    return false;
  };

  // --- City blocks and their buildings.
  ShopKind nextShop = ShopKind::Bakery;
  auto takeShop = [&]() {
    const ShopKind k = nextShop;
    nextShop = static_cast<ShopKind>(static_cast<int>(nextShop) % (static_cast<int>(ShopKind::Count) - 1) + 1);
    return k;
  };
  auto addBuilding = [&](BuildingType type, IRect plot, int facing, int storeys, ShopKind shop = ShopKind::None) {
    Building b;
    b.type = type;
    b.shop = shop;
    b.plot = plot;
    b.floor = L;
    b.facing = facing;
    b.storeys = storeys;
    b.seed = rng.next();
    b.procedural = true;
    const int mx = (plot.x0 + plot.x1) / 2, mz = (plot.z0 + plot.z1) / 2;
    switch (facing) {
    case 0:
      b.door = {mx, L + 1, plot.z0};
      break;
    case 1:
      b.door = {mx, L + 1, plot.z1};
      break;
    case 2:
      b.door = {plot.x0, L + 1, mz};
      break;
    default:
      b.door = {plot.x1, L + 1, mz};
      break;
    }
    b.height = cityStoreyBase(b, storeys);
    s.buildings.push_back(std::move(b));
  };

  auto plazaBlock = [&](int ix, int iz) {
    const int bx = blockOffset(ix), bz = blockOffset(iz);
    return bx > 0 && bx < 40 && bz > 0 && bz < 40;
  };
  for (int ix = 0; ix < nb; ix++) {
    for (int iz = 0; iz < nb; iz++) {
      const int root = ix * nb + iz;
      if (groupOf(ix, iz) != root)
        continue; // part of a merged lot planned at its first block
      // The group's extent (a rectangle of blocks starting here).
      int ix1 = ix, iz1 = iz;
      while (ix1 + 1 < nb && groupOf(ix1 + 1, iz) == root)
        ix1++;
      while (iz1 + 1 < nb && groupOf(ix, iz1 + 1) == root)
        iz1++;
      const bool merged = ix1 > ix || iz1 > iz;
      const int blocks = (ix1 - ix + 1) * (iz1 - iz + 1);
      const IRect block{c.x + lines[ix].first + lines[ix].second + 1, c.y + lines[iz].first + lines[iz].second + 1,
                        c.x + lines[ix1 + 1].first - lines[ix1 + 1].second - 1,
                        c.y + lines[iz1 + 1].first - lines[iz1 + 1].second - 1};
      const int bx = (block.x0 + block.x1) / 2 - c.x, bz = (block.z0 + block.z1) / 2 - c.y;
      const uint32_t h = hashOf(block.x0, 11, block.z0, seed);
      const float jitter = (static_cast<float>(h % 1000) / 1000.f - 0.5f) * 0.12f;
      const float r = static_cast<float>(std::max(std::abs(bx), std::abs(bz))) / CITY_HALF + jitter;
      const IRect lot = block.grown(-1);
      // Door towards the avenue/street on the block's longer side nearest the centre.
      const int facingToCentre = std::abs(bx) > std::abs(bz) ? (bx > 0 ? 2 : 3) : (bz > 0 ? 0 : 1);
      bool plaza = false, centralPark = false;
      for (int x = ix; x <= ix1; x++)
        for (int z = iz; z <= iz1; z++) {
          plaza |= plazaBlock(x, z);
          centralPark |= centralParkBlock(x, z);
        }
      // Central plaza, central park, water.
      if (plaza) {
        addBuilding(BuildingType::Plaza, lot, facingToCentre, 1);
        continue;
      }
      if (centralPark) {
        addBuilding(BuildingType::Park, lot, facingToCentre, 1);
        continue;
      }
      if (wet(block)) {
        addBuilding(BuildingType::Park, lot, facingToCentre, 1);
        continue;
      }
      const glm::ivec2 toIndustry = sideDir(industrySide);
      const float industryCoord = static_cast<float>(bx * toIndustry.x + bz * toIndustry.y) / CITY_HALF;
      const float industryLateral = static_cast<float>(std::abs(bx * toIndustry.y + bz * toIndustry.x)) / CITY_HALF;
      const bool industry = r >= 0.5f && industryCoord > 0.72f && industryLateral < 0.5f;
      if (merged) {
        // Merged lots: mostly parks and squares, some big buildings for their district.
        const uint32_t pick = (h >> 10) % 100;
        BuildingType type = BuildingType::Park;
        if (industry) {
          type = pick < 70 ? BuildingType::Warehouse : (pick < 90 ? BuildingType::Factory : BuildingType::Park);
        } else if (r < 0.25f) {
          type = blocks >= 4 ? (pick < 55 ? BuildingType::Park : BuildingType::Plaza)
                             : (pick < 40 ? BuildingType::Tower : (pick < 70 ? BuildingType::Plaza : BuildingType::Park));
        } else if (r < 0.5f) {
          type = pick < 45 ? BuildingType::Park
                           : (pick < 65 ? BuildingType::Plaza
                                        : (pick < 85 || blocks >= 4 ? BuildingType::MarketHall : BuildingType::Cinema));
        } else {
          type = pick < 70 ? BuildingType::Park : (pick < 88 ? BuildingType::School : BuildingType::Apartment);
        }
        switch (type) {
        case BuildingType::Tower: {
          const int maxStoreys = std::min(27, (236 - L - GROUND_STOREY) / UPPER_STOREY);
          const int storeys = std::clamp(static_cast<int>(maxStoreys * (1.f - r * 2.2f)) - static_cast<int>(h % 4), 10, maxStoreys);
          addBuilding(BuildingType::Tower, lot.grown(-2), facingToCentre, storeys);
          break;
        }
        case BuildingType::School:
          addBuilding(BuildingType::School, lot.grown(-3), facingToCentre, 3);
          break;
        case BuildingType::MarketHall:
          addBuilding(BuildingType::MarketHall, lot.grown(-1), facingToCentre, 1, ShopKind::Greengrocer);
          break;
        case BuildingType::Apartment: {
          // A long apartment slab along the lot's length, with a garden beside it.
          const bool longX = lot.width() >= lot.depth();
          const IRect slab = longX ? IRect{lot.x0, lot.z0, lot.x1, lot.z0 + 15} : IRect{lot.x0, lot.z0, lot.x0 + 15, lot.z1};
          addBuilding(BuildingType::Apartment, slab, longX ? 0 : 2, 5 + static_cast<int>(h % 4));
          addBuilding(BuildingType::Park, longX ? IRect{lot.x0, lot.z0 + 17, lot.x1, lot.z1} : IRect{lot.x0 + 17, lot.z0, lot.x1, lot.z1},
                      facingToCentre, 1);
          break;
        }
        default:
          addBuilding(type, lot, facingToCentre, 1);
          break;
        }
        continue;
      }
      if (r < 0.25f) {
        // Downtown: one tower per block, taller towards the centre.
        const int maxStoreys = std::min(27, (236 - L - GROUND_STOREY) / UPPER_STOREY);
        const int storeys = std::clamp(static_cast<int>(maxStoreys * (1.f - r * 2.2f)) - static_cast<int>(h % 6), 9, maxStoreys);
        addBuilding(BuildingType::Tower, lot.grown(-1), facingToCentre, storeys);
      } else if (r < 0.5f) {
        if (h % 100 < 6) {
          addBuilding(BuildingType::MarketHall, lot, facingToCentre, 1, ShopKind::Greengrocer);
        } else if (h % 100 < 10) {
          addBuilding(BuildingType::Cinema, lot, facingToCentre, 1);
        } else {
          // Four corner shops with apartments above.
          const int mx = (lot.x0 + lot.x1) / 2, mz = (lot.z0 + lot.z1) / 2;
          const IRect q[4] = {{lot.x0, lot.z0, mx - 1, mz - 1}, {mx + 1, lot.z0, lot.x1, mz - 1},
                              {lot.x0, mz + 1, mx - 1, lot.z1}, {mx + 1, mz + 1, lot.x1, lot.z1}};
          const int facings[4] = {0, 0, 1, 1};
          for (int k = 0; k < 4; k++)
            addBuilding(BuildingType::Shop, q[k], facings[k], 2 + static_cast<int>((h >> (k * 3)) % 3), takeShop());
        }
      } else if (industryCoord > 0.72f && industryLateral < 0.5f) {
        addBuilding(h % 3 == 0 ? BuildingType::Factory : BuildingType::Warehouse, lot, facingToCentre, 1);
      } else if (h % 100 < 4) {
        addBuilding(BuildingType::Park, lot, facingToCentre, 1);
      } else if (h % 100 < 10) {
        addBuilding(BuildingType::School, lot.grown(-1), facingToCentre, 2);
      } else if (r < 0.78f) {
        // Two apartment blocks.
        const bool splitX = lot.width() >= lot.depth();
        const int m = splitX ? (lot.x0 + lot.x1) / 2 : (lot.z0 + lot.z1) / 2;
        const IRect a = splitX ? IRect{lot.x0, lot.z0, m - 1, lot.z1} : IRect{lot.x0, lot.z0, lot.x1, m - 1};
        const IRect b = splitX ? IRect{m + 1, lot.z0, lot.x1, lot.z1} : IRect{lot.x0, m + 1, lot.x1, lot.z1};
        const int storeys = 4 + static_cast<int>(h % 5);
        addBuilding(BuildingType::Apartment, a, splitX ? 2 : 0, storeys);
        addBuilding(BuildingType::Apartment, b, splitX ? 3 : 1, storeys);
      } else {
        // Terraced houses along the two sides facing the streets, gardens behind.
        for (int side : {0, 1}) {
          const int depth = 11;
          for (int x = lot.x0; x + 6 <= lot.x1; x += 8) {
            const IRect plot = side == 0 ? IRect{x, lot.z0, x + 6, lot.z0 + depth - 1}
                                         : IRect{x, lot.z1 - depth + 1, x + 6, lot.z1};
            addBuilding(BuildingType::Townhouse, plot, side == 0 ? 0 : 1, 2 + static_cast<int>((h >> x % 7) % 2));
          }
        }
      }
    }
  }

  // --- Subway: line A along x (z = centre), line B along z (x = centre), both directions on two
  // tracks (offset +-2), stations every 256 with stairs up to the avenue's sidewalks.
  // Three lines each way under the avenues at -256, 0, +256: a station every 256 blocks in both
  // directions. Lines along x sit 10 blocks above those along z, so crossings never collide.
  for (int lineIndex = 0; lineIndex < 6; lineIndex++) {
    const bool alongX = lineIndex % 2 == 0;
    const int lineOffset = (lineIndex / 2 - 1) * 2 * AVENUE_STEP;
    s.subwayAxes.push_back({alongX, lineOffset});
    const int rail = L - (alongX ? STATION_DEPTH_A : STATION_DEPTH_B);
    TransitLine t;
    t.kind = TransitLine::Kind::Subway;
    t.id = s.seed + static_cast<uint32_t>(lineIndex);
    auto P = [&](int along, int across) {
      across += lineOffset;
      return alongX ? glm::vec3{static_cast<float>(c.x + along), static_cast<float>(rail), static_cast<float>(c.y + across)}
                    : glm::vec3{static_cast<float>(c.x + across), static_cast<float>(rail), static_cast<float>(c.y + along)};
    };
    // A loop: out on track -2, across at the far end, back on track +2.
    const int end = 4 * AVENUE_STEP;
    t.points = {P(-end, -2), P(end, -2), P(end, 2), P(-end, 2), P(-end, -2)};
    const float leg = static_cast<float>(2 * end);
    for (int k = 0; k <= 4; k++)
      t.stops.push_back(static_cast<float>(k * AVENUE_STEP * 2)); // outbound
    for (int k = 0; k <= 4; k++)
      t.stops.push_back(leg + 4.f + static_cast<float>(k * AVENUE_STEP * 2)); // inbound
    s.subway.push_back(t);
    for (int k = -2; k <= 2; k++) {
      const int along = k * 2 * AVENUE_STEP;
      Settlement::Station st;
      const glm::vec3 a = P(along - 20, -7), b = P(along + 19, 7);
      st.box = {static_cast<int>(std::min(a.x, b.x)), static_cast<int>(std::min(a.z, b.z)),
                static_cast<int>(std::max(a.x, b.x)), static_cast<int>(std::max(a.z, b.z))};
      st.floor = rail;
      // Stairs at the +along end of both platforms (across 5..7, outside the tunnel walls), one up per block.
      const int rise = L - rail;
      for (int side : {-1, 1}) {
        const glm::vec3 s0 = P(along + 20, side * 5), s1 = P(along + 20 + rise, side * 7);
        st.stairs.push_back({static_cast<int>(std::min(s0.x, s1.x)), static_cast<int>(std::min(s0.z, s1.z)),
                             static_cast<int>(std::max(s0.x, s1.x)), static_cast<int>(std::max(s0.z, s1.z))});
      }
      const glm::vec3 top = P(along + 21 + rise, 6);
      st.exit = {static_cast<int>(top.x), static_cast<int>(top.z)};
      s.stations.push_back(st);
    }
  }

  // --- Intercity stations: a hall on the central axis just outside the core, tracks through it.
  for (int side : stationSides) {
    const glm::ivec2 dir = sideDir(side);
    const glm::ivec2 across{std::abs(dir.y), std::abs(dir.x)};
    const glm::ivec2 p0 = c + dir * (CITY_HALF + TERMINAL_IN) - across * TERMINAL_HALF;
    const glm::ivec2 p1 = c + dir * (CITY_HALF + TERMINAL_IN + TERMINAL_LEN) + across * TERMINAL_HALF;
    const IRect plot{std::min(p0.x, p1.x), std::min(p0.y, p1.y), std::max(p0.x, p1.x), std::max(p0.y, p1.y)};
    // The building is the waiting hall on one side of the tracks; platforms run its length.
    const glm::ivec2 h0 = c + dir * (CITY_HALF + TERMINAL_IN) + across * 6;
    const glm::ivec2 h1 = c + dir * (CITY_HALF + TERMINAL_IN + TERMINAL_LEN) + across * TERMINAL_HALF;
    const IRect hallRect{std::min(h0.x, h1.x), std::min(h0.y, h1.y), std::max(h0.x, h1.x), std::max(h0.y, h1.y)};
    // Hall door towards the city (back towards the core).
    addBuilding(BuildingType::TrainStation, hallRect, side ^ 1, 1);
    Settlement::RailTerminal term;
    term.platform = plot;
    term.track = L + 1;
    term.direction = side;
    term.trackStart = c + dir * trackStartOffset();
    term.lanes = railLanes(rx, rz, side);
    s.terminals.push_back(term);
    // An avenue extension from the core edge to the station.
    const glm::ivec2 r0 = c + dir * CITY_HALF + across * 20, r1 = c + dir * (CITY_HALF + TERMINAL_IN + 10) + across * 20;
    s.roads.push_back({r0, r1, STREET_HALF, RoadKind::Street, L});
  }

  // --- Airport beside the core: two parallel runways, apron, terminal, hangars and a tower.
  {
    const glm::ivec2 dir = sideDir(airportSide);
    const glm::ivec2 across{std::abs(dir.y), std::abs(dir.x)};
    auto rectFrom = [&](int a0, int a1, int c0, int c1) { // along the airport direction, across it
      const glm::ivec2 p = c + dir * a0 + across * c0, q = c + dir * a1 + across * c1;
      return IRect{std::min(p.x, q.x), std::min(p.y, q.y), std::max(p.x, q.x), std::max(p.y, q.y)};
    };
    const int base = CITY_HALF + 12;
    s.airport = rectFrom(base, base + 300, -400, 400);
    s.runways.push_back(rectFrom(base + 150, base + 175, -360, 360));
    s.runways.push_back(rectFrom(base + 230, base + 255, -360, 360));
    // Terminal facing the city, hangars at one end, control tower at the other.
    addBuilding(BuildingType::Terminal, rectFrom(base + 8, base + 50, -80, 80), airportSide ^ 1, 1);
    for (int k = 0; k < 3; k++)
      addBuilding(BuildingType::Hangar, rectFrom(base + 60, base + 110, 150 + k * 60, 196 + k * 60), airportSide, 1);
    addBuilding(BuildingType::ControlTower, rectFrom(base + 60, base + 68, -200, -192), airportSide ^ 1, 8);
    // Access road from the core edge to the terminal.
    s.roads.push_back({c + dir * CITY_HALF, c + dir * (base + 7), AVENUE_HALF, RoadKind::Avenue, L});
  }

  // Bounds and spots (procedural interiors).
  IRect b = s.core;
  auto grow = [&b](const IRect &r) {
    b.x0 = std::min(b.x0, r.x0);
    b.z0 = std::min(b.z0, r.z0);
    b.x1 = std::max(b.x1, r.x1);
    b.z1 = std::max(b.z1, r.z1);
  };
  grow(s.airport);
  for (const auto &t : s.terminals)
    grow(t.platform);
  for (const Building &bd : s.buildings)
    grow(bd.plot);
  s.bounds = b.grown(72);

  for (Building &bd : s.buildings) {
    if (bd.type == BuildingType::Park || bd.type == BuildingType::Plaza)
      continue;
    for (int storey = 0; storey < cityStoreyCount(bd); storey++)
      cityInterior(s, bd, storey, [](int, int, int, BlockState) {}, [&bd](const Spot &sp) { bd.spots.push_back(sp); });
  }
  s.buildIndex();
  return city;
}

} // namespace lve
