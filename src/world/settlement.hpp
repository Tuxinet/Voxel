#pragma once

// Settlements (villages; cities later): planned globally, stamped per chunk.
//
// A settlement's layout is a pure function of (seed, region), planned once from cheap 2D samples
// of the *natural* terrain (no settlement grading) and cached, so every chunk agrees on it. The
// generator then
//   - grades the terrain under building plots in shapeAt (SettlementIndex::gradeAt),
//   - keeps caves, ravines, trees, plants and waterfalls out of settled ground,
//   - stamps streets and buildings into each chunk's work volume (stampSettlements).
// Heights here are measured upward (like the generator); world x/z.

#include "block_types.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lve {

class WorldGenerator;

// Inclusive integer rectangle in world x/z.
struct IRect {
  int x0 = 0, z0 = 0, x1 = -1, z1 = -1;
  bool contains(int x, int z) const { return x >= x0 && x <= x1 && z >= z0 && z <= z1; }
  bool overlaps(const IRect &o, int gap = 0) const {
    return x0 - gap <= o.x1 && o.x0 <= x1 + gap && z0 - gap <= o.z1 && o.z0 <= z1 + gap;
  }
  // Chebyshev-ish distance from the rectangle (0 inside).
  int distance(int x, int z) const {
    const int dx = x < x0 ? x0 - x : (x > x1 ? x - x1 : 0);
    const int dz = z < z0 ? z0 - z : (z > z1 ? z - z1 : 0);
    return dx > dz ? dx : dz;
  }
  int width() const { return x1 - x0 + 1; }
  int depth() const { return z1 - z0 + 1; }
  IRect grown(int g) const { return {x0 - g, z0 - g, x1 + g, z1 + g}; }
};

enum class SettlementKind : uint8_t { Village, City };
enum class SettlementStyle : uint8_t { Oak, Spruce, Sandstone, Savanna, Snowy };

enum class BuildingType : uint8_t {
  House,
  Farm,
  Smithy,
  Bakery,
  GeneralStore,
  Chapel,
  TownHall,
  Well,
  Count
};
const char *buildingTypeName(BuildingType type);

// Where villagers sleep, work, sit or stand (Phase 4 reads these; the stamp places the furniture).
enum class SpotKind : uint8_t { Bed, Work, Seat, Counter };
struct Spot {
  glm::ivec3 pos; // world x, height (feet stand at pos.y), z
  SpotKind kind;
  uint8_t facing; // 0 N (-Z), 1 S (+Z), 2 W (-X), 3 E (+X)
};

struct Building {
  BuildingType type = BuildingType::House;
  IRect plot;       // footprint including walls
  int floor = 0;    // height of the floor block (people stand on it, feet at floor + 1)
  int facing = 0;   // side with the door: 0 N (-Z), 1 S (+Z), 2 W (-X), 3 E (+X)
  int storeys = 1;
  uint32_t seed = 0;
  glm::ivec3 door{0}; // world x, height of the door's bottom half, z
  // Interior furniture (world x, height, z) and the spots it creates.
  std::vector<std::pair<glm::ivec3, BlockState>> interior;
  std::vector<Spot> spots;
};

// Axis-aligned street segment from a to b (inclusive), 2 * halfWidth + 1 wide.
struct Road {
  glm::ivec2 a, b;
  int halfWidth = 1;
  IRect rect() const {
    return {std::min(a.x, b.x) - halfWidth, std::min(a.y, b.y) - halfWidth, std::max(a.x, b.x) + halfWidth,
            std::max(a.y, b.y) + halfWidth};
  }
};

struct Settlement {
  SettlementKind kind = SettlementKind::Village;
  SettlementStyle style = SettlementStyle::Oak;
  uint32_t seed = 0;
  glm::ivec2 centre{0};
  IRect bounds; // everything the settlement touches (plots, roads, grading skirt)
  std::vector<Building> buildings;
  std::vector<Road> roads;
  std::vector<glm::ivec2> lamps; // street lamp columns (next to roads)

