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
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lve {

class WorldGenerator;
struct TerrainShape;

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
  // Villages
  House,
  Farm,
  Smithy,
  Bakery,
  GeneralStore,
  Chapel,
  TownHall,
  Well,
  // Cities
  Apartment,     // apartment block: units off a corridor on every floor
  Townhouse,     // narrow 2-3 storey house
  Tower,         // downtown office tower with a lobby
  Shop,          // shop on the ground floor (Building::shop), apartments above
  MarketHall,
  Cinema,
  School,
  Warehouse,
  Factory,
  Park,
  Plaza,         // paved square with a monument
  TrainStation,  // intercity station (RailLine ends here)
  Terminal,      // airport terminal
  Hangar,
  ControlTower,
  Count
};
const char *buildingTypeName(BuildingType type);

// What a shop trades (Phase 5 trade tables); villages' bakery/store/smithy map onto these.
enum class ShopKind : uint8_t {
  None,
  Bakery,
  Butcher,
  Greengrocer,
  Toolsmith,
  Armorer,
  Clothing,
  Bookstore,
  Florist,
  Jeweler,
  Hardware,
  Cafe,
  GeneralStore,
  Count
};
const char *shopKindName(ShopKind kind);

// Where villagers sleep, work, sit or stand (Phase 4 reads these; the stamp places the furniture).
enum class SpotKind : uint8_t { Bed, Work, Seat, Counter };
struct Spot {
  glm::ivec3 pos; // world x, height (feet stand at pos.y), z
  SpotKind kind;
  uint8_t facing; // 0 N (-Z), 1 S (+Z), 2 W (-X), 3 E (+X)
};

struct Building {
  BuildingType type = BuildingType::House;
  ShopKind shop = ShopKind::None;
  IRect plot;       // footprint including walls
  int floor = 0;    // height of the floor block (people stand on it, feet at floor + 1)
  int facing = 0;   // side with the door: 0 N (-Z), 1 S (+Z), 2 W (-X), 3 E (+X)
  int storeys = 1;
  int height = 0;   // city buildings: height of the roof slab (stamped up to here)
  uint32_t seed = 0;
  bool procedural = false; // city buildings: interior generated per floor (cityInterior), not stored
  glm::ivec3 door{0}; // world x, height of the door's bottom half, z
  // Interior furniture (world x, height, z) and the spots it creates.
  std::vector<std::pair<glm::ivec3, BlockState>> interior;
  std::vector<Spot> spots;
};

enum class RoadKind : uint8_t { Lane, Street, Avenue };

// Axis-aligned street segment from a to b (inclusive), 2 * halfWidth + 1 wide. City streets have a
// fixed surface height (bridges where the ground is lower); village lanes follow the ground.
struct Road {
  glm::ivec2 a, b;
  int halfWidth = 1;
  RoadKind kind = RoadKind::Lane;
  int surface = -1; // height of the road surface block, -1 = follow the ground
  IRect rect() const {
    return {std::min(a.x, b.x) - halfWidth, std::min(a.y, b.y) - halfWidth, std::max(a.x, b.x) + halfWidth,
            std::max(a.y, b.y) + halfWidth};
  }
};

// A rail line (subway or intercity): an axis-aligned polyline of track at given heights (the
// height of the rail block; trains ride on it), with stops (distance along the line).
struct TransitLine {
  enum class Kind : uint8_t { Subway, Intercity };
  Kind kind = Kind::Subway;
  uint32_t id = 0;
  std::vector<glm::vec3> points; // x, rail height, z (axis-aligned between consecutive points)
  std::vector<float> stops;      // distances along the line where trains stop
  float length() const;
  glm::vec3 at(float distance, glm::vec3 *direction = nullptr) const;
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

  // Cities only.
  int level = 0;                  // street level: height of the road/floor surface blocks
  IRect core;                     // the street grid; graded flat
  IRect airport;                  // runway area (empty rect if none)
  std::vector<IRect> runways;
  std::vector<TransitLine> subway; // tunnels under the avenues
  // Per subway line: runs along x (true) or z, and its centre line's offset from the city centre
  // across the line (the avenue it runs under). Stations: line i owns stations[5 * i .. 5 * i + 4].
  std::vector<std::pair<bool, int>> subwayAxes;
  // Subway station boxes (world rect, platform floor height) and entrance stair shafts.
  struct Station {
    IRect box;
    int floor;
    std::vector<IRect> stairs; // shafts from the platform up to the sidewalk
    glm::ivec2 exit;           // sidewalk cell at the top of the first stair
  };
  std::vector<Station> stations;
  // Intercity stations: platform rect, track height and the outward direction (0 N,1 S,2 W,3 E).
  struct RailTerminal {
    IRect platform;
    int track;
    int direction;
    glm::ivec2 trackStart; // where the track leaves the station (lane 0)
    // Lines to several cities on this side each get their own pair of tracks: lane k is shifted
    // RAIL_LANE_STEP * k across (towards the side away from the hall), sharing island platforms.
    int lanes = 1;
    static constexpr int RAIL_LANE_STEP = -9;
  };
  std::vector<RailTerminal> terminals;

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
  // Keep trees, plants, waterfalls, caves near the surface and ravines out: 1 village, 2 city
  // (caves stay below the subway).
  uint8_t settled = 0;
};

// An intercity rail line between two cities' stations, with its track height profile.
struct RailLine {
  TransitLine line;          // points: station A ... corner ... station B (heights = track)
  IRect bounds;              // the track (+ margin)
  std::vector<float> profile; // track height every RAIL_STEP blocks along the line
  static constexpr int RAIL_STEP = 16;
  float heightAt(float distance) const;
};

