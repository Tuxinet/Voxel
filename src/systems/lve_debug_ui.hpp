#pragma once

#include "lve_device.hpp"
#include "lve_settings.hpp"
#include "lve_window.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace lve {

// Numbers shown in the stats overlay, gathered by the app each frame.
struct DebugStats {
  float frameTimeMs = 0.f;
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
};

// One-shot requests from the UI, handled by the app after build().
struct DebugActions {
  bool toggleMode = false;
  bool respawn = false;
  bool remeshAll = false;
  bool saveSettings = false;
  bool resetAllSettings = false;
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
               uint8_t visibleFaces, bool crosshair);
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

  LveWindow &window;
  std::string iniPath; // must outlive the ImGui context (ImGui keeps the pointer)
  bool menuOpen = false;
  bool showDemoWindow = false;

  std::array<float, 240> frameTimes{}; // ms, ring buffer for the graph
  size_t frameTimeOffset = 0;
};

} // namespace lve
