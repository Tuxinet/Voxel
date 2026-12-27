#include "lve_debug_ui.hpp"

#include <cstdio>

// libs
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_vulkan.h"

// std
#include <algorithm>
#include <cmath>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace lve {

namespace {
void checkVk(VkResult result) {
  if (result != VK_SUCCESS)
    throw std::runtime_error("Dear ImGui Vulkan backend error: " + std::to_string(result));
}

// ImGui's colours are authored as sRGB, but we render into an sRGB swapchain, which encodes
// again on write; convert once so the UI isn't washed out.
void linearizeStyleColors(ImGuiStyle &style) {
  for (ImVec4 &color : style.Colors) {
    color.x = std::pow(color.x, 2.2f);
    color.y = std::pow(color.y, 2.2f);
    color.z = std::pow(color.z, 2.2f);
  }
}
} // namespace

LveDebugUi::LveDebugUi(LveWindow &window, LveDevice &device, VkRenderPass renderPass, uint32_t imageCount,
                       std::string iniPath)
    : window{window}, device{device}, iniPath{std::move(iniPath)} {
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = this->iniPath.c_str();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  ImGui::StyleColorsDark();
  linearizeStyleColors(ImGui::GetStyle());

  // install_callbacks = true chains to callbacks set earlier (LveWindow's resize callback).
  ImGui_ImplGlfw_InitForVulkan(window.getGLFWwindow(), true);

  ImGui_ImplVulkan_InitInfo info{};
  info.ApiVersion = VK_API_VERSION_1_3; // matches LveDevice's instance
  info.Instance = device.getInstance();
  info.PhysicalDevice = device.getPhysicalDevice();
  info.Device = device.device();
  info.QueueFamily = device.findPhysicalQueueFamilies().graphicsFamily;
  info.Queue = device.graphicsQueue(); // only the main thread uses the queue
  info.DescriptorPoolSize = 256; // backend owns its pool: font atlas + block/item icons
  info.MinImageCount = 2;
  info.ImageCount = std::max(imageCount, 2u);
  info.PipelineInfoMain.RenderPass = renderPass; // compatible with later swapchain render passes
  info.PipelineInfoMain.Subpass = 0;
  info.CheckVkResultFn = checkVk;
  ImGui_ImplVulkan_Init(&info);
}

LveDebugUi::~LveDebugUi() {
  // The app waits for the device to go idle before tearing down.
  for (auto &[tile, icon] : icons) {
    ImGui_ImplVulkan_RemoveTexture(icon.set);
    vkDestroyImageView(device.device(), icon.view, nullptr);
  }
  ImGui_ImplVulkan_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();
}

void LveDebugUi::beginFrame() {
  ImGui_ImplVulkan_NewFrame();
  ImGui_ImplGlfw_NewFrame();
  ImGui::NewFrame();

  // ImGui's input queue sees every key event, even a press+release within one frame, which
  // polling glfwGetKey would miss.
  if (ImGui::IsKeyPressed(ImGuiKey_F1, false))
    menuOpen = !menuOpen;
}

bool LveDebugUi::wantsKeyboard() const { return menuOpen && ImGui::GetIO().WantCaptureKeyboard; }

DebugActions LveDebugUi::build(Settings &settings, const DebugStats &stats) {
  frameTimes[frameTimeOffset] = stats.frameTimeMs;
  frameTimeOffset = (frameTimeOffset + 1) % frameTimes.size();

  DebugActions actions{};
  if (settings.showStatsOverlay)
    buildOverlay(stats);
  if (menuOpen)
    buildMenu(settings, stats, actions);
  if (menuOpen && showDemoWindow)
    ImGui::ShowDemoWindow(&showDemoWindow);
  if (showMap)
    buildMap(stats, actions);
  return actions;
}

void LveDebugUi::endFrame() { ImGui::Render(); }

