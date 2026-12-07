#pragma once

// The people of a settlement and their days. Every resident is a deterministic record (home bed,
// job, leisure place, look, schedule times); where a resident is at a given moment is a pure
// function of the world clock, computed from today's plan (sleep, breakfast, commute, work,
// commute, leisure trip, home, sleep). Commutes walk the street graph (sidewalks in cities) and,
// for long trips in cities, ride the subway on its timetable.
//
// Heights are "feet heights" measured upward (the air cell people stand in); a negative height
// means "on the ground here" (village lanes follow the terrain).

#include "game/transit.hpp"
#include "game/villager_look.hpp"
#include "world/settlement.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace lve {

struct Resident {
  uint32_t key = 0; // stable across sessions (settlement seed, home, bed)
  uint16_t home = 0, homeSpot = 0;
  int32_t work = -1;
  uint16_t workSpot = 0;
  int32_t leisure = -1;
  int32_t lunch = -1;  // workers: café/park/plaza near work for the lunch break (-1: eat at work)
  int32_t errand = -1; // a shop near home to go shopping at
  VillagerRole role = VillagerRole::Unemployed;
  uint32_t look = 0;
  float wake = 7.f, workStart = 9.f, workEnd = 17.f, bedtime = 22.5f, speed = 1.35f;
  glm::vec2 homeXZ{0.f}, workXZ{0.f};
};

struct WalkPath {
  std::vector<glm::vec3> points;
  std::vector<float> cumulative;
  std::vector<glm::ivec3> doors; // door cells (bottom half) on the way
  float length = 0.f;
  void add(glm::vec3 p);
  void append(const WalkPath &o);
  void finish();
  glm::vec3 at(float distance, glm::vec3 *direction = nullptr) const;
};

struct ResidentState {
  glm::vec3 position{0.f}; // x, feet height (< 0: on the ground), z
  float yaw = 0.f;
  VillagerPose pose = VillagerPose::Stand;
  bool walking = false;
  bool riding = false;
  uint64_t routeKey = 0;
  int vehicle = 0;
  float rideOffset = 0.f; // distance behind the first car's front
  float rideSide = 0.f;   // across the car
  std::vector<glm::ivec3> nearbyDoors; // doors within reach right now (to open)
  int building = -1;                   // indoors at a spot in this building (-1: outside or moving)
  enum class Activity : uint8_t { Sleeping, Home, Commuting, Working, Leisure } activity = Activity::Home;
};

class Population {
public:
  Population(std::shared_ptr<const Settlement> settlement, TransitNetwork *transit);

  const Settlement &settlement() const { return *s; }
  std::shared_ptr<const Settlement> settlementShared() const { return s; }
  const std::vector<Resident> &residents() const { return people; }

  // State of resident `i` at transit time `now`. `dayStart` is the transit time of 0:00 today,
  // `dayLength` the seconds per game day, `day` today's index (weekends: day % 7 >= 5).
  // Building a plan costs routing; `planBudget` limits how many plans may be built this call
  // round (returns false if the plan wasn't ready).
  bool stateAt(size_t i, double now, double dayStart, double dayLength, int64_t day, ResidentState &out,
               int &planBudget);

private:
  struct StreetNode {
    glm::vec2 p;
    glm::vec2 offset; // sidewalk offset (cities)
    std::vector<std::pair<int, float>> edges;
  };
  struct RoadPoint {
    int road;
    glm::vec2 p;
  };
  struct Trip {
    WalkPath streets;      // doorstep to doorstep, or to the first station's platform (subway)
    bool subway = false;
    uint64_t routeKey = 0;
    int fromStop = 0, toStop = 0;
    glm::vec3 waitPoint{0.f};
    WalkPath afterRide;    // platform to the destination's doorstep
  };
  struct Segment {
    enum class Kind : uint8_t { Spot, Walk, Wait, Ride } kind;
    double t0, t1;
    glm::vec3 pos{0.f};
    float yaw = 0.f;
    VillagerPose pose = VillagerPose::Stand;
    ResidentState::Activity activity = ResidentState::Activity::Home;
    std::shared_ptr<WalkPath> path; // Walk
    float speed = 1.35f;
    uint64_t routeKey = 0;          // Ride
    int vehicle = 0;
    float rideOffset = 0.f, rideSide = 0.f;
    int building = -1; // Spot: inside this building (not parks, plazas, farms, wells)
  };
  struct Plan {
    int64_t day = -1;
    double dayStart = 0.0, dayLength = 0.0;
    std::vector<Segment> segments;
  };

  void buildStreetGraph();
  RoadPoint nearestRoadPoint(glm::vec2 p) const;
  bool streetRoute(glm::vec2 from, glm::vec2 to, WalkPath &out) const;
  float streetHeight() const; // feet height on streets (-1 in villages)
  glm::vec3 withSidewalk(const RoadPoint &rp) const;
  std::shared_ptr<const Trip> trip(int fromBuilding, int toBuilding);
  WalkPath indoor(int building, const Spot &spot, bool leaving) const;
  // Indoor navigation: which cells of a storey's floor can be walked (from the planned layout:
  // furniture, interior walls, stairs and the holes above them), and a BFS through them.
  struct IndoorGrid {
    IRect area; // interior cells (inside the walls)
    int feet = 0;
    std::vector<uint8_t> blocked;
    bool isBlocked(int x, int z) const {
      return !area.contains(x, z) || blocked[static_cast<size_t>(x - area.x0) * area.depth() + (z - area.z0)];
    }
  };
  const IndoorGrid &indoorGrid(int building, int storey) const;
  // Cells from `from` to `to` on one storey (both included); empty if there's no way.
  std::vector<glm::ivec2> indoorPath(const IndoorGrid &grid, glm::ivec2 from, glm::ivec2 to) const;
  void buildPlan(size_t i, double dayStart, double dayLength, int64_t day, Plan &plan);
  // Appends a trip's segments starting at `t`; returns the arrival time.
  double addTrip(size_t i, int fromBuilding, const Spot *fromSpot, int toBuilding, const Spot *toSpot, double t,
                 Plan &plan, ResidentState::Activity activity);
  double tripDuration(size_t i, int fromBuilding, const Spot *fromSpot, int toBuilding, const Spot *toSpot, double t);
  Segment spotSegment(int building, const Spot &spot, double t0, double t1, ResidentState::Activity a) const;
  // Somewhere to be at `place` today: a seat (cafés, chapels, cinemas, benches), a customer's place
  // across a shop counter, or a free spot in an open place (parks, plazas). False if none.
  bool visitSpot(size_t i, int place, int64_t day, uint32_t salt, Spot &out) const;
  // From (from, fromSpot) at `start` to `spot` in `place`, stay until `until` (at least a little),
  // then back to (backTo, backSpot). Returns the arrival time back.
  double addVisit(size_t i, int from, const Spot *fromSpot, int place, const Spot &spot, double start, double until,
                  int backTo, const Spot *backSpot, Plan &plan, ResidentState::Activity a);

  std::shared_ptr<const Settlement> s;
  TransitNetwork *transit;
  std::vector<Resident> people;
  std::vector<StreetNode> nodes;
  std::vector<std::vector<int>> roadNodes; // per road: node indices sorted along it
  std::unordered_map<uint32_t, std::shared_ptr<const Trip>> trips;
  std::vector<std::unique_ptr<Plan>> plans;
  mutable std::unordered_map<uint32_t, IndoorGrid> grids; // key: building << 8 | storey
};

} // namespace lve