// Owned by a WorldGenerator; thread-safe. Plans settlements on demand and caches them.
class SettlementIndex {
public:
  static constexpr int VILLAGE_REGION = 640;
  static constexpr int VILLAGE_MARGIN = 165; // village centres stay this far inside their region
  static constexpr int CITY_REGION = 16384;  // at most one city per region (extremely rare)
  static constexpr int CITY_MARGIN = 2200;   // city centres stay this far inside their region
  static constexpr int CITY_HALF = 518;      // core: the avenue grid spans centre +- this
  static constexpr int CITY_REACH = 1000;    // nothing of a city is further than this from its centre

  explicit SettlementIndex(const WorldGenerator &generator) : generator{generator} {}

  // The village planned for a region (null if none).
  std::shared_ptr<const Settlement> villageInRegion(int rx, int rz) const;
  // A city region's site (centre and street level), without planning the layout; nullopt if none.
  struct CitySite {
    glm::ivec2 centre;
    int level;
  };
  const CitySite *citySite(int rx, int rz) const;
  // The city planned for a region (null if none).
  std::shared_ptr<const Settlement> cityInRegion(int rx, int rz) const;
  // All settlements whose bounds overlap the rectangle.
  void overlapping(const IRect &area, std::vector<std::shared_ptr<const Settlement>> &out) const;
  // Intercity rail lines whose track passes through the rectangle.
  void railLines(const IRect &area, std::vector<std::shared_ptr<const RailLine>> &out) const;
  // All intercity lines starting or ending at the city of region (rx, rz).
  void railLinesOfCity(int rx, int rz, std::vector<std::shared_ptr<const RailLine>> &out) const;
  // Grading and "settled" flag for a column (cheap; called per lattice node and column), given
  // the column's natural shape (water stays water).
  SettlementGrade gradeAt(int x, int z, const TerrainShape &natural) const;

private:
  std::shared_ptr<const Settlement> planVillage(int rx, int rz) const;
  std::shared_ptr<const Settlement> planCity(int rx, int rz, const CitySite &site) const;
  std::shared_ptr<const RailLine> planRail(int ax, int az, int bx, int bz) const;
  // The 1-2 cities each city connects to (neighbouring regions), in a stable order.
  std::vector<glm::ivec2> cityNeighbours(int rx, int rz) const;

public:
  // Cities linked by rail to the city of region (rx, rz): its nearest neighbours plus the ones
  // that picked it, in a canonical order.
  std::vector<glm::ivec2> cityPartners(int rx, int rz) const;
  // Lane at city (rx, rz) of the line to region `other` (0 or 1), and lanes on a side of a city.
  int railLane(int rx, int rz, glm::ivec2 other) const;
  int railLanes(int rx, int rz, int side) const;
  // Index of `other` among all of the city's partners (airport gates), and how many there are.
  int partnerIndex(int rx, int rz, glm::ivec2 other) const;

private:

  const WorldGenerator &generator;
  mutable std::mutex mutex;
  mutable std::unordered_map<int64_t, std::shared_ptr<const Settlement>> villages; // null = none
  mutable std::unordered_map<int64_t, std::unique_ptr<CitySite>> sites;          // null = none
  mutable std::unordered_map<int64_t, std::shared_ptr<const Settlement>> cities;
  mutable std::unordered_map<int64_t, std::shared_ptr<const RailLine>> rails; // key: ordered pair
};

// Procedural interior of a city building's floor: calls emit(x, height, z, state) for each block
// (furniture, interior walls, stairs) and spot(Spot) for villager spots. `storey` 0 = ground.
// Shared by the stamp and the planner (which collects the spots), so both agree.
void cityInterior(const Settlement &s, const Building &b, int storey,
                  const std::function<void(int, int, int, BlockState)> &emit,
                  const std::function<void(const Spot &)> &spot);
// Storey floor heights of a city building (ground floor first).
int cityStoreyBase(const Building &b, int storey);
int cityStoreyCount(const Building &b);
// Column (x, z) where people go up and down between storeys (the stairwell).
glm::ivec2 buildingStairs(const Building &b);
// The cell just outside a building's door (where routes to and from it start).
glm::ivec2 buildingDoorstep(const Building &b);
// Storeys: the feet height on storey `storey`, and the storey of a feet height (-1 if none).
int buildingStoreyFeet(const Building &b, int storey);
int buildingStorey(const Building &b, int feetHeight);
// Walking the stairs from storey `from` up to storey `to` (> from): feet waypoints (world x,
// feet height, z) from the floor cell before the first step to the floor cell after the last.
std::vector<glm::ivec3> buildingStairClimb(const Building &b, int from, int to);

// Writes the settlements' streets and buildings into a generator work volume (heights upward:
// column(lx, lz)[CHUNK_SIZE_Y - height]).
void stampSettlements(const std::vector<std::shared_ptr<const Settlement>> &settlements, BlockState *volume,
                      int workSize, int x0, int z0);
// Same for intercity rail track (viaducts, cuttings, tunnels, track).
void stampRailLines(const std::vector<std::shared_ptr<const RailLine>> &lines, BlockState *volume, int workSize,
                    int x0, int z0);
// City pieces (settlement_city_stamp.cpp).
void stampCity(const Settlement &s, BlockState *volume, int workSize, int x0, int z0);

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
