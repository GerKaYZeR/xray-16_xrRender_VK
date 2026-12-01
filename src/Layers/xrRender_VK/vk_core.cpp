#include "stdafx.h"
#include "vk_core.hpp"
#include "vk_texture.hpp"
#include <iostream>
#include <algorithm>
#include <cstring>
#include <cstddef>
#include "shaders/triangle_vert.h"
#include "shaders/triangle_frag.h"
#include "shaders/ui_vert.h"
#include "shaders/ui_frag.h"

static bool create_swapchain_and_views(VkDeviceContext& ctx, bool vsync) {
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(ctx.gpu, ctx.surface, &caps);

    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(ctx.gpu, ctx.surface, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(ctx.gpu, ctx.surface, &formatCount, formats.data());

    VkSurfaceFormatKHR chosenFormat = formats[0];
    for (const auto& f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosenFormat = f;
            break;
        }
    }
    ctx.swapchainFormat = chosenFormat.format;

    uint32_t modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(ctx.gpu, ctx.surface, &modeCount, nullptr);
    std::vector<VkPresentModeKHR> modes(modeCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(ctx.gpu, ctx.surface, &modeCount, modes.data());

    VkPresentModeKHR chosenMode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync) {
        for (auto m : modes) {
            if (m == VK_PRESENT_MODE_MAILBOX_KHR) { chosenMode = m; break; }
            if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) { chosenMode = m; }
        }
    }

    if (caps.currentExtent.width != UINT32_MAX) {
        ctx.swapchainExtent = caps.currentExtent;
    } else {
        int w = 0, h = 0;
        SDL_Vulkan_GetDrawableSize(ctx.window, &w, &h);
        ctx.swapchainExtent.width = std::clamp(static_cast<uint32_t>(w), caps.minImageExtent.width, caps.maxImageExtent.width);
        ctx.swapchainExtent.height = std::clamp(static_cast<uint32_t>(h), caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) {
        imageCount = caps.maxImageCount;
    }

    VkSwapchainCreateInfoKHR scInfo{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    scInfo.surface = ctx.surface;
    scInfo.minImageCount = imageCount;
    scInfo.imageFormat = chosenFormat.format;
    scInfo.imageColorSpace = chosenFormat.colorSpace;
    scInfo.imageExtent = ctx.swapchainExtent;
    scInfo.imageArrayLayers = 1;
    scInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    scInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    scInfo.preTransform = caps.currentTransform;
    scInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    scInfo.presentMode = chosenMode;
    scInfo.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(ctx.device, &scInfo, nullptr, &ctx.swapchain) != VK_SUCCESS) return false;

    vkGetSwapchainImagesKHR(ctx.device, ctx.swapchain, &imageCount, nullptr);
    ctx.swapchainImages.resize(imageCount);
    vkGetSwapchainImagesKHR(ctx.device, ctx.swapchain, &imageCount, ctx.swapchainImages.data());

    ctx.swapchainImageViews.resize(imageCount);
    for (size_t i = 0; i < imageCount; ++i) {
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = ctx.swapchainImages[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = ctx.swapchainFormat;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 1;

        if (vkCreateImageView(ctx.device, &viewInfo, nullptr, &ctx.swapchainImageViews[i]) != VK_SUCCESS) return false;
    }
    return true;
}

static bool create_render_pass_and_framebuffers(VkDeviceContext& ctx) {
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = ctx.swapchainFormat;
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference colorRef{};
    colorRef.attachment = 0;
    colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;

    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpInfo.attachmentCount = 1;
    rpInfo.pAttachments = &colorAttachment;
    rpInfo.subpassCount = 1;
    rpInfo.pSubpasses = &subpass;
    rpInfo.dependencyCount = 1;
    rpInfo.pDependencies = &dependency;

    if (vkCreateRenderPass(ctx.device, &rpInfo, nullptr, &ctx.renderPass) != VK_SUCCESS) return false;

    ctx.framebuffers.resize(ctx.swapchainImageViews.size());
    for (size_t i = 0; i < ctx.swapchainImageViews.size(); ++i) {
        VkFramebufferCreateInfo fbInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fbInfo.renderPass = ctx.renderPass;
        fbInfo.attachmentCount = 1;
        fbInfo.pAttachments = &ctx.swapchainImageViews[i];
        fbInfo.width = ctx.swapchainExtent.width;
        fbInfo.height = ctx.swapchainExtent.height;
        fbInfo.layers = 1;

        if (vkCreateFramebuffer(ctx.device, &fbInfo, nullptr, &ctx.framebuffers[i]) != VK_SUCCESS) return false;
    }
    return true;
}

static VkShaderModule make_shader_module(VkDevice device, const uint32_t* code, size_t sizeBytes) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = sizeBytes;
    info.pCode = code;
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &info, nullptr, &module) != VK_SUCCESS) return VK_NULL_HANDLE;
    return module;
}

