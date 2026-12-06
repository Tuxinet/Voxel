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

std::vector<WeatherFx::Segment> WeatherFx::makeBolt(glm::vec3 strike, uint32_t seed) {
  uint32_t s = seed * 2654435761u + 1u;
  std::vector<Segment> out;
  // Main channel from the cloud base down to the strike: a jagged walk pulled towards the target.
  const glm::vec3 top{strike.x + randomRange(s, -45.f, 45.f), CLOUD_BASE_Y, strike.z + randomRange(s, -45.f, 45.f)};
  // Tortuous like the real thing: each short step kinks sideways by up to ~40 degrees (weakly
  // correlated), on top of a slow large-scale meander.
  constexpr int STEPS = 46;
  const float stepLength = glm::length(strike - top) / STEPS;
  const glm::vec2 meanderPhase{randomRange(s, 0.f, 6.28f), randomRange(s, 0.f, 6.28f)};
  const float meanderSize = randomRange(s, 8.f, 22.f);
  std::vector<glm::vec3> points;
  glm::vec2 offset{0.f}, kink{0.f};
  for (int i = 0; i <= STEPS; i++) {
    const float t = static_cast<float>(i) / STEPS;
    glm::vec3 p = glm::mix(top, strike, t);
    const float freedom = std::sin(t * 3.14159265f); // pinned at both ends
    kink = kink * 0.3f + glm::vec2{randomRange(s, -1.f, 1.f), randomRange(s, -1.f, 1.f)} * stepLength * 0.85f;
    offset += kink;
    offset *= 0.93f; // drift back towards the straight line so it still lands on target
    const glm::vec2 meander = meanderSize * glm::vec2{std::sin(t * 5.1f + meanderPhase.x), std::sin(t * 4.3f + meanderPhase.y)};
    p.x += (offset.x + meander.x) * freedom;
    p.z += (offset.y + meander.y) * freedom;
    p.y += randomRange(s, -0.3f, 0.3f) * stepLength * freedom;
    points.push_back(p);
  }
  for (int i = 0; i < STEPS; i++)
    out.push_back({glm::vec4{points[i], 0.14f}, glm::vec4{points[i + 1], 1.f}});

  // Branches from the upper part of the channel, fading out sideways and down.
  const int branches = 3 + static_cast<int>(nextRandom(s) % 4);
  for (int b = 0; b < branches && out.size() < MAX_SEGMENTS - 12; b++) {
    const int from = static_cast<int>(randomRange(s, 2.f, STEPS * 0.7f));
    glm::vec3 p = points[from];
    glm::vec3 dir = glm::normalize(glm::vec3{randomRange(s, -1.f, 1.f), randomRange(s, 0.6f, 1.4f), randomRange(s, -1.f, 1.f)});
    const int length = 5 + static_cast<int>(nextRandom(s) % 8);
    for (int i = 0; i < length; i++) {
      const float fade = 1.f - static_cast<float>(i) / length;
      dir = glm::normalize(dir + glm::vec3{randomRange(s, -0.9f, 0.9f), randomRange(s, 0.f, 0.5f), randomRange(s, -0.9f, 0.9f)});
      const glm::vec3 next = p + dir * randomRange(s, 4.f, 8.f);
      out.push_back({glm::vec4{p, 0.07f * fade + 0.03f}, glm::vec4{next, 0.45f * fade}});
      p = next;
    }
  }
  return out;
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
    Bolt bolt;
    bolt.strike = e.strike;
    bolt.distance = glm::length(e.strike - camera);
    bolt.segments = makeBolt(e.strike, e.seed);
    bolts.push_back(std::move(bolt));
    thunder.push_back({bolt.distance / SPEED_OF_SOUND, bolt.distance, e.seed});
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
  float strongest = 0.f;
  for (auto it = bolts.begin(); it != bolts.end();) {
    it->age += dt;
    if (it->age > 0.9f) {
      it = bolts.erase(it);
      continue;
    }
    const float envelope = strokeEnvelope(it->age);
    // The channel stays faintly visible between strokes.
    const float visible = std::max(envelope, 0.12f * (1.f - it->age / 0.9f));
    for (const Segment &segment : it->segments) {
      if (frameSegments.size() >= MAX_SEGMENTS)
        break;
      Segment out = segment;
      out.b.w *= visible;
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
