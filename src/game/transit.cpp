#include "transit.hpp"

#include "world/lve_chunk_size.hpp"
#include "world/world_generator.hpp"

// libs
#include <glm/gtc/matrix_transform.hpp>

// std
#include <algorithm>
#include <cmath>

namespace lve {

namespace {
int floorDiv(int a, int b) { return static_cast<int>(std::floor(static_cast<double>(a) / b)); }
int64_t regionKey(int rx, int rz) { return (static_cast<int64_t>(rx) << 32) ^ static_cast<uint32_t>(rz); }
glm::ivec2 sideDirection(int side) {
  static constexpr glm::ivec2 D[4] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
  return D[side & 3];
}
} // namespace

// --- TransitRoute ---
void TransitRoute::build() {
  cumulative.assign(points.size(), 0.f);
  for (size_t i = 1; i < points.size(); i++)
    cumulative[i] = cumulative[i - 1] + glm::length(points[i] - points[i - 1]);
  length = cumulative.empty() ? 0.f : std::max(cumulative.back(), 1.f);
  if (segmentSpeed.size() + 1 < points.size())
    segmentSpeed.resize(points.size() - 1, segmentSpeed.empty() ? 10.f : segmentSpeed.back());
  // Segment time (time at segment speeds) at each point.
  tauCumulative.assign(points.size(), 0.f);
  for (size_t i = 1; i < points.size(); i++)
    tauCumulative[i] = tauCumulative[i - 1] + (cumulative[i] - cumulative[i - 1]) / std::max(segmentSpeed[i - 1], 0.5f);
  std::sort(stops.begin(), stops.end());
  if (stops.empty())
    stops.push_back(0.f);
  runs.clear();
  dwellStart.clear();
  float t = 0.f;
  for (size_t i = 0; i < stops.size(); i++) {
    dwellStart.push_back(t);
    t += dwell;
    const float d0 = stops[i];
    const float d1 = i + 1 < stops.size() ? stops[i + 1] : stops[0] + length;
    const float tau = tauAt(d1) - tauAt(d0);
    const float a = std::min(accelTime, tau);
    runs.push_back({t, tau + a, tau, d0, d1});
    t += tau + a;
  }
  cycle = std::max(t, 1.f);
}

float TransitRoute::tauAt(float distance) const {
  const float loopTau = tauCumulative.back();
  const float laps = std::floor(distance / length);
  const float d = distance - laps * length;
  size_t seg = std::upper_bound(cumulative.begin(), cumulative.end(), d) - cumulative.begin();
  seg = std::clamp<size_t>(seg, 1, points.size() - 1) - 1;
  const float len = cumulative[seg + 1] - cumulative[seg];
  const float f = len > 0.f ? (d - cumulative[seg]) / len : 0.f;
  return laps * loopTau + tauCumulative[seg] + f * (tauCumulative[seg + 1] - tauCumulative[seg]);
}

float TransitRoute::distanceAtTau(float tau) const {
  const float loopTau = std::max(tauCumulative.back(), 1e-3f);
  const float laps = std::floor(tau / loopTau);
  const float x = tau - laps * loopTau;
  size_t seg = std::upper_bound(tauCumulative.begin(), tauCumulative.end(), x) - tauCumulative.begin();
  seg = std::clamp<size_t>(seg, 1, points.size() - 1) - 1;
  const float span = tauCumulative[seg + 1] - tauCumulative[seg];
  const float f = span > 0.f ? (x - tauCumulative[seg]) / span : 0.f;
  return laps * length + cumulative[seg] + f * (cumulative[seg + 1] - cumulative[seg]);
}

float TransitRoute::runDistance(const Run &r, float t) const {
  // Trapezoid in segment time: speed ramps 0 -> 1 over `a` seconds at both ends.
  const float a = r.duration - r.tau;
  float tau;
  if (a <= 1e-4f)
    tau = t;
  else if (t < a)
    tau = t * t / (2.f * a);
  else if (t > r.duration - a)
    tau = r.tau - (r.duration - t) * (r.duration - t) / (2.f * a);
  else
    tau = t - a * 0.5f;
  tau = std::clamp(tau, 0.f, r.tau);
  return distanceAtTau(tauAt(r.d0) + tau);
}

float TransitRoute::distanceAt(double t, int v, int *stopOut) const {
  const double shifted = t + phase + static_cast<double>(v) * cycle / std::max(vehicles, 1);
  const float x = static_cast<float>(shifted - std::floor(shifted / cycle) * cycle);
  for (size_t i = 0; i < stops.size(); i++) {
    const float ds = dwellStart[i];
    if (x >= ds && x < runs[i].start) {
      if (stopOut)
        *stopOut = static_cast<int>(i);
      return stops[i];
    }
    if (x >= runs[i].start && x < runs[i].start + runs[i].duration) {
      if (stopOut)
        *stopOut = -1;
      return std::fmod(runDistance(runs[i], x - runs[i].start), length);
    }
  }
  if (stopOut)
    *stopOut = 0;
  return stops[0];
}

glm::vec3 TransitRoute::positionAt(float distance, glm::vec3 *direction) const {
  if (points.size() < 2)
    return points.empty() ? glm::vec3{0.f} : points[0];
  float d = std::fmod(distance, length);
  if (d < 0.f)
    d += length;
  size_t seg = std::upper_bound(cumulative.begin(), cumulative.end(), d) - cumulative.begin();
  seg = std::clamp<size_t>(seg, 1, points.size() - 1) - 1;
  const glm::vec3 a = points[seg], b = points[seg + 1];
  const float len = cumulative[seg + 1] - cumulative[seg];
  const float t = len > 0.f ? (d - cumulative[seg]) / len : 0.f;
  if (direction)
    *direction = len > 0.f ? (b - a) / len : glm::vec3{1.f, 0.f, 0.f};
  return a + (b - a) * t;
}

double TransitRoute::nextDeparture(double t, int stop, int *vehicleOut) const {
  double best = 1e300;
  const double period = cycle;
  for (int v = 0; v < std::max(vehicles, 1); v++) {
    // Vehicle v leaves `stop` when (t + v * cycle / N) mod cycle == runs[stop].start.
    const double offset = phase + static_cast<double>(v) * period / std::max(vehicles, 1);
    const double base = runs[static_cast<size_t>(stop)].start - offset;
    const double k = std::ceil((t - base) / period);
    const double when = base + k * period;
    if (when < best) {
      best = when;
      if (vehicleOut)
        *vehicleOut = v;
    }
  }
  return best;
}

double TransitRoute::travelTime(int fromStop, int toStop) const {
  double t = runs[static_cast<size_t>(fromStop)].duration;
  int s = (fromStop + 1) % static_cast<int>(stops.size());
  while (s != toStop) {
    t += dwell + runs[static_cast<size_t>(s)].duration;
    s = (s + 1) % static_cast<int>(stops.size());
  }
  return t;
}

int TransitRoute::nearestStop(glm::vec3 p) const {
  int best = 0;
  float bestD = 1e30f;
  for (size_t i = 0; i < stops.size(); i++) {
    const float d = glm::length(positionAt(stops[i]) - p);
    if (d < bestD) {
      bestD = d;
      best = static_cast<int>(i);
    }
  }
  return best;
}

glm::vec3 VehiclePose::carPosition(const TransitRoute &route, int c, glm::vec3 *dir) const {
  return route.positionAt(distance - static_cast<float>(c) * (carLength + 1.f), dir);
}

// --- TransitNetwork ---
uint64_t TransitNetwork::subwayKey(const Settlement &city, int line) {
  return (1ull << 60) | (static_cast<uint64_t>(city.seed) << 8) | static_cast<uint64_t>(line + 1);
}

VehiclePose TransitNetwork::pose(const TransitRoute &route, int vehicle, double t) {
  VehiclePose p;
  p.routeKey = route.key;
  p.vehicle = vehicle;
  p.kind = route.kind;
  p.cars = route.cars;
  p.carLength = route.carLength;
  p.carWidth = route.carWidth;
  p.distance = route.distanceAt(t, vehicle, &p.stop);
  p.position = route.positionAt(p.distance, &p.direction);
  return p;
}

const TransitRoute *TransitNetwork::route(uint64_t key) const {
  std::lock_guard<std::mutex> lock(mutex);
  auto it = routes.find(key);
  return it == routes.end() ? nullptr : it->second.get();
}

void TransitNetwork::addCityRoutes(int rx, int rz) {
  const SettlementIndex &index = generator.settlements();
  const auto city = index.cityInRegion(rx, rz);
  if (!city)
    return;
  std::vector<std::unique_ptr<TransitRoute>> made;
  // Subway loops: feet height one above the rail cell (platforms are at the rail height).
  for (size_t li = 0; li < city->subway.size(); li++) {
    const TransitLine &line = city->subway[li];
    auto r = std::make_unique<TransitRoute>();
    r->key = subwayKey(*city, static_cast<int>(li));
    r->kind = VehicleKind::Subway;
    for (const glm::vec3 p : line.points)
      r->points.push_back(p + glm::vec3{0.f, 1.f, 0.f});
    r->segmentSpeed.assign(r->points.size() - 1, 20.f);
    r->stops = line.stops;
    r->dwell = 9.f;
    r->accelTime = 5.f;
    r->vehicles = 4;
    r->cars = 3;
    r->carLength = 9.f;
    made.push_back(std::move(r));
  }

  // Intercity trains and flights to each linked city (built once per pair, from the lower key).
  std::vector<std::shared_ptr<const RailLine>> lines;
  index.railLinesOfCity(rx, rz, lines);
  for (const auto &line : lines) {
    const glm::vec3 a = line->line.points.front(), b = line->line.points.back();
    const glm::ivec2 ra{floorDiv(static_cast<int>(a.x), SettlementIndex::CITY_REGION),
                        floorDiv(static_cast<int>(a.z), SettlementIndex::CITY_REGION)};
    const glm::ivec2 rb{floorDiv(static_cast<int>(b.x), SettlementIndex::CITY_REGION),
                        floorDiv(static_cast<int>(b.z), SettlementIndex::CITY_REGION)};
    const auto cityA = index.cityInRegion(ra.x, ra.y), cityB = index.cityInRegion(rb.x, rb.y);
    if (!cityA || !cityB)
      continue;
    // Train: platform centre A -> line -> platform centre B, back on the other track.
    // The middle of the platform of the line's lane (its tracks are shifted across per lane).
    auto platformCentre = [](const Settlement &c, glm::vec3 trackStart) {
      for (const auto &t : c.terminals)
        for (int lane = 0; lane < t.lanes; lane++) {
          const bool alongX = t.direction >= 2;
          const int shift = Settlement::RailTerminal::RAIL_LANE_STEP * lane;
          const glm::ivec2 ts = t.trackStart + (alongX ? glm::ivec2{0, shift} : glm::ivec2{shift, 0});
          if (std::abs(ts.x - static_cast<int>(trackStart.x)) > 2 || std::abs(ts.y - static_cast<int>(trackStart.z)) > 2)
            continue;
          const glm::ivec2 mid{(t.platform.x0 + t.platform.x1) / 2, (t.platform.z0 + t.platform.z1) / 2};
          return glm::vec3{static_cast<float>(alongX ? mid.x : ts.x), static_cast<float>(t.track + 1),
                           static_cast<float>(alongX ? ts.y : mid.y)};
        }
      return trackStart;
    };
    {
      auto r = std::make_unique<TransitRoute>();
      r->key = (2ull << 60) | line->line.id;
      r->kind = VehicleKind::Train;
      std::vector<glm::vec3> centre;
      centre.push_back(platformCentre(*cityA, a));
      const float total = line->line.length();
      for (float d = 0.f; d < total; d += 16.f) {
        glm::vec3 p = line->line.at(d);
        p.y = line->heightAt(d) + 1.f;
        centre.push_back(p);
      }
      glm::vec3 end = line->line.at(total);
      end.y = line->heightAt(total) + 1.f;
      centre.push_back(end);
      centre.push_back(platformCentre(*cityB, b));
      // Each direction on its own track: 2 to the right of travel.
      auto offsetPath = [](const std::vector<glm::vec3> &path) {
        std::vector<glm::vec3> out;
        for (size_t i = 0; i < path.size(); i++) {
          const glm::vec3 dir = i + 1 < path.size() ? path[i + 1] - path[i] : path[i] - path[i - 1];
          glm::vec2 d{dir.x, dir.z};
          if (glm::length(d) < 1e-3f)
            d = {1.f, 0.f};
          d = glm::normalize(d);
          const glm::vec2 right{-d.y, d.x};
          out.push_back(path[i] + glm::vec3{right.x, 0.f, right.y} * 2.f);
        }
        return out;
      };
      std::vector<glm::vec3> forward = offsetPath(centre);
      std::vector<glm::vec3> reversed(centre.rbegin(), centre.rend());
      std::vector<glm::vec3> back = offsetPath(reversed);
      r->points = forward;
      r->points.insert(r->points.end(), back.begin(), back.end());
      r->points.push_back(r->points.front());
      r->segmentSpeed.assign(r->points.size() - 1, 40.f);
      for (size_t i = 0; i < r->segmentSpeed.size(); i++)
        if (i < 2 || (i + 3 >= forward.size() && i < forward.size() + 2) || i + 3 >= r->segmentSpeed.size())
          r->segmentSpeed[i] = 14.f; // station approaches
      // Stops: both platforms.
      float acc = 0.f;
      std::vector<float> cum{0.f};
      for (size_t i = 1; i < r->points.size(); i++)
        cum.push_back(acc += glm::length(r->points[i] - r->points[i - 1]));
      r->stops = {0.f, cum[forward.size()]};
      r->dwell = 25.f;
      r->accelTime = 20.f;
      r->vehicles = 2;
      r->cars = 4;
      r->carLength = 12.f;
      made.push_back(std::move(r));
    }
    // Flights between the airports.
    {
      struct Field {
        glm::vec3 gate, runwayA, runwayB; // runway ends (wheels height)
        glm::vec2 axis;                    // runway direction (unit)
      };
      // Each route has its own gate along the apron (planes of different routes never share one).
      auto field = [&](const Settlement &c, glm::ivec2 region, glm::ivec2 other) {
        Field f{};
        const int gateIndex = index.partnerIndex(region.x, region.y, other);
        const IRect &rw = c.runways.front();
        const bool alongX = rw.width() > rw.depth();
        const float h = static_cast<float>(c.level + 1);
        const glm::vec2 mid{(rw.x0 + rw.x1) * 0.5f, (rw.z0 + rw.z1) * 0.5f};
        f.axis = alongX ? glm::vec2{1.f, 0.f} : glm::vec2{0.f, 1.f};
        const float half = (alongX ? rw.width() : rw.depth()) * 0.5f - 6.f;
        f.runwayA = {mid.x - f.axis.x * half, h, mid.y - f.axis.y * half};
        f.runwayB = {mid.x + f.axis.x * half, h, mid.y + f.axis.y * half};
        glm::vec2 gate = mid;
        for (const Building &b : c.buildings)
          if (b.type == BuildingType::Terminal)
            gate = {(b.plot.x0 + b.plot.x1) * 0.5f, (b.plot.z0 + b.plot.z1) * 0.5f};
        // Gate: on the apron between the terminal and the runway.
        const glm::vec2 toRunway = mid - gate;
        const glm::vec2 perp = alongX ? glm::vec2{0.f, toRunway.y} : glm::vec2{toRunway.x, 0.f};
        gate += perp * 0.45f;
        // Gates 40 apart along the terminal (along the runway), centred.
        gate += f.axis * (static_cast<float>(gateIndex) - 1.f) * 40.f;
        f.gate = {gate.x, h, gate.y};
        return f;
      };
      const Field fa = field(*cityA, ra, rb), fb = field(*cityB, rb, ra);
      // One-way flight from X to Y as points with segment speeds.
      auto flight = [](const Field &x, const Field &y, glm::vec2 towards, std::vector<glm::vec3> &pts,
                       std::vector<float> &speeds) {
        const bool forwardX = glm::dot(x.axis, towards) >= 0.f;
        const glm::vec3 xs = forwardX ? x.runwayA : x.runwayB, xe = forwardX ? x.runwayB : x.runwayA;
        const glm::vec3 dirX = glm::normalize(xe - xs);
        const bool forwardY = glm::dot(y.axis, towards) >= 0.f;
        const glm::vec3 ys = forwardY ? y.runwayA : y.runwayB, ye = forwardY ? y.runwayB : y.runwayA;
        const glm::vec3 dirY = glm::normalize(ye - ys);
        auto add = [&](glm::vec3 p, float speed) {
          if (!pts.empty())
            speeds.push_back(speed);
          pts.push_back(p);
        };
        const float cruise = 236.f;
        add(x.gate, 0.f);
        add({xs.x, x.gate.y, xs.z}, 8.f);                         // taxi along the apron
        add(xs, 8.f);                                             // onto the runway
        add(xe, 28.f);                                            // takeoff roll
        add(xe + dirX * 900.f + glm::vec3{0.f, 70.f, 0.f}, 50.f); // climb out
        add(ys - dirY * 1600.f + glm::vec3{0.f, cruise - ys.y, 0.f}, 72.f); // cruise
        add(ys, 50.f);                                            // descent and touchdown
        add(ye, 26.f);                                            // landing roll
        add({ye.x, y.gate.y, ye.z}, 8.f);                         // taxi back
        add(y.gate, 8.f);
      };
      auto r = std::make_unique<TransitRoute>();
      r->key = (3ull << 60) | line->line.id;
      r->kind = VehicleKind::Plane;
      const glm::vec2 ab = glm::vec2{fb.gate.x - fa.gate.x, fb.gate.z - fa.gate.z};
      std::vector<float> speeds;
      flight(fa, fb, ab, r->points, speeds);
      const size_t outbound = r->points.size();
      std::vector<glm::vec3> back;
      std::vector<float> backSpeeds;
      flight(fb, fa, -ab, back, backSpeeds);
      speeds.push_back(8.f); // gate B -> (same point) start of the return
      r->points.insert(r->points.end(), back.begin(), back.end());
      speeds.insert(speeds.end(), backSpeeds.begin(), backSpeeds.end());
      r->points.push_back(r->points.front());
      speeds.push_back(8.f);
      r->segmentSpeed = speeds;
      float acc = 0.f;
      std::vector<float> cum{0.f};
      for (size_t i = 1; i < r->points.size(); i++)
        cum.push_back(acc += glm::length(r->points[i] - r->points[i - 1]));
      r->stops = {0.f, cum[outbound - 1]};
      r->dwell = 45.f;
      r->accelTime = 4.f;
      r->vehicles = 2;
      r->cars = 1;
      r->carLength = 22.f;
      r->carWidth = 4.f;
      made.push_back(std::move(r));
    }
  }
  std::lock_guard<std::mutex> lock(mutex);
  for (auto &r : made) {
    if (routes.count(r->key))
      continue;
    r->build();
    if (r->kind != VehicleKind::Subway) {
      // Spread routes over the headway (from the key: the same on server and clients).
      uint64_t h = r->key * 0x9E3779B97F4A7C15ull;
      h ^= h >> 29;
      r->phase = static_cast<double>(h % 10007u) / 10007.0 * r->cycle / std::max(r->vehicles, 1);
    }
    routes[r->key] = std::move(r);
  }
}

void TransitNetwork::routesNear(glm::vec2 pos, float radius, std::vector<const TransitRoute *> &out) {
  out.clear();
  const int R = SettlementIndex::CITY_REGION;
  // Lines link cities up to two regions apart, so look that far for their ends.
  const int rx0 = floorDiv(static_cast<int>(pos.x - radius), R) - 2, rx1 = floorDiv(static_cast<int>(pos.x + radius), R) + 2;
  const int rz0 = floorDiv(static_cast<int>(pos.y - radius), R) - 2, rz1 = floorDiv(static_cast<int>(pos.y + radius), R) + 2;
  for (int rx = rx0; rx <= rx1; rx++)
    for (int rz = rz0; rz <= rz1; rz++) {
      const SettlementIndex::CitySite *site = generator.settlements().citySite(rx, rz);
      if (!site)
        continue;
      bool done;
      {
        std::lock_guard<std::mutex> lock(mutex);
        done = citiesDone[regionKey(rx, rz)];
      }
      if (!done) {
        addCityRoutes(rx, rz);
        std::lock_guard<std::mutex> lock(mutex);
        citiesDone[regionKey(rx, rz)] = true;
      }
    }
  std::lock_guard<std::mutex> lock(mutex);
  for (const auto &[key, r] : routes) {
    // Near if any point of the route (or the segment between) comes within the radius.
    bool near = false;
    for (size_t i = 1; i < r->points.size() && !near; i++) {
      const glm::vec2 a{r->points[i - 1].x, r->points[i - 1].z}, b{r->points[i].x, r->points[i].z};
      const glm::vec2 ab = b - a;
      const float t = glm::dot(ab, ab) > 0.f ? std::clamp(glm::dot(pos - a, ab) / glm::dot(ab, ab), 0.f, 1.f) : 0.f;
      near = glm::length(a + ab * t - pos) < radius;
    }
    if (near)
      out.push_back(r.get());
  }
}

void TransitNetwork::vehiclesNear(glm::vec2 pos, float radius, double t, std::vector<VehiclePose> &out) {
  out.clear();
  std::vector<const TransitRoute *> near;
  routesNear(pos, radius, near);
  for (const TransitRoute *r : near)
    for (int v = 0; v < r->vehicles; v++) {
      VehiclePose p = pose(*r, v, t);
      if (glm::length(glm::vec2(p.position.x, p.position.z) - pos) < radius + p.cars * (p.carLength + 1.f))
        out.push_back(p);
    }
}

float TransitNetwork::carHeight(VehicleKind kind) {
  switch (kind) {
  case VehicleKind::Subway: return 3.0f;
  case VehicleKind::Train: return 3.4f;
  case VehicleKind::Plane: return 3.8f;
  }
  return 3.0f;
}

glm::vec3 TransitNetwork::toChunkLocalFeet(glm::vec3 upwardPos) {
  return {upwardPos.x, static_cast<float>(CHUNK_SIZE_Y) - upwardPos.y + 0.5f, upwardPos.z};
}

glm::mat4 TransitNetwork::carTransform(const TransitRoute &route, const VehiclePose &pose, int car) {
  glm::vec3 dir{1.f, 0.f, 0.f};
  const glm::vec3 pos = pose.carPosition(route, car, &dir);
  const glm::vec3 worldFloor = toChunkLocalFeet(pos);
  const float yaw = std::atan2(dir.x, dir.z);
  const float horiz = std::hypot(dir.x, dir.z);
  const float pitch = std::atan2(dir.y, std::max(horiz, 1e-4f));
  return glm::translate(glm::mat4(1.f), worldFloor) * glm::rotate(glm::mat4(1.f), yaw, glm::vec3{0.f, 1.f, 0.f}) *
         glm::rotate(glm::mat4(1.f), pitch, glm::vec3{1.f, 0.f, 0.f});
}

glm::vec3 TransitNetwork::riderWorldFeet(const TransitRoute &route, const RiderState &rider, double t) {
  const VehiclePose vp = pose(route, rider.vehicle, t);
  const glm::mat4 m = carTransform(route, vp, rider.car);
  return glm::vec3(m * glm::vec4(rider.seatOffset, 1.f));
}

std::optional<VehicleHit> TransitNetwork::raycastVehicles(glm::vec3 origin, glm::vec3 direction, float maxDistance,
                                                          double t) {
  const glm::vec3 dir = glm::normalize(direction);
  std::vector<VehiclePose> near;
  vehiclesNear({origin.x, origin.z}, maxDistance + 80.f, t, near);
  std::optional<VehicleHit> best;
  for (const VehiclePose &vp : near) {
    const TransitRoute *r = route(vp.routeKey);
    if (!r)
      continue;
    const float hw = vp.carWidth * 0.5f + 0.15f;
    const float h = carHeight(vp.kind);
    const glm::vec3 lo{-hw, -h, -vp.carLength};
    const glm::vec3 hi{hw, 0.15f, 0.f};
    for (int c = 0; c < vp.cars; c++) {
      const glm::mat4 inv = glm::inverse(carTransform(*r, vp, c));
      const glm::vec3 loOrig = glm::vec3(inv * glm::vec4(origin, 1.f));
      const glm::vec3 loDir = glm::vec3(inv * glm::vec4(dir, 0.f));
      float t0 = 0.f, t1 = maxDistance;
      bool hit = true;
      for (int a = 0; a < 3 && hit; a++) {
        if (std::abs(loDir[a]) < 1e-6f) {
          hit = loOrig[a] >= lo[a] && loOrig[a] <= hi[a];
          continue;
        }
        float a0 = (lo[a] - loOrig[a]) / loDir[a];
        float a1 = (hi[a] - loOrig[a]) / loDir[a];
        if (a0 > a1)
          std::swap(a0, a1);
        t0 = std::max(t0, a0);
        t1 = std::min(t1, a1);
        hit = t0 <= t1;
      }
      if (hit && (!best || t0 < best->distance)) {
        best = VehicleHit{vp.routeKey, vp.vehicle, c, vp.kind, vp.stop >= 0, t0};
      }
    }
  }
  return best;
}

} // namespace lve