static uint32_t find_memory_type(VkPhysicalDevice gpu, uint32_t typeBits, VkMemoryPropertyFlags wanted) {
    VkPhysicalDeviceMemoryProperties mem{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
    for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
    }
    return UINT32_MAX;
}

static bool create_ui_resources(VkDeviceContext& ctx) {
    VkShaderModule vert = make_shader_module(ctx.device, ui_vert_spv, sizeof(ui_vert_spv));
    VkShaderModule frag = make_shader_module(ctx.device, ui_frag_spv, sizeof(ui_frag_spv));
    if (vert == VK_NULL_HANDLE || frag == VK_NULL_HANDLE) return false;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    VkVertexInputBindingDescription binding{};
    binding.binding = 0;
    binding.stride = sizeof(VkUiVertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attrs[3]{};
    attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(VkUiVertex, x))};
    attrs[1] = {1, 0, VK_FORMAT_R32_UINT, static_cast<uint32_t>(offsetof(VkUiVertex, color))};
    attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<uint32_t>(offsetof(VkUiVertex, u))};

    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &binding;
    vertexInput.vertexAttributeDescriptionCount = 3;
    vertexInput.pVertexAttributeDescriptions = attrs;

    VkPipelineInputAssemblyStateCreateInfo inputAsm{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    inputAsm.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.blendEnable = VK_TRUE;
    blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;

    VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates;

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushRange.offset = 0;
    pushRange.size = sizeof(float) * 2; // размер экрана в пикселях

    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushRange;

    // Сэмплер (как читать текстуру), раскладка набора дескрипторов (одна текстура) и пул наборов.
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.maxLod = 0.0f;
    samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    if (vkCreateSampler(ctx.device, &samplerInfo, nullptr, &ctx.uiSampler) != VK_SUCCESS) return false;

    VkDescriptorSetLayoutBinding samplerBinding{};
    samplerBinding.binding = 0;
    samplerBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    samplerBinding.descriptorCount = 1;
    samplerBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo setLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setLayoutInfo.bindingCount = 1;
    setLayoutInfo.pBindings = &samplerBinding;
    if (vkCreateDescriptorSetLayout(ctx.device, &setLayoutInfo, nullptr, &ctx.uiSetLayout) != VK_SUCCESS) return false;

    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = 1024;
    VkDescriptorPoolCreateInfo poolCreateInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolCreateInfo.maxSets = 1024;
    poolCreateInfo.poolSizeCount = 1;
    poolCreateInfo.pPoolSizes = &poolSize;
    if (vkCreateDescriptorPool(ctx.device, &poolCreateInfo, nullptr, &ctx.uiDescPool) != VK_SUCCESS) return false;

    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &ctx.uiSetLayout;
    if (vkCreatePipelineLayout(ctx.device, &layoutInfo, nullptr, &ctx.uiPipelineLayout) != VK_SUCCESS) return false;

    VkGraphicsPipelineCreateInfo pipeInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeInfo.stageCount = 2;
    pipeInfo.pStages = stages;
    pipeInfo.pVertexInputState = &vertexInput;
    pipeInfo.pInputAssemblyState = &inputAsm;
    pipeInfo.pViewportState = &viewportState;
    pipeInfo.pRasterizationState = &raster;
    pipeInfo.pMultisampleState = &multisample;
    pipeInfo.pColorBlendState = &blend;
    pipeInfo.pDynamicState = &dynamic;
    pipeInfo.layout = ctx.uiPipelineLayout;
    pipeInfo.renderPass = ctx.renderPass;
    pipeInfo.subpass = 0;

    VkResult res = vkCreateGraphicsPipelines(ctx.device, VK_NULL_HANDLE, 1, &pipeInfo, nullptr, &ctx.uiPipeline);
    vkDestroyShaderModule(ctx.device, vert, nullptr);
    vkDestroyShaderModule(ctx.device, frag, nullptr);
    if (res != VK_SUCCESS) {
        std::cout << "[xRender-VK] UI pipeline failed, VkResult = " << res << "\n";
        return false;
    }

    // Буфер вершин на каждый кадр в полёте. Память видна процессору, пишем в неё напрямую.
    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        VkBufferCreateInfo bufInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufInfo.size = UI_VB_SIZE;
        bufInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(ctx.device, &bufInfo, nullptr, &ctx.uiVertexBuffers[i]) != VK_SUCCESS) return false;

        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(ctx.device, ctx.uiVertexBuffers[i], &req);
        uint32_t type = find_memory_type(ctx.gpu, req.memoryTypeBits,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type == UINT32_MAX) return false;

        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = type;
        if (vkAllocateMemory(ctx.device, &alloc, nullptr, &ctx.uiVertexMemory[i]) != VK_SUCCESS) return false;
        if (vkBindBufferMemory(ctx.device, ctx.uiVertexBuffers[i], ctx.uiVertexMemory[i], 0) != VK_SUCCESS) return false;

        void* ptr = nullptr;
        if (vkMapMemory(ctx.device, ctx.uiVertexMemory[i], 0, UI_VB_SIZE, 0, &ptr) != VK_SUCCESS) return false;
        ctx.uiVertexMapped[i] = static_cast<uint8_t*>(ptr);
    }
    return true;
}

