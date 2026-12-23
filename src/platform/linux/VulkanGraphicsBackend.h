#pragma once

#include "platform/IGraphicsBackend.h"

#include <vulkan/vulkan.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace camscreen {

struct LinuxVulkanFrame {
    VkImage         image = VK_NULL_HANDLE;
    VkDeviceMemory  memory = VK_NULL_HANDLE;
    VkImageView     view = VK_NULL_HANDLE;
    VkDescriptorSet imguiDesc = VK_NULL_HANDLE;
    uint32_t        width = 0;
    uint32_t        height = 0;
    bool            isDmaBuf = false;
    bool            isRgba = false;
};

// Native Linux Vulkan + GLFW3 (Wayland/X11) implementation of IGraphicsBackend.
// Features:
// - Borderless window with custom titlebar dragging, edge resizing, HiDPI scaling, and PNG icon
// - Dear ImGui Vulkan rendering
// - Zero-Copy PipeWire DMA-BUF import (VK_EXT_external_memory_dma_buf) + SHM upload fallback
// - Vulkan Compute Shader (SPIR-V) GPU BGRA/RGBA -> BT.709 NV12 color conversion & scaling
class VulkanGraphicsBackend final : public IGraphicsBackend {
public:
    VulkanGraphicsBackend() = default;
    ~VulkanGraphicsBackend() override;

    bool Initialize(int width, int height, const std::string& titleUtf8, WindowEventCallbacks cb) override;
    void Shutdown() override;

    bool PollEvents(bool& outQuit) override;
    void Show() override;
    void HideToTray() override;
    void Minimize() override;
    void ToggleMaximize() override;
    void RequestClose() override;
    bool IsMaximized() const override;
    bool IsMinimized() const override;
    bool IsVisible() const override;
    uint32_t Width() const override { return m_width; }
    uint32_t Height() const override { return m_height; }
    float DpiScale() const override { return m_dpiScale; }
    void SetTitlebarDragMetrics(int heightPx, int rightButtonsWidthPx) override;
    void* NativeWindowHandle() const override { return m_window; }

    bool InitImGuiBackend() override;
    void ShutdownImGuiBackend() override;
    void NewImGuiFrame() override;
    void RebuildImGuiFontTexture() override;

    bool Resize(uint32_t width, uint32_t height) override;
    void WaitForPreviewFence(const CapturedFrameView& frame) override;
    bool BeginFrame(const float clearColor[4]) override;
    void RenderImGuiDrawData() override;
    bool EndFrame(bool vsync) override;
    void WaitIdle() override;

    bool IsDeviceLost() const override { return m_deviceLost; }
    bool RecoverDevice() override;

    uint64_t AppIconTextureId() const override;

    bool LoadBackgroundImage(const std::filesystem::path& path, float blurAmount) override;
    void UpdateBackgroundBlur(float blurAmount) override;
    void ClearBackgroundImage() override;
    uint64_t BackgroundTextureId() const override { return reinterpret_cast<uint64_t>(m_bgDesc); }
    uint32_t BackgroundWidth()  const override { return m_bgWidth; }
    uint32_t BackgroundHeight() const override { return m_bgHeight; }

    bool InitColorConverter(uint32_t dstWidth, uint32_t dstHeight, void* interopDevice) override;
    bool ConvertFrameToNv12(const CapturedFrameView& srcFrame,
                            const CropUvRect& crop,
                            ConvertedNv12Frame& outNv12) override;
    void ShutdownColorConverter() override;

    std::string AdapterName() const override { return m_adapterName; }
    std::string GraphicsApiName() const override { return "Vulkan"; }
    GpuVideoCapabilities ProbeVideoCapabilities() override;
    TelemetrySnapshot QueryTelemetry() const override;
    bool SaveBackbufferBmp(const std::filesystem::path& path) override;
    void* NativeContext() override { return this; }

    // Frame import APIs called by LinuxScreenCapture (Wayland PipeWire DMA-BUF / X11 SHM)
    bool ImportDmaBufPreview(int dmabufFd, uint32_t width, uint32_t height,
                             uint32_t stride, uint64_t drmModifier, bool isRgba,
                             CapturedFrameView& outView);
    bool UploadHostBgraPreview(const uint8_t* pixels, uint32_t width, uint32_t height,
                               uint32_t stride, bool isRgba,
                               CapturedFrameView& outView);
    void ReleasePreviewResources();

    VkDevice         Device()         const { return m_device; }
    VkPhysicalDevice PhysicalDevice() const { return m_physDevice; }
    VkQueue          GraphicsQueue()  const { return m_graphicsQueue; }
    uint32_t         QueueFamily()    const { return m_queueFamily; }
    bool             SupportsDmaBuf() const { return m_supportsDmaBuf; }

private:
    bool CreateVulkanInstance();
    bool PickPhysicalDevice();
    bool CreateLogicalDevice();
    bool CreateSwapChain(uint32_t width, uint32_t height, bool vsync);
    void DestroySwapChain();
    bool CreateSyncObjects();
    bool UploadAppIconTexture();

    uint32_t FindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const;
    VkCommandBuffer BeginOneShotCmd();
    void EndOneShotCmd(VkCommandBuffer cmd);
    void TransitionImageLayout(VkCommandBuffer cmd, VkImage img,
                               VkImageLayout oldLayout, VkImageLayout newLayout,
                               VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage);

    void HandleBorderlessMouseDrag();
    void TelemetryWorker();

    GLFWwindow* m_window = nullptr;
    WindowEventCallbacks m_cb;
    uint32_t m_width = 1240;
    uint32_t m_height = 780;
    float    m_dpiScale = 1.0f;
    bool     m_vsync = true;
    int      m_titlebarHeightPx = 46;
    int      m_titlebarRightButtonsPx = 176;
    bool     m_draggingWindow = false;
    double   m_dragStartX = 0.0;
    double   m_dragStartY = 0.0;
    bool     m_visible = true;

