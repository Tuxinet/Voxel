#include "lve_debug_ui.hpp"

// libs
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_vulkan.h"

// std
#include <algorithm>
#include <cmath>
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
    : window{window}, iniPath{std::move(iniPath)} {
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
  info.ApiVersion = VK_API_VERSION_1_0; // matches LveDevice's instance
  info.Instance = device.getInstance();
  info.PhysicalDevice = device.getPhysicalDevice();
  info.Device = device.device();
  info.QueueFamily = device.findPhysicalQueueFamilies().graphicsFamily;
  info.Queue = device.graphicsQueue(); // only the main thread uses the queue
  info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE; // backend owns its pool (font atlas)
  info.MinImageCount = 2;
  info.ImageCount = std::max(imageCount, 2u);
  info.PipelineInfoMain.RenderPass = renderPass; // compatible with later swapchain render passes
  info.PipelineInfoMain.Subpass = 0;
  info.CheckVkResultFn = checkVk;
  ImGui_ImplVulkan_Init(&info);
}

LveDebugUi::~LveDebugUi() {
  // The app waits for the device to go idle before tearing down.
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
  return actions;
}

void LveDebugUi::endFrame() { ImGui::Render(); }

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
    ImGui::Text("Speed %.2f blocks/s", glm::length(stats.velocity));
    if (stats.underwater)
      ImGui::TextUnformatted("Underwater");
    ImGui::Separator();
    ImGui::Text("Chunks  %zu loaded, %zu in view", stats.loadedChunks, stats.visibleChunks);
    ImGui::Text("Uploads %zu pending", stats.pendingUploads);
    ImGui::Text("GPU frees %zu pending, %llu total", stats.pendingDeletions,
                static_cast<unsigned long long>(stats.retiredModels));
    ImGui::TextDisabled("F1: debug menu");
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
    const float jumpHeight = settings.player.gravity > 0.f
                                 ? settings.player.jumpSpeed * settings.player.jumpSpeed / (2.f * settings.player.gravity)
                                 : 0.f;
    ImGui::TextDisabled("Jump height: %.2f blocks", jumpHeight);
    if (ImGui::Button("Reset player tuning"))
      settings.player = PlayerTuning{};
  }

  if (ImGui::CollapsingHeader("World", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::SliderInt("Render distance", &settings.renderDistanceChunks, 2, 32, "%d chunks");
    ImGui::Checkbox("Distance fog", &settings.distanceFog);
    ImGui::SliderFloat("Fog start", &settings.fogStartFraction, 0.f, 0.95f, "%.2f of view distance");
    ImGui::ColorEdit3("Sky colour", &settings.skyColor.x, ImGuiColorEditFlags_Float);
    if (ImGui::SliderFloat3("Sun direction", &settings.sunDirection.x, -1.f, 1.f, "%.2f") &&
        glm::dot(settings.sunDirection, settings.sunDirection) < 1e-4f)
      settings.sunDirection = {0.f, -1.f, 0.f};
    ImGui::SliderFloat("Sun intensity", &settings.sunIntensity, 0.f, 2.f, "%.2f");
    ImGui::SliderFloat("Ambient", &settings.ambientIntensity, 0.f, 1.f, "%.2f");
    if (ImGui::Button("Reset world settings")) {
      const Settings defaults{};
      settings.renderDistanceChunks = defaults.renderDistanceChunks;
      settings.distanceFog = defaults.distanceFog;
      settings.fogStartFraction = defaults.fogStartFraction;
      settings.skyColor = defaults.skyColor;
      settings.sunDirection = defaults.sunDirection;
      settings.sunIntensity = defaults.sunIntensity;
      settings.ambientIntensity = defaults.ambientIntensity;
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

} // namespace lve
