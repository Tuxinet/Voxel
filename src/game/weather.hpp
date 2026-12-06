#pragma once

// Weather shared by the server (authoritative state machine, lightning strikes) and the client
// (rendering, audio). Vulkan-free.

// std
#include <algorithm>
#include <cstdint>

namespace lve {

enum class WeatherKind : uint8_t { Clear = 0, Cloudy = 1, Rain = 2, Thunder = 3, Count };

// Host override (F1 -> World -> Weather, VOXEL_WEATHER). Auto runs the cycle below.
enum class WeatherMode : uint8_t { Auto = 0, Clear = 1, Rain = 2, Thunder = 3, Count };

inline const char *weatherKindName(WeatherKind k) {
  switch (k) {
  case WeatherKind::Clear:
    return "Clear";
  case WeatherKind::Cloudy:
    return "Cloudy";
  case WeatherKind::Rain:
    return "Rain";
  case WeatherKind::Thunder:
    return "Thunderstorm";
  default:
    return "?";
  }
}

inline const char *weatherModeName(WeatherMode m) {
  switch (m) {
  case WeatherMode::Auto:
    return "Auto";
  case WeatherMode::Clear:
    return "Clear";
  case WeatherMode::Rain:
    return "Rain";
  case WeatherMode::Thunder:
    return "Thunderstorm";
  default:
    return "?";
  }
}

// Target levels for a weather kind (the client eases towards them over tens of seconds).
struct WeatherLevels {
  float clouds = 0.f;  // extra cloud coverage (0..1, blended over the configured coverage)
  float storm = 0.f;   // dark, heavy clouds; dimmer, greyer sky and sun
  float rain = 0.f;    // rain intensity
  float thunder = 0.f; // lightning activity
};

inline WeatherLevels weatherLevels(WeatherKind k) {
  switch (k) {
  case WeatherKind::Cloudy:
    return {0.55f, 0.25f, 0.f, 0.f};
  case WeatherKind::Rain:
    return {0.85f, 0.65f, 0.75f, 0.f};
  case WeatherKind::Thunder:
    return {1.f, 1.f, 1.f, 1.f};
  default:
    return {};
  }
}

inline WeatherKind weatherKindForMode(WeatherMode m) {
  switch (m) {
  case WeatherMode::Clear:
    return WeatherKind::Clear;
  case WeatherMode::Rain:
    return WeatherKind::Rain;
  case WeatherMode::Thunder:
    return WeatherKind::Thunder;
  default:
    return WeatherKind::Clear;
  }
}

// The automatic cycle: Clear -> Cloudy -> (Rain -> (Thunder -> Rain)) -> Cloudy -> Clear, with
// random durations. `random01` returns a uniform float in [0, 1).
class WeatherCycle {
public:
  WeatherKind kind() const { return current; }
  WeatherMode mode() const { return override; }

  // Returns true if the kind changed.
  template <typename Rng> bool update(float dt, Rng &&random01) {
    if (override != WeatherMode::Auto) {
      const WeatherKind forced = weatherKindForMode(override);
      const bool changed = forced != current;
      current = forced;
      return changed;
    }
    remaining -= dt;
    if (remaining > 0.f)
      return false;
    const float r = random01();
    switch (current) {
    case WeatherKind::Clear:
      current = WeatherKind::Cloudy;
      break;
    case WeatherKind::Cloudy:
      current = r < 0.55f ? WeatherKind::Rain : WeatherKind::Clear;
      break;
    case WeatherKind::Rain:
      current = r < 0.4f ? WeatherKind::Thunder : WeatherKind::Cloudy;
      break;
    case WeatherKind::Thunder:
      current = WeatherKind::Rain;
      break;
    default:
      current = WeatherKind::Clear;
    }
    remaining = durationFor(current, random01());
    return true;
  }

  // Forcing a kind takes effect on the next update(); back to Auto continues from there.
  void setMode(WeatherMode m) {
    override = m;
    if (m == WeatherMode::Auto)
      remaining = durationFor(current, 0.5f);
  }

  static float durationFor(WeatherKind k, float r) {
    switch (k) {
    case WeatherKind::Clear:
      return 60.f * (6.f + 10.f * r);
    case WeatherKind::Cloudy:
      return 60.f * (2.f + 3.f * r);
    case WeatherKind::Rain:
      return 60.f * (3.f + 4.f * r);
    case WeatherKind::Thunder:
      return 60.f * (2.f + 3.f * r);
    default:
      return 60.f;
    }
  }

private:
  WeatherKind current = WeatherKind::Clear;
  WeatherMode override = WeatherMode::Auto;
  float remaining = 60.f * 4.f;
};

} // namespace lve
