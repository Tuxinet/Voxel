// Stamping of cities (and intercity rail) into a generator work volume. Everything is a function
// of the planned layout and world coordinates, so chunks agree along their borders.

#include "settlement.hpp"

#include "lve_chunk_size.hpp"
#include "world_generator.hpp"

// std
#include <algorithm>
#include <cmath>

namespace lve {

namespace {
uint32_t cellHash(int x, int y, int z, uint32_t seed) {
  uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
               static_cast<uint32_t>(z) * 2246822519u + seed * 3266489917u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

struct Volume {
  BlockState *v;
  int size, x0, z0;
  IRect area() const { return {x0, z0, x0 + size - 1, z0 + size - 1}; }
  bool has(int x, int z) const {
    const int lx = x - x0, lz = z - z0;
    return lx >= 0 && lz >= 0 && lx < size && lz < size;
  }
  BlockState *at(int x, int h, int z) const {
    if (!has(x, z) || h < 1 || h > CHUNK_SIZE_Y)
      return nullptr;
    return &v[(static_cast<size_t>(x - x0) * size + (z - z0)) * CHUNK_SIZE_Y + (CHUNK_SIZE_Y - h)];
  }
  void set(int x, int h, int z, BlockState s) const {
    if (BlockState *b = at(x, h, z))
      *b = s;
  }
  BlockState get(int x, int h, int z) const {
    const BlockState *b = at(x, h, z);
    return b ? *b : BlockState::AIR;
  }
  // Topmost terrain block (not air, fluid or ice), or 0.
  int ground(int x, int z) const {
    for (int h = CHUNK_SIZE_Y - 1; h >= 1; h--) {
      const BlockState s = get(x, h, z);
      if (s != BlockState::AIR && !isFluid(s) && s != BlockState::ICE)
        return h;
    }
    return 0;
  }
  bool waterAbove(int x, int g, int z) const { return isFluid(get(x, g + 1, z)) || get(x, g + 1, z) == BlockState::ICE; }
  template <typename F> void forRect(const IRect &r, F &&f) const {
    const IRect a = area();
    for (int x = std::max(r.x0, a.x0); x <= std::min(r.x1, a.x1); x++)
      for (int z = std::max(r.z0, a.z0); z <= std::min(r.z1, a.z1); z++)
        f(x, z);
  }
};

void lampAt(const Volume &vol, int x, int base, int z) {
  vol.set(x, base + 1, z, furnitureState(Furniture::LAMP_POST, 0));
  vol.set(x, base + 2, z, furnitureState(Furniture::LAMP_POST, 0));
  vol.set(x, base + 3, z, furnitureState(Furniture::STREET_LAMP, 0));
}

void smallTree(const Volume &vol, int x, int base, int z, uint32_t h) {
  const int trunk = 4 + static_cast<int>(h % 3);
  for (int dx = -2; dx <= 2; dx++)
    for (int dz = -2; dz <= 2; dz++)
      for (int dy = -1; dy <= 1; dy++) {
        if (std::abs(dx) + std::abs(dz) + std::abs(dy) > 3)
          continue;
        if (vol.get(x + dx, base + trunk + dy, z + dz) == BlockState::AIR)
          vol.set(x + dx, base + trunk + dy, z + dz, BlockState::LEAVES);
      }
  for (int dy = 1; dy <= trunk; dy++)
    vol.set(x, base + dy, z, BlockState::LOG);
}

// 1. Graded ground: fill up to street level (stone bricks, so water edges get quay walls), clear
// above it, and pave/grass the surface. Natural water (rivers, sea) is left alone.
void stampGround(const Volume &vol, const Settlement &s, const IRect &zone, BlockState surface) {
  const int L = s.level;
  vol.forRect(zone, [&](int x, int z) {
    const int g = vol.ground(x, z);
    if (vol.waterAbove(x, g, z) && g < L - 1)
      return;
    for (int h = std::min(g + 1, L); h < L; h++)
      vol.set(x, h, z, BlockState::STONE_BRICKS);
    vol.set(x, L, z, surface);
    for (int h = L + 1; h <= std::max(g, L + 8); h++)
      vol.set(x, h, z, BlockState::AIR);
  });
}

// 2. Streets: asphalt with markings, sidewalks, crosswalks near crossings, bridges, lamps.
void stampRoads(const Volume &vol, const Settlement &s) {
  const int L = s.level;
  for (const Road &road : s.roads) {
    const IRect r = road.rect();
    if (!r.overlaps(vol.area()))
      continue;
    const bool alongX = road.a.y == road.b.y;
    vol.forRect(r, [&](int x, int z) {
      const int across = alongX ? z - road.a.y : x - road.a.x;
      const int along = alongX ? x : z;
      const int ad = std::abs(across);
      // Other roads through this cell (crossings).
      bool crossing = false, crossingSidewalk = false;
      int nearCrossing = 1 << 20;
      s.forRoadsNear(x, z, 4, [&](const Road &o) {
        if (&o == &road || (o.a.y == o.b.y) == alongX)
          return;
        const IRect orc = o.rect();
        if (orc.contains(x, z)) {
          crossing = true;
          const int oa = std::abs((o.a.y == o.b.y) ? z - o.a.y : x - o.a.x);
          crossingSidewalk |= oa >= o.halfWidth - 1;
        } else {
          nearCrossing = std::min(nearCrossing, orc.distance(x, z));
        }
      });
      const int g = vol.ground(x, z);
      const bool bridge = g < L - 1 || vol.waterAbove(x, g, z);
      const bool sidewalk = ad >= road.halfWidth - 1 && (!crossing || crossingSidewalk);
      BlockState top = BlockState::ASPHALT;
      if (sidewalk) {
        top = BlockState::SIDEWALK;
      } else if (!crossing) {
        if (nearCrossing <= 3 && nearCrossing >= 1)
          top = alongX ? BlockState::CROSSWALK_X : BlockState::CROSSWALK_Z;
        else if (across == 0 && road.kind == RoadKind::Avenue)
          top = alongX ? BlockState::ROAD_LINE_YELLOW_X : BlockState::ROAD_LINE_YELLOW_Z;
        else if (across == 0 && road.kind == RoadKind::Street && (along & 7) < 5)
          top = alongX ? BlockState::ROAD_LINE_WHITE_X : BlockState::ROAD_LINE_WHITE_Z;
      }
      if (bridge) {
        vol.set(x, L - 1, z, BlockState::STONE_BRICKS);
        if (ad >= road.halfWidth - 1 && (along % 12 + 12) % 12 < 2) // pillars down to the bed
          for (int h = L - 2; h > g; h--)
            vol.set(x, h, z, BlockState::STONE_BRICKS);
        if (ad == road.halfWidth && !crossing)
          vol.set(x, L + 1, z, BlockState::STONE_BRICKS); // parapet
      } else {
        for (int h = std::min(g + 1, L); h < L; h++)
          vol.set(x, h, z, BlockState::STONE_BRICKS);
      }
      vol.set(x, L, z, top);
      for (int h = (bridge && ad == road.halfWidth && !crossing) ? L + 2 : L + 1; h <= L + 7; h++)
        vol.set(x, h, z, BlockState::AIR);
      if (ad == road.halfWidth && !crossing && nearCrossing > 4 && (along % 16 + 16) % 16 == 8 && !bridge)
        lampAt(vol, x, L, z);
    });
  }
}

struct Shell {
  BlockState wall, window, corner, floor, roof;
  bool fullGlass = false; // curtain wall (towers)
};

// Storey bands and cornices: a lighter or contrasting course between floors of masonry facades.
BlockState bandFor(BlockState wall) {
  switch (wall) {
  case BlockState::BRICKS:
    return BlockState::CONCRETE;
  case BlockState::PLASTER:
  case BlockState::CONCRETE_YELLOW:
  case BlockState::CONCRETE_RED:
  case BlockState::CONCRETE_BLUE:
  case BlockState::CONCRETE_GREEN:
    return BlockState::STONE_BRICKS;
  case BlockState::CONCRETE_PANEL:
    return BlockState::CONCRETE_BLACK;
  case BlockState::STONE_BRICKS:
    return BlockState::MARBLE;
  default:
    return wall;
  }
}

Shell shellFor(const Settlement &s, const Building &b) {
  const uint32_t h = b.seed;
  static constexpr BlockState FACADES[] = {BlockState::BRICKS, BlockState::PLASTER, BlockState::CONCRETE_PANEL,
                                           BlockState::BRICKS, BlockState::STONE_BRICKS};
  static constexpr BlockState PASTEL[] = {BlockState::PLASTER, BlockState::CONCRETE_YELLOW, BlockState::CONCRETE_RED,
                                          BlockState::CONCRETE_BLUE, BlockState::BRICKS, BlockState::CONCRETE_GREEN};
  (void)s;
  switch (b.type) {
  case BuildingType::Tower:
    return {BlockState::OFFICE_WINDOW, BlockState::OFFICE_WINDOW, BlockState::STEEL, BlockState::PARQUET,
            BlockState::CONCRETE, true};
  case BuildingType::Apartment:
  case BuildingType::Shop:
    return {FACADES[h % 5], BlockState::GLASS, FACADES[h % 5], BlockState::PARQUET, BlockState::CONCRETE};
  case BuildingType::Townhouse:
    return {PASTEL[h % 6], BlockState::GLASS, BlockState::BRICKS, BlockState::PARQUET, BlockState::ROOF_TILES_GREY};
  case BuildingType::School:
    return {BlockState::BRICKS, BlockState::GLASS, BlockState::STONE_BRICKS, BlockState::TILE_FLOOR,
            BlockState::CONCRETE};
  case BuildingType::MarketHall:
    return {BlockState::STONE_BRICKS, BlockState::GLASS, BlockState::STONE_BRICKS, BlockState::TILE_FLOOR,
            BlockState::STEEL};
  case BuildingType::Cinema:
    return {BlockState::CONCRETE_RED, BlockState::CONCRETE_BLACK, BlockState::CONCRETE_BLACK, BlockState::CONCRETE,
            BlockState::CONCRETE_BLACK};
  case BuildingType::Warehouse:
  case BuildingType::Factory:
  case BuildingType::Hangar:
    return {BlockState::CORRUGATED_METAL, BlockState::GLASS, BlockState::STEEL, BlockState::CONCRETE,
            BlockState::STEEL};
  case BuildingType::TrainStation:
  case BuildingType::Terminal:
    return {BlockState::GLASS, BlockState::GLASS, BlockState::STEEL, BlockState::MARBLE, BlockState::STEEL};
  case BuildingType::ControlTower:
    return {BlockState::CONCRETE, BlockState::GLASS, BlockState::CONCRETE, BlockState::CONCRETE, BlockState::STEEL};
  default:
    return {BlockState::PLASTER, BlockState::GLASS, BlockState::PLASTER, BlockState::PARQUET, BlockState::CONCRETE};
  }
}

// 3. Buildings with a procedural interior.
void stampBuildingShell(const Volume &vol, const Settlement &s, const Building &b) {
  const Shell sh = shellFor(s, b);
  const int L = b.floor;
  const IRect &r = b.plot;
  const int n = cityStoreyCount(b);
  const int roof = b.height;
  const bool banded = !sh.fullGlass && (b.type == BuildingType::Apartment || b.type == BuildingType::Shop ||
                                        b.type == BuildingType::School || b.type == BuildingType::Townhouse);
  const BlockState band = bandFor(sh.wall);
  const bool gabled = b.type == BuildingType::Townhouse;
  // Townhouses: a stair gable roof with the ridge along the street (terraces share gable walls).
  const bool ridgeAlongX = b.facing <= 1;
  vol.forRect(r, [&](int x, int z) {
    for (int h = L - 4; h < L; h++)
      if (!blockProperties(vol.get(x, h, z)).solid)
        vol.set(x, h, z, BlockState::STONE_BRICKS);
    const bool wall = x == r.x0 || x == r.x1 || z == r.z0 || z == r.z1;
    const bool corner = (x == r.x0 || x == r.x1) && (z == r.z0 || z == r.z1);
    const int along = (x == r.x0 || x == r.x1) ? z - r.z0 : x - r.x0;
    const bool doorWall = (b.facing == 0 && z == r.z0) || (b.facing == 1 && z == r.z1) ||
                          (b.facing == 2 && x == r.x0) || (b.facing == 3 && x == r.x1);
    for (int k = 0; k < n; k++) {
      const int base = cityStoreyBase(b, k), next = cityStoreyBase(b, k + 1);
      BlockState floor = k == 0 && b.type == BuildingType::Tower ? BlockState::MARBLE : sh.floor;
      vol.set(x, base, z, wall ? (k > 0 && banded ? band : sh.corner) : floor);
      for (int h = base + 1; h < next; h++) {
        if (!wall) {
          vol.set(x, h, z, BlockState::AIR);
          continue;
        }
        const int row = h - base;
        BlockState w = corner ? sh.corner : sh.wall;
        if (!corner && !sh.fullGlass) {
          const bool shopFront = k == 0 && doorWall && (b.type == BuildingType::Shop || b.type == BuildingType::TrainStation ||
                                                        b.type == BuildingType::Terminal);
          if (shopFront && row >= 1 && row <= next - base - 2)
            w = sh.window;
          else if (row >= 2 && row <= next - base - 2 && along % 3 != 0)
            w = sh.window;
          if (b.type == BuildingType::ControlTower && k == n - 1 && row >= 1)
            w = BlockState::GLASS;
          if (b.type == BuildingType::Hangar && doorWall && along > 1 && along < (b.facing <= 1 ? r.width() : r.depth()) - 2 &&
              row < next - base - 2)
            w = BlockState::AIR; // open hangar door
        }
        if (sh.fullGlass && !corner && row == next - base - 1)
          w = BlockState::CONCRETE_PANEL; // floor band
        vol.set(x, h, z, w);
      }
    }
    if (gabled) {
      vol.set(x, roof, z, sh.floor);
      const int dLow = ridgeAlongX ? z - r.z0 : x - r.x0, dHigh = ridgeAlongX ? r.z1 - z : r.x1 - x;
      const int d = std::min(dLow, dHigh);
      const int rise = ((ridgeAlongX ? r.depth() : r.width()) + 1) / 2;
      for (int h = roof + 1; h <= roof + rise + 2; h++)
        vol.set(x, h, z, BlockState::AIR);
      const int roofH = roof + 1 + d;
      vol.set(x, roofH, z,
              dLow == dHigh ? BlockState::ROOF_TILES_GREY
                            : furnitureState(Furniture::ROOF_STAIR_GREY,
                                             ridgeAlongX ? (dLow < dHigh ? 0 : 1) : (dLow < dHigh ? 2 : 3)));
      const bool gableEnd = ridgeAlongX ? (x == r.x0 || x == r.x1) : (z == r.z0 || z == r.z1);
      if (gableEnd)
        for (int h = roof; h < roofH; h++)
          vol.set(x, h, z, sh.wall);
      return;
    }
    // The top storey's ceiling (its lamps go into it), then the roof surface and a parapet.
    vol.set(x, roof, z, wall ? sh.corner : sh.floor);
    vol.set(x, roof + 1, z, wall ? (corner ? sh.corner : sh.wall) : sh.roof);
    for (int h = roof + 2; h <= roof + 4; h++)
      vol.set(x, h, z, BlockState::AIR);
    if (wall)
      vol.set(x, roof + 2, z,
              corner ? sh.corner : sh.wall == BlockState::GLASS ? BlockState::STEEL : (banded ? band : sh.wall));
    // Rooftop air conditioners, away from the parapet.
    const bool interior2 = x > r.x0 + 1 && x < r.x1 - 1 && z > r.z0 + 1 && z < r.z1 - 1;
    if (interior2 && b.type != BuildingType::Park && b.type != BuildingType::Hangar &&
        cellHash(x, roof, z, b.seed) % 41 == 0)
      vol.set(x, roof + 2, z, furnitureState(Furniture::HVAC, static_cast<int>(cellHash(x, 0, z, b.seed) % 4)));
  });
  // Towers: a mechanical penthouse on the roof and a mast on the tallest.
  if (b.type == BuildingType::Tower && r.width() >= 9 && r.depth() >= 9) {
    const int cx = (r.x0 + r.x1) / 2, cz = (r.z0 + r.z1) / 2;
    for (int dx = -2; dx <= 2; dx++)
      for (int dz = -2; dz <= 2; dz++)
        for (int h = roof + 2; h <= roof + 5; h++)
          vol.set(cx + dx, h, cz + dz,
                  (std::abs(dx) == 2 || std::abs(dz) == 2 || h == roof + 5) ? BlockState::CONCRETE_PANEL
                                                                            : BlockState::AIR);
    if (roof - L > 70)
      for (int h = roof + 6; h <= roof + 17; h++)
        vol.set(cx, h, cz, BlockState::STEEL);
  }
  // Apartments: balconies (slab + railing) in front of every other window pair on the street side.
  const glm::ivec2 out = b.facing == 0 ? glm::ivec2{0, -1} : b.facing == 1 ? glm::ivec2{0, 1}
                         : b.facing == 2 ? glm::ivec2{-1, 0} : glm::ivec2{1, 0};
  const glm::ivec2 alongDir = b.facing <= 1 ? glm::ivec2{1, 0} : glm::ivec2{0, 1};
  const glm::ivec2 frontStart = b.facing == 0 ? glm::ivec2{r.x0, r.z0} : b.facing == 1 ? glm::ivec2{r.x0, r.z1}
                                : b.facing == 2 ? glm::ivec2{r.x0, r.z0} : glm::ivec2{r.x1, r.z0};
  const int frontLen = b.facing <= 1 ? r.width() : r.depth();
  if (b.type == BuildingType::Apartment && (b.seed >> 5) % 3 != 0) {
    for (int k = 1; k < n; k++) {
      const int base = cityStoreyBase(b, k);
      for (int u = 1; u < frontLen - 1; u++) {
        if (u % 6 != 1 && u % 6 != 2)
          continue;
        const glm::ivec2 c = frontStart + alongDir * u + out;
        if (vol.get(c.x, base + 1, c.y) != BlockState::AIR || vol.get(c.x, base, c.y) != BlockState::AIR)
          continue;
        vol.set(c.x, base, c.y, furnitureState(Furniture::STONE_SLAB, 0));
        vol.set(c.x, base + 1, c.y, furnitureState(Furniture::RAILING, b.facing ^ 1));
      }
    }
  }
  // Shops: an awning over the shop front; other big entrances: a canopy over the doors.
  if (b.type == BuildingType::Shop || b.type == BuildingType::MarketHall) {
    static constexpr Furniture AWNINGS[3] = {Furniture::AWNING_RED, Furniture::AWNING_GREEN, Furniture::AWNING_BLUE};
    const Furniture awning = AWNINGS[(static_cast<uint32_t>(b.shop) + b.seed) % 3];
    for (int u = 1; u < frontLen - 1; u++) {
      const glm::ivec2 c = frontStart + alongDir * u + out;
      if (vol.get(c.x, L + 4, c.y) == BlockState::AIR)
        vol.set(c.x, L + 4, c.y, furnitureState(awning, b.facing));
    }
  } else if (b.type == BuildingType::Apartment || b.type == BuildingType::Tower || b.type == BuildingType::School ||
             b.type == BuildingType::Cinema) {
    const glm::ivec2 d0{b.door.x, b.door.z};
    for (int u = -1; u <= 2; u++) {
      const glm::ivec2 c = d0 + alongDir * u + out;
      if (vol.get(c.x, L + 4, c.y) == BlockState::AIR)
        vol.set(c.x, L + 4, c.y, furnitureState(Furniture::STONE_SLAB, 0));
    }
  }
  // Factory chimney.
  if (b.type == BuildingType::Factory) {
    const int cx = r.x0 + 2, cz = r.z0 + 2;
    for (int dx = -1; dx <= 1; dx++)
      for (int dz = -1; dz <= 1; dz++)
        for (int h = roof; h <= roof + 28; h++)
          if (std::abs(dx) == 1 || std::abs(dz) == 1 || h <= roof)
            vol.set(cx + dx, h, cz + dz, BlockState::BRICKS);
          else
            vol.set(cx + dx, h, cz + dz, BlockState::AIR);
  }
  // Doors (double door for big buildings), and clear the step in front.
  const glm::ivec2 along = b.facing <= 1 ? glm::ivec2{1, 0} : glm::ivec2{0, 1};
  const int doors = (b.type == BuildingType::Townhouse) ? 1 : 2;
  for (int k = 0; k < doors; k++) {
    const glm::ivec2 p = glm::ivec2{b.door.x, b.door.z} + along * k;
    vol.set(p.x, L + 1, p.y, doorState(false, b.facing, false));
    vol.set(p.x, L + 2, p.y, doorState(true, b.facing, false));
  }
  cityInterior(s, b, 0, [&](int x, int h, int z, BlockState st) {
    if (r.contains(x, z))
      vol.set(x, h, z, st);
  }, [](const Spot &) {});
  for (int k = 1; k < n; k++)
    cityInterior(s, b, k, [&](int x, int h, int z, BlockState st) {
      if (r.contains(x, z))
        vol.set(x, h, z, st);
    }, [](const Spot &) {});
}

void stampPark(const Volume &vol, const Settlement &s, const Building &b) {
  const int L = s.level;
  const IRect &r = b.plot;
  const int cx = (r.x0 + r.x1) / 2, cz = (r.z0 + r.z1) / 2;
  const bool big = r.width() > 28;
  // Merged lots (several city blocks) get a ring path, and a pond sized to the park in a quadrant.
  const int span = std::min(r.width(), r.depth());
  const bool huge = std::max(r.width(), r.depth()) > 60;
  const float pondRadius = huge ? std::clamp(static_cast<float>(span) / 9.f, 5.5f, 11.f) : 5.5f;
  const int sx = (b.seed & 1) ? 1 : -1, sz = (b.seed & 2) ? 1 : -1;
  const int pcx = huge ? cx + sx * std::max(7, r.width() / 4) : cx + 7;
  const int pcz = huge ? cz + sz * std::max(7, r.depth() / 4) : cz + 7;
  vol.forRect(r.grown(1), [&](int x, int z) {
    const int g = vol.ground(x, z);
    if (g != L)
      return; // water / not graded
    const int edge = std::min(std::min(x - r.x0, r.x1 - x), std::min(z - r.z0, r.z1 - z));
    const bool ring = huge && span >= 40 && (edge == 6 || edge == 7);
    const bool path = std::abs(x - cx) <= 1 || std::abs(z - cz) <= 1 || ring ||
                      (r.grown(1).distance(x, z) == 0 && (x == r.x0 - 1 || x == r.x1 + 1 || z == r.z0 - 1 || z == r.z1 + 1));
    const float pond = std::hypot(static_cast<float>(x - pcx), static_cast<float>(z - pcz));
    if (big && pond < pondRadius && !path) {
      vol.set(x, L, z, BlockState::WATER);
      vol.set(x, L - 1, z, pond < pondRadius - 2.f ? BlockState::WATER : BlockState::SAND);
      vol.set(x, L - 2, z, BlockState::SAND);
      return;
    }
    vol.set(x, L, z, path ? BlockState::GRAVEL : BlockState::GRASS);
    const uint32_t h = cellHash(x, 3, z, s.seed);
    if (!path && r.distance(x, z) == 0 && r.grown(-2).contains(x, z) && h % 100 < (huge ? 3u : 4u) && pond > pondRadius + 2.5f)
      smallTree(vol, x, L, z, h);
    else if (!path && h % 100 < 22)
      vol.set(x, L + 1, z, (h >> 8) % 5 == 0 ? BlockState::FLOWER_YELLOW : BlockState::SHORT_GRASS);
    // Benches facing the paths, lamps along them.
    if (!path && (std::abs(x - cx) == 2 || std::abs(z - cz) == 2) && (x + z) % 7 == 0) {
      const int facing = std::abs(x - cx) == 2 ? (x > cx ? 2 : 3) : (z > cz ? 0 : 1);
      vol.set(x, L + 1, z, furnitureState(Furniture::BENCH, facing));
    }
    if (path && (std::abs(x - cx) == 1 || std::abs(z - cz) == 1) && ((x + z) % 12 == 0))
      lampAt(vol, x, L, z);
  });
}

void stampPlaza(const Volume &vol, const Settlement &s, const Building &b) {
  const int L = s.level;
  const IRect &r = b.plot;
  const int cx = (r.x0 + r.x1) / 2, cz = (r.z0 + r.z1) / 2;
  vol.forRect(r.grown(1), [&](int x, int z) {
    if (vol.ground(x, z) != L)
      return;
    vol.set(x, L, z, ((x + z) & 1) ? BlockState::MARBLE : BlockState::STONE_BRICKS);
    const int d = std::max(std::abs(x - cx), std::abs(z - cz));
    if (d == 9 && (x + z) % 4 == 0)
      vol.set(x, L + 1, z, furnitureState(Furniture::BENCH, std::abs(x - cx) == 9 ? (x > cx ? 2 : 3) : (z > cz ? 0 : 1)));
    if (d == 12 && (x + z) % 6 == 0)
      vol.set(x, L + 1, z, furnitureState(Furniture::PLANTER, 0));
    if (d == 13 && (x % 10 == 0) && (z % 10 == 0))
      lampAt(vol, x, L, z);
  });
  // Monument.
  const int kind = static_cast<int>(s.seed % 3);
  auto put = [&](int dx, int h, int dz, BlockState st) { vol.set(cx + dx, L + h, cz + dz, st); };
  if (kind == 0) { // obelisk
    for (int dx = -2; dx <= 2; dx++)
      for (int dz = -2; dz <= 2; dz++)
        for (int h = 1; h <= 3; h++)
          put(dx, h, dz, BlockState::MARBLE);
    for (int h = 4; h <= 32; h++)
      for (int dx = -1; dx <= 1; dx++)
        for (int dz = -1; dz <= 1; dz++)
          if (h < 28 || (dx == 0 && dz == 0))
            put(dx, h, dz, BlockState::MARBLE);
    put(0, 33, 0, BlockState::GOLD_BLOCK);
  } else if (kind == 1) { // statue on a pedestal
    for (int dx = -2; dx <= 2; dx++)
      for (int dz = -2; dz <= 2; dz++)
        for (int h = 1; h <= 4; h++)
          put(dx, h, dz, BlockState::MARBLE);
    for (int h = 5; h <= 8; h++) {
      put(-1, h, 0, BlockState::BRONZE);
      put(1, h, 0, BlockState::BRONZE);
    }
    for (int h = 9; h <= 12; h++)
      for (int dx = -1; dx <= 1; dx++)
        put(dx, h, 0, BlockState::BRONZE);
    for (int h = 10; h <= 12; h++) {
      put(-2, h, 0, BlockState::BRONZE);
      put(2, h + 2, 0, BlockState::BRONZE); // raised arm
    }
    put(2, 15, 0, BlockState::BRONZE);
    for (int h = 13; h <= 14; h++)
      put(0, h, 0, BlockState::BRONZE);
  } else { // clock tower
    for (int dx = -3; dx <= 3; dx++)
      for (int dz = -3; dz <= 3; dz++)
        for (int h = 1; h <= 34; h++) {
          const bool shell = std::abs(dx) == 3 || std::abs(dz) == 3;
          if (!shell) {
            put(dx, h, dz, BlockState::AIR);
            continue;
          }
          const bool face = h >= 27 && h <= 29 && (std::abs(dx) <= 1 || std::abs(dz) <= 1);
          put(dx, h, dz, face ? BlockState::LAMP_GLOW : BlockState::STONE_BRICKS);
        }
    for (int k = 0; k <= 4; k++)
      for (int dx = -4 + k; dx <= 4 - k; dx++)
        for (int dz = -4 + k; dz <= 4 - k; dz++)
          put(dx, 35 + k, dz, BlockState::ROOF_TILES_GREY);
  }
}

// 5. Subway tunnels, stations and stairs.
void stampSubway(const Volume &vol, const Settlement &s) {
  const int L = s.level;
  for (size_t li = 0; li < s.subway.size(); li++) {
    const TransitLine &t = s.subway[li];
    const bool alongX = s.subwayAxes[li].first;
    const int lineOffset = s.subwayAxes[li].second;
    const int rail = static_cast<int>(t.points[0].y);
    const int end = 4 * 128;
    // Line-local frame: `along` from the city centre, `across` from the line's centre line.
    const int cx = alongX ? s.centre.x : s.centre.x + lineOffset;
    const int cz = alongX ? s.centre.y + lineOffset : s.centre.y;
    const IRect lineRect = alongX ? IRect{cx - end - 21, cz - 8, cx + end + 20, cz + 8}
                                  : IRect{cx - 8, cz - end - 21, cx + 8, cz + end + 20};
    vol.forRect(lineRect, [&](int x, int z) {
      const int along = alongX ? x - cx : z - cz;
      const int across = alongX ? z - cz : x - cx;
      const int a = std::abs(across);
      // Station?
      int stationAlong = 1 << 20;
      for (int k = -2; k <= 2; k++)
        if (along >= k * 256 - 20 && along <= k * 256 + 19)
          stationAlong = along - k * 256;
      const bool station = stationAlong != (1 << 20) && a <= 7;
      if (!station && (a > 4 || along < -end - 20 || along > end + 19))
        return;
      const int top = station ? rail + 6 : rail + 5;
      const int wallA = station ? 7 : 4;
      for (int h = rail - 1; h <= top; h++) {
        BlockState b = BlockState::AIR;
        if (h == rail - 1 || h == top || a == wallA)
          b = (h == rail - 1) ? BlockState::CONCRETE : BlockState::METRO_TILE;
        if (station && a >= 4 && a <= 6 && h == rail)
          b = a == 4 ? BlockState::CONCRETE_YELLOW : BlockState::TILE_FLOOR;
        vol.set(x, h, z, b);
      }
      if (a == 2)
        vol.set(x, rail, z, furnitureState(Furniture::RAIL, alongX ? 2 : 0));
      if (across == 0 && (along % 12 + 12) % 12 == 0)
        vol.set(x, top, z, BlockState::LAMP_GLOW);
      if (station && a == 6 && (stationAlong % 6 + 6) % 6 == 0 && std::abs(stationAlong) < 16) {
        const int facing = alongX ? (across > 0 ? 0 : 1) : (across > 0 ? 2 : 3);
        vol.set(x, rail + 1, z, furnitureState(Furniture::BENCH, facing));
      }
      if (station && a == 0 && (stationAlong % 6 + 6) % 6 == 3)
        vol.set(x, top, z, BlockState::LAMP_GLOW);
      // End walls behind the terminus stations.
      if ((along == -end - 20 || along == end + 19) && a <= wallA)
        for (int h = rail - 1; h <= top; h++)
          vol.set(x, h, z, BlockState::METRO_TILE);
    });
  }
  // Stairs: from the platform end up to the sidewalk, one block up per block along.
  for (size_t si = 0; si < s.stations.size(); si++) {
    const auto &st = s.stations[si];
    for (const IRect &shaft : st.stairs) {
      if (!shaft.overlaps(vol.area().grown(1)))
        continue;
      const bool alongX = shaft.width() > shaft.depth();
      const int start = alongX ? shaft.x0 : shaft.z0;
      vol.forRect(shaft.grown(1), [&](int x, int z) {
        const int along = (alongX ? x : z) - start;
        const bool edge = !shaft.contains(x, z);
        const int step = st.floor + 1 + std::clamp(along, 0, L - st.floor - 1);
        if (along < 0 || along > L - st.floor)
          return;
        if (edge) {
          // Side walls, and a railing where the shaft opens at street level.
          for (int h = step - 1; h <= std::min(step + 4, L - 1); h++)
            vol.set(x, h, z, BlockState::METRO_TILE);
          if (step + 3 > L)
            vol.set(x, L + 1, z, furnitureState(Furniture::LAMP_POST, 0));
          return;
        }
        for (int h = step - 3; h <= step; h++)
          if (h >= st.floor)
            vol.set(x, h, z, BlockState::CONCRETE);
        for (int h = step + 1; h <= std::max(step + 3, L); h++)
          if (h <= step + 3 || h > L)
            vol.set(x, h, z, BlockState::AIR);
        if (step + 3 <= L) // ceiling over the buried part
          vol.set(x, std::min(step + 4, L), z, BlockState::METRO_TILE);
      });
    }
  }
}

// 6a. Intercity station platforms and tracks.
void stampTerminals(const Volume &vol, const Settlement &s) {
  const int L = s.level;
  for (const auto &t : s.terminals) {
    const glm::ivec2 dir = t.direction == 0 ? glm::ivec2{0, -1} : t.direction == 1 ? glm::ivec2{0, 1}
                                                             : t.direction == 2 ? glm::ivec2{-1, 0}
                                                                                : glm::ivec2{1, 0};
    const bool alongX = dir.x != 0;
    IRect r = t.platform;
    // Extend the tracks to where the intercity lines start (one pair per lane).
    const int laneSpan = Settlement::RailTerminal::RAIL_LANE_STEP * (t.lanes - 1); // <= 0
    const IRect trackRect{std::min(t.trackStart.x, alongX ? (dir.x > 0 ? r.x0 : r.x1) : t.trackStart.x - 4 + laneSpan),
                          std::min(t.trackStart.y, alongX ? t.trackStart.y - 4 + laneSpan : (dir.y > 0 ? r.z0 : r.z1)),
                          std::max(t.trackStart.x, alongX ? (dir.x > 0 ? r.x0 : r.x1) : t.trackStart.x + 4),
                          std::max(t.trackStart.y, alongX ? t.trackStart.y + 4 : (dir.y > 0 ? r.z0 : r.z1))};
    auto work = [&](int x, int z, bool inPlatform) {
      // Across the nearest lane's centre line.
      const int across0 = alongX ? z - t.trackStart.y : x - t.trackStart.x;
      int across = across0;
      for (int lane = 1; lane < t.lanes; lane++) {
        const int a = across0 - Settlement::RailTerminal::RAIL_LANE_STEP * lane;
        if (std::abs(a) < std::abs(across))
          across = a;
      }
      const int a = std::abs(across);
      const int along = alongX ? x : z;
      if (a <= 2) {
        vol.set(x, L, z, BlockState::GRAVEL);
        for (int h = L + 1; h <= L + 6; h++)
          vol.set(x, h, z, BlockState::AIR);
        if (a == 2)
          vol.set(x, L + 1, z, furnitureState(Furniture::RAIL, alongX ? 2 : 0));
      } else if (inPlatform && a <= 5) {
        vol.set(x, L + 1, z, a == 3 ? BlockState::CONCRETE_YELLOW : BlockState::CONCRETE);
        for (int h = L + 2; h <= L + 6; h++)
          vol.set(x, h, z, BlockState::AIR);
        if (a == 5 && (along % 8 + 8) % 8 == 0)
          for (int h = L + 2; h <= L + 6; h++)
            vol.set(x, h, z, BlockState::STEEL);
        else if (a == 5 && (along % 8 + 8) % 8 == 4)
          vol.set(x, L + 2, z, furnitureState(Furniture::BENCH, alongX ? (across > 0 ? 0 : 1) : (across > 0 ? 2 : 3)));
      }
      if (inPlatform && a <= 5)
        vol.set(x, L + 7, z, (along % 4 == 0) ? BlockState::GLASS : BlockState::STEEL); // canopy
    };
    vol.forRect(r, [&](int x, int z) { work(x, z, true); });
    vol.forRect(trackRect, [&](int x, int z) {
      if (!r.contains(x, z))
        work(x, z, false);
    });
  }
}

// 6b. Airport: grass, runways with markings, apron and taxiways.
void stampAirport(const Volume &vol, const Settlement &s) {
  if (s.airport.width() <= 0)
    return;
  const int L = s.level;
  for (const IRect &rw : s.runways) {
    const bool alongX = rw.width() > rw.depth();
    vol.forRect(rw, [&](int x, int z) {
      const int across = alongX ? z - rw.z0 : x - rw.x0;
      const int width = alongX ? rw.depth() : rw.width();
      const int along = alongX ? x - rw.x0 : z - rw.z0;
      const int len = alongX ? rw.width() : rw.depth();
      BlockState b = BlockState::ASPHALT;
      if (across == 1 || across == width - 2)
        b = alongX ? BlockState::ROAD_LINE_WHITE_X : BlockState::ROAD_LINE_WHITE_Z;
      else if (across == width / 2 && (along % 24) < 12)
        b = alongX ? BlockState::ROAD_LINE_WHITE_X : BlockState::ROAD_LINE_WHITE_Z;
      else if ((along < 14 || along > len - 15) && across > 3 && across < width - 4)
        b = alongX ? BlockState::CROSSWALK_Z : BlockState::CROSSWALK_X; // threshold bars
      vol.set(x, L, z, b);
    });
  }
  // Apron + taxiways: from the terminal to the first runway.
  const Building *terminal = nullptr;
  for (const Building &b : s.buildings)
    if (b.type == BuildingType::Terminal)
      terminal = &b;
  if (terminal && !s.runways.empty()) {
    const IRect &t = terminal->plot, &rw = s.runways[0];
    IRect apron{std::min(t.x0, rw.x0), std::min(t.z0, rw.z0), std::max(t.x1, rw.x1), std::max(t.z1, rw.z1)};
    const bool runwayAlongX = rw.width() > rw.depth();
    if (runwayAlongX) {
      apron.x0 = t.x0 - 40;
      apron.x1 = t.x1 + 40;
    } else {
      apron.z0 = t.z0 - 40;
      apron.z1 = t.z1 + 40;
    }
    vol.forRect(apron, [&](int x, int z) {
      if (!t.grown(1).contains(x, z) && !rw.contains(x, z))
        vol.set(x, L, z, BlockState::ASPHALT);
    });
  }
}
} // namespace

// 2b. Street furniture, after the buildings (so doors can be kept clear): trees on the curb of the
// side pedestrians don't walk on, traffic lights before crossings, bus shelters on avenues, bins
// and hydrants on the building side.
void stampStreetFurniture(const Volume &vol, const Settlement &s) {
  const int L = s.level;
  const IRect a = vol.area();
  for (const Road &road : s.roads) {
    if (road.kind == RoadKind::Lane || !road.rect().overlaps(a.grown(3)))
      continue;
    const bool alongX = road.a.y == road.b.y;
    const int line = alongX ? road.a.y : road.a.x;
    const int s0 = alongX ? std::min(road.a.x, road.b.x) : std::min(road.a.y, road.b.y);
    const int s1 = alongX ? std::max(road.a.x, road.b.x) : std::max(road.a.y, road.b.y);
    const int lo = std::max(s0, (alongX ? a.x0 : a.z0) - 3), hi = std::min(s1, (alongX ? a.x1 : a.z1) + 3);
    auto cellAt = [&](int along, int across) {
      return alongX ? glm::ivec2{along, line + across} : glm::ivec2{line + across, along};
    };
    // Distance (signed, along the road) to the nearest crossing road within 8, 0 if none.
    auto crossingOffset = [&](int along) {
      for (int k = 1; k <= 8; k++)
        for (int sgn : {1, -1}) {
          const glm::ivec2 c = cellAt(along + k * sgn, 0);
          bool hit = false;
          s.forRoadsNear(c.x, c.y, 1, [&](const Road &o) {
            if (&o != &road && (o.a.y == o.b.y) != alongX && o.rect().contains(c.x, c.y))
              hit = true;
          });
          if (hit)
            return k * sgn;
        }
      return 0;
    };
    auto onGround = [&](glm::ivec2 c) { // paved, not a bridge, nothing on it yet
      return vol.has(c.x, c.y) && vol.get(c.x, L, c.y) == BlockState::SIDEWALK && vol.ground(c.x, c.y) == L &&
             vol.get(c.x, L + 1, c.y) == BlockState::AIR;
    };
    auto nearDoor = [&](glm::ivec2 c) {
      for (int dx = -2; dx <= 2; dx++)
        for (int dz = -2; dz <= 2; dz++)
          if (isDoor(vol.get(c.x + dx, L + 1, c.y + dz)))
            return true;
      return false;
    };
    const int hw = road.halfWidth;
    for (int along = lo; along <= hi; along++) {
      const int cross = crossingOffset(along);
      const int ac = std::abs(cross);
      const uint32_t hsh = cellHash(along, line, static_cast<int>(alongX), s.seed);
      // Trees on the - side curb (avenues every 12, streets every 16), clear of crossings.
      const int treeStep = road.kind == RoadKind::Avenue ? 12 : 16;
      if ((along % treeStep + treeStep) % treeStep == 6 && (cross == 0 || ac > 6)) {
        const glm::ivec2 c = cellAt(along, -(hw - 1));
        if (onGround(c)) {
          vol.set(c.x, L, c.y, BlockState::GRASS);
          smallTree(vol, c.x, L, c.y, hsh);
        }
      }
      // Traffic lights on the outer sidewalk just before a crossing, facing traffic coming towards it.
      if (ac == 4) {
        for (int side : {1, -1}) {
          const glm::ivec2 c = cellAt(along, side * hw);
          if (!onGround(c) || nearDoor(c))
            continue;
          const int facing = alongX ? (cross > 0 ? 2 : 3) : (cross > 0 ? 0 : 1);
          vol.set(c.x, L + 1, c.y, furnitureState(Furniture::TRAFFIC_LIGHT, facing));
          vol.set(c.x, L + 2, c.y, furnitureState(Furniture::LAMP_POST, 0));
        }
      }
      if (cross != 0 && ac <= 6)
        continue;
      // Bus shelters: avenues, every 128, two cells on the + side, facing the road.
      const int m128 = (along % 128 + 128) % 128;
      if (road.kind == RoadKind::Avenue && (m128 == 40 || m128 == 41)) {
        const glm::ivec2 c = cellAt(along, hw);
        if (onGround(c) && !nearDoor(c))
          vol.set(c.x, L + 1, c.y, furnitureState(Furniture::BUS_SHELTER, alongX ? 0 : 2));
      }
      // Bins and hydrants on the outer sidewalk.
      const int m16 = (along % 16 + 16) % 16, m48 = (along % 48 + 48) % 48;
      if (m16 == 12 || m48 == 28) {
        const int side = m16 == 12 ? 1 : -1;
        const glm::ivec2 c = cellAt(along, side * hw);
        if (onGround(c) && !nearDoor(c))
          vol.set(c.x, L + 1, c.y,
                  furnitureState(m16 == 12 ? Furniture::TRASH_BIN : Furniture::HYDRANT, static_cast<int>(hsh % 4)));
      }
    }
  }
}

void stampCity(const Settlement &s, BlockState *volume, int workSize, int x0, int z0) {
  const Volume vol{volume, workSize, x0, z0};
  const IRect area = vol.area();
  stampGround(vol, s, s.core, BlockState::SIDEWALK);
  if (s.airport.width() > 0)
    stampGround(vol, s, s.airport, BlockState::GRASS);
  for (const auto &t : s.terminals)
    stampGround(vol, s, t.platform, BlockState::CONCRETE);
  stampAirport(vol, s);
  stampRoads(vol, s);
  for (const Building &b : s.buildings) {
    if (!b.plot.grown(2).overlaps(area))
      continue;
    if (b.type == BuildingType::Park)
      stampPark(vol, s, b);
    else if (b.type == BuildingType::Plaza)
      stampPlaza(vol, s, b);
    else
      stampBuildingShell(vol, s, b);
  }
  stampStreetFurniture(vol, s);
  stampTerminals(vol, s);
  stampSubway(vol, s);
}

void stampRailLines(const std::vector<std::shared_ptr<const RailLine>> &lines, BlockState *volume, int workSize,
                    int x0, int z0) {
  const Volume vol{volume, workSize, x0, z0};
  for (const auto &line : lines) {
    const auto &pts = line->line.points;
    float prefix = 0.f;
    for (size_t i = 1; i < pts.size(); i++) {
      const glm::ivec2 a{static_cast<int>(pts[i - 1].x), static_cast<int>(pts[i - 1].z)};
      const glm::ivec2 b{static_cast<int>(pts[i].x), static_cast<int>(pts[i].z)};
      const bool alongX = a.y == b.y;
      const float segLen = glm::length(glm::vec2(b - a));
      const IRect seg = IRect{std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)}.grown(4);
      vol.forRect(seg, [&](int x, int z) {
        const int across = alongX ? z - a.y : x - a.x;
        const int ac = std::abs(across);
        const float t = prefix + std::clamp(static_cast<float>(alongX ? std::abs(x - a.x) : std::abs(z - a.y)), 0.f, segLen);
        const int H = static_cast<int>(std::lround(line->heightAt(t)));
        const int g = vol.ground(x, z);
        const bool water = vol.waterAbove(x, g, z);
        const int alongI = static_cast<int>(t);
        if (ac <= 3) {
          if (g < H - 2 || water) {
            vol.set(x, H - 2, z, BlockState::STONE_BRICKS); // viaduct deck
            if (alongI % 16 < 3)
              for (int h = H - 3; h > g; h--)
                vol.set(x, h, z, BlockState::STONE_BRICKS); // piers
          } else {
            for (int h = g + 1; h <= H - 2; h++)
              vol.set(x, h, z, BlockState::GRAVEL); // embankment
          }
          vol.set(x, H - 1, z, BlockState::GRAVEL);
          for (int h = H; h <= H + 5; h++)
            vol.set(x, h, z, BlockState::AIR);
          if (ac == 2)
            vol.set(x, H, z, furnitureState(Furniture::RAIL, alongX ? 2 : 0));
        }
        if (g > H + 5) {
          // Tunnel: lining and ceiling with lamps.
          if (ac == 4)
            for (int h = H - 1; h <= H + 5; h++)
              vol.set(x, h, z, BlockState::STONE_BRICKS);
          if (ac <= 4)
            vol.set(x, H + 6, z, (across == 0 && alongI % 16 == 0) ? BlockState::LAMP_GLOW : BlockState::STONE_BRICKS);
        } else if (ac <= 4) {
          // Cutting or open line: clear to the sky; parapet on viaducts.
          for (int h = H; h <= std::max(g, H + 5); h++)
            if (ac <= 3 || h > H)
              vol.set(x, h, z, BlockState::AIR);
          if (ac == 4 && (g < H - 2 || water)) {
            vol.set(x, H - 2, z, BlockState::STONE_BRICKS);
            vol.set(x, H - 1, z, BlockState::STONE_BRICKS);
          }
        }
      });
      prefix += segLen;
    }
  }
}

} // namespace lve
