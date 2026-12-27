#include "first_app.hpp"
#include "engine/gpu_profiler.hpp"
#include "engine/lve_buffer.hpp"
#include "engine/lve_camera.hpp"
#include "engine/lve_descriptors.hpp"
#include "engine/lve_game_object.hpp"
#include "engine/lve_model.hpp"
#include "engine/lve_swap_chain.hpp"
#include "audio/lve_audio.hpp"
#include "game/world_persistence.hpp"
#include "gameplay/entity_renderer.hpp"
#include "gameplay/player_controller.hpp"
#include "gameplay/weather_fx.hpp"
#include "net/game_client.hpp"
#include "net/game_server.hpp"
#include "render/chunk_render_system.hpp"
#include "render/deferred_renderer.hpp"
#include "render/lve_sky.hpp"
#include "render/rt_scene.hpp"
#include "render/shadow_maps.hpp"
#include "render/noise_texture.hpp"
#include "render/valley_mist_map.hpp"
#include "ui/game_hud.hpp"
#include "world/block_textures.hpp"

#include <glm/geometric.hpp>
#include <memory>
#include <mutex>
#include <vulkan/vulkan_core.h>

// libs
#define GLM_FORCE_RADIANS
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

// std
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>

namespace lve {

namespace {
constexpr glm::vec3 SHALLOW_WATER_COLOR{0.02f, 0.13f, 0.24f};
constexpr glm::vec3 DEEP_WATER_COLOR{0.003f, 0.02f, 0.06f};

struct Fog {
  glm::vec3 color;
  float start;
  float end;
  float density = 0.f;
  bool underwater = false;
};

bool isUnderwater(LveWorld &world, glm::vec3 position) {
  const BlockState b = world.blockAtPosition(position);
  if (!isWater(b))
    return false;
  if (isWater(world.blockAtPosition(position + glm::vec3{0.f, -1.f, 0.f})))
    return true;
  const float surfaceY = std::round(position.y) - 0.5f + blockProperties(b).surfaceDrop;
  return position.y > surfaceY;
}

float waterAbove(LveWorld &world, glm::vec3 position) {
  constexpr int MAX = 64;
  int blocks = 0;
  while (blocks < MAX && isWater(world.blockAtPosition(position - glm::vec3{0.f, blocks + 1.f, 0.f})))
    blocks++;
  return static_cast<float>(blocks);
}

Fog fogFor(LveWorld &world, glm::vec3 cameraPosition, const Settings &settings, const SkyState &sky) {
  if (world.getDimension() == Dimension::BallefarGarage) {
    const float edge = std::min(115.f, static_cast<float>(settings.renderDistanceChunks * CHUNK_SIZE_X) - CHUNK_SIZE_X);
    if (!settings.distanceFog)
      return {sky.horizon, 1e9f, 2e9f};
    return {{0.022f, 0.025f, 0.023f}, 24.f, std::max(48.f, edge)};
  }
  if (isUnderwater(world, cameraPosition)) {
    const float depth = std::min(waterAbove(world, cameraPosition) / 40.f, 1.f);
    const float light = 2.5f * sky.daylight + 0.03f;
    return {glm::mix(SHALLOW_WATER_COLOR, DEEP_WATER_COLOR, depth) * light, 0.f, 0.f, 0.05f, true};
  }
  const float edge =
      static_cast<float>(std::max(settings.renderDistanceChunks - 1, settings.distantTerrainChunks) * CHUNK_SIZE_X);
  if (!settings.distanceFog)
    return {sky.horizon, 1e9f, 2e9f};
  return {sky.horizon, edge * settings.fogStartFraction, edge};
}

std::string defaultUsername() {
  if (const char *env = std::getenv("VOXEL_USERNAME"); env && *env)
    return env;
  if (const char *user = std::getenv("USER"); user && *user)
    return user;
  return "Player";
}
} // namespace

FirstApp::FirstApp() {
  globalPool = LveDescriptorPool::Builder(lveDevice)
                   .setMaxSets(LveSwapChain::MAX_FRAMES_IN_FLIGHT + 1)
                   .addPoolSize(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, LveSwapChain::MAX_FRAMES_IN_FLIGHT)
                   .addPoolSize(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5 * LveSwapChain::MAX_FRAMES_IN_FLIGHT + 1)
                   .addPoolSize(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, LveSwapChain::MAX_FRAMES_IN_FLIGHT)
                   .build();

  if (loadSettings(settings, settingsFilePath()))
    std::cout << "Settings: loaded " << settingsFilePath() << std::endl;
  else
    std::cout << "Settings: using defaults (" << settingsFilePath() << " not found)" << std::endl;
  savedSettings = serializeSettings(settings);
  applyEnvironmentOverrides(settings);
  world.reset(settings.worldSeed);

  std::error_code error;
  std::filesystem::create_directories(settingsDirectory(), error);
  debugUi = std::make_unique<LveDebugUi>(lveWindow, lveDevice, lveRenderer.getSwapChainRenderPass(),
                                         lveRenderer.getImageCount(), settingsDirectory() + "/imgui.ini");
  blockTextures = LveTextureArray::createFromSheet(lveDevice, "textures/blocks.png", tex::TILE_SIZE, tex::TILE_COUNT);
  itemTextures = LveTexture2D::createFromFile(lveDevice, "textures/items.png");
  loadChunks();
}

FirstApp::~FirstApp() { saveSettingsIfChanged(); }

void FirstApp::saveSettingsIfChanged() {
  const std::string current = serializeSettings(settings);
  if (current == savedSettings)
    return;
  if (saveSettings(settings, settingsFilePath())) {
    savedSettings = current;
    std::cout << "Settings: saved " << settingsFilePath() << std::endl;
  } else {
    std::cerr << "Settings: could not write " << settingsFilePath() << std::endl;
  }
}

void FirstApp::run() {
  std::vector<std::unique_ptr<LveBuffer>> uboBuffers(LveSwapChain::MAX_FRAMES_IN_FLIGHT);
  for (size_t i = 0; i < uboBuffers.size(); i++) {
    uboBuffers[i] = std::make_unique<LveBuffer>(lveDevice, sizeof(GlobalUbo), 1, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    uboBuffers[i]->map();
  }

  auto globalSetLayout = LveDescriptorSetLayout::Builder(lveDevice)
                             .addBinding(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_ALL)
                             .addBinding(1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_ALL)
                             .addBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_ALL)
                             .addBinding(3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_ALL)
                             .addBinding(4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_ALL)
                             .addBinding(5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_ALL)
                             .addBinding(6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_ALL)
                             .build();
  LveBuffer skyShBuffer(lveDevice, sizeof(glm::vec4), 9, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  ShadowMaps shadowMaps(lveDevice);
  ValleyMistMap valleyMistMap(lveDevice);
  NoiseTexture noiseTexture(lveDevice);
  GpuProfiler gpuProfiler(lveDevice);
  const bool logProfile = std::getenv("VOXEL_PROFILE") != nullptr;
  float profileTimer = 0.f;
  int profileFrames = 0;
  float profileWorst = 0.f, profileGpuMs = 0.f;

  std::vector<VkDescriptorSet> globalDescriptorSets(LveSwapChain::MAX_FRAMES_IN_FLIGHT);
  for (size_t i = 0; i < globalDescriptorSets.size(); i++) {
    auto bufferInfo = uboBuffers[i]->descriptorInfo();
    auto shadowInfo = shadowMaps.descriptorInfo();
    auto skyShInfo = skyShBuffer.descriptorInfo();
    auto mistInfo = valleyMistMap.descriptorInfo();
    auto noiseInfo = noiseTexture.descriptorInfo();
    LveDescriptorWriter(*globalSetLayout, *globalPool)
        .writeBuffer(0, &bufferInfo)
        .writeImage(1, &shadowInfo)
        .writeBuffer(2, &skyShInfo)
        .writeImage(3, &mistInfo)
        .writeImage(6, &noiseInfo) // 4 and 5: DeferredRenderer's targets, once configure() made them
        .build(globalDescriptorSets[i]);
  }

  auto textureSetLayout = LveDescriptorSetLayout::Builder(lveDevice)
                              .addBinding(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
                              .build();
  VkDescriptorSet textureSet;
  auto textureInfo = blockTextures->descriptorInfo();
  LveDescriptorWriter(*textureSetLayout, *globalPool).writeImage(0, &textureInfo).build(textureSet);

  std::unique_ptr<RtScene> rtScene;
  if (lveDevice.rayTracingSupported())
    rtScene = std::make_unique<RtScene>(lveDevice, deletionQueue, textureInfo);
  const VkDescriptorSetLayout rtLayout = rtScene ? rtScene->setLayout() : VK_NULL_HANDLE;

  ChunkRenderSystem chunkRenderSystem(lveDevice, globalSetLayout->getDescriptorSetLayout(),
                                      textureSetLayout->getDescriptorSetLayout(), textureSet, rtLayout);
  DistantTerrain distantTerrain{lveDevice, deletionQueue, uploadQueue};
  DeferredRenderer deferred(lveDevice, globalSetLayout->getDescriptorSetLayout(),
                            chunkRenderSystem.getMaterialSetLayout(), lveRenderer.getSwapChainRenderPass(), rtLayout);
  EntityRenderer entityRenderer(lveDevice, uploadQueue);
  GameHud gameHud(lveDevice, *blockTextures, *itemTextures);
  std::unique_ptr<TransitNetwork> clientTransit;
  auto rebuildClientTransit = [&]() {
    clientTransit.reset();
    if (world.getDimension() == Dimension::Overworld)
      clientTransit = std::make_unique<TransitNetwork>(world.getGenerator());
  };
  rebuildClientTransit();

  // Embedded authoritative server (Singleplayer + runtime Listen Server hosting).
  std::string username = defaultUsername();
  ServerConfig serverCfg{};
  serverCfg.seed = settings.worldSeed;
  serverCfg.worldDir = defaultWorldDirectory();
  serverCfg.initialTimeOfDay = settings.timeOfDay;
  serverCfg.dayLengthMinutes = settings.dayLengthMinutes;
  serverCfg.timePaused = settings.timePaused;
  serverCfg.initialTimeOverridesSave = std::getenv("VOXEL_TIME") != nullptr;
  serverCfg.initialWeatherMode = static_cast<WeatherMode>(settings.weatherMode);

  auto localServer = std::make_unique<GameServer>(serverCfg);
  if (std::getenv("VOXEL_MOB_TEST"))
    localServer->spawnTestBallefars();
  localServer->startBackground();

  GameClient client;
  LveAudio audio;
  WeatherFx weatherFx;
  // Rain map, bolt segments and colour for the weather pass (DeferredRenderer::weather).
  struct WeatherGpuData {
    glm::vec4 header;
    glm::vec4 boltColor;
    glm::vec4 groups[WeatherFx::MAX_GROUPS];
    WeatherFx::Segment segments[WeatherFx::MAX_SEGMENTS];
    float rainTop[WeatherFx::RAIN_MAP_SIZE * WeatherFx::RAIN_MAP_SIZE];
  };
  static_assert(sizeof(WeatherGpuData) == DeferredRenderer::WEATHER_DATA_BYTES, "weather.comp layout");
  auto weatherGpu = std::make_unique<WeatherGpuData>();
  auto connectToLocal = [&]() { client.connectLocal(localServer->attachLocalClient(), username); };

  // Optional env var VOXEL_JOIN="host:port" joins a remote server directly at startup.
  if (const char *joinEnv = std::getenv("VOXEL_JOIN"); joinEnv && *joinEnv) {
    std::string spec(joinEnv);
    std::string host = spec;
    uint16_t port = DEFAULT_SERVER_PORT;
    const auto colon = spec.rfind(':');
    if (colon != std::string::npos && spec.find(':') == colon) {
      host = spec.substr(0, colon);
      port = static_cast<uint16_t>(std::atoi(spec.substr(colon + 1).c_str()));
    }
    client.connectRemote(host, port, username);
  } else {
    connectToLocal();
  }

  struct ShutdownGuard {
    GameClient &client;
    std::unique_ptr<GameServer> &localServer;
    ChunkRenderSystem &chunkRenderSystem;
    DistantTerrain &distantTerrain;
    LveDevice &lveDevice;
    LveUploadQueue &uploadQueue;
    LveDeletionQueue &deletionQueue;
    ~ShutdownGuard() {
      client.disconnect();
      if (localServer)
        localServer->stop();
      chunkRenderSystem.stopMeshing();
      distantTerrain.stop();
      vkDeviceWaitIdle(lveDevice.device());
      uploadQueue.clear();
      deletionQueue.flush();
    }
  } shutdownGuard{client, localServer, chunkRenderSystem, distantTerrain, lveDevice, uploadQueue, deletionQueue};

  // Accumulation bookkeeping for the RT paths.
  glm::mat4 lastRtView{0.f};
  glm::vec3 lastRtSun{0.f};
  int lastRtConfig = -1;
  uint32_t accumulatedFrames = 0;
  glm::mat4 previousViewProjection{1.f};
  float previousUboTime = 0.f;
  bool sceneCut = true;
  std::vector<uint8_t> meshedChunks; // around the camera: 1 = has a mesh to draw

  LveCamera camera{};
  camera.setViewTarget(glm::vec3(-1.f, -2.f, 2.f), glm::vec3(0.f, 0.f, 2.5f));

  auto viewerObject = LveGameObject::createGameObject();
  PlayerController player{lveWindow, world, settings.player};
  const glm::ivec2 spawn = world.findSpawnColumn();
  player.spawnOnSurface(spawn.x, spawn.y);
  player.setRotation({-0.2f, glm::half_pi<float>(), 0.f});

  bool customCameraPose = false;
  glm::vec3 envEye{0.f}, envRot{0.f};
  if (const char *pose = std::getenv("VOXEL_CAMERA")) {
    if (std::sscanf(pose, "%f,%f,%f,%f,%f", &envEye.x, &envEye.y, &envEye.z, &envRot.x, &envRot.y) == 5) {
      customCameraPose = true;
      player.setPose(envEye, envRot);
      player.setMode(PlayerController::Mode::Creative);
    } else {
      std::cerr << "VOXEL_CAMERA must be \"x,y,z,pitch,yaw\"; ignoring" << std::endl;
    }
  }

  auto currentTime = std::chrono::high_resolution_clock::now();
  const auto startTime = currentTime;
  glm::vec2 autoFlyVelocity{0.f};
  const char *autoFlyEnv = std::getenv("VOXEL_AUTOFLY");
  const bool autoFly =
      autoFlyEnv && std::sscanf(autoFlyEnv, "%f,%f", &autoFlyVelocity.x, &autoFlyVelocity.y) == 2;
  if (autoFly)
    player.setMode(PlayerController::Mode::Creative);

  bool forceEnvMode = false;
  bool envCreative = false;
  if (const char *modeEnv = std::getenv("VOXEL_MODE")) {
    forceEnvMode = true;
    envCreative = std::string(modeEnv) == "creative";
    player.setMode(envCreative ? PlayerController::Mode::Creative : PlayerController::Mode::Survival);
  }
  if (const char *walkEnv = std::getenv("VOXEL_AUTOWALK")) {
    glm::vec2 wish{0.f};
    int jump = 0;
    if (std::sscanf(walkEnv, "%f,%f,%d", &wish.x, &wish.y, &jump) >= 2)
      player.setScriptedInput(wish, jump != 0);
  }
  if (const char *breakEnv = std::getenv("VOXEL_AUTOBREAK"))
    player.setScriptedBreak(std::strtof(breakEnv, nullptr));

  const bool logPlayer = std::getenv("VOXEL_PLAYER_LOG") != nullptr;
  float logTimer = 0.f;
  uint64_t frameCounter = 0;
  int32_t lastUnloadCx = 0, lastUnloadCz = 0, lastUnloadRadius = -1;
  bool menuOpenLastFrame = false;
  float moveSyncTimer = 0.f;
  float sprintFovOffset = 0.f;
  bool envSyncApplied = false;
  bool quitRequested = false;

  while (!lveWindow.shouldClose() && !quitRequested) {
    glfwPollEvents();
    debugUi->beginFrame();

    auto newTime = std::chrono::high_resolution_clock::now();
    float frameTime = std::chrono::duration<float, std::chrono::seconds::period>(newTime - currentTime).count();
    currentTime = newTime;
    const float clampedDt = std::min(frameTime, 0.1f);

    // Poll authoritative server updates (local or remote).
    client.poll(clampedDt);

    if (auto reset = client.takeWorldReset()) {
      settings.worldSeed = reset->seed;
      clientTransit.reset();
      world.reset(reset->seed, reset->dimension);
      rebuildClientTransit();
      sceneCut = true;
    }
    for (const auto &[pos, state] : client.takeBlockUpdates()) {
      world.setBlock(pos, state);
      weatherFx.markWorldChanged();
    }
    if (auto kb = client.takeKnockback())
      player.applyKnockback(*kb);
    if (auto tp = client.takeTeleport()) {
      if (!customCameraPose) {
        player.setFeetPose(tp->feet, tp->rotation);
        sceneCut = true;
      }
      if (!envSyncApplied && client.isConnected()) {
        envSyncApplied = true;
        if (customCameraPose || autoFly)
          client.sendSetCreative(true);
        else if (forceEnvMode)
          client.sendSetCreative(envCreative);
      }
    }

    if (client.isConnected() && !customCameraPose && !autoFly) {
      player.setMode(client.isCreative() ? PlayerController::Mode::Creative : PlayerController::Mode::Survival);
    }

    const BoatSnapshot *ridingBoat = client.mountedBoat();
    const RiderState &ridingTransit = client.ridingVehicle();
    gameHud.handleHotkeys(client, debugUi->isMenuOpen(), player.isMouseCaptured());
    const bool anyModalOpen = debugUi->isMenuOpen() || gameHud.isModalOpen(client);
    const bool anyWantsKeyboard = debugUi->wantsKeyboard() || gameHud.wantsKeyboard(client);
    player.setUiInput(anyModalOpen, anyWantsKeyboard);
    player.setSurvivalState(client.vitals().canSprint(client.isCreative()),
                            client.vitals().dead || ridingBoat != nullptr || ridingTransit.riding,
                            client.inventory().held(), !client.vitals().dead);

    if (autoFly)
      player.translate(glm::vec3{autoFlyVelocity.x, 0.f, autoFlyVelocity.y} * frameTime);
    if (ridingBoat) {
      player.setFeetPose(ridingBoat->pos + glm::vec3{0.f, -0.18f, 0.f}, player.getRotation());
    } else if (ridingTransit.riding && clientTransit) {
      const TransitRoute *rt = clientTransit->route(ridingTransit.routeKey);
      if (!rt) {
        std::vector<const TransitRoute *> tmpRoutes;
        clientTransit->routesNear({player.getFeet().x, player.getFeet().z}, 400.f, tmpRoutes);
        rt = clientTransit->route(ridingTransit.routeKey);
      }
      if (rt) {
        player.setFeetPose(TransitNetwork::riderWorldFeet(*rt, ridingTransit, client.transitSeconds()),
                           player.getRotation());
      }
    }
    player.update(frameTime, viewerObject);

    // While seated in a boat or riding transit, handle Shift dismount / boat controls.
    static bool shiftDismountSent = false;
    if (ridingBoat && !anyModalOpen && !anyWantsKeyboard) {
      GLFWwindow *gw = lveWindow.getGLFWwindow();
      float throttle = 0.f, steer = 0.f;
      if (glfwGetKey(gw, GLFW_KEY_W) == GLFW_PRESS)
        throttle += 1.f;
      if (glfwGetKey(gw, GLFW_KEY_S) == GLFW_PRESS)
        throttle -= 1.f;
      if (glfwGetKey(gw, GLFW_KEY_D) == GLFW_PRESS)
        steer += 1.f;
      if (glfwGetKey(gw, GLFW_KEY_A) == GLFW_PRESS)
        steer -= 1.f;
      const bool shiftDown =
          glfwGetKey(gw, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(gw, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
      const bool dismountNow = shiftDown && !shiftDismountSent;
      shiftDismountSent = shiftDown;
      if (dismountNow)
        client.sendBoatInput(0.f, 0.f, true);
      else if (moveSyncTimer + clampedDt >= 0.05f)
        client.sendBoatInput(throttle, steer, false);
    } else if (ridingTransit.riding && !anyModalOpen && !anyWantsKeyboard) {
      GLFWwindow *gw = lveWindow.getGLFWwindow();
      const bool shiftDown =
          glfwGetKey(gw, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(gw, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
      const bool leaveNow = shiftDown && !shiftDismountSent;
      shiftDismountSent = shiftDown;
      if (leaveNow)
        client.sendVehicleLeave();
    } else if (!ridingBoat && !ridingTransit.riding) {
      shiftDismountSent = false;
    }

    // Creative toggle key (C) -> authoritative server.
    if (player.takeModeToggle()) {
      const bool nextCreative = player.getMode() != PlayerController::Mode::Creative;
      player.setMode(nextCreative ? PlayerController::Mode::Creative : PlayerController::Mode::Survival);
      client.sendSetCreative(nextCreative);
    }

    // Q / Ctrl+Q -> drop held item.
    if (bool dropAll = false; player.takeDropRequest(dropAll))
      client.sendDropHeld(dropAll);

    // Hotbar selection (keys 1-9 & mouse wheel).
    if (!anyModalOpen && !anyWantsKeyboard) {
      for (int i = 0; i < 9; i++) {
        if (glfwGetKey(lveWindow.getGLFWwindow(), GLFW_KEY_1 + i) == GLFW_PRESS) {
          if (client.inventory().selectedHotbar != static_cast<uint8_t>(i))
            client.sendSelectHotbar(static_cast<uint8_t>(i));
        }
      }
    }
    if (player.isMouseCaptured()) {
      const float wheel = debugUi->mouseWheel();
      if (wheel != 0.f) {
        const int cur = static_cast<int>(client.inventory().selectedHotbar);
        const int next = ((cur + (wheel > 0.f ? -1 : 1)) % 9 + 9) % 9;
        client.sendSelectHotbar(static_cast<uint8_t>(next));
      }
    }

    // Left click: attack mob or boat if closer than targeted block; otherwise break block on mining finish.
    std::optional<glm::ivec3> breakRequest = player.takeBreakRequest();
    if (player.takeAttack()) {
      const glm::vec3 eye = player.getFeet() - glm::vec3{0.f, PlayerController::EYE_HEIGHT, 0.f};
      const float reach = settings.player.reach + (player.getMode() == PlayerController::Mode::Creative ? 0.5f : 0.f);
      const auto &target = player.getTarget();
      const float blockDist = target ? target->distance : 1e9f;
      const auto mobHit = EntityRenderer::raycastMobs(client.mobs(), eye, player.lookDirection(), reach);
      const auto boatHit = BoatSim::raycastSnapshots(client.boats(), eye, player.lookDirection(), reach);
      const float mobDist = mobHit ? mobHit->second : 1e9f;
      const float boatDist = boatHit ? boatHit->second : 1e9f;
      if (mobDist < blockDist && mobDist <= boatDist) {
        client.sendAttackMob(mobHit->first);
        breakRequest.reset();
      } else if (boatDist < blockDist) {
        client.sendAttackBoat(boatHit->first);
        breakRequest.reset();
      }
    }
    if (breakRequest)
      client.sendBreakBlock(*breakRequest);

    // Right click: mount boat, place boat on water/land, interact with workstation, eat food, or place block.
    if (auto rc = player.takeRightClick()) {
      bool handled = false;
      const glm::vec3 eye = player.getFeet() - glm::vec3{0.f, PlayerController::EYE_HEIGHT, 0.f};
      const float reach = settings.player.reach + (player.getMode() == PlayerController::Mode::Creative ? 0.5f : 0.f);
      if (!rc->shiftHeld) {
        if (auto mobHit = EntityRenderer::raycastMobs(client.mobs(), eye, player.lookDirection(), std::min(reach, 4.2f))) {
          if ((mobHit->first & VillagerSim::ID_FLAG) && (!rc->target || mobHit->second <= rc->target->distance + 0.35f)) {
            client.sendInteractMob(mobHit->first);
            handled = true;
          }
        }
      }
      if (!handled && !rc->shiftHeld) {
        if (auto boatHit = BoatSim::raycastSnapshots(client.boats(), eye, player.lookDirection(), reach)) {
          if (!rc->target || boatHit->second <= rc->target->distance + 0.25f) {
            client.sendBoatInteract(boatHit->first);
            handled = true;
          }
        }
      }
      if (!handled && !rc->shiftHeld && clientTransit && !ridingTransit.riding) {
        if (auto vh = clientTransit->raycastVehicles(eye, player.lookDirection(), reach + 2.f, client.transitSeconds())) {
          if (vh->stopped && (!rc->target || vh->distance <= rc->target->distance + 0.5f)) {
            client.sendVehicleBoard(vh->routeKey, vh->vehicle, vh->car);
            handled = true;
          }
        }
      }
      if (!handled && client.inventory().held().id == ItemId::OAK_BOAT) {
        // Raycast including water so boats can be placed right on the water surface!
        auto hitWaterOrSolid = raycastBlocks(world, eye, player.lookDirection(), reach + 1.f, [](BlockState s) {
          const auto &bp = blockProperties(s);
          return isWater(s) || bp.breakable || bp.interactable;
        });
        if (hitWaterOrSolid) {
          const BlockState hitB = world.getBlock(hitWaterOrSolid->block.x, hitWaterOrSolid->block.y, hitWaterOrSolid->block.z);
          glm::vec3 spawnPos = glm::vec3(hitWaterOrSolid->block + hitWaterOrSolid->normal);
          if (isWater(hitB)) {
            spawnPos = glm::vec3(hitWaterOrSolid->block.x,
                                 hitWaterOrSolid->block.y - 0.5f + blockProperties(hitB).surfaceDrop + 0.1f,
                                 hitWaterOrSolid->block.z);
          } else {
            spawnPos.y += 0.45f; // sit on top of ground block
          }
          client.sendPlaceBoat(spawnPos, player.getRotation().y);
          handled = true;
        }
      }
      if (!handled && client.inventory().held().id == ItemId::BUCKET) {
        // Scoop a water or lava source block directly under the crosshair.
        auto hitFluid = raycastBlocks(world, eye, player.lookDirection(), reach + 0.5f, [](BlockState s) {
          const auto &bp = blockProperties(s);
          return isLiquid(s) || bp.breakable || bp.interactable;
        });
        if (hitFluid) {
          const BlockState hitB = world.getBlock(hitFluid->block.x, hitFluid->block.y, hitFluid->block.z);
          if (hitB == BlockState::WATER || hitB == BlockState::LAVA) {
            client.sendUseBucket(hitFluid->block);
            handled = true;
          }
        }
      }
      if (!handled && rc->target && !rc->shiftHeld) {
        const BlockState hitBlock = world.getBlock(rc->target->block.x, rc->target->block.y, rc->target->block.z);
        if (blockProperties(hitBlock).interactable) {
          client.sendInteractBlock(rc->target->block);
          handled = true;
        }
      }
      if (!handled && rc->target) {
        const ItemId heldId = client.inventory().held().id;
        if (heldId == ItemId::WATER_BUCKET || heldId == ItemId::LAVA_BUCKET) {
          const glm::ivec3 cell = rc->target->block + rc->target->normal;
          if (cell.y > 0 && cell.y < CHUNK_SIZE_Y - 1) {
            client.sendUseBucket(cell);
            handled = true;
          }
        } else if (heldId == ItemId::RED_LIGHTER) {
          const glm::ivec3 cell = rc->target->block + rc->target->normal;
          if (cell.y > 0 && cell.y < CHUNK_SIZE_Y - 1) {
            client.sendUseLighter(cell);
            handled = true;
          }
        }
      }
      if (!handled) {
        const ItemStack &held = client.inventory().held();
        const ItemDef &def = itemDef(held.id);
        if (!held.empty() && def.category == ItemCategory::Food &&
            (client.vitals().canEat() || held.id == ItemId::GOLDEN_APPLE)) {
          client.sendEatHeld();
          handled = true;
        }
      }
      if (!handled && rc->target) {
        const ItemStack &held = client.inventory().held();
        const BlockState placing = itemDef(held.id).placesBlock;
        if (placing != BlockState::AIR) {
          const glm::ivec3 cell = rc->target->block + rc->target->normal;
          const BlockState existing = world.getBlock(cell.x, cell.y, cell.z);
          const bool free = existing == BlockState::AIR || isLiquid(existing) || isPlant(existing);
          const bool blocked = blockProperties(placing).solid &&
                               player.getMode() == PlayerController::Mode::Survival &&
                               (player.overlapsBlock(cell) ||
                                (isDoorBottom(placing) && player.overlapsBlock(cell + glm::ivec3{0, -1, 0})));
          if (free && !blocked && cell.y > 0 && cell.y < CHUNK_SIZE_Y - 1)
            client.sendPlaceBlock(cell, rc->target->normal);
        }
      }
    }

    // Send player pose & movement flags to authoritative server at ~20 Hz (or immediately on jump).
    const bool jumped = player.takeJumped();
    moveSyncTimer += clampedDt;
    if (client.isConnected() && (jumped || moveSyncTimer >= 0.05f)) {
      moveSyncTimer = 0.f;
      const glm::vec3 eyePos = player.getFeet() - glm::vec3{0.f, PlayerController::EYE_HEIGHT, 0.f};
      client.sendMove(player.getFeet(), player.getRotation(), player.isOnGround(), player.isInWater(),
                      isUnderwater(world, eyePos), player.isSprinting(), jumped);
    }

    if (logPlayer && (logTimer += frameTime) >= 0.5f) {
      logTimer = 0.f;
      player.printState(std::cout);
    }
    if (autoFly && frameCounter % 300 == 0) {
      std::cout << "autofly: at " << viewerObject.transform.translation.x << ","
                << viewerObject.transform.translation.z << ", " << world.loadedChunkCount() << " chunks loaded, "
                << deletionQueue.retiredCount() << " models retired, chunk generate "
                << WorldGenerator::averageGenerateMs() << " ms, mesh " << LveChunk::averageMeshMs() << " ms"
                << std::endl;
    }

    // Smooth sprint FOV boost.
    const float targetSprintFov = player.isSprinting() ? 7.f : 0.f;
    sprintFovOffset += (targetSprintFov - sprintFovOffset) * (1.f - std::exp(-10.f * clampedDt));

    camera.setViewYXZ(viewerObject.transform.translation, viewerObject.transform.rotation);
    const float aspect = lveRenderer.getAspectRatio();
    camera.setPerspectiveProjection(glm::radians(settings.fovDegrees + sprintFovOffset), aspect, 0.1f, 10000.f);

    // World time is the server's (embedded or remote), advanced smoothly by the client between syncs.
    if (client.hasServerTime()) {
      settings.timeOfDay = client.worldTimeOfDay();
    } else if (!settings.timePaused) {
      settings.timeOfDay = std::fmod(settings.timeOfDay + frameTime * 24.f / (settings.dayLengthMinutes * 60.f), 24.f);
    }
    const bool inGarage = world.getDimension() == Dimension::BallefarGarage;
    weatherFx.update(clampedDt, client, world, camera.getPosition(), !inGarage, audio.available() ? &audio : nullptr,
                     settings.audioVolume);
    const WeatherLevels &weatherLevelsNow = weatherFx.levels();
    const SkyState sky = inGarage ? garageSky()
                                  : applyWeather(skyAt(settings.timeOfDay), weatherLevelsNow.storm, weatherLevelsNow.clouds);
    Fog fog = fogFor(world, camera.getPosition(), settings, sky);
    if (!inGarage && !fog.underwater && settings.distanceFog) { // rain closes in the view
      fog.start *= 1.f - 0.7f * weatherLevelsNow.rain;
      fog.end *= 1.f - 0.3f * weatherLevelsNow.rain;
    }
    lveRenderer.setClearColor(fog.color);
    chunkRenderSystem.sortingEnabled = settings.translucentSorting;

    // Build Debug UI (F1) + Gameplay HUD (vitals, hotbar, inventory, workstations, multiplayer menu).
    DebugStats stats{};
    stats.frameTimeMs = frameTime * 1000.f;
    stats.rayTracingSupported = rtScene != nullptr;
    stats.dlssSRAvailable = deferred.dlssSRAvailable();
    stats.dlssRRAvailable = deferred.dlssRRAvailable();
    stats.dlssActive = deferred.dlssActive();
    stats.dlssRRActive = deferred.dlssRRActive();
    stats.renderExtent = deferred.renderExtent();
    stats.displayExtent = deferred.displayExtent();
    stats.rtInstances = rtScene ? rtScene->instanceCount() : 0;
    stats.rtPendingBuilds = rtScene ? rtScene->pendingBuilds() : 0;
    stats.rtSamples = accumulatedFrames;
    stats.mobs = client.mobs().size();
    stats.eye = camera.getPosition();
    stats.velocity = player.getVelocity();
    stats.chunk = {LveChunk::getChunkPositionX(stats.eye.x), LveChunk::getChunkPositionZ(stats.eye.z)};
    stats.creative = player.getMode() == PlayerController::Mode::Creative;
    stats.onGround = player.isOnGround();
    stats.inWater = player.isInWater();
    stats.underwater = fog.underwater;
    stats.loadedChunks = world.loadedChunkCount();
    stats.visibleChunks = chunkRenderSystem.getDrawnChunks();
    stats.pendingUploads = uploadQueue.pendingCount();
    stats.pendingDeletions = deletionQueue.pendingCount();
    stats.retiredModels = deletionQueue.retiredCount();
    stats.chunkGenerateMs = WorldGenerator::averageGenerateMs();
    stats.chunkMeshMs = LveChunk::averageMeshMs();
    stats.hasTarget = player.getTarget().has_value();
    if (stats.hasTarget)
      stats.target = player.getTarget()->block;
    stats.blockEdits = world.getEdits().count();
    stats.dimension = world.getDimension();
    stats.generator = world.getGeneratorShared();
    stats.column = stats.generator->describeColumn(static_cast<int>(std::floor(stats.eye.x)),
                                                   static_cast<int>(std::floor(stats.eye.z)));
    stats.yaw = viewerObject.transform.rotation.y;
    stats.settingsPath = settingsFilePath();
    stats.settingsUnsaved = debugUi->isMenuOpen() && serializeSettings(settings) != savedSettings;

    const float prevTimeSetting = settings.timeOfDay;
    const bool prevPausedSetting = settings.timePaused;
    const float prevDayLenSetting = settings.dayLengthMinutes;
    stats.weather = weatherKindName(client.weatherKind());
    stats.rain = weatherLevelsNow.rain;
    stats.storm = weatherLevelsNow.storm;
    stats.thunder = weatherLevelsNow.thunder;
    stats.weatherHost = client.isLocal();
    stats.audioAvailable = audio.available();
    const int prevWeatherMode = settings.weatherMode;
    const DebugActions actions = debugUi->build(settings, stats);
    if (client.isLocal() && (settings.weatherMode != prevWeatherMode || actions.strikeLightning))
      client.sendAdminSetWeather(static_cast<WeatherMode>(settings.weatherMode), actions.strikeLightning);
    if (client.isLocal() && (std::abs(settings.timeOfDay - prevTimeSetting) > 0.05f ||
                             settings.timePaused != prevPausedSetting || settings.dayLengthMinutes != prevDayLenSetting)) {
      client.sendAdminSetTime(settings.timeOfDay, settings.timePaused, settings.dayLengthMinutes);
    }

    if (actions.resetAllSettings)
      settings = Settings{};
    if (actions.saveSettings || (menuOpenLastFrame && !debugUi->isMenuOpen()))
      saveSettingsIfChanged();
    menuOpenLastFrame = debugUi->isMenuOpen();
    if (actions.toggleMode) {
      const bool nextCr = !stats.creative;
      player.setMode(nextCr ? PlayerController::Mode::Creative : PlayerController::Mode::Survival);
      client.sendSetCreative(nextCr);
    }
    if (actions.respawn) {
      client.sendSetCreative(false);
      client.sendRespawn();
      sceneCut = true;
    }
    if (actions.regenerateWorld && client.isLocal()) {
      client.sendAdminResetWorld(settings.worldSeed);
      sceneCut = true;
      std::cout << "World regenerated with seed " << settings.worldSeed << std::endl;
    }
    if (actions.teleport && client.isLocal()) {
      client.sendAdminTeleport(actions.teleportTarget.x, actions.teleportTarget.y);
      sceneCut = true;
    }
    if (actions.switchDimension && client.isLocal()) {
      client.sendAdminSwitchDimension(actions.targetDimension);
      sceneCut = true;
    }
    if (actions.remeshAll) {
      for (auto &chunk : world.getChunksAroundPosition(stats.chunk.x, stats.chunk.y, settings.renderDistanceChunks))
        chunk->dirtyMesh = true;
    }

    std::optional<glm::ivec3> outlined;
    uint8_t visibleFaces = 0;
    glm::vec3 outlineLo{-0.5f}, outlineHi{0.5f};
    if (player.getTarget()) {
      outlined = player.getTarget()->block;
      const BlockState hitState = world.getBlock(outlined->x, outlined->y, outlined->z);
      blockSelectionBounds(hitState, outlineLo, outlineHi);
      const bool subBlock = isTorch(hitState) || isDoor(hitState);
      for (int axis = 0; axis < 3; axis++) {
        for (int side = 0; side < 2; side++) {
          glm::ivec3 normal{0};
          normal[axis] = side ? 1 : -1;
          const glm::ivec3 n = *outlined + normal;
          const BlockProperties &neighbor = blockProperties(world.getBlock(n.x, n.y, n.z));
          const bool covered = !subBlock && neighbor.layer == RenderLayer::Solid;
          glm::vec3 faceCentre = glm::vec3(*outlined) + 0.5f * (outlineLo + outlineHi);
          faceCentre[axis] = static_cast<float>((*outlined)[axis]) + (side ? outlineHi[axis] : outlineLo[axis]);
          const glm::vec3 toCamera = camera.getPosition() - faceCentre;
          if (!covered && glm::dot(toCamera, glm::vec3(normal)) > 0.f)
            visibleFaces |= static_cast<uint8_t>(1u << (axis * 2 + side));
        }
      }
    }

    const glm::mat4 vp = camera.getProjection() * camera.getView();
    debugUi->drawHud(vp, outlined, visibleFaces, player.isMouseCaptured(), outlineLo, outlineHi);
    const HudActions hudActions =
        gameHud.draw(client, localServer.get(), vp, player.getMiningProgress(), player.isMouseCaptured(), username);
    if (hudActions.openHostNetwork && localServer)
      localServer->openToNetwork(hudActions.hostPort, hudActions.hostUpnp);
    if (hudActions.closeHostNetwork && localServer)
      localServer->closeNetwork();
    if (!hudActions.kickPlayer.empty() && localServer)
      localServer->kickPlayer(hudActions.kickPlayer);
    if (hudActions.saveWorld)
      client.sendAdminSaveWorld();
    if (hudActions.joinRemote) {
      username = hudActions.username.empty() ? username : hudActions.username;
      if (localServer && localServer->isNetworkOpen())
        localServer->closeNetwork();
      client.connectRemote(hudActions.joinHost, hudActions.joinPort, username);
    }
    if (hudActions.returnToSingleplayer)
      connectToLocal();
    if (hudActions.quitApp)
      quitRequested = true;

    debugUi->endFrame();

    if (auto commandBuffer = lveRenderer.beginFrame()) {
      const auto cpuFrameStart = std::chrono::high_resolution_clock::now();
      deletionQueue.nextFrame();
      uploadQueue.record(commandBuffer);
      const int frameIndex = lveRenderer.getFrameIndex();
      gpuProfiler.beginFrame(commandBuffer, frameIndex);
      if (logProfile) {
        profileTimer += frameTime;
        profileFrames++;
        profileWorst = std::max(profileWorst, frameTime);
        profileGpuMs += gpuProfiler.totalGpuMs();
        if (profileTimer >= 1.f && !gpuProfiler.results().empty()) {
          std::cout << "[PROFILE] avg=" << (profileFrames / profileTimer) << " FPS worst=" << profileWorst * 1000.f
                    << "ms gpu_avg=" << profileGpuMs / profileFrames << "ms" << std::endl;
          profileTimer = profileWorst = profileGpuMs = 0.f;
          profileFrames = 0;
          std::cout << "[PROFILE] frame=" << (frameTime * 1000.f) << "ms (" << (1.f / std::max(frameTime, 1e-4f))
                    << " FPS) gpu=" << gpuProfiler.totalGpuMs() << "ms |";
          for (const auto &z : gpuProfiler.results())
            std::cout << " " << z.name << "=" << z.ms << "ms";
          std::cout << std::endl;
        }
      }
      valleyMistMap.update(commandBuffer, frameIndex, world.getGeneratorShared(),
                           {camera.getPosition().x, camera.getPosition().z});
      const int32_t camCx = LveChunk::getChunkPositionX(camera.getPosition().x);
      const int32_t camCz = LveChunk::getChunkPositionZ(camera.getPosition().z);
      FrameInfo frameInfo{frameIndex,
                          frameTime,
                          commandBuffer,
                          camera,
                          globalDescriptorSets[frameIndex],
                          gameObjects,
                          world.getChunksAroundPosition(camCx, camCz, settings.renderDistanceChunks)};

      if (camCx != lastUnloadCx || camCz != lastUnloadCz || settings.renderDistanceChunks != lastUnloadRadius) {
        world.unloadOutside(camCx, camCz, settings.renderDistanceChunks + 2);
        lastUnloadCx = camCx;
        lastUnloadCz = camCz;
        lastUnloadRadius = settings.renderDistanceChunks;
      }

      // Simplified terrain beyond the chunks, and in place of the ones that aren't meshed yet.
      if (settings.distantTerrainChunks > 0 && !inGarage && !fog.underwater) {
        const int radius = settings.renderDistanceChunks + 1, side = 2 * radius + 1;
        meshedChunks.assign(static_cast<size_t>(side) * side, 0);
        for (const auto &chunk : frameInfo.chunks)
          if (chunk->modelGeneration > 1) // published at least once
            meshedChunks[static_cast<size_t>(chunk->m_pos_x - camCx + radius) * side + (chunk->m_pos_z - camCz + radius)] = 1;
        const int farChunks = std::max(settings.distantTerrainChunks, settings.renderDistanceChunks);
        distantTerrain.update(camera.getPosition(), static_cast<float>(farChunks * CHUNK_SIZE_X),
                              world.getGeneratorShared(), [&](int cx, int cz) {
                                const int dx = cx - camCx + radius, dz = cz - camCz + radius;
                                return dx >= 0 && dz >= 0 && dx < side && dz < side &&
                                       meshedChunks[static_cast<size_t>(dx) * side + dz] != 0;
                              });
      } else if (settings.distantTerrainChunks == 0 || inGarage) {
        distantTerrain.clear();
      }
      const bool showDistant = settings.distantTerrainChunks > 0 && !inGarage && !fog.underwater;

      if (settings.stressRemesh && frameCounter % 10 == 0) {
        const auto cx = LveChunk::getChunkPositionX(camera.getPosition().x);
        const auto cz = LveChunk::getChunkPositionZ(camera.getPosition().z);
        for (int i = 0; i < 9; i++)
          if (auto chunk = world.findChunk(cx + i / 3 - 1, cz + i % 3 - 1))
            chunk->dirtyMesh = true;
        if (frameCounter % 600 == 0)
          std::cout << "stress remesh: " << deletionQueue.retiredCount() << " models retired, "
                    << deletionQueue.pendingCount() << " awaiting deletion" << std::endl;
      }
      frameCounter++;

      const VkExtent2D displayExtent = lveRenderer.getSwapChainExtent();
      const int renderPath = rtScene ? settings.renderPath : 0;
      const bool reference = renderPath == 2 && settings.referenceMode;
      const bool allowDlss = !reference && settings.debugView == 0;
      const DlssQuality requestedQuality =
          allowDlss ? static_cast<DlssQuality>(settings.dlssMode) : DlssQuality::Off;
      const bool wantRR = allowDlss && renderPath != 0 && settings.dlssRR;
      float renderScale = settings.renderScale;
      if (renderScale <= 0.f) {
        constexpr float INTEGRATED_GPU_PIXELS = 4.2e6f; // native in a window; about 70% in 4K fullscreen
        const float pixels = static_cast<float>(displayExtent.width) * static_cast<float>(displayExtent.height);
        renderScale = lveDevice.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
                          ? std::clamp(std::sqrt(INTEGRATED_GPU_PIXELS / std::max(pixels, 1.f)), 0.5f, 1.f)
                          : 1.f;
      }
      if (reference || settings.debugView != 0)
        renderScale = 1.f;
      if (deferred.configure(displayExtent, requestedQuality, wantRR, renderScale)) {
        sceneCut = true;
        // New targets (the device is idle, and this frame hasn't bound the sets yet).
        for (VkDescriptorSet set : globalDescriptorSets) {
          auto reflectionInfo = deferred.cloudReflectionInfo();
          auto lowMistInfo = deferred.mistInfo();
          LveDescriptorWriter(*globalSetLayout, *globalPool)
              .writeImage(4, &reflectionInfo)
              .writeImage(5, &lowMistInfo)
              .overwrite(set);
        }
      }
      const VkExtent2D renderExtent = deferred.renderExtent();
      const bool useDlss = deferred.dlssActive();
      const bool useDlssRR = deferred.dlssRRActive();

      glm::vec2 jitterPx{0.f};
      glm::vec2 jitterNdc{0.f};
      float mipLodBias = 0.f;
      if (useDlss) {
        const uint32_t phases = DlssRR::jitterPhases(renderExtent, displayExtent);
        jitterPx = DlssRR::haltonJitter(static_cast<uint32_t>(frameCounter), phases);
        jitterNdc = {2.f * jitterPx.x / static_cast<float>(renderExtent.width),
                     2.f * jitterPx.y / static_cast<float>(renderExtent.height)};
        if (renderExtent.width < displayExtent.width)
          mipLodBias = std::log2(static_cast<float>(renderExtent.width) / static_cast<float>(displayExtent.width));
      }
      glm::mat4 projection = camera.getProjection();
      projection[2][0] += jitterNdc.x;
      projection[2][1] += jitterNdc.y;

      // Build entity draws, RT instances, and dynamic entity lights (BALLEFAR lighters).
      entityRenderer.advanceClock(clampedDt);
      std::vector<EntityDraw> entityDraws;
      std::vector<EntityInstance> entityInstances;
      std::vector<EntityRenderer::Light> entityLights;
      entityRenderer.build(world, client.mobs(), client.remotePlayers(), client.droppedItems(), client.boats(),
                           clientTransit.get(), client.transitSeconds(),
                           glm::vec2{camera.getPosition().x, camera.getPosition().z}, entityDraws, entityInstances,
                           entityLights);

      GlobalUbo ubo{};
      ubo.projection = projection;
      ubo.view = camera.getView();
      ubo.inverseView = camera.getInverseView();
      ubo.time = std::chrono::duration<float>(newTime - startTime).count();
      ubo.fogColor = glm::vec4(fog.color, 1.f);
      ubo.fogParams = glm::vec4(fog.start, fog.end, fog.underwater ? 1.f : 0.f, fog.density);
      ubo.skyColor = glm::vec4(sky.horizon, 1.f);
      ubo.sunPosition = glm::vec4(sky.sunDirection, 0.f);
      ubo.inverseProjection = glm::inverse(projection);
      ubo.previousViewProjection = previousViewProjection;
      previousViewProjection = camera.getProjection() * camera.getView();
      ubo.jitter = glm::vec4(jitterNdc, jitterPx);
      // y: seconds since last frame's ubo.time (cloud drift for motion vectors)
      ubo.dlssParams = glm::vec4(mipLodBias, ubo.time - previousUboTime, 0.f, 0.f);
      previousUboTime = ubo.time;
      ubo.cloudParams = glm::vec4((settings.clouds && !inGarage) ? 1.f : 0.f,
                                  glm::mix(settings.cloudCoverage, 0.97f, weatherLevelsNow.clouds), settings.cloudSpeed,
                                  (settings.cloudShadows && !inGarage) ? 1.f : 0.f);
      float mistActive = 0.f;
      if (!inGarage && settings.morningFog && settings.morningFogDensity > 0.001f && !fog.underwater) {
        const float timeFactor =
            settings.morningFogOnly
                ? smoothstepf(3.8f, 5.4f, settings.timeOfDay) * (1.f - smoothstepf(8.2f, 10.8f, settings.timeOfDay))
                : 1.f;
        mistActive = settings.morningFogDensity * timeFactor;
      }
      ubo.mistParams = glm::vec4(mistActive, settings.morningFogSpeed, 38.f, 0.f);
      ubo.mistMapBounds = valleyMistMap.bounds();
      ubo.sunDirection = glm::vec4(sky.sunDirection, 0.f);
      ubo.sunRadiance = glm::vec4(sky.sunRadiance, 0.f);
      ubo.moonDirection = glm::vec4(sky.moonDirection, 0.f);
      ubo.moonRadiance = glm::vec4(sky.moonRadiance, 0.f);
      ubo.skyZenith = glm::vec4(sky.zenith, sky.daylight);
      ubo.skyHorizon = glm::vec4(sky.horizon, sky.stars);
      ubo.sunsetGlow = glm::vec4(sky.sunsetGlow, sky.twilight);
      ubo.ambientUp = glm::vec4(sky.ambientUp, 0.f);
      ubo.ambientDown = glm::vec4(sky.ambientDown, 0.f);
      ubo.viewport =
          glm::vec4(renderExtent.width, renderExtent.height, 1.f / renderExtent.width, 1.f / renderExtent.height);
      ubo.renderParams = glm::vec4(settings.exposureCompensation, settings.bloomStrength,
                                   settings.autoExposure ? 1.f : 0.f, static_cast<float>(settings.debugView));
      // Prioritise nearest dynamic lights (BALLEFAR lighters & Sveise-Ballefar welding arcs) within MAX_LIGHTS.
      if (entityLights.size() > MAX_LIGHTS) {
        const glm::vec3 camPos = camera.getPosition();
        std::partial_sort(entityLights.begin(), entityLights.begin() + MAX_LIGHTS, entityLights.end(),
                          [&](const auto &a, const auto &b) {
                            const glm::vec3 da = a.position - camPos;
                            const glm::vec3 db = b.position - camPos;
                            return glm::dot(da, da) < glm::dot(db, db);
                          });
      }
      ubo.numLights = 0;
      for (const auto &l : entityLights) {
        if (ubo.numLights >= MAX_LIGHTS)
          break;
        ubo.pointLights[ubo.numLights].position = glm::vec4(l.position, 1.f);
        ubo.pointLights[ubo.numLights].color = glm::vec4(l.radiance, 1.f);
        ubo.numLights++;
      }
      ubo.lightParams = glm::vec4(settings.blockLightIntensity, settings.emissiveIntensity,
                                  static_cast<float>(frameCounter), settings.distanceFog ? 1.f : 0.f);
      const glm::vec3 luma{0.2126f, 0.7152f, 0.0722f};
      const bool sunMain = glm::dot(sky.sunRadiance, luma) >= glm::dot(sky.moonRadiance, luma);
      glm::vec3 toLight = sunMain ? sky.sunDirection : sky.moonDirection;
      glm::vec3 mainRadiance = sunMain ? sky.sunRadiance : sky.moonRadiance;
      // A lightning bolt brighter than the (storm-dimmed) sun/moon takes over as the main light for
      // its flash, so every render path shades and shadows the world from it. Clouds don't shadow it.
      const bool boltMain = !inGarage && glm::dot(weatherFx.boltLightRadiance(), luma) > glm::dot(mainRadiance, luma);
      if (boltMain) {
        toLight = weatherFx.boltLightDirection();
        mainRadiance = weatherFx.boltLightRadiance();
        ubo.cloudParams.w = 0.f;
      }
      ubo.lightDirection = glm::vec4(toLight, 0.f);
      ubo.lightRadiance = glm::vec4(mainRadiance, 0.f);
      ubo.weatherParams = glm::vec4(weatherLevelsNow.rain, weatherLevelsNow.storm, inGarage ? 0.f : weatherFx.flashSky(),
                                    boltMain ? 1.f : 0.f);
      ubo.lightningFlash = glm::vec4(weatherFx.flashCentre(), weatherFx.flashRadius());
      const bool drawShadows = settings.shadows && renderPath == 0;
      if (sceneCut || !drawShadows)
        shadowMaps.invalidate();
      shadowMaps.update(camera.getInverseView(), glm::radians(settings.fovDegrees + sprintFovOffset), aspect, toLight,
                        settings.shadowDistance);
      for (int c = 0; c < ShadowMaps::CASCADES; c++) {
        ubo.shadowMatrices[c] = shadowMaps.cascadeMatrix(c);
        ubo.cascadeSplits[c] = shadowMaps.cascadeEnd(c);
        ubo.cascadeTexel[c] = shadowMaps.texelSize(c);
      }
      ubo.shadowParams = glm::vec4(settings.shadowSoftness, settings.shadows ? 1.f : 0.f, 1.f, 0.f);
      uboBuffers[frameIndex]->writeToBuffer(&ubo);
      uboBuffers[frameIndex]->flush();

      deferred.skyIrradiance(commandBuffer, frameInfo.globaleDescriptorSet);
      if (rtScene) {
        int zRt = gpuProfiler.beginZone(commandBuffer, "RTscene");
        rtScene->update(commandBuffer, frameIndex, frameInfo.chunks, entityInstances);
        gpuProfiler.endZone(commandBuffer, zRt);
      }
      {
        int zSh = gpuProfiler.beginZone(commandBuffer, "Shadows");
        shadowMaps.beginFrame(commandBuffer);
        for (int c = 0; c < ShadowMaps::CASCADES && drawShadows; c++) {
          if (!shadowMaps.needsRender(c))
            continue;
          shadowMaps.beginCascade(commandBuffer, c);
          chunkRenderSystem.renderShadowCasters(frameInfo, shadowMaps.cascadeMatrix(c), toLight, !inGarage, c < 2, entityDraws);
          shadowMaps.endCascade(commandBuffer);
        }
        shadowMaps.endFrame(commandBuffer);
        gpuProfiler.endZone(commandBuffer, zSh);
      }
      {
        int zGb = gpuProfiler.beginZone(commandBuffer, "GBuffer");
        const float camSurfaceY =
            256.f - world.getGenerator()
                        .describeColumn(static_cast<int>(std::floor(camera.getPosition().x)),
                                        static_cast<int>(std::floor(camera.getPosition().z)))
                        .shape.baseHeight;
        const bool cameraAboveGround = !inGarage && (camera.getPosition().y <= camSurfaceY + 6.f);
        deferred.beginGBuffer(commandBuffer);
        chunkRenderSystem.renderChunks(frameInfo, cameraAboveGround);
        chunkRenderSystem.renderEntities(frameInfo, entityDraws);
        if (showDistant)
          chunkRenderSystem.renderDistant(frameInfo, distantTerrain.opaque());
        deferred.endGBuffer(commandBuffer);
        gpuProfiler.endZone(commandBuffer, zGb);
      }
      VkDescriptorSet rtSet = VK_NULL_HANDLE;
      bool rtReset = sceneCut;
      sceneCut = false;
      if (renderPath == 0) {
        int zAtmosphere = gpuProfiler.beginZone(commandBuffer, "Atmosphere");
        deferred.atmosphere(commandBuffer, frameInfo.globaleDescriptorSet);
        gpuProfiler.endZone(commandBuffer, zAtmosphere);
        int zLit = gpuProfiler.beginZone(commandBuffer, "Lighting");
        deferred.lighting(commandBuffer, frameInfo.globaleDescriptorSet, chunkRenderSystem.getMaterialSet());
        gpuProfiler.endZone(commandBuffer, zLit);
      } else {
        rtSet = rtScene->set(frameIndex);
        const int config = renderPath * 1000 + settings.pathBounces * 100 + settings.pathSamples * 2 +
                           (reference ? 1 : 0) + settings.debugView * 100000 + (useDlssRR ? 1000000 : 0);
        const glm::mat4 view = camera.getView();
        bool reset = rtReset || config != lastRtConfig;
        if (reference) {
          float viewChange = 0.f;
          for (int col = 0; col < 4; col++)
            viewChange += glm::length(view[col] - lastRtView[col]);
          reset |= viewChange > 1e-5f || glm::dot(sky.sunDirection, lastRtSun) < 0.999999f ||
                   rtScene->changedLastUpdate();
        }
        lastRtView = view;
        lastRtSun = sky.sunDirection;
        lastRtConfig = config;
        accumulatedFrames = reset ? 1 : accumulatedFrames + 1;
        rtReset = reset;

        DeferredRenderer::RtSettings rt;
        rt.mode = renderPath == 2 ? 1 : 0;
        rt.bounces = settings.pathBounces;
        rt.samples = settings.pathSamples;
        rt.alphaMin = reference ? 0.f : (renderPath == 2 ? 0.02f : 0.03f);
        rt.reset = reset;
        rt.denoise = settings.rtDenoise && !reference;
        rt.sunCone = glm::radians(settings.sunAngle);
        rt.restir = settings.restir;
        rt.dlssRR = useDlssRR;
        deferred.rayTracedLighting(commandBuffer, frameInfo.globaleDescriptorSet, chunkRenderSystem.getMaterialSet(),
                                   rtSet, rt, &gpuProfiler);
      }
      {
        int zTr = gpuProfiler.beginZone(commandBuffer, "Translucent");
        deferred.beginForward(commandBuffer);
        chunkRenderSystem.renderTranslucent(frameInfo, rtSet, showDistant ? distantTerrain.water() : std::vector<DistantDraw>{});
        deferred.endForward(commandBuffer);
        gpuProfiler.endZone(commandBuffer, zTr);
      }
      if (useDlss) {
        int zDlss = gpuProfiler.beginZone(commandBuffer, "DLSS");
        deferred.runDLSS(commandBuffer, frameInfo.globaleDescriptorSet, jitterPx, frameTime * 1000.f, rtReset);
        gpuProfiler.endZone(commandBuffer, zDlss);
      }
      {
        int zPost = gpuProfiler.beginZone(commandBuffer, "Post+UI");
        if (!inGarage && (weatherLevelsNow.rain > 0.005f || !weatherFx.segments().empty())) {
          const auto &segments = weatherFx.segments();
          const glm::ivec2 origin = weatherFx.rainMapOrigin();
          weatherGpu->header = glm::vec4(origin.x, origin.y, static_cast<float>(segments.size()),
                                         static_cast<float>(WeatherFx::RAIN_MAP_SIZE));
          weatherGpu->boltColor = glm::vec4(glm::vec3{0.95f, 0.96f, 1.f} * 40.f, 0.f);
          std::copy(segments.begin(), segments.end(), weatherGpu->segments);
          std::copy(weatherFx.segmentGroups().begin(), weatherFx.segmentGroups().end(), weatherGpu->groups);
          std::copy(weatherFx.rainMap().begin(), weatherFx.rainMap().end(), weatherGpu->rainTop);
          deferred.weather(commandBuffer, frameInfo.globaleDescriptorSet, frameIndex, weatherGpu.get());
        }
        deferred.postProcess(commandBuffer, frameInfo.globaleDescriptorSet, frameTime);

        lveRenderer.beginSwapChainRenderPass(commandBuffer);
        deferred.composite(commandBuffer, settings.bloomStrength, settings.debugView);
        debugUi->render(commandBuffer);

        lveRenderer.endSwapChainRenderPass(commandBuffer);
        gpuProfiler.endZone(commandBuffer, zPost);
      }
      const float cpuMs =
          std::chrono::duration<float, std::milli>(std::chrono::high_resolution_clock::now() - cpuFrameStart).count();
      if (logProfile && frameCounter % 120 == 0)
        std::cout << "[PROFILE] cpu_record=" << cpuMs << "ms chunks=" << frameInfo.chunks.size()
                  << " drawn=" << chunkRenderSystem.getDrawnChunks()
                  << " distant_tiles=" << distantTerrain.tileCount() << std::endl;
      lveRenderer.endFrame();
    }
  }
}

void FirstApp::loadChunks() {
  std::cout << "Generating initial chunk..." << std::endl;
  auto chunkStartTime = std::chrono::high_resolution_clock::now();
  auto chunks = world.getChunksAroundPosition(0, 0, 0);
  for (auto &chunk : chunks)
    chunk->generateMeshes(glm::vec3{0.f});
  auto chunkEndTime = std::chrono::high_resolution_clock::now();
  const float chunkGenTime =
      std::chrono::duration<float, std::chrono::seconds::period>(chunkEndTime - chunkStartTime).count();
  std::cout << "Initial chunk ready in " << chunkGenTime << "s" << std::endl;
}

} // namespace lve