static bool create_triangle_pipeline(VkDeviceContext& ctx) {
    VkShaderModule vert = make_shader_module(ctx.device, triangle_vert_spv, sizeof(triangle_vert_spv));
    VkShaderModule frag = make_shader_module(ctx.device, triangle_frag_spv, sizeof(triangle_frag_spv));
    if (vert == VK_NULL_HANDLE || frag == VK_NULL_HANDLE) return false;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};

    VkPipelineInputAssemblyStateCreateInfo inputAsm{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    inputAsm.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;

    VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates;

    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (vkCreatePipelineLayout(ctx.device, &layoutInfo, nullptr, &ctx.pipelineLayout) != VK_SUCCESS) return false;

    VkGraphicsPipelineCreateInfo pipeInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeInfo.stageCount = 2;
    pipeInfo.pStages = stages;
    pipeInfo.pVertexInputState = &vertexInput;
    pipeInfo.pInputAssemblyState = &inputAsm;
    pipeInfo.pViewportState = &viewportState;
    pipeInfo.pRasterizationState = &raster;
    pipeInfo.pMultisampleState = &multisample;
    pipeInfo.pColorBlendState = &blend;
    pipeInfo.pDynamicState = &dynamic;
    pipeInfo.layout = ctx.pipelineLayout;
    pipeInfo.renderPass = ctx.renderPass;
    pipeInfo.subpass = 0;

    VkResult res = vkCreateGraphicsPipelines(ctx.device, VK_NULL_HANDLE, 1, &pipeInfo, nullptr, &ctx.trianglePipeline);
    vkDestroyShaderModule(ctx.device, vert, nullptr);
    vkDestroyShaderModule(ctx.device, frag, nullptr);
    if (res != VK_SUCCESS) {
        std::cout << "[xRender-VK] vkCreateGraphicsPipelines failed, VkResult = " << res << "\n";
        return false;
    }
    return true;
}

