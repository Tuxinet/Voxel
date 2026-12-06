#pragma once

#include "game/weather.hpp"
#include "net/game_client.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <vector>

namespace lve {

class LveAudio;
class LveWorld;

// Client side of the weather (main thread): eases the server's weather into smooth levels,
// turns lightning strikes into bolts + flashes + delayed thunder, adds distant sheet lightning,
// and keeps a small "where does rain reach" height map around the camera for the rain pass.
class WeatherFx {
public:
  static constexpr int RAIN_MAP_SIZE = 64; // columns (1 block each), centred on the camera
  static constexpr int MAX_SEGMENTS = 384; // bolt segments uploaded per frame
  static constexpr int SEGMENT_GROUP = 16; // segments per culling group (weather.comp)
  static constexpr int MAX_GROUPS = MAX_SEGMENTS / SEGMENT_GROUP;
  static constexpr float CLOUD_BASE_Y = -110.f; // sky.glsl CLOUD_BOTTOM_Y (-Y is up)

  struct Segment {
    glm::vec4 a; // xyz, w = width (blocks)
    glm::vec4 b; // xyz, w = brightness
  };

  // `active` false (another dimension) eases everything back to clear.
  void update(float dt, GameClient &client, LveWorld &world, glm::vec3 camera, bool active, LveAudio *audio,
              float audioVolume);
  void markWorldChanged() { rainMapDirty = true; }

  // Smoothed levels (game/weather.hpp).
  const WeatherLevels &levels() const { return current; }

  // Lightning this frame. flash*: glow of the clouds/sky around `flashCentre` (radius in blocks).
  float flashSky() const { return skyFlash; }
  glm::vec3 flashCentre() const { return flashPos; }
  float flashRadius() const { return flashRange; }
  // The strongest bolt as a light on the scene: direction from the camera, radiance (0 if none).
  glm::vec3 boltLightDirection() const { return lightDir; }
  glm::vec3 boltLightRadiance() const { return lightRadiance; }
  const std::vector<Segment> &segments() const { return frameSegments; }
  // Bounding sphere (xyz centre, w radius) of each run of SEGMENT_GROUP segments, for culling.
  const std::vector<glm::vec4> &segmentGroups() const { return frameGroups; }

  // Rain reach: per column the world y of the top face of the highest block that stops rain
  // (1e4 = nothing), row-major [x][z] from `rainMapOrigin`.
  const std::vector<float> &rainMap() const { return rainHeights; }
  glm::ivec2 rainMapOrigin() const { return rainOrigin; }
  // 0 (under a roof) .. 1 (open sky) around the camera.
  float rainExposure() const { return exposure; }

private:
  struct Stroke {
    float start, amplitude, decay; // seconds after the leader lands, 0..1, 1/s
  };
  struct Bolt {
    glm::vec3 strike{0.f};
    float age = 0.f;
    float distance = 0.f;
    float leaderTime = 0.06f; // stepped leader: top to ground
    float lifetime = 1.f;
    std::vector<Segment> segments; // brightness in b.w is relative (1 main channel)
    std::vector<float> arrival;    // 0..1: when the leader reaches each segment
    std::vector<uint8_t> branch;   // 0 main channel, 1 branch, 2 sub-branch
    std::vector<Stroke> strokes;
    float envelope(float t, bool mainChannel) const; // t: seconds after the leader lands
  };
  struct PendingThunder {
    float delay = 0.f;
    float distance = 0.f;
    uint32_t seed = 0;
  };

  static Bolt makeBolt(glm::vec3 strike, uint32_t seed);
  static float strokeEnvelope(float age); // sheet lightning: 0..1
  void rebuildRainMap(LveWorld &world, glm::vec3 camera);

  WeatherLevels current{};
  bool initialized = false;
  std::vector<Bolt> bolts;
  std::vector<PendingThunder> thunder;
  float sheetTimer = 8.f, sheetAge = 10.f, sheetDistance = 0.f;
  glm::vec3 sheetPos{0.f};
  uint32_t rng = 0x9E3779B9u;

  float skyFlash = 0.f, flashRange = 200.f;
  glm::vec3 flashPos{0.f}, lightDir{0.f, -1.f, 0.f}, lightRadiance{0.f};
  std::vector<Segment> frameSegments;
  std::vector<glm::vec4> frameGroups;

  std::vector<float> rainHeights = std::vector<float>(RAIN_MAP_SIZE * RAIN_MAP_SIZE, 1e4f);
  glm::ivec2 rainOrigin{0};
  glm::vec3 rainMapCamera{1e9f};
  bool rainMapDirty = true;
  float rainMapTimer = 0.f;
  float exposure = 1.f;
};

} // namespace lve
