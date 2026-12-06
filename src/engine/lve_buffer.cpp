/*
 * Encapsulates a vulkan buffer
 *
 * Initially based off VulkanBuffer by Sascha Willems -
 * https://github.com/SaschaWillems/Vulkan/blob/master/base/VulkanBuffer.h
 */
 
#include "lve_buffer.hpp"
 
// std
#include <cassert>
#include <cstring>
#include <stdexcept>
 
namespace lve {
 
/**
 * Returns the minimum instance size required to be compatible with devices minOffsetAlignment
 *
 * @param instanceSize The size of an instance
 * @param minOffsetAlignment The minimum required alignment, in bytes, for the offset member (eg
 * minUniformBufferOffsetAlignment)
 *
 * @return VkResult of the buffer mapping call
 */
VkDeviceSize LveBuffer::getAlignment(VkDeviceSize instanceSize, VkDeviceSize minOffsetAlignment) {
  if (minOffsetAlignment > 0) {
    return (instanceSize + minOffsetAlignment - 1) & ~(minOffsetAlignment - 1);
  }
  return instanceSize;
}
 
LveBuffer::LveBuffer(
    LveDevice &device,
    VkDeviceSize instanceSize,
    uint32_t instanceCount,
    VkBufferUsageFlags usageFlags,
    VkMemoryPropertyFlags memoryPropertyFlags,
    VkDeviceSize minOffsetAlignment,
    VkDeviceSize allocationAlignment)
    : lveDevice{device},
      instanceSize{instanceSize},
      instanceCount{instanceCount},
      usageFlags{usageFlags},
      memoryPropertyFlags{memoryPropertyFlags} {
  alignmentSize = getAlignment(instanceSize, minOffsetAlignment);
  bufferSize = alignmentSize * instanceCount;

  VkBufferCreateInfo bufferInfo{};
  bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bufferInfo.size = bufferSize;
  bufferInfo.usage = usageFlags;
  bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VmaAllocationCreateInfo allocationInfo{};
  allocationInfo.usage = VMA_MEMORY_USAGE_UNKNOWN; // memory type chosen by the flags below
  allocationInfo.requiredFlags = memoryPropertyFlags;
  auto createWith = [&](const VmaAllocationCreateInfo &info) {
    return allocationAlignment > 0
               ? vmaCreateBufferWithAlignment(device.allocator(), &bufferInfo, &info, allocationAlignment, &buffer,
                                              &allocation, nullptr)
               : vmaCreateBuffer(device.allocator(), &bufferInfo, &info, &buffer, &allocation, nullptr);
  };
  VkResult result = createWith(allocationInfo);
  if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY && memoryPropertyFlags == VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) {
    // VRAM full (e.g. dense city at high render distance + RT): spill gracefully into system RAM.
    allocationInfo.requiredFlags = 0;
    allocationInfo.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    result = createWith(allocationInfo);
  }
  if (result != VK_SUCCESS)
    throw std::runtime_error("failed to create buffer (size=" + std::to_string(bufferSize) +
                             ", VkResult=" + std::to_string(result) + ")");
}
 
LveBuffer::~LveBuffer() {
  unmap();
  vmaDestroyBuffer(lveDevice.allocator(), buffer, allocation);
}
 
/**
 * Map a memory range of this buffer. If successful, mapped points to the specified buffer range.
 *
 * @param size (Optional) Size of the memory range to map. Pass VK_WHOLE_SIZE to map the complete
 * buffer range.
 * @param offset (Optional) Byte offset from beginning
 *
 * @return VkResult of the buffer mapping call
 */
VkResult LveBuffer::map(VkDeviceSize size, VkDeviceSize offset) {
  assert(buffer && allocation && "Called map on buffer before create");
  // VMA maps the whole allocation; partial mapping isn't used anywhere.
  assert(size == VK_WHOLE_SIZE && offset == 0 && "only whole-buffer mapping is supported");
  return vmaMapMemory(lveDevice.allocator(), allocation, &mapped);
}
 