bool vk_init(VkDeviceContext& ctx, SDL_Window* window, bool vsync) {
	
    ctx.window = window;

    uint32_t extCount = 0;
    if (!SDL_Vulkan_GetInstanceExtensions(window, &extCount, nullptr)) return false;
    std::vector<const char*> extensions(extCount);
    SDL_Vulkan_GetInstanceExtensions(window, &extCount, extensions.data());

    VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    appInfo.pApplicationName = "OpenXRay_VK";
    appInfo.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo instInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instInfo.pApplicationInfo = &appInfo;
    instInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    instInfo.ppEnabledExtensionNames = extensions.data();

    if (vkCreateInstance(&instInfo, nullptr, &ctx.instance) != VK_SUCCESS) return false;
    if (!SDL_Vulkan_CreateSurface(window, ctx.instance, &ctx.surface)) return false;

    uint32_t gpuCount = 0;
    vkEnumeratePhysicalDevices(ctx.instance, &gpuCount, nullptr);
    if (gpuCount == 0) return false;
    std::vector<VkPhysicalDevice> gpus(gpuCount);
    vkEnumeratePhysicalDevices(ctx.instance, &gpuCount, gpus.data());

    for (VkPhysicalDevice candidate : gpus) {
        uint32_t qCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qCount, nullptr);
        std::vector<VkQueueFamilyProperties> qProps(qCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qCount, qProps.data());

        for (uint32_t i = 0; i < qCount; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, ctx.surface, &present);
            if ((qProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                ctx.gpu = candidate;
                ctx.graphicsFamily = i;
                break;
            }
        }
        if (ctx.gpu != VK_NULL_HANDLE) break;
    }
    if (ctx.gpu == VK_NULL_HANDLE) return false;

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(ctx.gpu, &props);
    std::cout << "[xRender-VK] GPU: " << props.deviceName << "\n";

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qInfo.queueFamilyIndex = ctx.graphicsFamily;
    qInfo.queueCount = 1;
    qInfo.pQueuePriorities = &prio;

    const char* deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        VkPhysicalDeviceFeatures supportedFeatures{};
    vkGetPhysicalDeviceFeatures(ctx.gpu, &supportedFeatures);
    VkPhysicalDeviceFeatures enabledFeatures{};
    if (supportedFeatures.textureCompressionBC) {
        enabledFeatures.textureCompressionBC = VK_TRUE;
        ctx.textureCompressionBC = true;
    }
    std::cout << "[xRender-VK] textureCompressionBC: " << (ctx.textureCompressionBC ? "yes" : "no") << "\n";
    VkDeviceCreateInfo devInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    devInfo.queueCreateInfoCount = 1;
    devInfo.pQueueCreateInfos = &qInfo;
    devInfo.enabledExtensionCount = 1;
    devInfo.ppEnabledExtensionNames = deviceExtensions;
    devInfo.pEnabledFeatures = &enabledFeatures;

    if (vkCreateDevice(ctx.gpu, &devInfo, nullptr, &ctx.device) != VK_SUCCESS) return false;
    vkGetDeviceQueue(ctx.device, ctx.graphicsFamily, 0, &ctx.graphicsQueue);

    if (!create_swapchain_and_views(ctx, vsync)) return false;
    if (!create_render_pass_and_framebuffers(ctx)) return false;
    if (!create_triangle_pipeline(ctx)) return false;
    if (!create_ui_resources(ctx)) return false;

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = ctx.graphicsFamily;
    if (vkCreateCommandPool(ctx.device, &poolInfo, nullptr, &ctx.commandPool) != VK_SUCCESS) return false;

    VkCommandBufferAllocateInfo allocInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocInfo.commandPool = ctx.commandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = MAX_FRAMES_IN_FLIGHT;
    if (vkAllocateCommandBuffers(ctx.device, &allocInfo, ctx.commandBuffers.data()) != VK_SUCCESS) return false;

    VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        if (vkCreateSemaphore(ctx.device, &semInfo, nullptr, &ctx.imageAvailableSemaphores[i]) != VK_SUCCESS ||
            vkCreateSemaphore(ctx.device, &semInfo, nullptr, &ctx.renderFinishedSemaphores[i]) != VK_SUCCESS ||
            vkCreateFence(ctx.device, &fenceInfo, nullptr, &ctx.inFlightFences[i]) != VK_SUCCESS) {
            return false;
        }
    }

    ctx.initialized = true;
    return true;
}

