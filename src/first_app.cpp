#include "first_app.hpp"
#include "render/chunk_render_system.hpp"
#include "gameplay/player_controller.hpp"
#include "engine/lve_buffer.hpp"
#include "engine/lve_camera.hpp"
#include "engine/lve_descriptors.hpp"
#include "engine/lve_game_object.hpp"
#include "engine/lve_model.hpp"
#include "engine/lve_swap_chain.hpp"
#include "render/deferred_renderer.hpp"
#include "render/lve_sky.hpp"
#include "render/shadow_maps.hpp"
#include "render/rt_scene.hpp"
#include "gameplay/mob_system.hpp"
#include "world/block_textures.hpp"
#include "engine/gpu_profiler.hpp"
#include "render/valley_mist_map.hpp"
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
// Colours are linear (the swapchain is sRGB). Sky colour, render distance etc. live in Settings.
constexpr glm::vec3 SHALLOW_WATER_COLOR{0.02f, 0.13f, 0.24f};
constexpr glm::vec3 DEEP_WATER_COLOR{0.003f, 0.02f, 0.06f};

struct Fog {
  glm::vec3 color;
  float start;
  float end;
  float density = 0.f; // > 0: exponential fog (start still applies), else linear start..end
  bool underwater = false;
};

// Underwater if the camera is in a water block and, in the topmost water block, below the
// (lowered) surface. -Y is up, so "below" means larger y.
bool isUnderwater(LveWorld &world, glm::vec3 position) {
  if (world.blockAtPosition(position) != BlockState::WATER)
    return false;
  if (world.blockAtPosition(position + glm::vec3{0.f, -1.f, 0.f}) == BlockState::WATER)
    return true;
  const float surfaceY = std::round(position.y) - 0.5f + blockProperties(BlockState::WATER).surfaceDrop;
  return position.y > surfaceY;
}

// Blocks of water above the camera (0 just below the surface).
float waterAbove(LveWorld &world, glm::vec3 position) {
  constexpr int MAX = 64;
  int blocks = 0;
  while (blocks < MAX && world.blockAtPosition(position - glm::vec3{0.f, blocks + 1.f, 0.f}) == BlockState::WATER)
    blocks++;
  return static_cast<float>(blocks);
}

Fog fogFor(LveWorld &world, glm::vec3 cameraPosition, const Settings &settings, const SkyState &sky) {
  if (isUnderwater(world, cameraPosition)) {
    // Exponential: ~50% at 14 blocks, ~90% at 46. Darker the deeper you are, and at night.
    const float depth = std::min(waterAbove(world, cameraPosition) / 40.f, 1.f);
    const float light = 2.5f * sky.daylight + 0.03f;
    return {glm::mix(SHALLOW_WATER_COLOR, DEEP_WATER_COLOR, depth) * light, 0.f, 0.f, 0.05f, true};
  }
  // Linear fog towards the sky in each direction (the shaders evaluate the sky colour), fading
  // out before the edge of the loaded area so chunks don't pop in visibly.
  const float edge = static_cast<float>(settings.renderDistanceChunks * CHUNK_SIZE_X) - CHUNK_SIZE_X;
  if (!settings.distanceFog)
    return {sky.horizon, 1e9f, 2e9f}; // effectively off
  return {sky.horizon, edge * settings.fogStartFraction, edge};
}
} // namespace

