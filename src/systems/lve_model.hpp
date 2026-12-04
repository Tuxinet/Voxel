#pragma once

#include "lve_buffer.hpp"
#include "lve_device.hpp"
#include "lve_upload_queue.hpp"

// libs
#define GLM_FORCE_RADIANS
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#include <glm/glm.hpp>

// std
#include <memory>
#include <vector>
#include <mutex>

namespace lve {
class LveModel {

public:
  struct Vertex {
    glm::vec3 position{};
    glm::vec4 color{1.f}; // RGBA tint; alpha matters only in blended pipelines
    glm::vec3 normal{};
    glm::vec2 uv{};
    glm::vec3 tex{0.f, 1.f, 0.f}; // texture array: (first tile, frame count, ms per frame)
    // Fluids only: depth of fluid behind this vertex, in blocks (< 0 = not a fluid). For
    // fluid vertices color.a is the absorption coefficient instead of a fixed opacity.
    float fluidDepth = -1.f;

    static std::vector<VkVertexInputBindingDescription> getBindingDescriptions();
    static std::vector<VkVertexInputAttributeDescription> getAttributeDescriptions();

    bool operator==(const Vertex &other) const {
      return position == other.position && color == other.color && normal == other.normal && uv == other.uv &&
             tex == other.tex && fluidDepth == other.fluidDepth;
    }
  };

  struct Builder {
    std::vector<Vertex> m_vertices{};
    std::vector<uint32_t> m_indices{};

    void loadModel(const std::string &filepath);
    void loadVertices(const std::vector<Vertex> &vertices);
    void loadBuffers(const std::vector<Vertex> &vertices, const std::vector<uint32_t> &indices);
    void combineModels(std::vector<std::shared_ptr<LveModel>> &models);
  };

  // With `batch` == nullptr the data is uploaded immediately (blocking; main thread, e.g. at
  // startup). Otherwise the copies are added to `batch` and the model must not be drawn
  // before the batch's onReady runs (see LveUploadQueue).
  LveModel(LveDevice &device, const LveModel::Builder &builder, UploadBatch *batch = nullptr);
  ~LveModel();

  LveModel(const LveModel &) = delete;
  LveModel &operator=(const LveModel &) = delete;

  static std::unique_ptr<LveModel> createModelFromFile(LveDevice &device, const std::string filepath);
  static std::unique_ptr<LveModel> createModelFromVertices(LveDevice &device, const std::vector<Vertex> &vertices);
  static std::unique_ptr<LveModel> createModelFromBuffers(LveDevice &device, const std::vector<Vertex> &vertices,
                                                          const std::vector<uint32_t> &indices,
                                                          UploadBatch *batch = nullptr);

  void bind(VkCommandBuffer commandBuffer);
  void draw(VkCommandBuffer commandBuffer);
  bool usesIndexBuffer() { return hasIndexBuffer; };

  // Guards the graphics queue/command pool for immediate (blocking) uploads.
  inline static std::mutex m_createBuffersMutex;

  // Device-local index buffer, for index buffers swapped independently of their vertices.
  // Same `batch` semantics as the constructor.
  static std::unique_ptr<LveBuffer> createIndexBuffer(LveDevice &device, const std::vector<uint32_t> &indices,
                                                      UploadBatch *batch = nullptr);

  // Device-local buffer filled with `data` via a staging buffer, immediately or through `batch`.
  static std::unique_ptr<LveBuffer> createDeviceBuffer(LveDevice &device, const void *data, uint32_t elementSize,
                                                       uint32_t count, VkBufferUsageFlags usage, UploadBatch *batch);

private:

  LveDevice &lveDevice;

  std::unique_ptr<LveBuffer> vertexBuffer;
  uint32_t vertexCount;

  bool hasIndexBuffer = false;
  std::unique_ptr<LveBuffer> indexBuffer;
  uint32_t indexCount;

};
} // namespace lve