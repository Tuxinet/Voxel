#pragma once

// Timetabled transit: subway trains, intercity trains and planes. A vehicle's pose is a pure
// function of (route, vehicle index, transit clock), so the server and every client compute the
// same positions from the world seed without sending them. Only boarding state is networked.
//
// Routes are closed loops (x, height, z: the height passengers' feet stand at, measured upward),
// with stops where vehicles dwell. Between stops vehicles accelerate, cruise at each segment's
// speed, and brake (trapezoid in "segment time").

#include "world/settlement.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace lve {

class WorldGenerator;

enum class VehicleKind : uint8_t { Subway, Train, Plane };

struct RiderState {
  bool riding = false;
  uint64_t routeKey = 0;
  int32_t vehicle = 0;
  int32_t car = 0;
  glm::vec3 seatOffset{0.f}; // car-local space (-Y up, +Z forward, z in [-carLength, 0])
};

struct VehicleHit {
  uint64_t routeKey = 0;
  int32_t vehicle = 0;
  int32_t car = 0;
  VehicleKind kind = VehicleKind::Subway;
  bool stopped = false;
  float distance = 0.f;
};

struct TransitRoute {
  uint64_t key = 0;
  VehicleKind kind = VehicleKind::Subway;
  std::vector<glm::vec3> points;    // closed loop: points.back() == points.front()
  std::vector<float> segmentSpeed;  // blocks/s per segment
  std::vector<float> stops;         // ascending distances along the loop
  float dwell = 10.f;               // seconds at each stop
  float accelTime = 6.f;            // seconds to reach cruise speed
  int vehicles = 1;
  int cars = 1;
  float carLength = 9.f;
  float carWidth = 3.f;
  // Timetable offset (seconds): routes sharing tracks, runways or platforms don't run in lockstep.
  double phase = 0.0;

  // Derived by build().
  std::vector<float> cumulative; // distance at each point
  float length = 0.f;
  float cycle = 0.f;
  struct Run {
    float start;     // time at the end of the dwell (departure)
    float duration;  // real seconds of the run
    float tau;       // seconds at segment speeds without acceleration
    float d0, d1;    // distances (d1 may exceed length: wraps)
  };
  std::vector<Run> runs; // runs[i]: from stops[i] to stops[i+1] (wrapping)
  std::vector<float> dwellStart; // time the dwell at stop i starts
  void build();

  // Distance along the loop of vehicle `v` at clock `t`; sets `stopOut` to the stop index while
  // dwelling, else -1.
  float distanceAt(double t, int v, int *stopOut = nullptr) const;
  glm::vec3 positionAt(float distance, glm::vec3 *direction = nullptr) const;
  // Earliest departure from `stop` at or after `t` (any vehicle); returns its time.
  double nextDeparture(double t, int stop, int *vehicleOut = nullptr) const;
  // Seconds from leaving `fromStop` to arriving (dwell start) at `toStop` going forward.
  double travelTime(int fromStop, int toStop) const;
  int nearestStop(glm::vec3 p) const;

private:
  std::vector<float> tauCumulative; // segment time at each point
  float tauAt(float distance) const;        // segment time from the loop start (distance may wrap)
  float distanceAtTau(float tau) const;     // inverse
  float runDistance(const Run &r, float t) const; // t in [0, duration]
};

struct VehiclePose {
  uint64_t routeKey = 0;
  int vehicle = 0;
  VehicleKind kind = VehicleKind::Subway;
  glm::vec3 position{0.f}; // reference point of the first car (floor, upward height)
  glm::vec3 direction{1.f, 0.f, 0.f};
  float distance = 0.f;
  int stop = -1; // dwelling at this stop, else -1
  int cars = 1;
  float carLength = 9.f;
  float carWidth = 3.f;
  // Floor reference point and direction of car `c` (cars trail behind the first).
  glm::vec3 carPosition(const TransitRoute &route, int c, glm::vec3 *dir = nullptr) const;
};

// Routes around the world, built lazily from the world generator's settlements (thread-safe;
// the server and the client each own one).
class TransitNetwork {
public:
  explicit TransitNetwork(const WorldGenerator &generator) : generator{generator} {}

  // Routes of the cities within `radius` of `pos` (x, z) and the lines/flights between them.
  void routesNear(glm::vec2 pos, float radius, std::vector<const TransitRoute *> &out);
  const TransitRoute *route(uint64_t key) const;
  // The subway routes of one city (key from cityRouteKey), used by villager commutes.
  static uint64_t subwayKey(const Settlement &city, int line);
  static VehiclePose pose(const TransitRoute &route, int vehicle, double t);
  static float carHeight(VehicleKind kind);
  static glm::vec3 toChunkLocalFeet(glm::vec3 upwardPos);
  static glm::mat4 carTransform(const TransitRoute &route, const VehiclePose &pose, int car);
  static glm::vec3 riderWorldFeet(const TransitRoute &route, const RiderState &rider, double t);
  void vehiclesNear(glm::vec2 pos, float radius, double t, std::vector<VehiclePose> &out);
  std::optional<VehicleHit> raycastVehicles(glm::vec3 origin, glm::vec3 direction, float maxDistance, double t);

private:
  void addCityRoutes(int rx, int rz);

  const WorldGenerator &generator;
  mutable std::mutex mutex;
  std::unordered_map<int64_t, bool> citiesDone;
  std::unordered_map<uint64_t, std::unique_ptr<TransitRoute>> routes;
};

} // namespace lve
