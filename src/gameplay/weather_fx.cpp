#include "weather_fx.hpp"

#include "audio/lve_audio.hpp"
#include "world/lve_world.hpp"

// std
#include <algorithm>
#include <array>
#include <cmath>

namespace lve {

namespace {

constexpr float SPEED_OF_SOUND = 343.f; // blocks (metres) per second
constexpr glm::vec3 FLASH_COLOUR{0.78f, 0.84f, 1.f};

uint32_t nextRandom(uint32_t &s) {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}
float random01(uint32_t &s) { return static_cast<float>(nextRandom(s) & 0xFFFFFF) / 16777216.f; }
float randomRange(uint32_t &s, float lo, float hi) { return lo + (hi - lo) * random01(s); }

// Stops rain: any full cube (leaves and glass included). Plants, torches, fire and doors don't.
bool blocksRain(BlockState state) {
  if (state == BlockState::AIR)
    return false;
  const BlockProperties &p = blockProperties(state);
  return p.shape == BlockShape::Cube && p.layer != RenderLayer::None;
}

} // namespace

float WeatherFx::strokeEnvelope(float age) {
  // A lightning flash is a few return strokes along the same channel within ~0.5 s.
  static constexpr std::array<std::array<float, 2>, 4> STROKES{{{0.f, 1.f}, {0.11f, 0.65f}, {0.24f, 0.85f}, {0.43f, 0.4f}}};
  float e = 0.f;
  for (const auto &[t0, amplitude] : STROKES)
    if (age >= t0)
      e += amplitude * std::exp(-(age - t0) * 26.f);
  return std::min(e, 1.2f);
}

namespace {

// Jagged path from a to b: recursive midpoint displacement perpendicular to each piece,
// proportional to its length, so the bolt kinks by a similar angle (~20-30 deg) at most scales
// like a real channel; the two coarsest levels are calmer so the overall course stays readable.
// Returns 2^levels + 1 points.
std::vector<glm::vec3> fractalPath(glm::vec3 a, glm::vec3 b, int levels, float roughness, uint32_t &s) {
  std::vector<glm::vec3> points{a, b};
  for (int level = 0; level < levels; level++) {
    std::vector<glm::vec3> next;
    next.reserve(points.size() * 2);
    for (size_t i = 0; i + 1 < points.size(); i++) {
      const glm::vec3 p = points[i], q = points[i + 1];
      const glm::vec3 d = q - p;
      const float length = glm::length(d);
      glm::vec3 r{randomRange(s, -1.f, 1.f), randomRange(s, -1.f, 1.f), randomRange(s, -1.f, 1.f)};
      if (length > 1e-4f)
        r -= d * (glm::dot(r, d) / (length * length)); // perpendicular part
      next.push_back(p);
      const float scale = level == 0 ? 0.45f : level == 1 ? 0.7f : 1.f;
      next.push_back(0.5f * (p + q) + r * (length * roughness * scale));
    }
    next.push_back(points.back());
    points = std::move(next);
  }
  return points;
}

} // namespace

float WeatherFx::Bolt::envelope(float t, bool mainChannel) const {
  // Return strokes: the first lights the whole tree; later ones (dart leaders) only retrace the
  // main channel, which is why branches flash once while the trunk keeps flickering.
  float e = 0.f;
  for (size_t i = 0; i < strokes.size(); i++) {
    const Stroke &k = strokes[i];
    if (t < k.start || (!mainChannel && i > 0))
      continue;
    const float x = t - k.start;
    e += k.amplitude * std::min(1.f, x / 0.004f) * std::exp(-x * k.decay);
  }
  return std::min(e, 1.3f);
}

WeatherFx::Bolt WeatherFx::makeBolt(glm::vec3 strike, uint32_t seed) {
  uint32_t s = seed * 2654435761u + 1u;
  Bolt bolt;
  bolt.strike = strike;

  // Main channel: from inside the cloud base, wandering sideways, down to the strike.
  const glm::vec3 top{strike.x + randomRange(s, -60.f, 60.f), CLOUD_BASE_Y - 6.f, strike.z + randomRange(s, -60.f, 60.f)};
  const std::vector<glm::vec3> trunk = fractalPath(top, strike, 7, 0.23f, s); // 128 segments
  std::vector<float> trunkDistance{0.f};
  for (size_t i = 1; i < trunk.size(); i++)
    trunkDistance.push_back(trunkDistance.back() + glm::length(trunk[i] - trunk[i - 1]));
  const float trunkLength = trunkDistance.back();

  auto addPath = [&](const std::vector<glm::vec3> &path, float startDistance, float width, float brightness,
                     float endBrightness, uint8_t order) {
    float travelled = startDistance;
    const size_t n = path.size() - 1;
    for (size_t i = 0; i < n && bolt.segments.size() < MAX_SEGMENTS; i++) {
      const float f = static_cast<float>(i) / n;
      // Luminous "beads": the brightness varies along the channel.
      const float bead = randomRange(s, 0.7f, 1.f);
      float b = glm::mix(brightness, endBrightness, f) * bead;
      // The top fades into the cloud base.
      b *= std::clamp((path[i].y - (CLOUD_BASE_Y - 6.f)) / 18.f, 0.f, 1.f) * 0.85f + 0.15f;
      bolt.segments.push_back({glm::vec4{path[i], glm::mix(width, width * 0.5f, f)}, glm::vec4{path[i + 1], b}});
      bolt.arrival.push_back(std::min(travelled / trunkLength, 1.f));
      bolt.branch.push_back(order);
      travelled += glm::length(path[i + 1] - path[i]);
    }
  };
  addPath(trunk, 0.f, 0.13f, 1.f, 1.f, 0);

  // Branches: the stepped leader forks many times on the way down; the forks head down and out
  // and die out before reaching the ground. Mostly from the upper part of the channel.
  const int branchCount = 8 + static_cast<int>(nextRandom(s) % 8);
  for (int b = 0; b < branchCount && bolt.segments.size() + 8 <= MAX_SEGMENTS; b++) {
    const float along = std::pow(random01(s), 1.4f) * 0.85f;
    const size_t from = std::min(trunk.size() - 2, static_cast<size_t>(along * (trunk.size() - 1)));
    const glm::vec3 start = trunk[from];
    // Branches head downwards (+Y) whatever the local kink of the trunk is doing.
    const glm::vec3 local = glm::normalize(trunk[std::min(from + 8, trunk.size() - 1)] - start);
    const glm::vec3 down = glm::normalize(local + glm::vec3{0.f, 1.6f, 0.f});
    glm::vec3 out{randomRange(s, -1.f, 1.f), 0.f, randomRange(s, -1.f, 1.f)};
    out = glm::normalize(out - down * glm::dot(out, down) + glm::vec3{1e-4f, 0.f, 0.f});
    const float angle = glm::radians(randomRange(s, 18.f, 50.f));
    const glm::vec3 dir = glm::normalize(down * std::cos(angle) + out * std::sin(angle));
    const float length = randomRange(s, 15.f, 65.f) * (1.f - 0.55f * along);
    const glm::vec3 end = start + dir * length;
    const int levels = length > 40.f ? 5 : 4;
    const std::vector<glm::vec3> path = fractalPath(start, end, levels, 0.32f, s);
    addPath(path, trunkDistance[from], 0.07f, randomRange(s, 0.3f, 0.5f), 0.08f, 1);

    // An occasional fork of the fork.
    if (length > 35.f && random01(s) < 0.45f && bolt.segments.size() + 4 <= MAX_SEGMENTS) {
      const size_t at = path.size() / 3 + nextRandom(s) % (path.size() / 3);
      const glm::vec3 subDir =
          glm::normalize(dir + glm::vec3{randomRange(s, -0.8f, 0.8f), randomRange(s, 0.3f, 0.8f), randomRange(s, -0.8f, 0.8f)});
      const std::vector<glm::vec3> sub = fractalPath(path[at], path[at] + subDir * length * randomRange(s, 0.3f, 0.5f), 3, 0.32f, s);
      addPath(sub, trunkDistance[from] + length * static_cast<float>(at) / (path.size() - 1), 0.05f, 0.18f, 0.04f, 2);
    }
  }

  // Timing: the faint leader takes tens of ms to reach the ground, then 1-5 return strokes
  // 35-100 ms apart, sometimes with a slowly decaying continuing current.
  bolt.leaderTime = randomRange(s, 0.05f, 0.09f);
  const int strokes = 1 + static_cast<int>(std::min(random01(s), random01(s)) * 5.f);
  float t = 0.f;
  for (int i = 0; i < strokes; i++) {
    const float amplitude = i == 0 ? 1.f : randomRange(s, 0.45f, 0.9f);
    bolt.strokes.push_back({t, amplitude, randomRange(s, 18.f, 32.f)});
    if (random01(s) < 0.18f) // continuing current
      bolt.strokes.push_back({t + 0.01f, amplitude * 0.22f, randomRange(s, 4.f, 7.f)});
    t += randomRange(s, 0.035f, 0.1f);
  }
  bolt.lifetime = bolt.leaderTime + t + 0.45f;
  return bolt;
}

void WeatherFx::update(float dt, GameClient &client, LveWorld &world, glm::vec3 camera, bool active,
                       LveAudio *audio, float audioVolume) {
  // Levels: ease towards the server's weather (clouds slowly, rain and thunder a bit faster).
  const WeatherLevels target = active ? weatherLevels(client.weatherKind()) : WeatherLevels{};
  if (!initialized && client.hasWeather()) { // start in the server's weather, don't fade in
    current = target;
    initialized = true;
  }
  auto ease = [dt](float &v, float to, float seconds) { v += (to - v) * (1.f - std::exp(-dt / seconds)); };
  ease(current.clouds, target.clouds, 25.f);
  ease(current.storm, target.storm, 20.f);
  ease(current.rain, target.rain, 10.f);
  ease(current.thunder, target.thunder, 6.f);

  // Lightning strikes from the server (taken even when inactive so they don't pile up).
  for (const GameClient::LightningEvent &e : client.takeLightning()) {
    if (!active)
      continue;
    Bolt bolt = makeBolt(e.strike, e.seed);
    bolt.distance = glm::length(e.strike - camera);
    thunder.push_back({bolt.distance / SPEED_OF_SOUND, bolt.distance, e.seed});
    bolts.push_back(std::move(bolt));
  }

  // Sheet lightning: flashes inside distant clouds, no visible channel.
  sheetAge += dt;
  if (active && current.thunder > 0.3f) {
    sheetTimer -= dt;
    if (sheetTimer <= 0.f) {
      sheetTimer = randomRange(rng, 5.f, 16.f) / current.thunder;
      sheetAge = 0.f;
      const float angle = randomRange(rng, 0.f, 6.2831853f), distance = randomRange(rng, 160.f, 520.f);
      sheetPos = {camera.x + std::cos(angle) * distance, CLOUD_BASE_Y - 40.f, camera.z + std::sin(angle) * distance};
      sheetDistance = glm::length(sheetPos - camera);
      thunder.push_back({sheetDistance / SPEED_OF_SOUND, sheetDistance, nextRandom(rng)});
    }
  }

  // This frame's flash and bolt geometry.
  skyFlash = 0.f;
  lightRadiance = glm::vec3{0.f};
  frameSegments.clear();
  frameGroups.clear();
  float strongest = 0.f;
  for (auto it = bolts.begin(); it != bolts.end();) {
    it->age += dt;
    if (it->age > it->lifetime) {
      it = bolts.erase(it);
      continue;
    }
    const float t = it->age - it->leaderTime; // < 0 while the leader is still coming down
    const float envelope = t < 0.f ? 0.f : it->envelope(t, true);
    const float branchEnvelope = t < 0.f ? 0.f : it->envelope(t, false);
    // Hot channel afterglow, fading over the bolt's life.
    const float afterglow = 0.05f * std::max(0.f, 1.f - it->age / it->lifetime);
    for (size_t i = 0; i < it->segments.size() && frameSegments.size() < MAX_SEGMENTS; i++) {
      float level;
      if (t < 0.f) {
        // Stepped leader: dim, growing down; its tip is brightest.
        const float front = it->age / it->leaderTime;
        if (it->arrival[i] > front)
          continue;
        level = 0.05f + 0.25f * std::exp(-(front - it->arrival[i]) * 18.f);
      } else {
        level = std::max(it->branch[i] == 0 ? envelope : branchEnvelope, afterglow);
      }
      Segment out = it->segments[i];
      out.b.w *= level;
      if (out.b.w > 0.002f)
        frameSegments.push_back(out);
    }
    const float sky = envelope * std::clamp(320.f / (it->distance + 80.f), 0.15f, 2.f);
    skyFlash += sky;
    const float scene = envelope * 4.f * std::clamp(40.f / (it->distance + 10.f), 0.02f, 1.5f);
    if (scene > strongest) {
      strongest = scene;
      flashPos = {it->strike.x, CLOUD_BASE_Y - 30.f, it->strike.z};
      const glm::vec3 lightPoint = it->strike + glm::vec3{0.f, -50.f, 0.f};
      lightDir = glm::normalize(lightPoint - camera);
      lightRadiance = FLASH_COLOUR * scene;
    }
    ++it;
  }
  // Culling groups for weather.comp.
  for (size_t g = 0; g < frameSegments.size(); g += SEGMENT_GROUP) {
    glm::vec3 lo{1e9f}, hi{-1e9f};
    float width = 0.f;
    for (size_t i = g; i < std::min(frameSegments.size(), g + SEGMENT_GROUP); i++) {
      for (const glm::vec3 p : {glm::vec3{frameSegments[i].a}, glm::vec3{frameSegments[i].b}}) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
      }
      width = std::max(width, frameSegments[i].a.w);
    }
    frameGroups.push_back(glm::vec4{0.5f * (lo + hi), 0.5f * glm::length(hi - lo) + width});
  }
  if (sheetAge < 0.8f) {
    const float sheet = 0.6f * strokeEnvelope(sheetAge) * std::clamp(320.f / (sheetDistance + 80.f), 0.15f, 1.f);
    if (sheet > skyFlash) {
      flashPos = sheetPos;
    }
    skyFlash += sheet;
  }
  flashRange = 260.f;

