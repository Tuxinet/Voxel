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
};

Palette paletteFor(SettlementStyle style, BuildingType type) {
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

  const Palette p = paletteFor(s.style, b.type);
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
              BlockState w = corner ? p.pillar : p.wall;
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
      // Roof: a gable along the longer side with a one-block overhang (flat with a parapet for
      // sandstone). Gable ends are filled with wall.
      if (p.flatRoof) {
        if (inside && (x == r.x0 || x == r.x1 || z == r.z0 || z == r.z1))
          vol.set(x, top + 1, z, p.wall);
        continue;
      }
      const int d = ridgeAlongX ? std::min(z - (r.z0 - 1), (r.z1 + 1) - z) : std::min(x - (r.x0 - 1), (r.x1 + 1) - x);
      const int roofH = top + 1 + d;
      vol.set(x, roofH, z, p.roof);
      if (s.style == SettlementStyle::Snowy)
        vol.set(x, roofH + 1, z, BlockState::SNOW);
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
      if (b.plot.grown(1).overlaps(area))
        stampBuilding(vol, *s, b);
    for (const glm::ivec2 &p : s->lamps)
      stampLamp(vol, p);
  }
}

} // namespace lve
