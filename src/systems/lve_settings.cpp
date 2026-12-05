#include "lve_settings.hpp"

// std
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>

namespace lve {

namespace {
// Calls `f(key, field)` for every persisted setting. One list drives both load and save, so
// adding a setting means adding one line here (and a widget in the debug UI).
template <typename S, typename F> void visitSettings(S &s, F &&f) {
  f("camera.fov_degrees", s.fovDegrees);
  f("camera.mouse_sensitivity", s.player.mouseSensitivity);
  f("camera.invert_mouse_y", s.player.invertMouseY);

  f("world.seed", s.worldSeed);
  f("world.render_distance_chunks", s.renderDistanceChunks);
  f("world.distance_fog", s.distanceFog);
  f("world.fog_start_fraction", s.fogStartFraction);
  f("world.day_length_minutes", s.dayLengthMinutes);

  f("render.auto_exposure", s.autoExposure);
  f("render.exposure_compensation", s.exposureCompensation);
  f("render.bloom_strength", s.bloomStrength);
  f("render.block_light_intensity", s.blockLightIntensity);
  f("render.emissive_intensity", s.emissiveIntensity);
  f("render.path", s.renderPath);
  f("render.path_bounces", s.pathBounces);
  f("render.path_samples", s.pathSamples);
  f("render.rt_denoise", s.rtDenoise);
  f("render.restir", s.restir);
  f("render.sun_angle", s.sunAngle);
  f("render.shadows", s.shadows);
  f("render.shadow_distance", s.shadowDistance);
  f("render.shadow_softness", s.shadowSoftness);

  f("player.walk_speed", s.player.walkSpeed);
  f("player.sprint_speed", s.player.sprintSpeed);
  f("player.swim_speed", s.player.swimSpeed);
  f("player.fly_speed", s.player.flySpeed);
  f("player.gravity", s.player.gravity);
  f("player.jump_speed", s.player.jumpSpeed);
  f("player.reach", s.player.reach);

  f("debug.show_stats_overlay", s.showStatsOverlay);
  // Not persisted: translucentSorting / stressRemesh are debug toggles that env switches force,
  // and saving them would bake a test run's override into the file.
}

std::string format(float value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%g", value);
  return buffer;
}
std::string format(int value) { return std::to_string(value); }
std::string format(bool value) { return value ? "true" : "false"; }
std::string format(const glm::vec3 &v) { return format(v.x) + ", " + format(v.y) + ", " + format(v.z); }

bool parse(const std::string &text, float &out) {
  char *end = nullptr;
  const float value = std::strtof(text.c_str(), &end);
  if (end == text.c_str())
    return false;
  out = value;
  return true;
}
bool parse(const std::string &text, int &out) {
  char *end = nullptr;
  const long value = std::strtol(text.c_str(), &end, 10);
  if (end == text.c_str())
    return false;
  out = static_cast<int>(value);
  return true;
}
bool parse(const std::string &text, bool &out) {
  if (text == "true" || text == "1") {
    out = true;
    return true;
  }
  if (text == "false" || text == "0") {
    out = false;
    return true;
  }
  return false;
}
bool parse(const std::string &text, glm::vec3 &out) {
  glm::vec3 value;
  if (std::sscanf(text.c_str(), "%f , %f , %f", &value.x, &value.y, &value.z) != 3)
    return false;
  out = value;
  return true;
}

std::string trim(const std::string &text) {
  const auto begin = text.find_first_not_of(" \t\r");
  if (begin == std::string::npos)
    return "";
  const auto end = text.find_last_not_of(" \t\r");
  return text.substr(begin, end - begin + 1);
}

// Keep hand-edited or old files from producing broken values.
void sanitize(Settings &s) {
  s.fovDegrees = std::clamp(s.fovDegrees, 10.f, 150.f);
  s.renderDistanceChunks = std::clamp(s.renderDistanceChunks, 2, 32);
  s.fogStartFraction = std::clamp(s.fogStartFraction, 0.f, 0.95f);
  s.player.mouseSensitivity = std::clamp(s.player.mouseSensitivity, 0.0001f, 0.05f);
  s.player.reach = std::clamp(s.player.reach, 1.f, 64.f);
  s.dayLengthMinutes = std::clamp(s.dayLengthMinutes, 0.1f, 600.f);
  s.exposureCompensation = std::clamp(s.exposureCompensation, -6.f, 6.f);
  s.bloomStrength = std::clamp(s.bloomStrength, 0.f, 1.f);
  s.blockLightIntensity = std::clamp(s.blockLightIntensity, 0.f, 20.f);
  s.emissiveIntensity = std::clamp(s.emissiveIntensity, 0.f, 50.f);
  s.shadowDistance = std::clamp(s.shadowDistance, 32.f, 1024.f);
  s.renderPath = std::clamp(s.renderPath, 0, 2);
  s.pathBounces = std::clamp(s.pathBounces, 1, 16);
  s.pathSamples = std::clamp(s.pathSamples, 1, 64);
  s.sunAngle = std::clamp(s.sunAngle, 0.f, 10.f);
  s.shadowSoftness = std::clamp(s.shadowSoftness, 0.f, 2.f);
}
} // namespace

std::string settingsDirectory() {
  if (const char *dir = std::getenv("VOXEL_CONFIG_DIR"))
    return dir;
  if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg)
    return std::string(xdg) + "/voxel";
  if (const char *home = std::getenv("HOME"))
    return std::string(home) + "/.config/voxel";
  return "."; // last resort: working directory
}