  // Thunder arrives at the speed of sound.
  for (auto it = thunder.begin(); it != thunder.end();) {
    it->delay -= dt;
    if (it->delay <= 0.f) {
      if (audio)
        audio->playThunder(it->distance, it->seed);
      it = thunder.erase(it);
    } else {
      ++it;
    }
  }

  // Rain reach map (only needed while it rains).
  rainMapTimer -= dt;
  const glm::vec2 moved = glm::vec2{camera.x, camera.z} - glm::vec2{rainMapCamera.x, rainMapCamera.z};
  if (current.rain > 0.005f && ((rainMapDirty && rainMapTimer <= 0.f) || glm::dot(moved, moved) > 9.f)) {
    rebuildRainMap(world, camera);
    rainMapDirty = false;
    rainMapTimer = 0.25f;
  }
  // Exposure: share of nearby columns with nothing above the eye.
  int open = 0, samples = 0;
  for (int dx = -6; dx <= 6; dx += 2)
    for (int dz = -6; dz <= 6; dz += 2) {
      const int ix = static_cast<int>(std::round(camera.x)) + dx - rainOrigin.x;
      const int iz = static_cast<int>(std::round(camera.z)) + dz - rainOrigin.y;
      if (ix < 0 || iz < 0 || ix >= RAIN_MAP_SIZE || iz >= RAIN_MAP_SIZE)
        continue;
      samples++;
      if (rainHeights[ix * RAIN_MAP_SIZE + iz] >= camera.y - 0.2f)
        open++;
    }
  const float exposed = samples ? static_cast<float>(open) / samples : 1.f;
  ease(exposure, exposed, 0.4f);