FirstApp::FirstApp() {
  globalPool = LveDescriptorPool::Builder(lveDevice)
                   .setMaxSets(LveSwapChain::MAX_FRAMES_IN_FLIGHT + 1)
                   .addPoolSize(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, LveSwapChain::MAX_FRAMES_IN_FLIGHT)
                   // per frame: shadow map + valley mist map; plus the block texture set
                   .addPoolSize(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * LveSwapChain::MAX_FRAMES_IN_FLIGHT + 1)
                   .addPoolSize(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, LveSwapChain::MAX_FRAMES_IN_FLIGHT) // sky SH
                   .build();
  // Settings: defaults <- file <- environment switches.
  if (loadSettings(settings, settingsFilePath()))
    std::cout << "Settings: loaded " << settingsFilePath() << std::endl;
  else
    std::cout << "Settings: using defaults (" << settingsFilePath() << " not found)" << std::endl;
  savedSettings = serializeSettings(settings);
  applyEnvironmentOverrides(settings);
  world.reset(settings.worldSeed);

  std::error_code error; // ImGui writes its layout file there too; make sure the folder exists
  std::filesystem::create_directories(settingsDirectory(), error);
  debugUi = std::make_unique<LveDebugUi>(lveWindow, lveDevice, lveRenderer.getSwapChainRenderPass(),
                                         lveRenderer.getImageCount(), settingsDirectory() + "/imgui.ini");
  blockTextures = LveTextureArray::createFromSheet(lveDevice, "textures/blocks.png", tex::TILE_SIZE, tex::TILE_COUNT);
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

  for (int i = 0; i < uboBuffers.size(); i++) {
    uboBuffers[i] = std::make_unique<LveBuffer>(lveDevice, sizeof(GlobalUbo), 1, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);

    uboBuffers[i]->map();
  }

  // Set 0 everywhere: the frame UBO, shadow cascades, sky SH, and valley mist geography map.
  auto globalSetLayout = LveDescriptorSetLayout::Builder(lveDevice)
                             .addBinding(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_ALL)
                             .addBinding(1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_ALL)
                             .addBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_ALL)
                             .addBinding(3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_ALL)
                             .build();
  // Sky irradiance as spherical harmonics (9 vec4), written by DeferredRenderer::skyIrradiance.
  LveBuffer skyShBuffer(lveDevice, sizeof(glm::vec4), 9, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  ShadowMaps shadowMaps(lveDevice);
  ValleyMistMap valleyMistMap(lveDevice);
  GpuProfiler gpuProfiler(lveDevice);
  const bool logProfile = std::getenv("VOXEL_PROFILE") != nullptr;
  float profileTimer = 0.f;

  std::vector<VkDescriptorSet> globalDescriptorSets(LveSwapChain::MAX_FRAMES_IN_FLIGHT);

  for (int i = 0; i < globalDescriptorSets.size(); i++) {
    auto bufferInfo = uboBuffers[i]->descriptorInfo();
    auto shadowInfo = shadowMaps.descriptorInfo();
    auto skyShInfo = skyShBuffer.descriptorInfo();
    auto mistInfo = valleyMistMap.descriptorInfo();
    LveDescriptorWriter(*globalSetLayout, *globalPool)
        .writeBuffer(0, &bufferInfo)
        .writeImage(1, &shadowInfo)
        .writeBuffer(2, &skyShInfo)
        .writeImage(3, &mistInfo)
        .build(globalDescriptorSets[i]);
  }

  auto textureSetLayout = LveDescriptorSetLayout::Builder(lveDevice)
                              .addBinding(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
                              .build();
  VkDescriptorSet textureSet;
  auto textureInfo = blockTextures->descriptorInfo();
  LveDescriptorWriter(*textureSetLayout, *globalPool).writeImage(0, &textureInfo).build(textureSet);

  // Ray tracing scene (only if the GPU supports ray queries; otherwise everything is raster).
  std::unique_ptr<RtScene> rtScene;
  if (lveDevice.rayTracingSupported())
    rtScene = std::make_unique<RtScene>(lveDevice, deletionQueue, textureInfo);
  const VkDescriptorSetLayout rtLayout = rtScene ? rtScene->setLayout() : VK_NULL_HANDLE;

  ChunkRenderSystem chunkRenderSystem(lveDevice, globalSetLayout->getDescriptorSetLayout(),
                                      textureSetLayout->getDescriptorSetLayout(), textureSet, rtLayout);
  DeferredRenderer deferred(lveDevice, globalSetLayout->getDescriptorSetLayout(),
                            chunkRenderSystem.getMaterialSetLayout(), lveRenderer.getSwapChainRenderPass(), rtLayout);
  MobSystem mobs(lveDevice, uploadQueue);
  // Dev aid: VOXEL_MOB_TEST=1 puts three BALLEFARs on the test pavilion floor (needs
  // VOXEL_TEST_STRUCTURES; pose 41,138.6,41,-0.3,0.8 looks at them).
  if (std::getenv("VOXEL_MOB_TEST")) {
    for (int i = 0; i < 3; i++)
      mobs.spawnAt({43.f + 2.f * i, 140.5f - 0.001f, 44.f + i}, 3.6f + 0.4f * i);
  }

  // Accumulation bookkeeping for the RT paths (reference mode restarts when anything changes).
  glm::mat4 lastRtView{0.f};
  glm::vec3 lastRtSun{0.f};
  int lastRtConfig = -1;
  uint32_t accumulatedFrames = 0;
  glm::mat4 previousViewProjection{1.f};
  bool sceneCut = true; // triggers temporal reset on first frame and teleports/world regens

  LveCamera camera{};
  camera.setViewTarget(glm::vec3(-1.f, -2.f, 2.f), glm::vec3(0.f, 0.f, 2.5f));

  auto viewerObject = LveGameObject::createGameObject();
  PlayerController player{lveWindow, world, settings.player};
  // Spawn standing on dry land near the origin.
  const glm::ivec2 spawn = world.findSpawnColumn();
  player.spawnOnSurface(spawn.x, spawn.y);
  player.setRotation({-0.2f, glm::half_pi<float>(), 0.f});
  // Dev aid: VOXEL_CAMERA="x,y,z,pitch,yaw" sets the eye pose and starts in creative mode so
  // the pose holds still (handy for screenshots).
  if (const char *pose = std::getenv("VOXEL_CAMERA")) {
    glm::vec3 eye{0.f}, rotation{0.f};
    if (std::sscanf(pose, "%f,%f,%f,%f,%f", &eye.x, &eye.y, &eye.z, &rotation.x, &rotation.y) == 5) {
      player.setPose(eye, rotation);
      player.setMode(PlayerController::Mode::Creative);
    } else {
      std::cerr << "VOXEL_CAMERA must be \"x,y,z,pitch,yaw\"; ignoring" << std::endl;
    }
  }

  auto currentTime = std::chrono::high_resolution_clock::now();
  const auto startTime = currentTime;
  // Dev aid: VOXEL_AUTOFLY="vx,vz" moves the camera at a constant speed (blocks/s) and logs
  // loaded-chunk counts, to exercise chunk streaming/unloading without input.
  glm::vec2 autoFlyVelocity{0.f};
  const char *autoFlyEnv = std::getenv("VOXEL_AUTOFLY");
  const bool autoFly =
      autoFlyEnv && std::sscanf(autoFlyEnv, "%f,%f", &autoFlyVelocity.x, &autoFlyVelocity.y) == 2;
  if (autoFly)
    player.setMode(PlayerController::Mode::Creative);
  // Dev aids for testing the player without a keyboard:
  //   VOXEL_MODE=survival|creative  overrides the starting mode
  //   VOXEL_AUTOWALK="vx,vz,jump"   survival input: constant wish velocity, jump held if 1
  //   VOXEL_PLAYER_LOG=1            logs position/velocity/ground state twice a second
  if (const char *modeEnv = std::getenv("VOXEL_MODE")) {
    player.setMode(std::string(modeEnv) == "creative" ? PlayerController::Mode::Creative
                                                       : PlayerController::Mode::Survival);
  }
  if (const char *walkEnv = std::getenv("VOXEL_AUTOWALK")) {
    glm::vec2 wish{0.f};
    int jump = 0;
    if (std::sscanf(walkEnv, "%f,%f,%d", &wish.x, &wish.y, &jump) >= 2)
      player.setScriptedInput(wish, jump != 0);
  }
  //   VOXEL_AUTOBREAK=<seconds>     breaks the targeted block at that interval
  if (const char *breakEnv = std::getenv("VOXEL_AUTOBREAK"))
    player.setScriptedBreak(std::strtof(breakEnv, nullptr));
  const bool logPlayer = std::getenv("VOXEL_PLAYER_LOG") != nullptr;
  float logTimer = 0.f;
  uint64_t frameCounter = 0;
  size_t visibleChunks = 0;
  int32_t lastUnloadCx = 0, lastUnloadCz = 0, lastUnloadRadius = -1;
  bool menuOpenLastFrame = false;
  // Hotbar: blocks the player can place (right click), picked with 1-9 or the mouse wheel.
  const std::array<BlockState, 9> hotbar{BlockState::PLANKS,
                                         BlockState::LOG,
                                         BlockState::TORCH,
                                         BlockState::GLASS,
                                         BlockState::STAINED_GLASS_RED,
                                         BlockState::STAINED_GLASS_YELLOW,
                                         BlockState::STAINED_GLASS_GREEN,
                                         BlockState::STAINED_GLASS_BLUE,
                                         BlockState::STAINED_GLASS_PURPLE};
  int hotbarSlot = 0;

  while (!lveWindow.shouldClose()) {
    glfwPollEvents();
    debugUi->beginFrame();
    player.setUiInput(debugUi->isMenuOpen(), debugUi->wantsKeyboard());

    auto newTime = std::chrono::high_resolution_clock::now();
    float frameTime = std::chrono::duration<float, std::chrono::seconds::period>(newTime - currentTime).count();
    currentTime = newTime;

    if (autoFly)
      player.translate(glm::vec3{autoFlyVelocity.x, 0.f, autoFlyVelocity.y} * frameTime);
    player.update(frameTime, viewerObject);
    // Left click hits a mob if one is closer than the targeted block; otherwise it breaks.
    std::optional<glm::ivec3> breakRequest = player.takeBreakRequest();
    if (player.takeAttack()) {
      const glm::vec3 eye = player.getFeet() - glm::vec3{0.f, PlayerController::EYE_HEIGHT, 0.f};
      const float reach = settings.player.reach + (player.getMode() == PlayerController::Mode::Creative ? 0.5f : 0.f);
      if (auto hit = mobs.raycast(eye, player.lookDirection(), reach)) {
        const auto &target = player.getTarget();
        if (!target || hit->second < target->distance) {
          mobs.hit(hit->first, eye);
          breakRequest.reset();
        }
      }
    }
    if (breakRequest)
      world.breakBlock(*breakRequest);
    if (!debugUi->wantsKeyboard() && !debugUi->isMenuOpen()) {
      for (int i = 0; i < 9; i++)
        if (glfwGetKey(lveWindow.getGLFWwindow(), GLFW_KEY_1 + i) == GLFW_PRESS)
          hotbarSlot = i;
    }
    if (player.isMouseCaptured()) {
      const float wheel = debugUi->mouseWheel();
      if (wheel != 0.f)
        hotbarSlot = ((hotbarSlot + (wheel > 0.f ? -1 : 1)) % 9 + 9) % 9;
    }
    if (auto cell = player.takePlaceRequest()) {
      // Only into empty space (air, fluid, plants), never a solid block inside the player.
      const BlockState placing = hotbar[hotbarSlot];
      const BlockState existing = world.getBlock(cell->x, cell->y, cell->z);
      const bool free = existing == BlockState::AIR || isFluid(existing) || isPlant(existing);
      const bool blocked = blockProperties(placing).solid && player.getMode() == PlayerController::Mode::Survival &&
                           player.overlapsBlock(*cell);
      if (free && !blocked && cell->y > 0 && cell->y < CHUNK_SIZE_Y - 1)
        world.setBlock(*cell, placing);
    }
    if (logPlayer && (logTimer += frameTime) >= 0.5f) {
      logTimer = 0.f;
      player.printState(std::cout);
    }
    if (autoFly) {
      if (frameCounter % 300 == 0)
        std::cout << "autofly: at " << viewerObject.transform.translation.x << ","
                  << viewerObject.transform.translation.z << ", " << world.loadedChunkCount() << " chunks loaded, "
                  << deletionQueue.retiredCount() << " models retired, chunk generate "
                  << WorldGenerator::averageGenerateMs() << " ms, mesh " << LveChunk::averageMeshMs() << " ms"
                  << std::endl;
    }
    camera.setViewYXZ(viewerObject.transform.translation, viewerObject.transform.rotation);

    float aspect = lveRenderer.getAspectRatio();
    // camera.setOrthographicProjection(-aspect, aspect, -1, 1, -1, 1);
    camera.setPerspectiveProjection(glm::radians(settings.fovDegrees), aspect, 0.1f, 10000.f);

    if (!settings.timePaused)
      settings.timeOfDay = std::fmod(settings.timeOfDay + frameTime * 24.f / (settings.dayLengthMinutes * 60.f), 24.f);
    const SkyState sky = skyAt(settings.timeOfDay);
    const Fog fog = fogFor(world, camera.getPosition(), settings, sky);
    mobs.update(frameTime, world, player.getFeet(), sky.daylight);
    lveRenderer.setClearColor(fog.color);
    chunkRenderSystem.sortingEnabled = settings.translucentSorting;

    // Debug UI: stats in, settings edited in place, one-shot actions out.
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
    stats.mobs = mobs.count();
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
    stats.generator = world.getGeneratorShared();
    stats.column = stats.generator->describeColumn(static_cast<int>(std::floor(stats.eye.x)),
                                                   static_cast<int>(std::floor(stats.eye.z)));
    stats.yaw = viewerObject.transform.rotation.y;
    stats.settingsPath = settingsFilePath();
    stats.settingsUnsaved = debugUi->isMenuOpen() && serializeSettings(settings) != savedSettings;
    const DebugActions actions = debugUi->build(settings, stats);
    if (actions.resetAllSettings)
      settings = Settings{};
    // Save on request, or when the menu was closed since last frame (F1 or its close button).
    if (actions.saveSettings || (menuOpenLastFrame && !debugUi->isMenuOpen()))
      saveSettingsIfChanged();
    menuOpenLastFrame = debugUi->isMenuOpen();
    if (actions.toggleMode)
      player.setMode(stats.creative ? PlayerController::Mode::Survival : PlayerController::Mode::Creative);
    if (actions.respawn) {
      player.setMode(PlayerController::Mode::Survival);
      const glm::ivec2 respawn = world.findSpawnColumn();
      player.spawnOnSurface(respawn.x, respawn.y);
      sceneCut = true;
    }
    if (actions.regenerateWorld) {
      world.reset(settings.worldSeed);
      mobs.clear();
      const glm::ivec2 spawnColumn = world.findSpawnColumn();
      player.spawnOnSurface(spawnColumn.x, spawnColumn.y);
      sceneCut = true;
      std::cout << "World regenerated with seed " << settings.worldSeed << std::endl;
    }
    if (actions.teleport) {
      player.spawnOnSurface(actions.teleportTarget.x, actions.teleportTarget.y);
      sceneCut = true;
    }
    if (actions.remeshAll) {
      for (auto &chunk : world.getChunksAroundPosition(stats.chunk.x, stats.chunk.y, settings.renderDistanceChunks))
        chunk->dirtyMesh = true;
    }
    std::optional<glm::ivec3> outlined;
    uint8_t visibleFaces = 0;
    if (player.getTarget()) {
      outlined = player.getTarget()->block;
      // A face shows if nothing solid covers it and the camera is in front of it.
      for (int axis = 0; axis < 3; axis++) {
        for (int side = 0; side < 2; side++) {
          glm::ivec3 normal{0};
          normal[axis] = side ? 1 : -1;
          const glm::ivec3 n = *outlined + normal;
          const BlockProperties &neighbor = blockProperties(world.getBlock(n.x, n.y, n.z));
          const bool covered = neighbor.layer == RenderLayer::Solid;
          const glm::vec3 toCamera = camera.getPosition() - (glm::vec3(*outlined) + 0.5f * glm::vec3(normal));
          if (!covered && glm::dot(toCamera, glm::vec3(normal)) > 0.f)
            visibleFaces |= static_cast<uint8_t>(1u << (axis * 2 + side));
        }
      }
    }
    debugUi->drawHud(camera.getProjection() * camera.getView(), outlined, visibleFaces, player.isMouseCaptured());
    debugUi->drawHotbar(*blockTextures, hotbar, hotbarSlot);
    debugUi->endFrame();

    if (auto commandBuffer = lveRenderer.beginFrame()) {
      const auto cpuFrameStart = std::chrono::high_resolution_clock::now();
      deletionQueue.nextFrame(); // beginFrame waited on the oldest in-flight frame's fence
      // Mesh uploads from workers: copies go into this frame's command buffer (before the
      // render pass), then their models are published and can be drawn this frame.
      uploadQueue.record(commandBuffer);
      int frameIndex = lveRenderer.getFrameIndex();
      gpuProfiler.beginFrame(commandBuffer, frameIndex);
      if (logProfile) {
        profileTimer += frameTime;
        if (profileTimer >= 1.f && !gpuProfiler.results().empty()) {
          profileTimer = 0.f;
          std::cout << "[PROFILE] frame=" << (frameTime * 1000.f) << "ms (" << (1.f / std::max(frameTime, 1e-4f))
                    << " FPS) gpu=" << gpuProfiler.totalGpuMs() << "ms |";
          for (const auto &z : gpuProfiler.results())
            std::cout << " " << z.name << "=" << z.ms << "ms";
          std::cout << std::endl;
        }
      }
      valleyMistMap.update(commandBuffer, frameIndex, world.getGenerator(),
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
      visibleChunks = frameInfo.chunks.size();

      // Unload chunks beyond the render distance only when the camera crosses a chunk boundary.
      if (camCx != lastUnloadCx || camCz != lastUnloadCz || settings.renderDistanceChunks != lastUnloadRadius) {
        world.unloadOutside(camCx, camCz, settings.renderDistanceChunks + 2);
        lastUnloadCx = camCx;
        lastUnloadCz = camCz;
        lastUnloadRadius = settings.renderDistanceChunks;
      }

      // Dev aid (VOXEL_STRESS_REMESH=1 or the debug menu): keep remeshing the chunks around the
      // camera, to exercise deferred deletion (validation flags buffers freed while in use).
      if (settings.stressRemesh && frameCounter % 10 == 0) {
        const auto cx = LveChunk::getChunkPositionX(camera.getPosition().x);
        const auto cz = LveChunk::getChunkPositionZ(camera.getPosition().z);
        for (int i = 0; i < 9; i++) // findChunk: don't replace the frame's cached chunk list
          if (auto chunk = world.findChunk(cx + i / 3 - 1, cz + i % 3 - 1))
            chunk->dirtyMesh = true;
        if (frameCounter % 600 == 0)
          std::cout << "stress remesh: " << deletionQueue.retiredCount() << " models retired, "
                    << deletionQueue.pendingCount() << " awaiting deletion" << std::endl;
      }
      frameCounter++;

      // Configure deferred targets and active DLSS feature (SR or RR) before building the UBO.
      const VkExtent2D displayExtent = lveRenderer.getSwapChainExtent();
      const int renderPath = rtScene ? settings.renderPath : 0;
      const bool reference = renderPath == 2 && settings.referenceMode;
      const bool allowDlss = !reference && settings.debugView == 0;
      const DlssQuality requestedQuality =
          allowDlss ? static_cast<DlssQuality>(settings.dlssMode) : DlssQuality::Off;
      const bool wantRR = allowDlss && renderPath != 0 && settings.dlssRR;
      if (deferred.configure(displayExtent, requestedQuality, wantRR))
        sceneCut = true;
      const VkExtent2D renderExtent = deferred.renderExtent();
      const bool useDlss = deferred.dlssActive();
      const bool useDlssRR = deferred.dlssRRActive();

      glm::vec2 jitterPx{0.f};
      glm::vec2 jitterNdc{0.f};
      float mipLodBias = 0.f;
      if (useDlss) {
        const uint32_t phases = DlssRR::jitterPhases(renderExtent, displayExtent);
        jitterPx = DlssRR::haltonJitter(static_cast<uint32_t>(frameCounter), phases);
        // Shift projection by (+2*jx/w, +2*jy/h) so screen pixels shift by (+jx, +jy),
        // matching NGX's InJitterOffset = (+jx, +jy) convention in Vulkan screen space.
        jitterNdc = {2.f * jitterPx.x / static_cast<float>(renderExtent.width),
                     2.f * jitterPx.y / static_cast<float>(renderExtent.height)};
        if (renderExtent.width < displayExtent.width)
          mipLodBias = std::log2(static_cast<float>(renderExtent.width) / static_cast<float>(displayExtent.width));
      }
      glm::mat4 projection = camera.getProjection();
      projection[2][0] += jitterNdc.x;
      projection[2][1] += jitterNdc.y;

      // update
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
      previousViewProjection = camera.getProjection() * camera.getView(); // unjittered for motion vectors
      ubo.jitter = glm::vec4(jitterNdc, jitterPx);
      ubo.dlssParams = glm::vec4(mipLodBias, 0.f, 0.f, 0.f);
      ubo.cloudParams = glm::vec4(settings.clouds ? 1.f : 0.f, settings.cloudCoverage, settings.cloudSpeed,
                                  settings.cloudShadows ? 1.f : 0.f);
      float mistActive = 0.f;
      if (settings.morningFog && settings.morningFogDensity > 0.001f && !fog.underwater) {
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
      // Mobs' lighter flames as dynamic point lights.
      ubo.numLights = 0;
      for (const MobSystem::Light &l : mobs.lights()) {
        if (ubo.numLights >= MAX_LIGHTS)
          break;
        ubo.pointLights[ubo.numLights].position = glm::vec4(l.position, 1.f);
        ubo.pointLights[ubo.numLights].color = glm::vec4(l.radiance, 1.f);
        ubo.numLights++;
      }
      ubo.lightParams = glm::vec4(settings.blockLightIntensity, settings.emissiveIntensity,
                                  static_cast<float>(frameCounter), settings.distanceFog ? 1.f : 0.f);
      // One main light for shading and shadows: the brighter of sun and moon.
      const glm::vec3 luma{0.2126f, 0.7152f, 0.0722f};
      const bool sunMain = glm::dot(sky.sunRadiance, luma) >= glm::dot(sky.moonRadiance, luma);
      const glm::vec3 toLight = sunMain ? sky.sunDirection : sky.moonDirection;
      ubo.lightDirection = glm::vec4(toLight, 0.f);
      ubo.lightRadiance = glm::vec4(sunMain ? sky.sunRadiance : sky.moonRadiance, 0.f);
      shadowMaps.update(camera.getInverseView(), glm::radians(settings.fovDegrees), aspect, toLight,
                        settings.shadowDistance);
      for (int c = 0; c < ShadowMaps::CASCADES; c++) {
        ubo.shadowMatrices[c] = shadowMaps.cascadeMatrix(c);
        ubo.cascadeSplits[c] = shadowMaps.cascadeEnd(c);
        ubo.cascadeTexel[c] = shadowMaps.texelSize(c);
      }
      ubo.shadowParams = glm::vec4(settings.shadowSoftness, settings.shadows ? 1.f : 0.f, 1.f, 0.f);
      uboBuffers[frameIndex]->writeToBuffer(&ubo);
      uboBuffers[frameIndex]->flush();

      // render: G-buffer -> lighting -> translucent -> (DLSS-RR) -> post -> swapchain (tonemap + UI)
      const std::vector<EntityDraw> mobDraws = mobs.draws(world);
      deferred.skyIrradiance(commandBuffer, frameInfo.globaleDescriptorSet);
      if (rtScene) {
        int zRt = gpuProfiler.beginZone(commandBuffer, "RTscene");
        rtScene->update(commandBuffer, frameIndex, frameInfo.chunks, mobs.instances()); // kept current in every path
        gpuProfiler.endZone(commandBuffer, zRt);
      }
      {
        int zSh = gpuProfiler.beginZone(commandBuffer, "Shadows");
        shadowMaps.beginFrame(commandBuffer);
        for (int c = 0; c < ShadowMaps::CASCADES && settings.shadows && renderPath == 0; c++) {
          shadowMaps.beginCascade(commandBuffer, c);
          chunkRenderSystem.renderShadowCasters(frameInfo, shadowMaps.cascadeMatrix(c), mobDraws);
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
        const bool cameraAboveGround = camera.getPosition().y <= camSurfaceY + 6.f;
        deferred.beginGBuffer(commandBuffer);
        chunkRenderSystem.renderChunks(frameInfo, cameraAboveGround);
        chunkRenderSystem.renderEntities(frameInfo, mobDraws);
        deferred.endGBuffer(commandBuffer);
        gpuProfiler.endZone(commandBuffer, zGb);
      }
      VkDescriptorSet rtSet = VK_NULL_HANDLE;
      bool rtReset = sceneCut;
      sceneCut = false;
      if (renderPath == 0) {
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
        // History length while nothing moves: ~33 frames hybrid, ~50 path traced (reference: all).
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
        chunkRenderSystem.renderTranslucent(frameInfo, rtSet); // back to front, blended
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
        deferred.postProcess(commandBuffer, frameInfo.globaleDescriptorSet, frameTime);

        lveRenderer.beginSwapChainRenderPass(commandBuffer);
        deferred.composite(commandBuffer, settings.bloomStrength, settings.debugView);
        debugUi->render(commandBuffer); // UI on top of everything

        lveRenderer.endSwapChainRenderPass(commandBuffer);
        gpuProfiler.endZone(commandBuffer, zPost);
      }
      const float cpuMs =
          std::chrono::duration<float, std::milli>(std::chrono::high_resolution_clock::now() - cpuFrameStart).count();
      if (logProfile && frameCounter % 120 == 0)
        std::cout << "[PROFILE] cpu_record=" << cpuMs << "ms chunks=" << frameInfo.chunks.size()
                  << " drawn=" << chunkRenderSystem.getDrawnChunks() << std::endl;
      lveRenderer.endFrame();
    }
  }

  chunkRenderSystem.stopMeshing();
  vkDeviceWaitIdle(lveDevice.device());
  uploadQueue.clear();
  deletionQueue.flush();
}

void FirstApp::loadChunks() {
  std::shared_ptr<LveModel> cubeModel = LveModel::createModelFromFile(lveDevice, "models/cube.obj");
  std::shared_ptr<LveModel> cubeColorModel = LveModel::createModelFromFile(lveDevice, "models/colored_cube.obj");
  std::shared_ptr<LveModel> floorModel = LveModel::createModelFromFile(lveDevice, "models/quad.obj");
  std::shared_ptr<LveModel> vaseModel = LveModel::createModelFromFile(lveDevice, "models/smooth_vase.obj");

  auto floor = LveGameObject::createGameObject();
  floor.model = nullptr;
  floor.transform.translation = {0.5f, 2.2f, 0.5f};
  floor.transform.scale = {3.f, 1.5f, 3.5f};

  std::cout << "Generating world..." << std::endl;
  auto chunkStartTime = std::chrono::high_resolution_clock::now();

  auto chunks = world.getChunksAroundPosition(0, 0, 0);

  std::cout << "Generating chunk meshes..." << std::endl;
  for (auto chunk : chunks) {
    chunk->generateMeshes(glm::vec3{0.f});
  }

  auto chunkEndTime = std::chrono::high_resolution_clock::now();
  float chunkGenTime = std::chrono::duration<float, std::chrono::seconds::period>(chunkEndTime - chunkStartTime).count();

  std::cout << "World generation took " << chunkGenTime << " seconds" << std::endl;

  std::cout << "Number of gameobjects: " << gameObjects.size() << std::endl;
}
} // namespace lve