std::string settingsFilePath() { return settingsDirectory() + "/settings.ini"; }

std::string serializeSettings(const Settings &settings) {
  std::ostringstream out;
  out << "# Voxel settings. Written by the game (F1 menu); safe to edit while it's not running.\n"
         "# Unknown keys are ignored; delete a line to get its default back.\n";
  visitSettings(settings, [&](const char *key, const auto &value) { out << key << " = " << format(value) << "\n"; });
  return out.str();
}

bool loadSettings(Settings &settings, const std::string &path) {
  std::ifstream file{path};
  if (!file)
    return false;

  std::map<std::string, std::string> values;
  std::string line;
  while (std::getline(file, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#')
      continue;
    const auto equals = line.find('=');
    if (equals == std::string::npos)
      continue;
    values[trim(line.substr(0, equals))] = trim(line.substr(equals + 1));
  }

  visitSettings(settings, [&](const char *key, auto &value) {
    if (auto it = values.find(key); it != values.end())
      parse(it->second, value); // bad values keep the current setting
  });
  sanitize(settings);
  return true;
}

bool saveSettings(const Settings &settings, const std::string &path) {
  namespace fs = std::filesystem;
  std::error_code error;
  fs::create_directories(fs::path(path).parent_path(), error);

  const std::string temporary = path + ".tmp";
  {
    std::ofstream file{temporary, std::ios::trunc};
    if (!file)
      return false;
    file << serializeSettings(settings);
    if (!file.flush())
      return false;
  }
  fs::rename(temporary, path, error); // atomic replace: a crash never leaves a half-written file
  return !error;
}

void applyEnvironmentOverrides(Settings &settings) {
  if (const char *seed = std::getenv("VOXEL_SEED"))
    settings.worldSeed = std::atoi(seed);
  if (std::getenv("VOXEL_NO_SORT"))
    settings.translucentSorting = false;
  if (std::getenv("VOXEL_STRESS_REMESH"))
    settings.stressRemesh = true;
  if (std::getenv("VOXEL_NO_RESTIR"))
    settings.restir = false;
  if (std::getenv("VOXEL_NO_DENOISE"))
    settings.rtDenoise = false;
  // VOXEL_DEBUG_VIEW=<n>: start in that debug view (see Settings::debugView)
  if (const char *view = std::getenv("VOXEL_DEBUG_VIEW"))
    settings.debugView = std::atoi(view);
  // VOXEL_RENDER_PATH=raster|hybrid|pathtraced|reference
  if (const char *path = std::getenv("VOXEL_RENDER_PATH")) {
    const std::string p = path;
    settings.renderPath = p == "raster" ? 0 : p == "hybrid" ? 1 : 2;
    settings.referenceMode = p == "reference";
  }
  // VOXEL_TIME=<hours>: start at that time of day, paused (reproducible screenshots).
  if (const char *time = std::getenv("VOXEL_TIME")) {
    settings.timeOfDay = std::fmod(std::fabs(std::strtof(time, nullptr)), 24.f);
    settings.timePaused = true;
  }
}

} // namespace lve