    // Vulkan core
    VkInstance       m_instance = VK_NULL_HANDLE;
    VkPhysicalDevice m_physDevice = VK_NULL_HANDLE;
    VkDevice         m_device = VK_NULL_HANDLE;
    VkQueue          m_graphicsQueue = VK_NULL_HANDLE;
    uint32_t         m_queueFamily = 0;
    VkSurfaceKHR     m_surface = VK_NULL_HANDLE;
    VkDescriptorPool m_imguiDescPool = VK_NULL_HANDLE;
    VkCommandPool    m_cmdPool = VK_NULL_HANDLE;
    VkSampler        m_linearSampler = VK_NULL_HANDLE;

    bool m_supportsDmaBuf = false;
    bool m_supportsDrmModifier = false;
    bool m_supportsMemBudget = false;
    bool m_deviceLost = false;
    bool m_imguiInit = false;
    std::string m_adapterName = "Vulkan GPU";

    // Swapchain
    static constexpr uint32_t kMaxFramesInFlight = 2;
    VkSwapchainKHR           m_swapchain = VK_NULL_HANDLE;
    VkFormat                 m_swapFormat = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D               m_swapExtent{};
    VkRenderPass             m_renderPass = VK_NULL_HANDLE;
    std::vector<VkImage>     m_swapImages;
    std::vector<VkImageView> m_swapViews;
    std::vector<VkFramebuffer> m_framebuffers;

    std::array<VkCommandBuffer, kMaxFramesInFlight> m_cmdBufs{};
    std::array<VkSemaphore, kMaxFramesInFlight>     m_imageAvailSem{};
    std::array<VkSemaphore, kMaxFramesInFlight>     m_renderDoneSem{};
    std::array<VkFence, kMaxFramesInFlight>         m_inFlightFences{};
    uint32_t m_frameIdx = 0;
    uint32_t m_currentImageIdx = 0;
    bool     m_frameStarted = false;

    // Embedded titlebar app icon texture
    VkImage         m_iconImage = VK_NULL_HANDLE;
    VkDeviceMemory  m_iconMem = VK_NULL_HANDLE;
    VkImageView     m_iconView = VK_NULL_HANDLE;
    VkDescriptorSet m_iconDesc = VK_NULL_HANDLE;

    // Custom background GPU texture + cached source RGBA for instant blur updates
    bool UploadBgRgbaToGpu(const uint8_t* rgba, uint32_t width, uint32_t height);
    std::vector<uint8_t> m_bgSrcRgba;
    uint32_t             m_bgWidth = 0;
    uint32_t             m_bgHeight = 0;
    VkImage              m_bgImage = VK_NULL_HANDLE;
    VkDeviceMemory       m_bgMem = VK_NULL_HANDLE;
    VkImageView          m_bgView = VK_NULL_HANDLE;
    VkDescriptorSet      m_bgDesc = VK_NULL_HANDLE;

    // Triple-buffered preview ring (DMA-BUF or staged host BGRA) prevents destroying in-flight ImGui textures
    static constexpr int kPreviewSlots = 3;
    mutable std::mutex m_previewMutex;
    std::mutex         m_queueMutex;
    LinuxVulkanFrame   m_previewSlots[kPreviewSlots]{};
    int                m_activePreviewSlot = -1;
    uint64_t           m_previewSeq = 0;
    VkBuffer           m_uploadStageBuf = VK_NULL_HANDLE;
    VkDeviceMemory     m_uploadStageMem = VK_NULL_HANDLE;
    size_t             m_uploadStageCap = 0;
    void*              m_uploadStageMapped = nullptr;

    // Vulkan Compute Shader BGRA->NV12 pipeline
    VkDescriptorSetLayout m_compDescLayout = VK_NULL_HANDLE;
    VkDescriptorPool      m_compDescPool = VK_NULL_HANDLE;
    VkDescriptorSet       m_compDescSet = VK_NULL_HANDLE;
    VkPipelineLayout      m_compPipeLayout = VK_NULL_HANDLE;
    VkPipeline            m_compPipeline = VK_NULL_HANDLE;
    VkCommandPool         m_compCmdPool = VK_NULL_HANDLE;
    VkCommandBuffer       m_compCmdBuf = VK_NULL_HANDLE;
    VkFence               m_compFence = VK_NULL_HANDLE;

    uint32_t       m_nv12Width = 0;
    uint32_t       m_nv12Height = 0;
    VkImage        m_yImage = VK_NULL_HANDLE;
    VkDeviceMemory m_yMem = VK_NULL_HANDLE;
    VkImageView    m_yView = VK_NULL_HANDLE;
    VkImage        m_uvImage = VK_NULL_HANDLE;
    VkDeviceMemory m_uvMem = VK_NULL_HANDLE;
    VkImageView    m_uvView = VK_NULL_HANDLE;

    // Host-visible coherent readback staging buffers for FFmpeg VA-API / NVENC / Vulkan upload
    VkBuffer       m_nv12ReadBuf = VK_NULL_HANDLE;
    VkDeviceMemory m_nv12ReadMem = VK_NULL_HANDLE;
    uint8_t*       m_nv12ReadMapped = nullptr;

    // Background telemetry sampler
    std::thread m_teleThread;
    std::atomic<bool>     m_teleRunning{false};
    std::atomic<float>    m_gpuLoad{0.0f};
    std::atomic<float>    m_cpuLoad{0.0f};
    std::atomic<uint64_t> m_vramUsedMB{0};
    std::atomic<uint64_t> m_vramBudgetMB{0};
};

} // namespace camscreen
