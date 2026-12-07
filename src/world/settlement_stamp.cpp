// Writes planned settlements (settlement.hpp) into a generator work volume: streets, building
// shells by style, the planned interiors, and street lamps. Everything is a function of the
// layout and world coordinates, so neighbouring chunks write identical blocks along borders.

#include "settlement.hpp"

#include "lve_chunk_size.hpp"
#include "world_generator.hpp"

// std
#include <algorithm>

namespace lve {

namespace {
uint32_t cellHash(int x, int y, int z, uint32_t seed) {
  uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
               static_cast<uint32_t>(z) * 2246822519u + seed * 3266489917u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

// The work volume in world coordinates (heights upward).
struct Volume {
  BlockState *v;
  int size, x0, z0;
  BlockState *at(int x, int h, int z) const {
    const int lx = x - x0, lz = z - z0;
    if (lx < 0 || lz < 0 || lx >= size || lz >= size || h < 1 || h > CHUNK_SIZE_Y)
      return nullptr;
    return &v[(static_cast<size_t>(lx) * size + lz) * CHUNK_SIZE_Y + (CHUNK_SIZE_Y - h)];
  }
  bool inColumnRange(int x, int z) const {
    const int lx = x - x0, lz = z - z0;
    return lx >= 0 && lz >= 0 && lx < size && lz < size;
  }
  void set(int x, int h, int z, BlockState s) const {
    if (BlockState *b = at(x, h, z))
      *b = s;
  }
  BlockState get(int x, int h, int z) const {
    const BlockState *b = at(x, h, z);
    return b ? *b : BlockState::AIR;
  }
  // Topmost terrain block (not air or water) of a column, or -1.
  int ground(int x, int z) const {
    for (int h = CHUNK_SIZE_Y - 1; h >= 1; h--) {
      const BlockState s = get(x, h, z);
      if (s != BlockState::AIR && !isFluid(s) && s != BlockState::ICE)
        return h;
    }
    return -1;
  }
};

struct Palette {
  BlockState wall, pillar, floor, foundation, roof, ceiling;
  bool flatRoof;
  Furniture roofStair = Furniture::ROOF_STAIR_RED;
  BlockState lowerWall = BlockState::AIR; // ground storey of two-storey houses (AIR: same as wall)
};

Palette paletteFor(SettlementStyle style, BuildingType type, uint32_t seed) {
  Palette p{BlockState::PLANKS, BlockState::LOG,   BlockState::PLANKS, BlockState::COBBLESTONE,
            BlockState::ROOF_TILES_RED, BlockState::PLANKS, false};
  switch (style) {
  case SettlementStyle::Spruce:
  case SettlementStyle::Snowy:
    p = {BlockState::SPRUCE_PLANKS, BlockState::SPRUCE_LOG,      BlockState::SPRUCE_PLANKS, BlockState::STONE_BRICKS,
         BlockState::ROOF_TILES_GREY, BlockState::SPRUCE_PLANKS, false};
    break;
  case SettlementStyle::Sandstone:
    p = {BlockState::SANDSTONE, BlockState::SANDSTONE, BlockState::SANDSTONE, BlockState::SANDSTONE,
         BlockState::SANDSTONE, BlockState::SANDSTONE, true};
    break;
  case SettlementStyle::Savanna:
    p = {BlockState::PLASTER,      BlockState::LOG,    BlockState::PLANKS, BlockState::COBBLESTONE,
         BlockState::ROOF_TILES_RED, BlockState::PLANKS, false};
    break;
  default:
    break;
  }
  switch (type) {
  case BuildingType::Chapel:
  case BuildingType::TownHall:
    p.wall = style == SettlementStyle::Sandstone ? BlockState::SANDSTONE : BlockState::STONE_BRICKS;
    p.pillar = style == SettlementStyle::Sandstone ? BlockState::SANDSTONE : BlockState::STONE_BRICKS;
    if (type == BuildingType::TownHall && !p.flatRoof)
      p.floor = BlockState::PARQUET;
    break;
  case BuildingType::Smithy:
    p.wall = style == SettlementStyle::Sandstone ? BlockState::SANDSTONE : BlockState::COBBLESTONE;
    p.floor = BlockState::STONE_BRICKS;
    break;
  case BuildingType::Bakery:
  case BuildingType::GeneralStore:
    if (!p.flatRoof)
      p.floor = BlockState::TILE_FLOOR;
    break;
  default:
    break;
  }
  // Houses vary within the village's style: wall material, roof colour, a stone ground storey.
  if (type == BuildingType::House) {
    const uint32_t v = (seed >> 3) % 4;
    switch (style) {
    case SettlementStyle::Spruce:
    case SettlementStyle::Snowy:
      if (v == 1)
        p.lowerWall = BlockState::COBBLESTONE;
      else if (v == 2)
        p.wall = BlockState::PLANKS, p.roof = BlockState::ROOF_TILES_RED;
      else if (v == 3)
        p.lowerWall = BlockState::STONE_BRICKS;
      break;
    case SettlementStyle::Sandstone:
      if (v >= 2)
        p.wall = BlockState::PLASTER;
      break;
    case SettlementStyle::Savanna:
      if (v == 1)
        p.wall = BlockState::CONCRETE_YELLOW;
      else if (v == 2)
        p.wall = BlockState::CONCRETE_RED, p.pillar = BlockState::PLASTER;
      break;
    default: // oak villages
      if (v == 1)
        p.wall = BlockState::BIRCH_PLANKS;
      else if (v == 2)
        p.wall = BlockState::PLASTER, p.roof = BlockState::ROOF_TILES_GREY; // half-timbered (log corners)
      else if (v == 3)
        p.wall = BlockState::BRICKS, p.pillar = BlockState::BRICKS, p.roof = BlockState::ROOF_TILES_GREY;
      if (((seed >> 7) & 1u) != 0)
        p.lowerWall = BlockState::COBBLESTONE;
      break;
    }
  }
  p.roofStair = style == SettlementStyle::Snowy               ? Furniture::SNOW_STAIR
                : p.roof == BlockState::ROOF_TILES_GREY ? Furniture::ROOF_STAIR_GREY
                                                        : Furniture::ROOF_STAIR_RED;
  if (style == SettlementStyle::Snowy)
    p.roof = BlockState::SNOW;
  return p;
}

void stampRoad(const Volume &vol, const Settlement &s, const Road &road) {
  const IRect r = road.rect();
  const BlockState path = s.style == SettlementStyle::Sandstone ? BlockState::SANDSTONE : BlockState::GRAVEL;
  for (int x = r.x0; x <= r.x1; x++)
    for (int z = r.z0; z <= r.z1; z++) {
      if (!vol.inColumnRange(x, z))
        continue;
      // Over water: a plank bridge at the water surface.
      const int g = vol.ground(x, z);
      if (g < 0)
        continue;
      if (isFluid(vol.get(x, g + 1, z))) {
        int top = g + 1;
        while (isFluid(vol.get(x, top + 1, z)))
          top++;
        vol.set(x, top, z, BlockState::PLANKS);
        continue;
      }
      vol.set(x, g, z, path);
      for (int h = g + 1; h <= g + 3; h++)
        vol.set(x, h, z, BlockState::AIR);
    }
}

void stampFarm(const Volume &vol, const Building &b) {
  const int H = b.floor;
  for (int x = b.plot.x0; x <= b.plot.x1; x++)
    for (int z = b.plot.z0; z <= b.plot.z1; z++) {
      if (!vol.inColumnRange(x, z))
        continue;
      for (int h = H - 4; h < H; h++)
        if (!blockProperties(vol.get(x, h, z)).solid)
          vol.set(x, h, z, BlockState::DIRT);
      for (int h = H + 1; h <= H + 6; h++)
        vol.set(x, h, z, BlockState::AIR);
      const bool edge = x == b.plot.x0 || x == b.plot.x1 || z == b.plot.z0 || z == b.plot.z1;
      const bool channel = b.facing <= 1 ? x == (b.plot.x0 + b.plot.x1) / 2 : z == (b.plot.z0 + b.plot.z1) / 2;
      if (edge) {
        vol.set(x, H, z, BlockState::LOG);
      } else if (channel) {
        vol.set(x, H, z, BlockState::WATER);
      } else {
        vol.set(x, H, z, BlockState::DIRT);
        vol.set(x, H + 1, z, BlockState::WHEAT);
      }
    }
}

void stampWell(const Volume &vol, const Settlement &s, const Building &b) {
  const int H = b.floor;
  const BlockState stone = s.style == SettlementStyle::Sandstone ? BlockState::SANDSTONE : BlockState::COBBLESTONE;
  const int cx = (b.plot.x0 + b.plot.x1) / 2, cz = (b.plot.z0 + b.plot.z1) / 2;
  for (int x = b.plot.x0; x <= b.plot.x1; x++)
    for (int z = b.plot.z0; z <= b.plot.z1; z++) {
      if (!vol.inColumnRange(x, z))
        continue;
      for (int h = H - 4; h < H; h++)
        if (!blockProperties(vol.get(x, h, z)).solid)
          vol.set(x, h, z, stone);
      for (int h = H + 1; h <= H + 6; h++)
        vol.set(x, h, z, BlockState::AIR);
      vol.set(x, H, z, stone);
      const int dx = std::abs(x - cx), dz = std::abs(z - cz);
      if (dx <= 1 && dz <= 1) {
        if (dx == 0 && dz == 0) {
          for (int h = H - 3; h <= H; h++)
            vol.set(x, h, z, BlockState::WATER);
        } else {
          vol.set(x, H + 1, z, stone);
        }
        if (dx == 1 && dz == 1)
          for (int h = H + 2; h <= H + 3; h++)
            vol.set(x, h, z, s.style == SettlementStyle::Sandstone ? stone : BlockState::LOG);
        vol.set(x, H + 4, z, s.style == SettlementStyle::Sandstone ? stone : BlockState::PLANKS);
      }
    }
}

// Walls, floors, windows, door, roof, ceiling lamps, then the planned interior.
void stampBuilding(const Volume &vol, const Settlement &s, const Building &b) {
  if (b.type == BuildingType::Farm)
    return stampFarm(vol, b);
  if (b.type == BuildingType::Well)
    return stampWell(vol, s, b);

  const Palette p = paletteFor(s.style, b.type, b.seed);
  const int H = b.floor;
  const int storeyHeight = b.type == BuildingType::Chapel ? 7 : 5; // floor to next floor
  const int top = H + storeyHeight * b.storeys;                    // ceiling slab of the top storey
  const IRect &r = b.plot;
  const bool ridgeAlongX = r.width() >= r.depth();
  const int across = ridgeAlongX ? r.depth() : r.width();
  const int roofRise = p.flatRoof ? 1 : (across + 1) / 2 + 1;

  for (int x = r.x0 - 1; x <= r.x1 + 1; x++) {
    for (int z = r.z0 - 1; z <= r.z1 + 1; z++) {
      if (!vol.inColumnRange(x, z))
        continue;
      const bool inside = r.contains(x, z);
      if (inside) {
        // Foundation down to the ground, floor, and air for the whole height.
        for (int h = H - 8; h < H; h++)
          if (!blockProperties(vol.get(x, h, z)).solid || isFluid(vol.get(x, h, z)))
            vol.set(x, h, z, p.foundation);
        const bool wall = x == r.x0 || x == r.x1 || z == r.z0 || z == r.z1;
        vol.set(x, H, z, wall ? p.foundation : p.floor);
        for (int h = H + 1; h <= top + roofRise + 1; h++)
          vol.set(x, h, z, BlockState::AIR);
        const bool corner = (x == r.x0 || x == r.x1) && (z == r.z0 || z == r.z1);
        for (int storey = 0; storey < b.storeys; storey++) {
          const int base = H + storeyHeight * storey;
          if (wall) {
            for (int h = base + 1; h < base + storeyHeight; h++) {
              BlockState w = corner ? p.pillar
                             : (storey == 0 && b.storeys > 1 && p.lowerWall != BlockState::AIR) ? p.lowerWall
                                                                                                : p.wall;
              // Windows: two rows high, every third wall cell, not next to corners or the door.
              const int along = (x == r.x0 || x == r.x1) ? z - r.z0 : x - r.x0;
              const int alongLen = (x == r.x0 || x == r.x1) ? r.depth() : r.width();
              const bool nearDoor = std::abs(x - b.door.x) + std::abs(z - b.door.z) <= 1;
              const bool windowRow = h >= base + 2 && h <= base + (b.type == BuildingType::Chapel ? 5 : 3);
              if (!corner && !nearDoor && windowRow && along % 3 == 2 && along < alongLen - 2) {
                if (b.type == BuildingType::Chapel) {
                  static constexpr BlockState STAINED[5] = {
                      BlockState::STAINED_GLASS_RED, BlockState::STAINED_GLASS_YELLOW, BlockState::STAINED_GLASS_GREEN,
                      BlockState::STAINED_GLASS_BLUE, BlockState::STAINED_GLASS_PURPLE};
                  w = STAINED[cellHash(x, h, z, b.seed) % 5];
                } else {
                  w = BlockState::GLASS;
                }
              }
              vol.set(x, h, z, w);
            }
          }
          // Ceiling / next floor slab, with a lamp in the middle of the room.
          const int slab = base + storeyHeight;
          const bool lamp = x == (r.x0 + r.x1) / 2 && z == (r.z0 + r.z1) / 2;
          vol.set(x, slab, z, corner ? p.pillar : (wall ? p.wall : (lamp ? BlockState::LAMP_GLOW : p.ceiling)));
        }
      }
      // Roof: a gable along the longer side with a one-block overhang, sloped with stairs (flat
      // with a parapet for sandstone). Gable ends are filled with wall.
      if (p.flatRoof) {
        // A roof layer over the top ceiling (its lamp would show), and a parapet.
        if (inside) {
          vol.set(x, top + 1, z, p.wall);
          if (x == r.x0 || x == r.x1 || z == r.z0 || z == r.z1)
            vol.set(x, top + 2, z, p.wall);
        }
        continue;
      }
      const int dLow = ridgeAlongX ? z - (r.z0 - 1) : x - (r.x0 - 1);
      const int dHigh = ridgeAlongX ? (r.z1 + 1) - z : (r.x1 + 1) - x;
      const int d = std::min(dLow, dHigh);
      const int roofH = top + 1 + d;
      BlockState roofBlock = p.roof;
      if (dLow != dHigh) // a slope: the low step faces the eaves
        roofBlock = furnitureState(p.roofStair, ridgeAlongX ? (dLow < dHigh ? 0 : 1) : (dLow < dHigh ? 2 : 3));
      vol.set(x, roofH, z, roofBlock);
      const bool gableEnd = ridgeAlongX ? (x == r.x0 || x == r.x1) : (z == r.z0 || z == r.z1);
      if (inside && gableEnd)
        for (int h = top + 1; h < roofH; h++)
          vol.set(x, h, z, p.wall);
    }
  }

  // Door (closed, both halves).
  vol.set(b.door.x, b.door.y, b.door.z, doorState(false, b.facing, false));
  vol.set(b.door.x, b.door.y + 1, b.door.z, doorState(true, b.facing, false));
  // A step down to the ground in front of the door, if it's lower.
  static constexpr int OUT_X[4] = {0, 0, -1, 1}, OUT_Z[4] = {-1, 1, 0, 0};
  const int fx = b.door.x + OUT_X[b.facing], fz = b.door.z + OUT_Z[b.facing];
  if (vol.inColumnRange(fx, fz)) {
    for (int h = H; h > H - 4 && !blockProperties(vol.get(fx, h, fz)).solid; h--)
      vol.set(fx, h, fz, p.foundation);
    for (int h = H + 1; h <= H + 3; h++)
      vol.set(fx, h, fz, BlockState::AIR);
  }

  // --- Outside details ---
  const uint32_t look = cellHash(r.x0, H, r.z0, b.seed);
  const bool sandstone = s.style == SettlementStyle::Sandstone;
  // Along the front wall: cells outside it, in order (u = offset along the wall).
  const bool frontAlongX = b.facing <= 1;
  const int frontLen = frontAlongX ? r.width() : r.depth();
  auto outside = [&](int u, int out) -> glm::ivec2 { // out = 1 first row in front of the wall
    if (frontAlongX)
      return {r.x0 + u, b.facing == 0 ? r.z0 - out : r.z1 + out};
    return {b.facing == 2 ? r.x0 - out : r.x1 + out, r.z0 + u};
  };
  const int doorU = frontAlongX ? b.door.x - r.x0 : b.door.z - r.z0;
  auto isFrontWindow = [&](int u) { return u % 3 == 2 && u < frontLen - 2 && std::abs(u - doorU) > 1; };

  // Front yard (2 rows to the street): a path to the door, a fence along the street with a gate gap
  // (houses), flowers and grass in between.
  {
    const BlockState pathBlock = sandstone ? BlockState::SANDSTONE : BlockState::COBBLESTONE;
    for (int u = -1; u <= frontLen; u++)
      for (int out = 1; out <= 2; out++) {
        const glm::ivec2 c = outside(u, out);
        if (!vol.inColumnRange(c.x, c.y))
          continue;
        const int g = vol.ground(c.x, c.y);
        if (g < 0 || isFluid(vol.get(c.x, g + 1, c.y)) || g < H - 3 || g > H + 1)
          continue;
        const bool path = std::abs(u - doorU) <= (b.type == BuildingType::House ? 0 : 1);
        const BlockState above = vol.get(c.x, g + 1, c.y);
        if (above != BlockState::AIR && !isPlant(above))
          continue; // something's there already (a neighbour's overhang, a lamp)
        if (path) {
          vol.set(c.x, g, c.y, pathBlock);
          vol.set(c.x, g + 1, c.y, BlockState::AIR);
          continue;
        }
        const uint32_t hsh = cellHash(c.x, g, c.y, b.seed);
        if (b.type == BuildingType::House && out == 2 && (look & 1u) && !sandstone) {
          vol.set(c.x, g + 1, c.y, furnitureState(Furniture::FENCE, frontAlongX ? 0 : 2));
        } else if (out == 1 && u >= 0 && u < frontLen && vol.get(c.x, g, c.y) == BlockState::GRASS) {
          static constexpr BlockState FLOWERS[5] = {BlockState::FLOWER_RED, BlockState::FLOWER_YELLOW,
                                                    BlockState::FLOWER_WHITE, BlockState::LAVENDER,
                                                    BlockState::FLOWER_BLUE};
          if (hsh % 3 != 0)
            vol.set(c.x, g + 1, c.y, FLOWERS[(look >> 4) % 5 == 4 ? hsh % 5 : (look >> 4) % 5]);
        } else if (sandstone && out == 1 && u >= 0 && u < frontLen && hsh % 4 == 0) {
          vol.set(c.x, g + 1, c.y, BlockState::DEAD_BUSH);
        }
      }
  }

  // Window boxes under the front windows of houses (each storey), facing the street.
  if (b.type == BuildingType::House && (look & 6u) != 0 && !sandstone) {
    for (int storey = 0; storey < b.storeys; storey++)
      for (int u = 1; u < frontLen - 1; u++) {
        if (!isFrontWindow(u))
          continue;
        const glm::ivec2 c = outside(u, 1);
        const int h = H + storeyHeight * storey + 1;
        if (vol.inColumnRange(c.x, c.y) && (vol.get(c.x, h, c.y) == BlockState::AIR || isPlant(vol.get(c.x, h, c.y))))
          vol.set(c.x, h, c.y, furnitureState(Furniture::WINDOW_BOX, b.facing));
      }
  }

  // Shops: a striped awning along the front, above the windows and door.
  if (b.type == BuildingType::Bakery || b.type == BuildingType::GeneralStore) {
    static constexpr Furniture AWNINGS[3] = {Furniture::AWNING_RED, Furniture::AWNING_GREEN, Furniture::AWNING_BLUE};
    const Furniture awning = AWNINGS[b.type == BuildingType::Bakery ? 0 : 1 + (look >> 8) % 2];
    for (int u = 1; u < frontLen - 1; u++) {
      const glm::ivec2 c = outside(u, 1);
      vol.set(c.x, H + 4, c.y, furnitureState(awning, b.facing));
    }
  } else if (b.type == BuildingType::House && !sandstone) {
    // A small slab canopy over the door.
    for (int u = doorU - 1; u <= doorU + 1; u++) {
      const glm::ivec2 c = outside(u, 1);
      if (vol.get(c.x, H + 4, c.y) == BlockState::AIR)
        vol.set(c.x, H + 4, c.y, furnitureState(Furniture::WOOD_SLAB, 0));
    }
  }

  // Chimney: up the outside of a gable end (bakeries and smithies always, most houses), opposite the
  // door if that's on a gable end.
  const bool wantsChimney = b.type == BuildingType::Bakery || b.type == BuildingType::Smithy ||
                            (b.type == BuildingType::House && (look >> 12) % 5 < 3);
  if (wantsChimney && !p.flatRoof) {
    const int ridgeTop = top + 1 + (across + 1) / 2;
    bool highEnd = (look >> 16) & 1u;
    if (ridgeAlongX && b.facing >= 2)
      highEnd = b.facing == 2;
    if (!ridgeAlongX && b.facing <= 1)
      highEnd = b.facing == 0;
    const int along = ridgeAlongX ? r.z0 + 1 + static_cast<int>((look >> 18) % std::max(1, r.depth() - 2))
                                  : r.x0 + 1 + static_cast<int>((look >> 18) % std::max(1, r.width() - 2));
    const int cx = ridgeAlongX ? (highEnd ? r.x1 + 1 : r.x0 - 1) : along;
    const int cz = ridgeAlongX ? along : (highEnd ? r.z1 + 1 : r.z0 - 1);
    if (vol.inColumnRange(cx, cz)) {
      const BlockState brick = s.style == SettlementStyle::Spruce || s.style == SettlementStyle::Snowy
                                   ? BlockState::STONE_BRICKS
                                   : BlockState::BRICKS;
      for (int h = H - 2; h <= ridgeTop + 1; h++)
        vol.set(cx, h, cz, h == ridgeTop + 1 ? BlockState::COBBLESTONE : brick);
      vol.set(cx, ridgeTop + 2, cz, BlockState::AIR);
    }
  }

  for (const auto &[pos, state] : b.interior)
    vol.set(pos.x, pos.y, pos.z, state);
}

void stampLamp(const Volume &vol, glm::ivec2 p) {
  if (!vol.inColumnRange(p.x, p.y))
    return;
  const int g = vol.ground(p.x, p.y);
  if (g < 0 || isFluid(vol.get(p.x, g + 1, p.y)))
    return;
  vol.set(p.x, g + 1, p.y, furnitureState(Furniture::LAMP_POST, 0));
  vol.set(p.x, g + 2, p.y, furnitureState(Furniture::LAMP_POST, 0));
  vol.set(p.x, g + 3, p.y, furnitureState(Furniture::STREET_LAMP, 0));
}
} // namespace

void stampSettlements(const std::vector<std::shared_ptr<const Settlement>> &settlements, BlockState *volume,
                      int workSize, int x0, int z0) {
  const Volume vol{volume, workSize, x0, z0};
  const IRect area{x0, z0, x0 + workSize - 1, z0 + workSize - 1};
  for (const auto &s : settlements) {
    if (s->kind == SettlementKind::City) {
      stampCity(*s, volume, workSize, x0, z0);
      continue;
    }
    for (const Road &r : s->roads)
      if (r.rect().overlaps(area))
        stampRoad(vol, *s, r);
    for (const Building &b : s->buildings)
      if (b.plot.grown(3).overlaps(area))
        stampBuilding(vol, *s, b);
    for (const glm::ivec2 &p : s->lamps)
      stampLamp(vol, p);
  }
}

} // namespace lve