  // Spatial index: buildings and roads per 16x16 cell over `bounds`.
  static constexpr int CELL = 16;
  int gridX0 = 0, gridZ0 = 0, gridW = 0, gridH = 0;
  std::vector<std::vector<uint16_t>> cellBuildings, cellRoads;
  void buildIndex();
  template <typename F> void forBuildingsNear(int x, int z, int radius, F &&f) const;
  template <typename F> void forRoadsNear(int x, int z, int radius, F &&f) const;
};

// Terrain influence of settlements on one column.
struct SettlementGrade {
  float height = 0.f; // target base height (graded plots)
  float weight = 0.f; // 0 = natural terrain .. 1 = fully graded
  bool settled = false; // keep trees, plants, waterfalls, caves near the surface and ravines out
};

// Owned by a WorldGenerator; thread-safe. Plans settlements on demand and caches them.
class SettlementIndex {
public:
  static constexpr int VILLAGE_REGION = 640;
  static constexpr int VILLAGE_MARGIN = 165; // village centres stay this far inside their region

  explicit SettlementIndex(const WorldGenerator &generator) : generator{generator} {}

  // The village planned for a region (null if none).
  std::shared_ptr<const Settlement> villageInRegion(int rx, int rz) const;
  // All settlements whose bounds overlap the rectangle.
  void overlapping(const IRect &area, std::vector<std::shared_ptr<const Settlement>> &out) const;
  // Grading and "settled" flag for a column (cheap; called per lattice node and column).
  SettlementGrade gradeAt(int x, int z) const;

private:
  std::shared_ptr<const Settlement> planVillage(int rx, int rz) const;

  const WorldGenerator &generator;
  mutable std::mutex mutex;
  mutable std::unordered_map<int64_t, std::shared_ptr<const Settlement>> villages; // null = none
};

// Writes the settlements' streets and buildings into a generator work volume (heights upward:
// column(lx, lz)[CHUNK_SIZE_Y - height]). `groundY` is updated where buildings replace ground.
void stampSettlements(const std::vector<std::shared_ptr<const Settlement>> &settlements, BlockState *volume,
                      int workSize, int x0, int z0);

// --- template definitions ---
template <typename F> void Settlement::forBuildingsNear(int x, int z, int radius, F &&f) const {
  if (gridW == 0)
    return;
  const int cx0 = std::max(0, (x - radius - gridX0) / CELL), cx1 = std::min(gridW - 1, (x + radius - gridX0) / CELL);
  const int cz0 = std::max(0, (z - radius - gridZ0) / CELL), cz1 = std::min(gridH - 1, (z + radius - gridZ0) / CELL);
  if (x + radius < gridX0 || z + radius < gridZ0)
    return;
  for (int cx = cx0; cx <= cx1; cx++)
    for (int cz = cz0; cz <= cz1; cz++)
      for (uint16_t i : cellBuildings[static_cast<size_t>(cx) * gridH + cz])
        f(buildings[i]);
}
template <typename F> void Settlement::forRoadsNear(int x, int z, int radius, F &&f) const {
  if (gridW == 0)
    return;
  const int cx0 = std::max(0, (x - radius - gridX0) / CELL), cx1 = std::min(gridW - 1, (x + radius - gridX0) / CELL);
  const int cz0 = std::max(0, (z - radius - gridZ0) / CELL), cz1 = std::min(gridH - 1, (z + radius - gridZ0) / CELL);
  if (x + radius < gridX0 || z + radius < gridZ0)
    return;
  for (int cx = cx0; cx <= cx1; cx++)
    for (int cz = cz0; cz <= cz1; cz++)
      for (uint16_t i : cellRoads[static_cast<size_t>(cx) * gridH + cz])
        f(roads[i]);
}

} // namespace lve
