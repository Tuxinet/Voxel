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
  float twilight;        // 0..1 dawn/dusk peak (packed in GlobalUbo::sunsetGlow.w)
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

  // Sunlight through more air near the horizon: blue/green scatter out first, turning sunrise and
  // sunset light into rich molten gold -> tangerine -> deep crimson while keeping noon crisp.
  const float airMass = std::min(1.f / (std::max(sunUp, 0.f) + 0.032f), 40.f);
  const glm::vec3 extinction{0.020f, 0.085f, 0.22f};
  s.sunRadiance = 3.35f * glm::exp(-extinction * airMass) * smoothstepf(-0.045f, 0.055f, sunUp);
  s.moonRadiance = glm::vec3{0.014f, 0.020f, 0.036f} * smoothstepf(-0.04f, 0.15f, moonUp);

  s.daylight = smoothstepf(-0.18f, 0.22f, sunUp);
  s.stars = 1.f - smoothstepf(-0.25f, 0.02f, sunUp);
  const glm::vec3 dayZenith{0.16f, 0.34f, 0.82f}, dayHorizon{0.55f, 0.72f, 0.98f};
  const glm::vec3 nightZenith{0.0012f, 0.0020f, 0.0060f}, nightHorizon{0.0035f, 0.0055f, 0.013f};
  s.zenith = glm::mix(nightZenith, dayZenith, s.daylight);
  s.horizon = glm::mix(nightHorizon, dayHorizon, s.daylight);

  // Dawn/dusk spectacle: wide golden-hour envelope + deep magenta/crimson twilight right at the
  // horizon. Zenith deepens into royal indigo-violet while the horizon blazes coral-amber.
  const float twilight = smoothstepf(-0.20f, 0.02f, sunUp) * (1.f - smoothstepf(0.04f, 0.38f, sunUp));
  const float deepTwilight = smoothstepf(-0.22f, -0.01f, sunUp) * (1.f - smoothstepf(-0.01f, 0.18f, sunUp));
  s.twilight = twilight;
  s.sunsetGlow = glm::mix(glm::vec3{2.15f, 0.62f, 0.14f}, glm::vec3{2.45f, 0.36f, 0.22f}, deepTwilight * 0.65f) *
                 twilight;
  s.zenith = glm::mix(s.zenith, glm::vec3{0.11f, 0.09f, 0.36f}, twilight * 0.72f);
  s.horizon = glm::mix(s.horizon, glm::vec3{1.15f, 0.38f, 0.24f}, twilight * 0.76f);
  s.horizon = glm::mix(s.horizon, glm::vec3{0.82f, 0.20f, 0.38f}, deepTwilight * 0.35f);

  // Ambient: the sky dome seen by an upward face, and light bounced from the lit ground below.
  s.ambientUp = glm::mix(s.horizon, s.zenith, 0.55f) * 0.9f + s.sunsetGlow * 0.10f;
  s.ambientDown = s.ambientUp * 0.25f + (s.sunRadiance * std::max(sunUp, 0.f) + s.moonRadiance * std::max(moonUp, 0.f)) *
                                            glm::vec3{0.07f, 0.065f, 0.05f};
  return s;
}

// Overcast/storm sky: greyer, darker sky and ambient, dimmer sun and moon (thick clouds also
// shadow them), no stars or sunset colours. storm/clouds: WeatherFx levels (0..1).
inline SkyState applyWeather(SkyState s, float storm, float clouds) {
  if (storm <= 0.f && clouds <= 0.f)
    return s;
  const glm::vec3 luma{0.2126f, 0.7152f, 0.0722f};
  auto grey = [&](glm::vec3 c, float brightness) { return glm::vec3{glm::dot(c, luma)} * glm::vec3{0.92f, 0.96f, 1.f} * brightness; };
  s.zenith = glm::mix(s.zenith, grey(s.zenith, 0.5f), 0.9f * storm);
  s.horizon = glm::mix(s.horizon, grey(s.horizon, 0.62f), 0.85f * storm);
  s.ambientUp = glm::mix(s.ambientUp, grey(s.ambientUp, 0.55f), storm);
  s.ambientDown *= 1.f - 0.4f * storm;
  s.sunsetGlow *= 1.f - 0.85f * storm;
  s.sunRadiance *= 1.f - 0.7f * storm;
  s.moonRadiance *= 1.f - 0.7f * storm;
  s.stars *= 1.f - std::max(storm, clouds);
  s.twilight *= 1.f - 0.85f * storm;
  return s;
}

// Moody enclosed indoor atmosphere for Ballefars Garasje: no sun/moon, dim dusty basement ambient.
inline SkyState garageSky() {
  SkyState s{};
  s.sunDirection = {0.f, 1.f, 0.f};
  s.moonDirection = {0.f, 1.f, 0.f};
  s.sunRadiance = {0.f, 0.f, 0.f};
  s.moonRadiance = {0.f, 0.f, 0.f};
  s.zenith = {0.010f, 0.012f, 0.011f};
  s.horizon = {0.018f, 0.020f, 0.019f};
  s.sunsetGlow = {0.f, 0.f, 0.f};
  s.ambientUp = {0.008f, 0.009f, 0.0085f};
  s.ambientDown = {0.005f, 0.0055f, 0.005f};
  s.daylight = 0.f;
  s.stars = 0.f;
  s.twilight = 0.f;
  return s;
}

} // namespace lve