void LveDebugUi::drawHud(const glm::mat4 &viewProjection, const std::optional<glm::ivec3> &outlinedBlock,
                         uint8_t visibleFaces, bool crosshair, glm::vec3 localLo, glm::vec3 localHi) {
  ImDrawList *draw = ImGui::GetBackgroundDrawList(); // behind the menu/overlay windows
  const ImVec2 size = ImGui::GetIO().DisplaySize;

  if (outlinedBlock) {
    // The 12 edges of the selection box, slightly enlarged so the lines sit just outside its faces.
    const glm::vec3 lo = glm::vec3(*outlinedBlock) + localLo - glm::vec3{0.005f};
    const glm::vec3 hi = glm::vec3(*outlinedBlock) + localHi + glm::vec3{0.005f};
    glm::vec3 corners[8];
    for (int i = 0; i < 8; i++)
      corners[i] = {(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
    static constexpr int EDGES[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                         {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    constexpr float NEAR_W = 0.01f;
    for (const auto &edge : EDGES) {
      // Corner index bits are (x, y, z) sides. An edge runs along the axis where its corners
      // differ and borders the faces given by the other two shared bits.
      const int along = (edge[0] ^ edge[1]) == 1 ? 0 : (edge[0] ^ edge[1]) == 2 ? 1 : 2;
      bool visible = false;
      for (int axis = 0; axis < 3; axis++) {
        if (axis == along)
          continue;
        const int side = (edge[0] >> axis) & 1;
        visible |= (visibleFaces >> (axis * 2 + side)) & 1;
      }
      if (!visible)
        continue;

      glm::vec4 a = viewProjection * glm::vec4(corners[edge[0]], 1.f);
      glm::vec4 b = viewProjection * glm::vec4(corners[edge[1]], 1.f);
      if (a.w < NEAR_W && b.w < NEAR_W)
        continue; // entirely behind the camera
      // Clip the part behind the camera so it doesn't project to garbage.
      if (a.w < NEAR_W)
        a = glm::mix(a, b, (NEAR_W - a.w) / (b.w - a.w));
      else if (b.w < NEAR_W)
        b = glm::mix(b, a, (NEAR_W - b.w) / (a.w - b.w));
      // Vulkan NDC: x right, y down, both -1..1.
      const ImVec2 pa{(a.x / a.w * 0.5f + 0.5f) * size.x, (a.y / a.w * 0.5f + 0.5f) * size.y};
      const ImVec2 pb{(b.x / b.w * 0.5f + 0.5f) * size.x, (b.y / b.w * 0.5f + 0.5f) * size.y};
      draw->AddLine(pa, pb, IM_COL32(0, 0, 0, 170), 2.f);
    }
  }

  if (crosshair) {
    const ImVec2 c{size.x * 0.5f, size.y * 0.5f};
    constexpr float ARM = 9.f;
    for (const auto &[color, thickness] : {std::pair{IM_COL32(0, 0, 0, 160), 4.f}, std::pair{IM_COL32(255, 255, 255, 230), 2.f}}) {
      draw->AddLine({c.x - ARM, c.y}, {c.x + ARM + 1.f, c.y}, color, thickness);
      draw->AddLine({c.x, c.y - ARM}, {c.x, c.y + ARM + 1.f}, color, thickness);
    }
  }
}

void LveDebugUi::render(VkCommandBuffer commandBuffer) {
  ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer);
}

void LveDebugUi::buildOverlay(const DebugStats &stats) {
  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                 ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
  ImGui::SetNextWindowPos(ImVec2(10.f, 10.f), ImGuiCond_Always);
  ImGui::SetNextWindowBgAlpha(0.45f);
  if (ImGui::Begin("Stats", nullptr, flags)) {
    const float fps = stats.frameTimeMs > 0.f ? 1000.f / stats.frameTimeMs : 0.f;
    ImGui::Text("%.0f FPS  %.2f ms (avg %.1f FPS)", fps, stats.frameTimeMs, ImGui::GetIO().Framerate);
    ImGui::PlotLines("##frametime", frameTimes.data(), static_cast<int>(frameTimes.size()),
                     static_cast<int>(frameTimeOffset), "frame time (ms)", 0.f, 33.f, ImVec2(260.f, 45.f));
    ImGui::Separator();
    ImGui::Text("%s%s", stats.creative ? "Creative" : "Survival",
                stats.creative ? "" : (stats.inWater ? "  (swimming)" : (stats.onGround ? "  (on ground)" : "  (airborne)")));
    ImGui::Text("Eye   %.2f, %.2f, %.2f", stats.eye.x, stats.eye.y, stats.eye.z);
    ImGui::Text("Chunk %d, %d", stats.chunk.x, stats.chunk.y);
    ImGui::Text("Dim   %s", dimensionName(stats.dimension));
    ImGui::Text("Biome %s", biomeName(stats.column.biome));
    ImGui::Text("Climate T %.2f  H %.2f  C %.2f  E %.2f", stats.column.climate.temperature, stats.column.climate.humidity,
                stats.column.climate.continentalness, stats.column.climate.erosion);
    ImGui::Text("Terrain ~%.0f (sea %d)%s", stats.column.shape.baseHeight, SEA_LEVEL,
                stats.column.shape.islandMask > 0.f ? "  floating island above" : "");
    ImGui::Text("Speed %.2f blocks/s", glm::length(stats.velocity));
    ImGui::Text("Weather %s  (rain %.2f, storm %.2f, thunder %.2f)", stats.weather, stats.rain, stats.storm,
                stats.thunder);
    if (stats.underwater)
      ImGui::TextUnformatted("Underwater");
    if (stats.hasTarget)
      ImGui::Text("Target %d, %d, %d", stats.target.x, stats.target.y, stats.target.z);
    ImGui::Text("Edits %zu blocks changed", stats.blockEdits);
    ImGui::Text("Mobs  %zu", stats.mobs);
    if (stats.rtSamples > 0)
      ImGui::Text("RT    %u frames accumulated", stats.rtSamples);
    if (stats.dlssActive)
      ImGui::Text("DLSS  %s %ux%u -> %ux%u", stats.dlssRRActive ? "RR" : "SR", stats.renderExtent.width,
                  stats.renderExtent.height, stats.displayExtent.width, stats.displayExtent.height);
    ImGui::Separator();
    ImGui::Text("Chunks  %zu loaded, %zu drawn (frustum culled)", stats.loadedChunks, stats.visibleChunks);
    ImGui::Text("Uploads %zu pending", stats.pendingUploads);
    ImGui::Text("Chunk  generate %.2f ms, mesh %.2f ms (avg)", stats.chunkGenerateMs, stats.chunkMeshMs);
    ImGui::Text("GPU frees %zu pending, %llu total", stats.pendingDeletions,
                static_cast<unsigned long long>(stats.retiredModels));
    ImGui::TextDisabled("F1: debug menu   LMB: break block");
  }
  ImGui::End();
}

void LveDebugUi::buildMenu(Settings &settings, const DebugStats &stats, DebugActions &actions) {
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 470.f, 10.f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(460.f, 620.f), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Debug menu (F1)", &menuOpen)) {
    ImGui::End();
    return;
  }
  ImGui::PushItemWidth(-ImGui::GetFontSize() * 11.f); // leave room for the labels

  if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::SliderFloat("FOV", &settings.fovDegrees, 30.f, 120.f, "%.0f deg");
    float sensitivity = settings.player.mouseSensitivity * 1000.f;
    if (ImGui::SliderFloat("Mouse sensitivity", &sensitivity, 0.5f, 8.f, "%.2f"))
      settings.player.mouseSensitivity = sensitivity / 1000.f;
    ImGui::Checkbox("Invert mouse Y", &settings.player.invertMouseY);
  }

  if (ImGui::CollapsingHeader("Player", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Text("Mode: %s", stats.creative ? "Creative" : "Survival");
    ImGui::SameLine();
    if (ImGui::Button(stats.creative ? "Switch to survival" : "Switch to creative"))
      actions.toggleMode = true;
    ImGui::SameLine();
    if (ImGui::Button("Respawn"))
      actions.respawn = true;
    ImGui::SliderFloat("Walk speed", &settings.player.walkSpeed, 1.f, 20.f, "%.1f b/s");
    ImGui::SliderFloat("Sprint speed", &settings.player.sprintSpeed, 1.f, 30.f, "%.1f b/s");
    ImGui::SliderFloat("Swim speed", &settings.player.swimSpeed, 0.5f, 10.f, "%.1f b/s");
    ImGui::SliderFloat("Fly speed", &settings.player.flySpeed, 5.f, 400.f, "%.0f b/s");
    ImGui::SliderFloat("Gravity", &settings.player.gravity, 0.f, 80.f, "%.1f b/s^2");
    ImGui::SliderFloat("Jump speed", &settings.player.jumpSpeed, 0.f, 30.f, "%.1f b/s");
    ImGui::SliderFloat("Reach", &settings.player.reach, 1.f, 20.f, "%.1f blocks");
    const float jumpHeight = settings.player.gravity > 0.f
                                 ? settings.player.jumpSpeed * settings.player.jumpSpeed / (2.f * settings.player.gravity)
                                 : 0.f;
    ImGui::TextDisabled("Jump height: %.2f blocks", jumpHeight);
    if (ImGui::Button("Reset player tuning"))
      settings.player = PlayerTuning{};
  }

  if (ImGui::CollapsingHeader("World generation", ImGuiTreeNodeFlags_DefaultOpen)) {
    if (!seedInputInitialised) {
      seedInput = settings.worldSeed;
      seedInputInitialised = true;
    }
    ImGui::InputInt("Seed", &seedInput);
    if (ImGui::Button("Generate with this seed")) {
      settings.worldSeed = seedInput;
      actions.regenerateWorld = true;
    }
    ImGui::Separator();
    ImGui::Text("Dimension: %s", dimensionName(stats.dimension));
    const bool inGarage = stats.dimension == Dimension::BallefarGarage;
    if (ImGui::Button(inGarage ? "Return to Overworld" : "Enter Ballefars Garasje")) {
      actions.switchDimension = true;
      actions.targetDimension = inGarage ? Dimension::Overworld : Dimension::BallefarGarage;
    }
    ImGui::TextDisabled("Or light a Deepslate/Obsidian frame with Ballefars Lighter!");
    ImGui::SameLine();
    if (ImGui::Button("Random new world")) {
      seedInput = static_cast<int>(ImGui::GetTime() * 1000003.0) ^ (stats.chunk.x * 7919 + stats.chunk.y);
      settings.worldSeed = seedInput;
      actions.regenerateWorld = true;
    }
    ImGui::TextDisabled("Regenerating drops all changes you made to the world.");

    ImGui::InputInt2("Teleport x, z", teleportInput);
    ImGui::SameLine();
    if (ImGui::Button("Go")) {
      actions.teleport = true;
      actions.teleportTarget = {teleportInput[0], teleportInput[1]};
    }

    const bool canFindSettlement = stats.generator && stats.dimension == Dimension::Overworld;
    if (!canFindSettlement)
      ImGui::BeginDisabled();
    if (ImGui::Button("Teleport to village") && canFindSettlement) {
      const glm::vec2 origin{stats.eye.x, stats.eye.z};
      const int r0x = static_cast<int>(std::floor(origin.x / SettlementIndex::VILLAGE_REGION));
      const int r0z = static_cast<int>(std::floor(origin.y / SettlementIndex::VILLAGE_REGION));
      bool found = false;
      int foundRing = 8;
      float bestD = 1e30f;
      glm::ivec2 bestPos{0};
      for (int ring = 0; ring <= std::min(8, foundRing + 1); ring++) {
        for (int dx = -ring; dx <= ring; dx++) {
          for (int dz = -ring; dz <= ring; dz++) {
            if (std::abs(dx) != ring && std::abs(dz) != ring)
              continue;
            if (auto v = stats.generator->settlements().villageInRegion(r0x + dx, r0z + dz)) {
              const float d = glm::length(glm::vec2(v->centre) - origin);
              if (d < 50.f)
                continue; // already at this village; hop to the next nearest
              if (d < bestD) {
                bestD = d;
                bestPos = v->centre;
                if (!found) {
                  found = true;
                  foundRing = ring;
                }
              }
            }
          }
        }
      }
      if (found) {
        teleportInput[0] = bestPos.x;
        teleportInput[1] = bestPos.y;
        actions.teleport = true;
        actions.teleportTarget = bestPos;
        findBiomeResult = "Village at " + std::to_string(bestPos.x) + ", " + std::to_string(bestPos.y) + " (" +
                          std::to_string(static_cast<int>(bestD)) + " blocks away)";
      } else {
        findBiomeResult = "No village found nearby";
      }
    }
    ImGui::SameLine();
    if (ImGui::Button("Teleport to city") && canFindSettlement) {
      const glm::vec2 origin{stats.eye.x, stats.eye.z};
      const int r0x = static_cast<int>(std::floor(origin.x / SettlementIndex::CITY_REGION));
      const int r0z = static_cast<int>(std::floor(origin.y / SettlementIndex::CITY_REGION));
      bool found = false;
      int foundRing = 5;
      float bestD = 1e30f;
      glm::ivec2 bestPos{0};
      for (int ring = 0; ring <= std::min(5, foundRing + 1); ring++) {
        for (int dx = -ring; dx <= ring; dx++) {
          for (int dz = -ring; dz <= ring; dz++) {
            if (std::abs(dx) != ring && std::abs(dz) != ring)
              continue;
            if (const auto *site = stats.generator->settlements().citySite(r0x + dx, r0z + dz)) {
              const float d = glm::length(glm::vec2(site->centre) - origin);
              if (d < 50.f)
                continue; // already at this city's centre; hop to the next nearest
              if (d < bestD) {
                bestD = d;
                bestPos = site->centre;
                if (!found) {
                  found = true;
                  foundRing = ring;
                }
              }
            }
          }
        }
      }
      if (found) {
        teleportInput[0] = bestPos.x;
        teleportInput[1] = bestPos.y;
        actions.teleport = true;
        actions.teleportTarget = bestPos;
        findBiomeResult = "City at " + std::to_string(bestPos.x) + ", " + std::to_string(bestPos.y) + " (" +
                          std::to_string(static_cast<int>(bestD)) + " blocks away)";
      } else {
        findBiomeResult = "No city found within 5 regions";
      }
    }
    ImGui::SameLine();
    if (ImGui::Button("Teleport to Trollgeir") && canFindSettlement) {
      // Nearest troll cave (other than one right here): lands outside its mouth.
      const glm::vec2 origin{stats.eye.x, stats.eye.z};
      const int r0x = static_cast<int>(std::floor(origin.x / TrollCave::REGION));
      const int r0z = static_cast<int>(std::floor(origin.y / TrollCave::REGION));
      bool found = false;
      int foundRing = 12;
      float bestD = 1e30f;
      glm::ivec2 bestPos{0};
      for (int ring = 0; ring <= std::min(12, foundRing + 1); ring++)
        for (int dx = -ring; dx <= ring; dx++)
          for (int dz = -ring; dz <= ring; dz++) {
            if (std::abs(dx) != ring && std::abs(dz) != ring)
              continue;
            if (auto cave = stats.generator->trollCaveInRegion(r0x + dx, r0z + dz)) {
              const glm::ivec2 outside = cave->cell(cave->mouth + cave->ramp + 6, 0);
              const float d = glm::length(glm::vec2(outside) - origin);
              if (d < 30.f || d >= bestD)
                continue;
              bestD = d;
              bestPos = outside;
              if (!found) {
                found = true;
                foundRing = ring;
              }
            }
          }
      if (found) {
        teleportInput[0] = bestPos.x;
        teleportInput[1] = bestPos.y;
        actions.teleport = true;
        actions.teleportTarget = bestPos;
        findBiomeResult = "Trollgeir's cave mouth at " + std::to_string(bestPos.x) + ", " + std::to_string(bestPos.y) +
                          " (" + std::to_string(static_cast<int>(bestD)) + " blocks away)";
      } else {
        findBiomeResult = "No troll cave found within 12 regions";
      }
    }
    if (!canFindSettlement) {
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Switch to the Overworld to find villages and cities");
    }

    if (ImGui::BeginCombo("Find biome", biomeName(static_cast<Biome>(findBiomeIndex)))) {
      for (int b = 0; b < static_cast<int>(Biome::Count); b++)
        if (ImGui::Selectable(biomeName(static_cast<Biome>(b)), b == findBiomeIndex))
          findBiomeIndex = b;
      ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Find nearest") && stats.generator) {
      // Spiral out from the player over the cheap climate map.
      const Biome wanted = static_cast<Biome>(findBiomeIndex);
      const glm::ivec2 origin{static_cast<int>(stats.eye.x), static_cast<int>(stats.eye.z)};
      bool found = false;
      for (int radius = 32; radius <= 12000 && !found; radius += 32) {
        const int steps = std::max(8, radius / 8);
        for (int i = 0; i < steps && !found; i++) {
          const float angle = static_cast<float>(i) / steps * 6.2831853f;
          const glm::ivec2 p = origin + glm::ivec2{static_cast<int>(std::cos(angle) * radius),
                                                   static_cast<int>(std::sin(angle) * radius)};
          if (stats.generator->describeColumn(p.x, p.y).biome == wanted) {
            actions.teleport = true;
            actions.teleportTarget = p;
            findBiomeResult = std::string(biomeName(wanted)) + " at " + std::to_string(p.x) + ", " +
                              std::to_string(p.y) + " (" + std::to_string(radius) + " blocks away)";
            found = true;
          }
        }
      }
      if (!found)
        findBiomeResult = std::string("No ") + biomeName(wanted) + " within 8192 blocks";
    }
    if (!findBiomeResult.empty())
      ImGui::TextDisabled("%s", findBiomeResult.c_str());
    ImGui::Checkbox("Biome map window", &showMap);
  }

  if (ImGui::CollapsingHeader("World", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::SliderInt("Render distance", &settings.renderDistanceChunks, 2, 32, "%d chunks");
    ImGui::SliderInt("Distant terrain", &settings.distantTerrainChunks, 0, 128,
                     settings.distantTerrainChunks == 0 ? "off" : "%d chunks");
    ImGui::SetItemTooltip("Simplified terrain beyond the render distance. Much cheaper than real chunks, so a\n"
                          "short render distance with far distant terrain runs best.");
    ImGui::Checkbox("Distance fog", &settings.distanceFog);
    ImGui::SliderFloat("Fog start", &settings.fogStartFraction, 0.f, 0.95f, "%.2f of view distance");
    ImGui::Checkbox("Clouds", &settings.clouds);
    ImGui::SameLine();
    ImGui::Checkbox("Cloud shadows", &settings.cloudShadows);
    if (settings.clouds) {
      ImGui::SliderFloat("Cloud coverage", &settings.cloudCoverage, 0.f, 1.f, "%.2f");
      ImGui::SliderFloat("Cloud speed", &settings.cloudSpeed, 0.f, 5.f, "%.2fx");
    }
    {
      static const char *WEATHER_MODES[] = {"Auto (cycle)", "Clear", "Rain", "Thunderstorm"};
      ImGui::BeginDisabled(!stats.weatherHost);
      ImGui::Combo("Weather", &settings.weatherMode, WEATHER_MODES, IM_ARRAYSIZE(WEATHER_MODES));
      ImGui::SameLine();
      if (ImGui::SmallButton("Lightning!"))
        actions.strikeLightning = true;
      ImGui::EndDisabled();
      ImGui::Text("Now: %s (rain %.2f, storm %.2f)", stats.weather, stats.rain, stats.storm);
      ImGui::BeginDisabled(!stats.audioAvailable);
      ImGui::SliderFloat("Volume", &settings.audioVolume, 0.f, 1.f, "%.2f");
      ImGui::EndDisabled();
    }
    ImGui::Checkbox("Valley mist", &settings.morningFog);
    ImGui::SameLine();
    ImGui::Checkbox("Morning only", &settings.morningFogOnly);
    if (settings.morningFog) {
      ImGui::SliderFloat("Mist density", &settings.morningFogDensity, 0.f, 2.5f, "%.2f");
      ImGui::SliderFloat("Mist wind", &settings.morningFogSpeed, 0.f, 4.f, "%.2fx");
    }
    const int minutes = static_cast<int>(settings.timeOfDay * 60.f) % (24 * 60);
    char timeLabel[32];
    std::snprintf(timeLabel, sizeof(timeLabel), "%02d:%02d", minutes / 60, minutes % 60);
    ImGui::SliderFloat("Time of day", &settings.timeOfDay, 0.f, 24.f, timeLabel);
    ImGui::Checkbox("Pause time", &settings.timePaused);
    ImGui::SameLine();
    for (auto [label, hours] : {std::pair{"Dawn", 6.3f}, {"Noon", 12.f}, {"Dusk", 17.8f}, {"Night", 0.f}}) {
      if (ImGui::SmallButton(label))
        settings.timeOfDay = hours;
      ImGui::SameLine();
    }
    ImGui::NewLine();
    ImGui::SliderFloat("Day length", &settings.dayLengthMinutes, 0.5f, 120.f, "%.1f min", ImGuiSliderFlags_Logarithmic);
    if (ImGui::Button("Reset world settings")) {
      const Settings defaults{};
      settings.renderDistanceChunks = defaults.renderDistanceChunks;
      settings.distantTerrainChunks = defaults.distantTerrainChunks;
      settings.distanceFog = defaults.distanceFog;
      settings.fogStartFraction = defaults.fogStartFraction;
      settings.clouds = defaults.clouds;
      settings.cloudCoverage = defaults.cloudCoverage;
      settings.cloudSpeed = defaults.cloudSpeed;
      settings.cloudShadows = defaults.cloudShadows;
      settings.morningFog = defaults.morningFog;
      settings.morningFogOnly = defaults.morningFogOnly;
      settings.morningFogDensity = defaults.morningFogDensity;
      settings.morningFogSpeed = defaults.morningFogSpeed;
      settings.dayLengthMinutes = defaults.dayLengthMinutes;
    }
  }

  if (ImGui::CollapsingHeader("Rendering", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Checkbox("Auto exposure", &settings.autoExposure);
    ImGui::SliderFloat("Exposure", &settings.exposureCompensation, -6.f, 6.f, "%+.1f EV");
    ImGui::SliderFloat("Bloom", &settings.bloomStrength, 0.f, 0.5f, "%.3f");
    ImGui::SliderFloat("Block light", &settings.blockLightIntensity, 0.f, 10.f, "%.2f");
    ImGui::SliderFloat("Emissive", &settings.emissiveIntensity, 0.f, 20.f, "%.2f");
    bool autoScale = settings.renderScale <= 0.f;
    const float currentScale = stats.displayExtent.width > 0 ? static_cast<float>(stats.renderExtent.width) /
                                                                   static_cast<float>(stats.displayExtent.width)
                                                             : 1.f;
    ImGui::BeginDisabled(stats.dlssActive); // DLSS picks the render resolution itself
    if (ImGui::Checkbox("Automatic render scale", &autoScale))
      settings.renderScale = autoScale ? 0.f : std::clamp(currentScale, 0.25f, 1.f);
    if (!autoScale) {
      // Applied on release: every change recreates the render targets.
      static float editing = 1.f;
      static bool active = false;
      if (!active)
        editing = settings.renderScale;
      ImGui::SliderFloat("Render scale", &editing, 0.25f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      active = ImGui::IsItemActive();
      if (ImGui::IsItemDeactivatedAfterEdit())
        settings.renderScale = editing;
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("%ux%u -> %ux%u", stats.renderExtent.width, stats.renderExtent.height,
                        stats.displayExtent.width, stats.displayExtent.height);
    const char *dlssModes[] = {"Off", "DLAA", "Quality", "Balanced", "Performance", "Ultra Performance"};
    const bool anyDlssAvailable = stats.dlssSRAvailable || stats.dlssRRAvailable;
    if (!anyDlssAvailable)
      ImGui::BeginDisabled();
    int dlssMode = anyDlssAvailable ? settings.dlssMode : 0;
    if (ImGui::Combo("DLSS", &dlssMode, dlssModes, IM_ARRAYSIZE(dlssModes)))
      settings.dlssMode = dlssMode;
    if (!anyDlssAvailable) {
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("NVIDIA DLSS isn't available on this GPU/driver");
    } else if (stats.dlssActive) {
      ImGui::TextDisabled("%s: %ux%u -> %ux%u", stats.dlssRRActive ? "DLSS-RR" : "DLSS-SR", stats.renderExtent.width,
                          stats.renderExtent.height, stats.displayExtent.width, stats.displayExtent.height);
    }
    const char *paths[] = {"Raster", "Ray traced (hybrid)", "Path traced"};
    if (!stats.rayTracingSupported) {
      ImGui::BeginDisabled();
      int raster = 0;
      ImGui::Combo("Render path", &raster, paths, IM_ARRAYSIZE(paths));
      ImGui::EndDisabled();
      ImGui::TextDisabled("Ray tracing isn't available on this GPU/driver");
    } else {
      ImGui::Combo("Render path", &settings.renderPath, paths, IM_ARRAYSIZE(paths));
      if (settings.renderPath == 2) {
        ImGui::Checkbox("Reference (accumulate while still)", &settings.referenceMode);
        ImGui::SliderInt("Bounces", &settings.pathBounces, 1, 12);
        ImGui::SliderInt("Samples / pixel", &settings.pathSamples, 1, 16);
      }
      if (settings.renderPath != 0) {
        ImGui::Checkbox("Denoiser", &settings.rtDenoise);
        ImGui::SameLine();
        if (!stats.dlssRRAvailable)
          ImGui::BeginDisabled();
        bool dlssRR = stats.dlssRRAvailable && settings.dlssRR;
        if (ImGui::Checkbox("DLSS Ray Reconstruction", &dlssRR))
          settings.dlssRR = dlssRR;
        if (!stats.dlssRRAvailable) {
          ImGui::EndDisabled();
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("NVIDIA DLSS Ray Reconstruction isn't available on this GPU/driver");
        }
        ImGui::Checkbox("ReSTIR block light", &settings.restir);
        ImGui::SliderFloat("Sun size", &settings.sunAngle, 0.f, 5.f, "%.2f deg");
        ImGui::Text("RT: %u instances, %zu BLAS builds pending, %u samples", stats.rtInstances, stats.rtPendingBuilds,
                    stats.rtSamples);
      }
    }
    ImGui::Checkbox("Shadow maps (raster)", &settings.shadows);
    ImGui::SliderFloat("Shadow distance", &settings.shadowDistance, 32.f, 1024.f, "%.0f blocks",
                       ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Shadow softness", &settings.shadowSoftness, 0.f, 1.f, "%.2f blocks");
    const char *views[] = {"Final",     "Albedo",      "Normals",    "Ambient occlusion",  "Sky light",
                           "Block light", "Shadows", "Light only (RT)", "Samples (RT)"};
    ImGui::Combo("Debug view", &settings.debugView, views, IM_ARRAYSIZE(views));
    if (ImGui::Button("Reset rendering settings")) {
      const Settings defaults{};
      settings.autoExposure = defaults.autoExposure;
      settings.exposureCompensation = defaults.exposureCompensation;
      settings.bloomStrength = defaults.bloomStrength;
      settings.blockLightIntensity = defaults.blockLightIntensity;
      settings.emissiveIntensity = defaults.emissiveIntensity;
      settings.renderScale = defaults.renderScale;
      settings.debugView = defaults.debugView;
      settings.shadows = defaults.shadows;
      settings.shadowDistance = defaults.shadowDistance;
      settings.shadowSoftness = defaults.shadowSoftness;
    }
  }

  if (ImGui::CollapsingHeader("Settings file")) {
    ImGui::TextWrapped("%s", stats.settingsPath.c_str());
    ImGui::TextDisabled(stats.settingsUnsaved ? "Unsaved changes (saved when this menu closes)" : "Saved");
    if (ImGui::Button("Save now"))
      actions.saveSettings = true;
    ImGui::SameLine();
    if (ImGui::Button("Reset ALL to defaults"))
      actions.resetAllSettings = true;
  }

  if (ImGui::CollapsingHeader("Debug")) {
    ImGui::Checkbox("Stats overlay", &settings.showStatsOverlay);
    ImGui::Checkbox("Translucent face sorting", &settings.translucentSorting);
    ImGui::Checkbox("Stress: remesh chunks around camera", &settings.stressRemesh);
    if (ImGui::Button("Remesh all loaded chunks"))
      actions.remeshAll = true;
    ImGui::Checkbox("Show Dear ImGui demo window", &showDemoWindow);
  }

  ImGui::PopItemWidth();
  ImGui::End();
}

void LveDebugUi::buildMap(const DebugStats &stats, DebugActions &actions) {
  if (!stats.generator)
    return;
  const glm::ivec2 player{static_cast<int>(std::floor(stats.eye.x)), static_cast<int>(std::floor(stats.eye.z))};
  const int seed = stats.generator->getSeed();

  // Collect a finished map; start a new one if the player moved a quarter of the map away
  // (or the seed changed) and none is running.
  if (pendingMap.valid() && pendingMap.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    map = pendingMap.get();
  const bool stale = !map || map->seed != seed ||
                     std::abs(map->centre.x - player.x) > MAP_CELLS * MAP_SCALE / 4 ||
                     std::abs(map->centre.y - player.y) > MAP_CELLS * MAP_SCALE / 4;
  if (stale && !pendingMap.valid()) {
    pendingMap = std::async(std::launch::async, [generator = stats.generator, player, seed] {
      auto result = std::make_shared<BiomeMap>();
      result->centre = player;
      result->seed = seed;
      result->cells.resize(static_cast<size_t>(MAP_CELLS) * MAP_CELLS);
      for (int j = 0; j < MAP_CELLS; j++)
        for (int i = 0; i < MAP_CELLS; i++)
          result->cells[static_cast<size_t>(j) * MAP_CELLS + i] = generator->describeColumn(
              player.x + (i - MAP_CELLS / 2) * MAP_SCALE, player.y + (j - MAP_CELLS / 2) * MAP_SCALE);
      return std::shared_ptr<const BiomeMap>(result);
    });
  }

  ImGui::SetNextWindowPos(ImVec2(10.f, 240.f), ImGuiCond_FirstUseEver); // below the stats overlay
  ImGui::SetNextWindowSize(ImVec2(560.f, 620.f), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Biome map", &showMap)) {
    ImGui::End();
    return;
  }
  if (!map) {
    ImGui::TextUnformatted("Generating map...");
    ImGui::End();
    return;
  }

  const float size = std::max(64.f, std::min(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y - 40.f));
  const float cellPx = size / MAP_CELLS;
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImDrawList *draw = ImGui::GetWindowDrawList();
  for (int j = 0; j < MAP_CELLS; j++) {
    for (int i = 0; i < MAP_CELLS; i++) {
      const ColumnInfo &cell = map->cells[static_cast<size_t>(j) * MAP_CELLS + i];
      glm::vec3 c = biomeMapColor(cell.biome);
      const float h = cell.shape.baseHeight;
      c *= h >= SEA_LEVEL ? 0.75f + 0.35f * std::min((h - SEA_LEVEL) / 120.f, 1.f)
                          : 0.55f + 0.45f * std::max(1.f - (SEA_LEVEL - h) / 60.f, 0.f);
      if (cell.shape.islandMask > 0.f)
        c = glm::mix(c, glm::vec3{1.f}, 0.45f);
      // sRGB map colours into the sRGB swapchain: linearise like the ImGui style colours.
      const ImU32 col = ImGui::ColorConvertFloat4ToU32(
          ImVec4(std::pow(std::clamp(c.r, 0.f, 1.f), 2.2f), std::pow(std::clamp(c.g, 0.f, 1.f), 2.2f),
                 std::pow(std::clamp(c.b, 0.f, 1.f), 2.2f), 1.f));
      const ImVec2 a{origin.x + i * cellPx, origin.y + j * cellPx};
      draw->AddRectFilled(a, ImVec2(a.x + cellPx + 0.5f, a.y + cellPx + 0.5f), col);
    }
  }

  // Player arrow (the map's centre is where it was computed; the player may have moved since).
  const ImVec2 p{origin.x + (MAP_CELLS / 2 + (player.x - map->centre.x) / static_cast<float>(MAP_SCALE)) * cellPx,
                 origin.y + (MAP_CELLS / 2 + (player.y - map->centre.y) / static_cast<float>(MAP_SCALE)) * cellPx};
  const ImVec2 dir{std::sin(stats.yaw), std::cos(stats.yaw)}; // +x right, +z down on the map
  const ImVec2 side{-dir.y, dir.x};
  draw->AddTriangleFilled(ImVec2(p.x + dir.x * 10.f, p.y + dir.y * 10.f),
                          ImVec2(p.x - dir.x * 6.f + side.x * 6.f, p.y - dir.y * 6.f + side.y * 6.f),
                          ImVec2(p.x - dir.x * 6.f - side.x * 6.f, p.y - dir.y * 6.f - side.y * 6.f),
                          IM_COL32(255, 30, 30, 255));

  ImGui::InvisibleButton("map", ImVec2(size, size));
  if (ImGui::IsItemHovered()) {
    const ImVec2 m = ImGui::GetIO().MousePos;
    const int i = std::clamp(static_cast<int>((m.x - origin.x) / cellPx), 0, MAP_CELLS - 1);
    const int j = std::clamp(static_cast<int>((m.y - origin.y) / cellPx), 0, MAP_CELLS - 1);
    const glm::ivec2 world{map->centre.x + (i - MAP_CELLS / 2) * MAP_SCALE,
                           map->centre.y + (j - MAP_CELLS / 2) * MAP_SCALE};
    const ColumnInfo &cell = map->cells[static_cast<size_t>(j) * MAP_CELLS + i];
    ImGui::SetTooltip("%s\nx %d, z %d\nterrain ~%.0f\nclick to teleport", biomeName(cell.biome), world.x, world.y,
                      cell.shape.baseHeight);
    if (ImGui::IsItemClicked()) {
      actions.teleport = true;
      actions.teleportTarget = world;
    }
  }
  ImGui::TextDisabled("%d x %d blocks, north up (-z). Hover for details, click to teleport.", MAP_CELLS * MAP_SCALE,
                      MAP_CELLS * MAP_SCALE);
  ImGui::End();
}

uint64_t LveDebugUi::tileIcon(const LveTextureArray &textures, uint32_t tile) {
  auto it = icons.find(tile);
  if (it == icons.end()) {
    Icon icon{};
    icon.view = textures.createLayerView(tile);
    icon.set = ImGui_ImplVulkan_AddTexture(textures.getSampler(), icon.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    it = icons.emplace(tile, icon).first;
  }
  return reinterpret_cast<uint64_t>(it->second.set);
}

float LveDebugUi::mouseWheel() const { return ImGui::GetIO().MouseWheel; }

namespace {
const char *hotbarName(BlockState state) {
  switch (state) {
  case BlockState::PLANKS: return "Planks";
  case BlockState::LOG: return "Log";
  case BlockState::TORCH: return "Torch";
  case BlockState::GLASS: return "Glass";
  case BlockState::STAINED_GLASS_RED: return "Red stained glass";
  case BlockState::STAINED_GLASS_YELLOW: return "Yellow stained glass";
  case BlockState::STAINED_GLASS_GREEN: return "Green stained glass";
  case BlockState::STAINED_GLASS_BLUE: return "Blue stained glass";
  case BlockState::STAINED_GLASS_PURPLE: return "Purple stained glass";
  case BlockState::STONE: return "Stone";
  case BlockState::DIRT: return "Dirt";
  default: return "Block";
  }
}

ImU32 linearColour(glm::vec3 c, float a = 1.f) {
  c = glm::clamp(c, 0.f, 1.f);
  return IM_COL32(static_cast<int>(c.r * 255.f), static_cast<int>(c.g * 255.f), static_cast<int>(c.b * 255.f),
                  static_cast<int>(a * 255.f));
}
} // namespace

void LveDebugUi::drawHotbar(const LveTextureArray &textures, const std::array<BlockState, 9> &slots, int selected) {
  ImDrawList *draw = ImGui::GetBackgroundDrawList();
  const ImVec2 display = ImGui::GetIO().DisplaySize;
  const float slot = std::clamp(display.y * 0.055f, 40.f, 72.f);
  const float gap = slot * 0.08f;
  const float width = slots.size() * slot + (slots.size() - 1) * gap;
  const ImVec2 origin{(display.x - width) * 0.5f, display.y - slot - slot * 0.35f};

  draw->AddRectFilled({origin.x - gap * 2, origin.y - gap * 2}, {origin.x + width + gap * 2, origin.y + slot + gap * 2},
                      IM_COL32(0, 0, 0, 110), gap * 2);
  for (size_t i = 0; i < slots.size(); i++) {
    const ImVec2 lo{origin.x + i * (slot + gap), origin.y};
    const ImVec2 hi{lo.x + slot, lo.y + slot};
    draw->AddRectFilled(lo, hi, IM_COL32(40, 40, 40, 150), gap);
    const BlockProperties &p = blockProperties(slots[i]);
    const float pad = slot * 0.14f;
    const ImVec2 ilo{lo.x + pad, lo.y + pad}, ihi{hi.x - pad, hi.y - pad};
    if (p.shape == BlockShape::Torch) {
      // A little stick with a flame.
      const float cx = (ilo.x + ihi.x) * 0.5f, w = slot * 0.07f;
      draw->AddImage(ImTextureRef(tileIcon(textures, p.side.tile)), {cx - w, ilo.y + slot * 0.2f}, {cx + w, ihi.y});
      draw->AddCircleFilled({cx, ilo.y + slot * 0.14f}, slot * 0.11f, IM_COL32(255, 150, 40, 255));
      draw->AddCircleFilled({cx, ilo.y + slot * 0.15f}, slot * 0.06f, IM_COL32(255, 230, 140, 255));
    } else if (p.stained) {
      draw->AddRectFilled(ilo, ihi, linearColour(glm::vec3(p.tint), 0.85f));
      draw->AddImage(ImTextureRef(tileIcon(textures, p.side.tile)), ilo, ihi);
    } else {
      draw->AddImage(ImTextureRef(tileIcon(textures, p.side.tile)), ilo, ihi, {0, 0}, {1, 1},
                     linearColour(glm::vec3(p.tint)));
    }
    if (static_cast<int>(i) == selected)
      draw->AddRect({lo.x - gap * 0.5f, lo.y - gap * 0.5f}, {hi.x + gap * 0.5f, hi.y + gap * 0.5f},
                    IM_COL32(255, 255, 255, 230), gap, 0, gap * 0.9f);
    char key[2] = {static_cast<char>('1' + i), 0};
    draw->AddText({lo.x + gap, lo.y + gap * 0.5f}, IM_COL32(255, 255, 255, 160), key);
  }

  // Name of the selected block for a moment after it changes.
  if (selected != lastHotbarSlot) {
    lastHotbarSlot = selected;
    hotbarNameTimer = 2.f;
  }
  hotbarNameTimer = std::max(hotbarNameTimer - ImGui::GetIO().DeltaTime, 0.f);
  if (hotbarNameTimer > 0.f && selected >= 0 && selected < static_cast<int>(slots.size())) {
    const char *name = hotbarName(slots[selected]);
    const ImVec2 textSize = ImGui::CalcTextSize(name);
    const float alpha = std::min(hotbarNameTimer, 1.f);
    draw->AddText({(display.x - textSize.x) * 0.5f, origin.y - slot * 0.35f - textSize.y},
                  IM_COL32(255, 255, 255, static_cast<int>(alpha * 255)), name);
  }
}

} // namespace lve
