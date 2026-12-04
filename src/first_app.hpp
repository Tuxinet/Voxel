#pragma once

#include "systems/lve_chunk.hpp"
#include "systems/lve_deletion_queue.hpp"
#include "systems/lve_upload_queue.hpp"
#include "systems/lve_debug_ui.hpp"
#include "systems/lve_descriptors.hpp"
#include "systems/lve_settings.hpp"
#include "systems/lve_device.hpp"
#include "systems/lve_game_object.hpp"
#include "systems/lve_model.hpp"
#include "systems/lve_renderer.hpp"
#include "systems/lve_texture.hpp"
#include "systems/lve_window.hpp"
#include "systems/lve_world.hpp"

// std
#include <memory>
#include <string>
#include <vector>

namespace lve {
class FirstApp {
public:
  static constexpr int WIDTH = 800;
  static constexpr int HEIGHT = 600;

  FirstApp();
  ~FirstApp();

  FirstApp(const FirstApp &) = delete;
  FirstApp &operator=(const FirstApp &) = delete;

  void run();

private:
  void loadChunks();
  void saveSettingsIfChanged();

  LveWindow lveWindow{WIDTH, HEIGHT, "Hello Vulkan!"};
  LveDevice lveDevice{lveWindow};
  LveRenderer lveRenderer{lveWindow, lveDevice};
  Settings settings{};
  std::string savedSettings; // serialized form last loaded/saved, to detect changes
  std::unique_ptr<LveDebugUi> debugUi{}; // destroyed before the renderer/device
  // Must outlive the world (chunks retire models into it) and die before the device.
  LveDeletionQueue deletionQueue;
  LveUploadQueue uploadQueue{deletionQueue};

  // note: order of declarations matters
  std::unique_ptr<LveDescriptorPool> globalPool{};
  std::unique_ptr<LveTextureArray> blockTextures{};
  LveGameObject::Map gameObjects;
  LveWorld world{lveDevice, deletionQueue, uploadQueue};
};
} // namespace lve