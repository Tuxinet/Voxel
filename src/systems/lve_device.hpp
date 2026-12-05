#pragma once

#include "lve_window.hpp"

// libs
#include "vma/vk_mem_alloc.h"

// std lib headers
#include <string>
#include <vector>

namespace lve {

struct SwapChainSupportDetails {
  VkSurfaceCapabilitiesKHR capabilities;
  std::vector<VkSurfaceFormatKHR> formats;
  std::vector<VkPresentModeKHR> presentModes;
};

struct QueueFamilyIndices {
  uint32_t graphicsFamily;
  uint32_t presentFamily;
  bool graphicsFamilyHasValue = false;
  bool presentFamilyHasValue = false;
  bool isComplete() { return graphicsFamilyHasValue && presentFamilyHasValue; }
};

class LveDevice {
 public:
#ifdef NDEBUG
  const bool enableValidationLayers = false;
#else
  const bool enableValidationLayers = true;
#endif

  LveDevice(LveWindow &window);
  ~LveDevice();

  // Not copyable or movable
  LveDevice(const LveDevice &) = delete;
  LveDevice& operator=(const LveDevice &) = delete;
  LveDevice(LveDevice &&) = delete;
  LveDevice &operator=(LveDevice &&) = delete;

  VkCommandPool getCommandPool() { return commandPool; }
  VkDevice device() { return device_; }
  VkSurfaceKHR surface() { return surface_; }
  VkQueue graphicsQueue() { return graphicsQueue_; }
  VkQueue presentQueue() { return presentQueue_; }
  VkInstance getInstance() { return instance; }
  // Sub-allocates buffers from large memory blocks (thread-safe). Use it instead of
  // vkAllocateMemory per buffer: those calls are slow and stalled frames while streaming.
  VmaAllocator allocator() { return allocator_; }
  // Acceleration structures + ray queries are enabled (the RT render paths can be used).
  bool rayTracingSupported() const { return rayTracingSupported_; }
  // NVIDIA NGX initialized on this device (DLSS Ray Reconstruction may be available).
  bool ngxInitialized() const { return ngxInitialized_; }
  // Acceleration structure entry points (loaded when ray tracing is supported).
  struct RayTracingFunctions {
    PFN_vkGetAccelerationStructureBuildSizesKHR getBuildSizes = nullptr;
    PFN_vkCreateAccelerationStructureKHR create = nullptr;
    PFN_vkDestroyAccelerationStructureKHR destroy = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR cmdBuild = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR getDeviceAddress = nullptr;
  };
  const RayTracingFunctions &rt() const { return rtFunctions_; }
  VkDeviceSize scratchAlignment() const { return scratchAlignment_; }
  VkPhysicalDevice getPhysicalDevice() { return physicalDevice; }

  SwapChainSupportDetails getSwapChainSupport() { return querySwapChainSupport(physicalDevice); }
  uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties);
  QueueFamilyIndices findPhysicalQueueFamilies() { return findQueueFamilies(physicalDevice); }
  VkFormat findSupportedFormat(
      const std::vector<VkFormat> &candidates, VkImageTiling tiling, VkFormatFeatureFlags features);

  // Buffer Helper Functions
  void createBuffer(
      VkDeviceSize size,
      VkBufferUsageFlags usage,
      VkMemoryPropertyFlags properties,
      VkBuffer &buffer,
      VkDeviceMemory &bufferMemory);
  VkCommandBuffer beginSingleTimeCommands();
  void endSingleTimeCommands(VkCommandBuffer commandBuffer);
  void copyBuffer(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size);
  void copyBufferToImage(
      VkBuffer buffer, VkImage image, uint32_t width, uint32_t height, uint32_t layerCount);

  // Image helpers (blocking: submit + wait on the graphics queue). Callers that may run
  // concurrently with rendering must hold LveModel::m_createBuffersMutex.
  void transitionImageLayout(
      VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout, uint32_t mipLevels, uint32_t layerCount);
  // Expects every mip level in TRANSFER_DST_OPTIMAL with level 0 filled; leaves all levels
  // in SHADER_READ_ONLY_OPTIMAL.
  void generateMipmaps(
      VkImage image, VkFormat format, int32_t width, int32_t height, uint32_t mipLevels, uint32_t layerCount);

  void createImageWithInfo(
      const VkImageCreateInfo &imageInfo,
      VkMemoryPropertyFlags properties,
      VkImage &image,
      VkDeviceMemory &imageMemory);

  VkPhysicalDeviceProperties properties;

 private:
  void createInstance();
  void setupDebugMessenger();
  void createSurface();
  void pickPhysicalDevice();
  void createLogicalDevice();
  void createCommandPool();

  // helper functions
  bool isDeviceSuitable(VkPhysicalDevice device);
  std::vector<const char *> getRequiredExtensions();
  bool checkValidationLayerSupport();
  QueueFamilyIndices findQueueFamilies(VkPhysicalDevice device);
  void populateDebugMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT &createInfo);
  void hasGflwRequiredInstanceExtensions();
  bool checkDeviceExtensionSupport(VkPhysicalDevice device);
  bool checkRayTracingSupport(VkPhysicalDevice device);
  SwapChainSupportDetails querySwapChainSupport(VkPhysicalDevice device);

  VkInstance instance;
  VkDebugUtilsMessengerEXT debugMessenger;
  VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
  LveWindow &window;
  VkCommandPool commandPool;

  VkDevice device_;
  VkSurfaceKHR surface_;
  VkQueue graphicsQueue_;
  VkQueue presentQueue_;
  VmaAllocator allocator_ = VK_NULL_HANDLE;
  bool rayTracingSupported_ = false;
  bool ngxInitialized_ = false;
  RayTracingFunctions rtFunctions_{};
  VkDeviceSize scratchAlignment_ = 256;

  const std::vector<const char *> validationLayers = {"VK_LAYER_KHRONOS_validation"};
  const std::vector<const char *> deviceExtensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
  const std::vector<const char *> rayTracingExtensions = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                                          VK_KHR_RAY_QUERY_EXTENSION_NAME,
                                                          VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};
};

}  // namespace lve