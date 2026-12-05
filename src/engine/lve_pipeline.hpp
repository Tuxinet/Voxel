#pragma once

#include "lve_device.hpp"
#include <string>
#include <vector>
#include <vulkan/vulkan_core.h>

namespace lve {
    struct PipelineConfigInfo {
        PipelineConfigInfo() = default;
        PipelineConfigInfo(const PipelineConfigInfo&) = delete;
        PipelineConfigInfo& operator=(const PipelineConfigInfo&) = delete;

        std::vector<VkVertexInputBindingDescription> bindingDescriptions{};
        std::vector<VkVertexInputAttributeDescription> attributeDescriptions{};
        VkPipelineViewportStateCreateInfo viewportInfo;
        VkPipelineInputAssemblyStateCreateInfo inputAssemblyInfo;
        VkPipelineRasterizationStateCreateInfo rasterizationInfo;
        VkPipelineMultisampleStateCreateInfo multisampleInfo;
        VkPipelineColorBlendAttachmentState colorBlendAttachment;
        VkPipelineColorBlendStateCreateInfo colorBlendInfo;
        VkPipelineDepthStencilStateCreateInfo depthStencilInfo;
        std::vector<VkDynamicState> dynamicStateEnables;
        VkPipelineDynamicStateCreateInfo  dynamicStateInfo;
        VkPipelineLayout pipelineLayout = nullptr;
        VkRenderPass renderPass = nullptr;
        uint32_t subpass = 0;
        // Optional specialization constants for the fragment shader (caller owns the storage).
        const VkSpecializationInfo *fragmentSpecialization = nullptr;
        // Dynamic rendering (renderPass == VK_NULL_HANDLE): attachment formats.
        std::vector<VkFormat> colorFormats{};
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        // Blend state per colour attachment; empty = colorBlendAttachment for every attachment.
        std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachments{};
    };

    class LvePipeline {
        public:
            LvePipeline(
                LveDevice& device, 
                const std::string& vertFilepath,    
                const std::string& fragFilepath,    
                const PipelineConfigInfo& configInfo);  
            ~LvePipeline();

            LvePipeline(const LvePipeline&) = delete;
            LvePipeline& operator=(const LvePipeline&) = delete;
            

            void bind(VkCommandBuffer commandBuffer);
            
            static void defaultPipelineConfigInfo(PipelineConfigInfo& configInfo);
            static void enableAlphaBlending(PipelineConfigInfo& configInfo);

            // Reads a file relative to the engine directory (shaders/..., models/...).
            static std::vector<char> readFile(const std::string& filepath);

        private:

            void createGraphicsPipeline(
                const std::string& vertFilepath, 
                const std::string& fragFilepath, 
                const PipelineConfigInfo& configInfo);

            void createShaderModule(const std::vector<char>& code, VkShaderModule* shaderModule);

            LveDevice& lveDevice;
            VkPipeline graphicsPipeline;
            VkShaderModule vertShaderModule;
            VkShaderModule fragShaderModule = VK_NULL_HANDLE;
    };

    // A compute pipeline from one SPIR-V file (relative to the engine directory).
    class LveComputePipeline {
        public:
            LveComputePipeline(LveDevice& device, const std::string& spvPath, VkPipelineLayout layout,
                               const VkSpecializationInfo* specialization = nullptr);
            ~LveComputePipeline();
            LveComputePipeline(const LveComputePipeline&) = delete;
            LveComputePipeline& operator=(const LveComputePipeline&) = delete;

            void bind(VkCommandBuffer commandBuffer) const {
                vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
            }
            VkPipeline handle() const { return pipeline; }

        private:
            LveDevice& lveDevice;
            VkPipeline pipeline = VK_NULL_HANDLE;
    };
}