/**
 * Unmap a mapped memory range
 *
 * @note Does not return a result as vkUnmapMemory can't fail
 */
void LveBuffer::unmap() {
  if (mapped) {
    vmaUnmapMemory(lveDevice.allocator(), allocation);
    mapped = nullptr;
  }
}
 
/**
 * Copies the specified data to the mapped buffer. Default value writes whole buffer range
 *
 * @param data Pointer to the data to copy
 * @param size (Optional) Size of the data to copy. Pass VK_WHOLE_SIZE to flush the complete buffer
 * range.
 * @param offset (Optional) Byte offset from beginning of mapped region
 *
 */
void LveBuffer::writeToBuffer(void *data, VkDeviceSize size, VkDeviceSize offset) {
  assert(mapped && "Cannot copy to unmapped buffer");
 
  if (size == VK_WHOLE_SIZE) {
    memcpy(mapped, data, bufferSize);
  } else {
    char *memOffset = (char *)mapped;
    memOffset += offset;
    memcpy(memOffset, data, size);
  }
}
 
/**
 * Flush a memory range of the buffer to make it visible to the device
 *
 * @note Only required for non-coherent memory
 *
 * @param size (Optional) Size of the memory range to flush. Pass VK_WHOLE_SIZE to flush the
 * complete buffer range.
 * @param offset (Optional) Byte offset from beginning
 *
 * @return VkResult of the flush call
 */
VkResult LveBuffer::flush(VkDeviceSize size, VkDeviceSize offset) {
  return vmaFlushAllocation(lveDevice.allocator(), allocation, offset, size);
}
 
/**
 * Invalidate a memory range of the buffer to make it visible to the host
 *
 * @note Only required for non-coherent memory
 *
 * @param size (Optional) Size of the memory range to invalidate. Pass VK_WHOLE_SIZE to invalidate
 * the complete buffer range.
 * @param offset (Optional) Byte offset from beginning
 *
 * @return VkResult of the invalidate call
 */
VkResult LveBuffer::invalidate(VkDeviceSize size, VkDeviceSize offset) {
  return vmaInvalidateAllocation(lveDevice.allocator(), allocation, offset, size);
}
 
/**
 * Create a buffer info descriptor
 *
 * @param size (Optional) Size of the memory range of the descriptor
 * @param offset (Optional) Byte offset from beginning
 *
 * @return VkDescriptorBufferInfo of specified offset and range
 */
VkDescriptorBufferInfo LveBuffer::descriptorInfo(VkDeviceSize size, VkDeviceSize offset) {
  return VkDescriptorBufferInfo{
      buffer,
      offset,
      size,
  };
}
 
/**
 * Copies "instanceSize" bytes of data to the mapped buffer at an offset of index * alignmentSize
 *
 * @param data Pointer to the data to copy
 * @param index Used in offset calculation
 *
 */
void LveBuffer::writeToIndex(void *data, int index) {
  writeToBuffer(data, instanceSize, index * alignmentSize);
}
 
/**
 *  Flush the memory range at index * alignmentSize of the buffer to make it visible to the device
 *
 * @param index Used in offset calculation
 *
 */
VkResult LveBuffer::flushIndex(int index) { return flush(alignmentSize, index * alignmentSize); }
 
/**
 * Create a buffer info descriptor
 *
 * @param index Specifies the region given by index * alignmentSize
 *
 * @return VkDescriptorBufferInfo for instance at index
 */
VkDescriptorBufferInfo LveBuffer::descriptorInfoForIndex(int index) {
  return descriptorInfo(alignmentSize, index * alignmentSize);
}
 
/**
 * Invalidate a memory range of the buffer to make it visible to the host
 *
 * @note Only required for non-coherent memory
 *
 * @param index Specifies the region to invalidate: index * alignmentSize
 *
 * @return VkResult of the invalidate call
 */
VkResult LveBuffer::invalidateIndex(int index) {
  return invalidate(alignmentSize, index * alignmentSize);
}
 
}  // namespace lve