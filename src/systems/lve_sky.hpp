#pragma once

// libs
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

// std
#include <algorithm>
#include <cmath>

namespace lve {

// Day/night: sun and moon directions/radiance and the procedural sky's colours for a time of
// day. Linear HDR units: the noon sun is ~3, the full-moon night ~1/50 of that. Shared by the
// renderer (uniforms) and the CPU (fog colour, UI). -Y is up.
struct SkyState {
  glm::vec3 sunDirection;  // towards the sun
  glm::vec3 sunRadiance;   // light arriving from the sun (0 below the horizon)
  glm::vec3 moonDirection; // towards the moon (opposite the sun)
  glm::vec3 moonRadiance;
  glm::vec3 zenith;      // sky colour straight up
  glm::vec3 horizon;     // sky colour at the horizon
  glm::vec3 sunsetGlow;  // extra horizon colour towards the sun at dawn/dusk
  glm::vec3 ambientUp;   // irradiance on an upward face from the open sky (already / pi)
  glm::vec3 ambientDown; // on a downward face (light bounced off the ground)
  float daylight;        // 0 night .. 1 day
  float stars;           // star visibility 0..1
};

inline float smoothstepf(float e0, float e1, float x) {
  const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
  return t * t * (3.f - 2.f * t);
}

// hours: 0..24 (6 sunrise, 12 noon, 18 sunset).
inline SkyState skyAt(float hours) {
  SkyState s{};
  const float angle = (hours - 6.f) / 12.f * glm::pi<float>(); // 0 at sunrise, pi at sunset
  // The sun rises in +x, sets in -x, and is tilted a bit towards +z so noon isn't straight up.
  s.sunDirection = glm::normalize(glm::vec3{std::cos(angle), -std::sin(angle), 0.35f});
  s.moonDirection = -s.sunDirection;
  const float sunUp = -s.sunDirection.y; // sine of the elevation
  const float moonUp = -s.moonDirection.y;

  // Sunlight through more air near the horizon: blue scatters out first, so it reddens.
  const float airMass = std::min(1.f / (std::max(sunUp, 0.f) + 0.035f), 40.f);
  const glm::vec3 extinction{0.025f, 0.06f, 0.14f};
  s.sunRadiance = 3.2f * glm::exp(-extinction * airMass) * smoothstepf(-0.04f, 0.06f, sunUp);
  s.moonRadiance = glm::vec3{0.045f, 0.06f, 0.09f} * smoothstepf(-0.04f, 0.15f, moonUp);

  s.daylight = smoothstepf(-0.18f, 0.22f, sunUp);
  s.stars = 1.f - smoothstepf(-0.25f, 0.02f, sunUp);
  const glm::vec3 dayZenith{0.16f, 0.34f, 0.82f}, dayHorizon{0.55f, 0.72f, 0.98f};
  const glm::vec3 nightZenith{0.0025f, 0.004f, 0.011f}, nightHorizon{0.008f, 0.012f, 0.025f};
  s.zenith = glm::mix(nightZenith, dayZenith, s.daylight);
  s.horizon = glm::mix(nightHorizon, dayHorizon, s.daylight);
  // Dawn/dusk: orange glow around the sun near the horizon, warmer horizon overall.
  const float twilight = smoothstepf(-0.22f, 0.0f, sunUp) * (1.f - smoothstepf(0.0f, 0.3f, sunUp));
  s.sunsetGlow = glm::vec3{1.2f, 0.42f, 0.12f} * twilight;
  s.horizon = glm::mix(s.horizon, glm::vec3{0.85f, 0.5f, 0.35f}, twilight * 0.45f);

  // Ambient: the sky dome seen by an upward face, and light bounced from the lit ground below.
  s.ambientUp = glm::mix(s.horizon, s.zenith, 0.55f) * 0.9f + s.sunsetGlow * 0.08f;
  s.ambientDown = s.ambientUp * 0.25f + (s.sunRadiance * std::max(sunUp, 0.f) + s.moonRadiance * std::max(moonUp, 0.f)) *
                                            glm::vec3{0.07f, 0.065f, 0.05f};
  return s;
}

} // namespace lve
