#pragma once

#include "world/block_types.hpp"
#include "engine/lve_device.hpp"
#include "engine/lve_texture.hpp"
#include "lve_settings.hpp"
#include "engine/lve_window.hpp"
#include "world/world_generator.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <array>
#include <cstddef>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <vector>
#include <optional>
#include <string>

namespace lve {

// Numbers shown in the stats overlay, gathered by the app each frame.
struct DebugStats {
  float frameTimeMs = 0.f;
  bool rayTracingSupported = false;
  bool dlssSRAvailable = false;
  bool dlssRRAvailable = false;
  bool dlssActive = false;
  bool dlssRRActive = false;
  VkExtent2D renderExtent{0, 0};
  VkExtent2D displayExtent{0, 0};
  uint32_t rtInstances = 0;
  size_t rtPendingBuilds = 0;
  uint32_t rtSamples = 0; // frames accumulated (reference mode)
  size_t mobs = 0;
  glm::vec3 eye{0.f};
  glm::vec3 velocity{0.f};
  glm::ivec2 chunk{0};
  bool creative = false;
  bool onGround = false;
  bool inWater = false;
  bool underwater = false; // camera below the water surface
  size_t loadedChunks = 0;
  size_t visibleChunks = 0;
  size_t pendingUploads = 0;
  size_t pendingDeletions = 0;
  uint64_t retiredModels = 0;
  double chunkGenerateMs = 0.0; // averages per chunk
  double chunkMeshMs = 0.0;

  bool hasTarget = false;
  glm::ivec3 target{0};
  size_t blockEdits = 0;

  std::string settingsPath;
  bool settingsUnsaved = false;

  // World generation at the player and the generator itself (for the biome map).
  Dimension dimension = Dimension::Overworld;
  ColumnInfo column{};
  std::shared_ptr<const WorldGenerator> generator;
  float yaw = 0.f; // camera yaw, for the map's player arrow

  // Weather (WeatherFx levels; kind name from the server).
  const char *weather = "Clear";
  float rain = 0.f, storm = 0.f, thunder = 0.f;
  bool weatherHost = true; // the host controls the weather (a remote client can't)
  bool audioAvailable = false;
};

// One-shot requests from the UI, handled by the app after build().
struct DebugActions {
  bool toggleMode = false;
  bool respawn = false;
  bool remeshAll = false;
  bool saveSettings = false;
  bool resetAllSettings = false;
  bool regenerateWorld = false;   // with settings.worldSeed
  bool teleport = false;          // to teleportTarget, standing on the top surface
  glm::ivec2 teleportTarget{0};
  bool switchDimension = false;
  Dimension targetDimension = Dimension::Overworld;
  bool strikeLightning = false; // host: a lightning strike near the player
};

// Dear ImGui debug UI: F1 opens the settings menu (releases the mouse); an optional stats
// overlay stays visible when the menu is closed. Owns the ImGui context and its GLFW/Vulkan
// backends, and draws inside the swapchain render pass.
class LveDebugUi {
public:
  // `iniPath`: where ImGui keeps its window layout (next to the settings file).
  LveDebugUi(LveWindow &window, LveDevice &device, VkRenderPass renderPass, uint32_t imageCount,
             std::string iniPath);
  ~LveDebugUi();

  LveDebugUi(const LveDebugUi &) = delete;
  LveDebugUi &operator=(const LveDebugUi &) = delete;

  // Start a UI frame (after glfwPollEvents) and handle the F1 toggle.
  void beginFrame();
  // Build the menu/overlay. Edits `settings` directly; returns requested actions.
  DebugActions build(Settings &settings, const DebugStats &stats);
  // In-world HUD, drawn behind the UI windows: a crosshair while the mouse is captured, and an
  // outline around `outlinedBlock` (projected with `viewProjection`). There's no depth test, so
  // only edges of faces in `visibleFaces` are drawn (bit axis * 2 + side, side 1 = + direction).
  void drawHud(const glm::mat4 &viewProjection, const std::optional<glm::ivec3> &outlinedBlock,
               uint8_t visibleFaces, bool crosshair, glm::vec3 localLo = {-0.5f, -0.5f, -0.5f},
               glm::vec3 localHi = {0.5f, 0.5f, 0.5f});
  // Hotbar (Minecraft-style, bottom centre): block icons from `textures`, `selected` highlighted,
  // the block's name shown for a moment after the selection changes.
  void drawHotbar(const LveTextureArray &textures, const std::array<BlockState, 9> &slots, int selected);
  // Mouse wheel steps this frame (scrolls the hotbar while playing).
  float mouseWheel() const;
  // Finish the UI frame. Call once per frame, even when nothing gets drawn.
  void endFrame();
  // Record draw commands; inside the swapchain render pass, after the scene.
  void render(VkCommandBuffer commandBuffer);

  bool isMenuOpen() const { return menuOpen; }
  // True while a widget has keyboard focus (e.g. typing into a field).
  bool wantsKeyboard() const;

private:
  void buildMenu(Settings &settings, const DebugStats &stats, DebugActions &actions);
  void buildOverlay(const DebugStats &stats);
  void buildMap(const DebugStats &stats, DebugActions &actions);

  // ImGui texture (descriptor set) for one tile of the block texture array, created on first use.
  uint64_t tileIcon(const LveTextureArray &textures, uint32_t tile);

  LveWindow &window;
  LveDevice &device;
  struct Icon {
    VkImageView view;
    VkDescriptorSet set;
  };
  std::map<uint32_t, Icon> icons;
  int lastHotbarSlot = -1;
  float hotbarNameTimer = 0.f;
  std::string iniPath; // must outlive the ImGui context (ImGui keeps the pointer)
  bool menuOpen = false;
  bool showDemoWindow = false;
  bool showMap = false;

  // World section inputs.
  int seedInput = 0;
  bool seedInputInitialised = false;
  int teleportInput[2] = {0, 0};
  int findBiomeIndex = static_cast<int>(Biome::Forest);
  std::string findBiomeResult;

  // Biome map: computed on a worker thread when the player moves far enough; the last finished
  // map stays on screen meanwhile.
  struct BiomeMap {
    glm::ivec2 centre{0};
    int seed = 0;
    std::vector<ColumnInfo> cells;
  };
  static constexpr int MAP_CELLS = 128;  // per side
  static constexpr int MAP_SCALE = 8;    // blocks per cell (1024-block map)
  std::shared_ptr<const BiomeMap> map;
  std::future<std::shared_ptr<const BiomeMap>> pendingMap;

  std::array<float, 240> frameTimes{}; // ms, ring buffer for the graph
  size_t frameTimeOffset = 0;
};

} // namespace lve