bool vk_begin_frame(VkDeviceContext& ctx, float r, float g, float b) {
    if (!ctx.initialized || ctx.frameStarted) return false;
    uint32_t frame = ctx.currentFrame;

    vkWaitForFences(ctx.device, 1, &ctx.inFlightFences[frame], VK_TRUE, UINT64_MAX);
    ctx.uiVertexOffset = 0; // буфер этого кадра свободен, начинаем с начала
    vkResetFences(ctx.device, 1, &ctx.inFlightFences[frame]);

    VkResult res = vkAcquireNextImageKHR(
        ctx.device, ctx.swapchain, UINT64_MAX,
        ctx.imageAvailableSemaphores[frame], VK_NULL_HANDLE, &ctx.currentImageIndex
    );
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) return false;

    VkCommandBuffer cmd = ctx.commandBuffers[frame];
    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(cmd, &beginInfo);

    VkClearValue clearColor{{{r, g, b, 1.0f}}};
    VkRenderPassBeginInfo rpBegin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpBegin.renderPass = ctx.renderPass;
    rpBegin.framebuffer = ctx.framebuffers[ctx.currentImageIndex];
    rpBegin.renderArea.offset = {0, 0};
    rpBegin.renderArea.extent = ctx.swapchainExtent;
    rpBegin.clearValueCount = 1;
    rpBegin.pClearValues = &clearColor;

    vkCmdBeginRenderPass(cmd, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
        // ВРЕМЕННО: тестовый треугольник. Позже здесь будет рисоваться интерфейс.
    VkViewport viewport{0.0f, 0.0f, static_cast<float>(ctx.swapchainExtent.width),
                        static_cast<float>(ctx.swapchainExtent.height), 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    VkRect2D scissor{{0, 0}, ctx.swapchainExtent};
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    ctx.frameStarted = true;
    return true;
}

void vk_end_frame(VkDeviceContext& ctx) {
    if (!ctx.initialized || !ctx.frameStarted) return;
    uint32_t frame = ctx.currentFrame;
    VkCommandBuffer cmd = ctx.commandBuffers[frame];

    vkCmdEndRenderPass(cmd);
    vkEndCommandBuffer(cmd);

    VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &ctx.imageAvailableSemaphores[frame];
    submitInfo.pWaitDstStageMask = waitStages;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &ctx.renderFinishedSemaphores[frame];

    vkQueueSubmit(ctx.graphicsQueue, 1, &submitInfo, ctx.inFlightFences[frame]);

    VkPresentInfoKHR presentInfo{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &ctx.renderFinishedSemaphores[frame];
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &ctx.swapchain;
    presentInfo.pImageIndices = &ctx.currentImageIndex;

    vkQueuePresentKHR(ctx.graphicsQueue, &presentInfo);
    ctx.currentFrame = (frame + 1) % MAX_FRAMES_IN_FLIGHT;
    ctx.frameStarted = false;
}

bool vk_ui_draw(VkDeviceContext& ctx, const VkUiVertex* verts, uint32_t count, VkDescriptorSet set) {
    if (!ctx.initialized || !ctx.frameStarted || count == 0 || set == VK_NULL_HANDLE) {
        // ДИАГНОСТИКА: печатаем 1-й, 2-й, 4-й, 8-й ... отказ, чтобы не засорять лог
        static uint32_t s_rejected = 0;
        ++s_rejected;
        if ((s_rejected & (s_rejected - 1)) == 0)
            std::cout << "[xRender-VK] vk_ui_draw rejected #" << s_rejected << ": initialized=" << ctx.initialized
                      << " frameStarted=" << ctx.frameStarted << " count=" << count
                      << " set=" << (set != VK_NULL_HANDLE) << "\n";
        return false;
    }
    const VkDeviceSize bytes = sizeof(VkUiVertex) * count;
    if (ctx.uiVertexOffset + bytes > UI_VB_SIZE) {
        static uint32_t s_full = 0;
        if (++s_full <= 5)
            std::cout << "[xRender-VK] vk_ui_draw: vertex buffer is full\n";
        return false;
    }

    uint32_t frame = ctx.currentFrame;
    std::memcpy(ctx.uiVertexMapped[frame] + ctx.uiVertexOffset, verts, bytes);

    VkCommandBuffer cmd = ctx.commandBuffers[frame];
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx.uiPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx.uiPipelineLayout, 0, 1, &set, 0, nullptr);
    float screen[2] = {static_cast<float>(ctx.swapchainExtent.width),
                       static_cast<float>(ctx.swapchainExtent.height)};
    vkCmdPushConstants(cmd, ctx.uiPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(screen), screen);
    VkDeviceSize offset = ctx.uiVertexOffset;
    vkCmdBindVertexBuffers(cmd, 0, 1, &ctx.uiVertexBuffers[frame], &offset);
    vkCmdDraw(cmd, count, 1, 0, 0);

    ctx.uiVertexOffset += bytes;
    return true;
}

void vk_shutdown(VkDeviceContext& ctx) {
    if (!ctx.initialized) return;
    vkDeviceWaitIdle(ctx.device);
    vk_texture_shutdown(ctx);
    
    if (ctx.trianglePipeline != VK_NULL_HANDLE) vkDestroyPipeline(ctx.device, ctx.trianglePipeline, nullptr);
    if (ctx.pipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(ctx.device, ctx.pipelineLayout, nullptr);

    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        if (ctx.uiVertexMapped[i]) vkUnmapMemory(ctx.device, ctx.uiVertexMemory[i]);
        if (ctx.uiVertexBuffers[i] != VK_NULL_HANDLE) vkDestroyBuffer(ctx.device, ctx.uiVertexBuffers[i], nullptr);
        if (ctx.uiVertexMemory[i] != VK_NULL_HANDLE) vkFreeMemory(ctx.device, ctx.uiVertexMemory[i], nullptr);
    }
    if (ctx.uiPipeline != VK_NULL_HANDLE) vkDestroyPipeline(ctx.device, ctx.uiPipeline, nullptr);
    if (ctx.uiPipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(ctx.device, ctx.uiPipelineLayout, nullptr);
    if (ctx.uiDescPool != VK_NULL_HANDLE) vkDestroyDescriptorPool(ctx.device, ctx.uiDescPool, nullptr);
    if (ctx.uiSetLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx.device, ctx.uiSetLayout, nullptr);
    if (ctx.uiSampler != VK_NULL_HANDLE) vkDestroySampler(ctx.device, ctx.uiSampler, nullptr);

    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        vkDestroySemaphore(ctx.device, ctx.imageAvailableSemaphores[i], nullptr);
        vkDestroySemaphore(ctx.device, ctx.renderFinishedSemaphores[i], nullptr);
        vkDestroyFence(ctx.device, ctx.inFlightFences[i], nullptr);
    }
    vkDestroyCommandPool(ctx.device, ctx.commandPool, nullptr);

    for (auto fb : ctx.framebuffers) vkDestroyFramebuffer(ctx.device, fb, nullptr);
    vkDestroyRenderPass(ctx.device, ctx.renderPass, nullptr);
    for (auto view : ctx.swapchainImageViews) vkDestroyImageView(ctx.device, view, nullptr);

    vkDestroySwapchainKHR(ctx.device, ctx.swapchain, nullptr);
    vkDestroyDevice(ctx.device, nullptr);
    vkDestroySurfaceKHR(ctx.instance, ctx.surface, nullptr);
    vkDestroyInstance(ctx.instance, nullptr);
    ctx.initialized = false;
}
