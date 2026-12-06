#include <catch2/catch_test_macros.hpp>

#include "game/population.hpp"
#include "world/world_generator.hpp"

#include <cmath>

using namespace lve;

namespace {
constexpr double DAY = 1200.0; // seconds per game day (20 minutes)

std::shared_ptr<const Settlement> nearestVillage(const WorldGenerator &g) {
  std::vector<std::shared_ptr<const Settlement>> found;
  g.settlements().overlapping({-3000, -3000, 3000, 3000}, found);
  for (const auto &s : found)
    if (s->kind == SettlementKind::Village)
      return s;
  return nullptr;
}

void checkDays(Population &pop, int64_t day, int &atWork, int &employed, int &inBed) {
  int budget = 1 << 30;
  const double dayStart = 100000.0 + static_cast<double>(day) * DAY;
  for (size_t i = 0; i < pop.residents().size(); i++) {
    const Resident &r = pop.residents()[i];
    ResidentState night, noon;
    REQUIRE(pop.stateAt(i, dayStart + 3.0 / 24.0 * DAY, dayStart, DAY, day, night, budget));
    // 3 AM: asleep in bed.
    REQUIRE(night.activity == ResidentState::Activity::Sleeping);
    REQUIRE(night.pose == VillagerPose::Lie);
    inBed++;
    REQUIRE(pop.stateAt(i, dayStart + 11.0 / 24.0 * DAY, dayStart, DAY, day, noon, budget));
    if (r.work >= 0) {
      employed++;
      if (noon.activity == ResidentState::Activity::Working) {
        atWork++;
        const Spot &spot = pop.settlement().buildings[static_cast<size_t>(r.work)].spots[r.workSpot];
        REQUIRE(glm::length(noon.position - glm::vec3(spot.pos)) < 0.01f);
      }
    }
    // Walking positions are continuous through the day (no jumps beyond walking speed, except
    // getting on and off vehicles).
    ResidentState prev;
    REQUIRE(pop.stateAt(i, dayStart, dayStart, DAY, day, prev, budget));
    for (double t = dayStart; t < dayStart + DAY; t += 0.5) {
      ResidentState st;
      REQUIRE(pop.stateAt(i, t, dayStart, DAY, day, st, budget));
      if (st.walking && prev.walking && prev.position.y >= 0.f && st.position.y >= 0.f) {
        const glm::vec2 a{prev.position.x, prev.position.z}, b{st.position.x, st.position.z};
        REQUIRE(glm::length(b - a) <= r.speed * 0.5f + 0.05f);
      }
      prev = st;
    }
  }
}
} // namespace

TEST_CASE("Village residents sleep, work their shifts and walk continuously", "[population]") {
  const WorldGenerator g{1337};
  const auto village = nearestVillage(g);
  REQUIRE(village);
  Population pop{village, nullptr};
  REQUIRE(pop.residents().size() >= 8);
  int atWork = 0, employed = 0, inBed = 0;
  checkDays(pop, 1, atWork, employed, inBed); // a weekday
  REQUIRE(employed > 0);
  REQUIRE(atWork * 10 >= employed * 9); // nearly everyone employed is at work at 11:00
  // Weekend: nobody at work.
  int weekendWork = 0, e2 = 0, b2 = 0;
  checkDays(pop, 5, weekendWork, e2, b2);
  REQUIRE(weekendWork == 0);
}

TEST_CASE("City residents commute, some by subway, riding inside the train", "[population]") {
  const WorldGenerator g{1337};
  TransitNetwork transit{g};
  std::shared_ptr<const Settlement> city;
  for (int rx = -2; rx <= 2 && !city; rx++)
    for (int rz = -2; rz <= 2 && !city; rz++)
      city = g.settlements().cityInRegion(rx, rz);
  REQUIRE(city);
  std::vector<const TransitRoute *> routes;
  transit.routesNear(glm::vec2(city->centre), 800.f, routes);
  Population pop{city, &transit};
  REQUIRE(pop.residents().size() > 5000);

  // Find riders during the morning rush on a weekday (sample residents to keep the test fast).
  const int64_t day = 2;
  const double dayStart = 200000.0 + day * DAY;
  int budget = 1 << 30, riders = 0, checked = 0;
  for (size_t i = 0; i < pop.residents().size() && checked < 1500; i += 7, checked++) {
    if (pop.residents()[i].work < 0)
      continue;
    for (double h = 5.0; h < 10.0; h += 0.05) {
      ResidentState st;
      REQUIRE(pop.stateAt(i, dayStart + h / 24.0 * DAY, dayStart, DAY, day, st, budget));
      if (!st.riding)
        continue;
      riders++;
      // The rider is inside one of the train's cars (within its length behind the front).
      const TransitRoute *route = transit.route(st.routeKey);
      REQUIRE(route);
      const VehiclePose vp = TransitNetwork::pose(*route, st.vehicle, dayStart + h / 24.0 * DAY);
      const float behind = st.rideOffset;
      REQUIRE(behind >= 0.f);
      REQUIRE(behind <= route->cars * (route->carLength + 1.f));
      const glm::vec3 seat = route->positionAt(vp.distance - behind);
      REQUIRE(glm::length(glm::vec2(seat.x, seat.z) - glm::vec2(st.position.x, st.position.z)) < 1.5f);
      break;
    }
  }
  REQUIRE(riders > 0);
}
