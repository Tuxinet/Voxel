#include <catch2/catch_test_macros.hpp>

#include "game/transit.hpp"
#include "world/world_generator.hpp"

#include <cmath>

using namespace lve;

namespace {
// The city nearest the origin for seed 1337 and its routes.
std::vector<const TransitRoute *> routesOfNearestCity(const WorldGenerator &g, TransitNetwork &net, glm::vec2 &centre) {
  std::vector<const TransitRoute *> routes;
  for (int rx = -2; rx <= 2 && routes.empty(); rx++)
    for (int rz = -2; rz <= 2 && routes.empty(); rz++)
      if (const auto *site = g.settlements().citySite(rx, rz)) {
        centre = glm::vec2(site->centre);
        net.routesNear(centre, 1200.f, routes);
      }
  return routes;
}
} // namespace

TEST_CASE("Transit timetables: continuous motion, dwelling at stops, consistent departures", "[transit]") {
  const WorldGenerator g{1337};
  TransitNetwork net{g};
  glm::vec2 centre{0.f};
  const auto routes = routesOfNearestCity(g, net, centre);
  REQUIRE(!routes.empty());

  int subways = 0, trains = 0, planes = 0;
  for (const TransitRoute *r : routes) {
    subways += r->kind == VehicleKind::Subway;
    trains += r->kind == VehicleKind::Train;
    planes += r->kind == VehicleKind::Plane;
    REQUIRE(r->cycle > 0.f);
    REQUIRE(r->length > 0.f);
    float maxSpeed = 0.f;
    for (float s : r->segmentSpeed)
      maxSpeed = std::max(maxSpeed, s);

    for (int v = 0; v < r->vehicles; v++) {
      // Continuity: no jumps larger than the fastest speed allows (+ slack for the loop seam).
      glm::vec3 prev = TransitNetwork::pose(*r, v, 1000.0).position;
      bool dwelled = false;
      for (double t = 1000.0; t < 1000.0 + r->cycle; t += 0.25) {
        const VehiclePose p = TransitNetwork::pose(*r, v, t + 0.25);
        REQUIRE(glm::length(p.position - prev) <= maxSpeed * 0.25f * 1.6f + 0.5f);
        prev = p.position;
        dwelled |= p.stop >= 0;
      }
      REQUIRE(dwelled);
    }

    // nextDeparture: the vehicle is at the stop just before and moving just after.
    for (int stop = 0; stop < static_cast<int>(r->stops.size()); stop++) {
      int vehicle = -1;
      const double dep = r->nextDeparture(5000.0, stop, &vehicle);
      REQUIRE(dep >= 5000.0);
      REQUIRE(dep < 5000.0 + r->cycle + 1.0);
      int stopBefore = -2;
      r->distanceAt(dep - 0.5, vehicle, &stopBefore);
      REQUIRE(stopBefore == stop);
      // And it arrives at the next stop after the timetabled travel time.
      const int next = (stop + 1) % static_cast<int>(r->stops.size());
      int stopAfter = -2;
      r->distanceAt(dep + r->travelTime(stop, next) + 0.5, vehicle, &stopAfter);
      REQUIRE(stopAfter == next);
    }

    // Vehicles on one route keep apart (evenly spaced departures).
    if (r->vehicles > 1) {
      const double a = r->nextDeparture(9000.0, 0);
      int v0 = -1;
      r->nextDeparture(9000.0, 0, &v0);
      const double b = r->nextDeparture(a + 1.0, 0);
      REQUIRE(b - a > r->cycle / r->vehicles * 0.9);
    }
  }
  REQUIRE(subways == 6); // three lines each way
  REQUIRE(trains >= 1);
  REQUIRE(planes >= 1);
}
