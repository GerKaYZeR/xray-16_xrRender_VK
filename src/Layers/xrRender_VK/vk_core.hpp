#pragma once

#include <vulkan/vulkan.h>
#include <SDL.h>
#include <SDL_vulkan.h>
#include <vector>
#include <array>
#include <cstdint>

constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;

constexpr VkDeviceSize UI_VB_SIZE = 4 * 1024 * 1024; // буфер вершин интерфейса на кадр

struct VkUiVertex {
    float x, y, z;
    uint32_t color; // ARGB
    float u, v;
};

struct VkDeviceContext {
    SDL_Window* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;

    uint32_t graphicsFamily = UINT32_MAX;
    VkQueue graphicsQueue = VK_NULL_HANDLE;
    bool textureCompressionBC = false;

    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchainFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D swapchainExtent = {0, 0};
    std::vector<VkImage> swapchainImages;
    std::vector<VkImageView> swapchainImageViews;

    VkRenderPass renderPass = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> framebuffers;

    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline trianglePipeline = VK_NULL_HANDLE;

    VkPipelineLayout uiPipelineLayout = VK_NULL_HANDLE;
    VkPipeline uiPipeline = VK_NULL_HANDLE;
    std::array<VkBuffer, MAX_FRAMES_IN_FLIGHT> uiVertexBuffers{};
    std::array<VkDeviceMemory, MAX_FRAMES_IN_FLIGHT> uiVertexMemory{};
    std::array<uint8_t*, MAX_FRAMES_IN_FLIGHT> uiVertexMapped{};
    VkDeviceSize uiVertexOffset = 0;
    VkDescriptorSetLayout uiSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool uiDescPool = VK_NULL_HANDLE;
    VkSampler uiSampler = VK_NULL_HANDLE;

    VkCommandPool commandPool = VK_NULL_HANDLE;
    std::array<VkCommandBuffer, MAX_FRAMES_IN_FLIGHT> commandBuffers{};

    std::array<VkSemaphore, MAX_FRAMES_IN_FLIGHT> imageAvailableSemaphores{};
    std::array<VkSemaphore, MAX_FRAMES_IN_FLIGHT> renderFinishedSemaphores{};
    std::array<VkFence, MAX_FRAMES_IN_FLIGHT> inFlightFences{};

    uint32_t currentFrame = 0;
    uint32_t currentImageIndex = 0;
    bool frameStarted = false;
    bool initialized = false;
};

bool vk_init(VkDeviceContext& ctx, SDL_Window* window, bool vsync = true);
bool vk_begin_frame(VkDeviceContext& ctx, float r, float g, float b);
void vk_end_frame(VkDeviceContext& ctx);
bool vk_ui_draw(VkDeviceContext& ctx, const VkUiVertex* verts, uint32_t count, VkDescriptorSet set);
void vk_shutdown(VkDeviceContext& ctx);
