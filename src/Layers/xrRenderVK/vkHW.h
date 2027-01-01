#pragma once

#include "Layers/xrRender/HWCaps.h"
#include "xrCore/ModuleLookup.hpp"

#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>

namespace xray::render::RENDER_NAMESPACE
{
// Устройство Vulkan. Снаружи -- тот же CHW, что у GL-рендера: общий код и
// модуль рендера зовут одни и те же методы.
class CHW
    : public pureAppActivate,
      public pureAppDeactivate
{
public:
    CHW();
    ~CHW();

    void CreateDevice(SDL_Window* sdlWnd);
    void DestroyDevice();

    void Reset();

    void SetPrimaryAttributes(u32& windowFlags);

    IRender::RenderContext GetCurrentContext() const;
    int  MakeContextCurrent(IRender::RenderContext context) const;

    static std::pair<u32, u32> GetSurfaceSize();
    DeviceState GetDeviceState() const;

public:
    void BeginScene();
    void EndScene();
    void Present();

public:
    void OnAppActivate() override;
    void OnAppDeactivate() override;

private:
    bool ThisInstanceIsGlobal() const;
    bool CreateSwapchain();
    void DestroySwapchain();

public:
    void BeginPixEvent(pcstr name) const;
    void EndPixEvent() const;

public:
    static constexpr auto IMM_CTX_ID = 0;

    CHWCaps Caps;

    u32 BackBufferCount{};
    u32 CurrentBackBuffer{};

    // Кадровый буфер «по умолчанию». У GL-рендера это настоящий объект, который
    // код целей передаёт в set_FB; здесь -- ненулевая метка, что устройство есть.
    GLuint pFB{};

    SDL_Window* m_window{};

    pcstr AdapterName{};
    pcstr OpenGLVersionString{};
    pcstr ShadingVersion{};
    bool ComputeShadersSupported{};

    // --- Vulkan ---
    VkInstance instance{};
    VkPhysicalDevice gpu{};
    VkPhysicalDeviceProperties gpuProperties{};
    bool hasPipelineStatistics{};
    // Наибольшее число сэмплов MSAA, которое умеют ВСЕ вложения и выборки G-буфера устройства (1, 2, 4 или 8).
    u32 MaxMsaaSamples() const
    {
        const VkPhysicalDeviceLimits& l = gpuProperties.limits;
        const VkSampleCountFlags common = l.framebufferColorSampleCounts & l.framebufferDepthSampleCounts &
            l.framebufferStencilSampleCounts & l.sampledImageColorSampleCounts & l.sampledImageDepthSampleCounts &
            l.sampledImageIntegerSampleCounts;
        for (u32 s = 8; s > 1; s >>= 1)
            if (common & s)
                return s;
        return 1;
    }
    // Поворот, с которым кадр уходит на экран: кадр поворачивает сам рендер
    // (проход вывода), а не компоновщик системы. Выключается, если проход
    // вывода собрать не удалось.
    VkSurfaceTransformFlagBitsKHR swapchainTransform{ VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR };
    bool allowPreRotation{ true };
    // Переменная частота закраски (VK_KHR_fragment_shading_rate).
    bool hasShadingRate{};
    // Поворот прохода драйвером (VK_QCOM_render_pass_transform): итоговый
    // проход рисуется прямо в повёрнутую картинку экрана (vkBackend.cpp).
    bool hasRenderPassTransform{};
    bool hasBufferMarker{}; // VK_AMD_buffer_marker: метка у каждого вызова (vkGpuDebug.cpp)
    bool hasDeviceFault{};  // VK_EXT_device_fault: драйвер сам называет причину сбоя (vkGpuDebug.cpp)
    PFN_vkCmdWriteBufferMarkerAMD cmdWriteBufferMarker{};
    bool hasShadingRateAttachment{};
    // Запасной путь для видеочипов без Vulkan 1.3 / dynamic rendering (Mali-G57
    // и др., Vulkan 1.2): классические VkRenderPass с imageless framebuffer, а
    // cull/topology/глубина/трафарет -- в ключе конвейера, не в динамическом
    // состоянии. Путь 1.3 при этом не меняется.
    bool legacyRendering{};
    // Устройство умеет Vulkan 1.1 (запросы Features2/Properties2, SPIR-V 1.3). Нет -- Vulkan 1.0: признаки по старой
    // функции, без цепочек pNext и расширений признаков, шейдеры в SPIR-V 1.0 (патч 1, 27.10).
    bool apiAtLeast11{ true };
    // Запасной путь без imageless framebuffer (Mali-G51 Kirin 710A, Huawei MatePad, 22.10): кадровые буферы
    // создаются под конкретные изображения и кэшируются по набору представлений (vkBackend.cpp).
    bool imagelessFramebuffer{ true };
    VkExtent2D shadingRateTexel{};
    void (VKAPI_PTR* cmdSetFragmentShadingRate)(VkCommandBuffer, const VkExtent2D*,
        const VkFragmentShadingRateCombinerOpKHR[2]){};
    VkDevice device{};
    u32 queueFamily{};
    VkQueue queue{};
    // Очередь одна: submit/present из потока показа (vk_present_thread), загрузки текстур, снимки -- под этим замком.
    std::mutex queueLock;
    VkSurfaceKHR surface{};

    VkSwapchainKHR swapchain{};
    u32 swapchainSerial{}; // растёт при каждом создании цепочки: описатель драйвер может повторить
    VkFormat swapchainFormat{ VK_FORMAT_UNDEFINED };
    VkExtent2D swapchainExtent{};
    xr_vector<VkImage> swapchainImages;
    xr_vector<VkImageView> swapchainViews;

    VkCommandPool commandPool{};

    // Глубина NDC [-1, 1], как в GL: без этого расширения пришлось бы править
    // проекции и шейдеры (PROGRESS.md, соглашения координат).
    bool hasDepthClipControl{};
    bool hasCullDistance{}; // отбрасывание треугольника целиком по расстояниям из вершинного шейдера
    bool hasStoreNone{};    // STORE_OP_NONE: вложение только читается, выгружать нечего
    bool hasStencilUsage{}; // VK_EXT_separate_stencil_usage: D24S8 читается без трафарета и остаётся сжатой
    bool hasAstcDecodeMode{}; // VK_EXT_astc_decode_mode: ASTC распаковывается в 8 бит на канал (vkResources.cpp)
    bool hasTextureBC{}; // чип читает сжатые BC (Adreno и др.); иначе -- распаковка на процессоре

    // Функции ядра 1.3 берутся у устройства, а не у компоновщика.
    //
    // The libvulkan.so stub in the NDK sysroot for the app's minimum API level
    // predates Vulkan 1.3 and does not export them, so a direct call does not
    // link. Linking against a newer stub would make libmain.so fail to load on
    // older devices -- for the GL renderer too. The driver has them.
    void (VKAPI_PTR* cmdBeginRendering)(VkCommandBuffer, const VkRenderingInfo*){};
    void (VKAPI_PTR* cmdEndRendering)(VkCommandBuffer){};
    void (VKAPI_PTR* cmdSetCullMode)(VkCommandBuffer, VkCullModeFlags){};
    void (VKAPI_PTR* cmdSetFrontFace)(VkCommandBuffer, VkFrontFace){};
    void (VKAPI_PTR* cmdSetPrimitiveTopology)(VkCommandBuffer, VkPrimitiveTopology){};
    void (VKAPI_PTR* cmdSetDepthTestEnable)(VkCommandBuffer, VkBool32){};
    void (VKAPI_PTR* cmdSetDepthWriteEnable)(VkCommandBuffer, VkBool32){};
    void (VKAPI_PTR* cmdSetDepthCompareOp)(VkCommandBuffer, VkCompareOp){};
    void (VKAPI_PTR* cmdSetStencilTestEnable)(VkCommandBuffer, VkBool32){};
    void (VKAPI_PTR* cmdSetStencilOp)(VkCommandBuffer, VkStencilFaceFlags, VkStencilOp, VkStencilOp, VkStencilOp,
        VkCompareOp){};

    static constexpr u32 FRAMES_IN_FLIGHT = 2;
    struct FrameContext
    {
        VkCommandBuffer cmd{};
        VkFence fence{};
        VkSemaphore imageAcquired{};
        VkSemaphore renderFinished{};
    };
    FrameContext frames[FRAMES_IN_FLIGHT]{};
    u32 frameSlot{};

    VkImageUsageFlags swapchainUsage{};

    // Цепочка показа больше не годится: окно сменило размер или поверхность
    // потеряна. Пересоздаётся в начале следующего вывода кадра.
    void SwapchainLost() { swapchainDirty = true; }
    // Показ удался, но цепочка не под нынешний экран (телефон перевернули): пересобрать, когда поворот устоится.
    void SwapchainSuboptimal();
    // Есть ли куда показывать кадр. В фоне поверхности нет, и кадр приходится
    // доводить до конца без вывода -- иначе его команды копятся без отправки.
    bool SwapchainUsable() const { return swapchain != VK_NULL_HANDLE && !swapchainDirty; }
    bool WindowHasSurface() const;

private:
    bool swapchainDirty{};
    bool swapchainVSync{}; // с какой синхронизацией собрана нынешняя цепочка
    string64 apiVersionString{};
};

extern ECORE_API CHW HW;

// Видеочип не отвечает или потерян: журнал сбрасывается на диск, процесс завершается с понятной причиной.
// Бесконечное ожидание ограждения давало зависший кадр и ANR вместо отчёта о падении.
[[noreturn]] ECORE_API void vk_fatal(pcstr what, int result);
// После потери видеочипа: на каком проходе он остановился (метки видеочипа, vkBackend.cpp).
void vk_backend_crumbs_report();
// Ожидание ограждения с пределом (по умолчанию 20 с): истёк -- vk_fatal.
ECORE_API void vk_wait_fence(VkFence fence, pcstr what, u32 limit_ms = 20000);
// Дождаться потока показа кадров (vk_present_thread) и устройства целиком; вместо прямого vkDeviceWaitIdle.
void vk_present_drain();
void vk_device_wait_idle();
// Проекция в стиле DX (глубина 0..1) -> глубина в NDC [-1, 1], как её понимает Vulkan-путь (с VK_EXT_depth_clip_control
// и без него -- там z переписывается в шейдере): z' = 2z - w.
inline void vk_projection_depth_to_gl(Fmatrix& m)
{
    m._13 = 2.f * m._13 - m._14;
    m._23 = 2.f * m._23 - m._24;
    m._33 = 2.f * m._33 - m._34;
    m._43 = 2.f * m._43 - m._44;
}
} // namespace xray::render::RENDER_NAMESPACE