  if (audio) {
    audio->setMasterVolume(audioVolume);
    audio->setRain(active ? current.rain * (0.3f + 0.7f * exposure) : 0.f);
  }
}

void WeatherFx::rebuildRainMap(LveWorld &world, glm::vec3 camera) {
  rainMapCamera = camera;
  const int half = RAIN_MAP_SIZE / 2;
  rainOrigin = {static_cast<int>(std::round(camera.x)) - half, static_cast<int>(std::round(camera.z)) - half};

  // The window lies within the camera chunk and its 8 neighbours, so one snapshot covers the edits.
  const int ccx = LveChunk::getChunkPositionX(camera.x), ccz = LveChunk::getChunkPositionZ(camera.z);
  const BlockEdits edits = world.getEdits().snapshotAround(ccx, ccz);
  std::vector<std::vector<std::pair<int, BlockState>>> columnEdits(RAIN_MAP_SIZE * RAIN_MAP_SIZE);
  for (const auto &[pos, state] : edits) {
    const int ix = pos.x - rainOrigin.x, iz = pos.z - rainOrigin.y;
    if (ix >= 0 && iz >= 0 && ix < RAIN_MAP_SIZE && iz < RAIN_MAP_SIZE)
      columnEdits[ix * RAIN_MAP_SIZE + iz].push_back({pos.y, state});
  }

  std::array<std::shared_ptr<const ChunkData>, 9> data{};
  std::array<bool, 9> looked{};
  for (int ix = 0; ix < RAIN_MAP_SIZE; ix++) {
    for (int iz = 0; iz < RAIN_MAP_SIZE; iz++) {
      const int x = rainOrigin.x + ix, z = rainOrigin.y + iz;
      const int cx = LveChunk::getChunkPositionX(static_cast<float>(x)), cz = LveChunk::getChunkPositionZ(static_cast<float>(z));
      float top = 1e4f;
      const int slot = (cx - ccx + 1) * 3 + (cz - ccz + 1);
      if (slot >= 0 && slot < 9 && std::abs(cx - ccx) <= 1 && std::abs(cz - ccz) <= 1) {
        if (!looked[slot]) {
          looked[slot] = true;
          if (auto chunk = world.findChunk(cx, cz))
            data[slot] = chunk->data();
        }
        if (const ChunkData *d = data[slot].get()) {
          const auto &overrides = columnEdits[ix * RAIN_MAP_SIZE + iz];
          for (int y = 0; y < CHUNK_SIZE_Y; y++) {
            BlockState state = d->get(x, y, z);
            for (const auto &[ey, es] : overrides)
              if (ey == y)
                state = es;
            if (blocksRain(state)) {
              top = static_cast<float>(y) - 0.5f;
              break;
            }
          }
        }
      }
      rainHeights[ix * RAIN_MAP_SIZE + iz] = top;
    }
  }
}

} // namespace lve
