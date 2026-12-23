#include "platform/linux/VulkanGraphicsBackend.h"
#include "core/Clock.h"
#include "core/Logger.h"
#include "platform/linux/PngLoader.h"

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/version.h>
}

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <unistd.h>

namespace camscreen {

namespace {

struct alignas(16) VkConvertPushConstants {
    float    uvOffsetX;
    float    uvOffsetY;
    float    uvScaleX;
    float    uvScaleY;
    uint32_t dstWidth;
    uint32_t dstHeight;
    uint32_t swapRB;
    uint32_t pad0;
};

std::filesystem::path GetLinuxExeDir() {
    char buf[4096]{};
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        return std::filesystem::path(buf).parent_path();
    }
    return std::filesystem::current_path();
}

std::vector<uint32_t> LoadSpirvFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return {};
    const auto sz = ifs.tellg();
    if (sz <= 0 || (sz % 4) != 0) return {};
    ifs.seekg(0, std::ios::beg);
    std::vector<uint32_t> words(static_cast<size_t>(sz) / 4);
    ifs.read(reinterpret_cast<char*>(words.data()), sz);
    return ifs.good() ? words : std::vector<uint32_t>{};
}

bool HasDeviceExtension(VkPhysicalDevice dev, const char* extName) {
    uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(dev, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> props(count);
    vkEnumerateDeviceExtensionProperties(dev, nullptr, &count, props.data());
    for (const auto& p : props) {
        if (std::strcmp(p.extensionName, extName) == 0) return true;
    }
    return false;
}

bool ProbeFfmpegHwDevice(AVHWDeviceType type) {
    AVBufferRef* devCtx = nullptr;
    int err = av_hwdevice_ctx_create(&devCtx, type, nullptr, nullptr, 0);
    if (err >= 0 && devCtx) {
        av_buffer_unref(&devCtx);
        return true;
    }
    return false;
}

} // namespace

VulkanGraphicsBackend::~VulkanGraphicsBackend() {
    Shutdown();
}

bool VulkanGraphicsBackend::Initialize(int width, int height, const std::string& titleUtf8, WindowEventCallbacks cb) {
    Shutdown();
    m_cb = std::move(cb);
    m_deviceLost = false;

    if (!glfwInit()) {
        CSLOG_ERROR("GLFW initialization failed.");
        return false;
    }
    if (!glfwVulkanSupported()) {
        CSLOG_ERROR("Vulkan is not supported by GLFW/system.");
        return false;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);

    m_window = glfwCreateWindow(std::max(920, width), std::max(620, height),
                                titleUtf8.c_str(), nullptr, nullptr);
    if (!m_window) {
        CSLOG_ERROR("glfwCreateWindow failed.");
        return false;
    }

    glfwSetWindowSizeLimits(m_window, 920, 620, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwSetWindowUserPointer(m_window, this);

    glfwSetFramebufferSizeCallback(m_window, [](GLFWwindow* w, int fbW, int fbH) {
        auto* self = static_cast<VulkanGraphicsBackend*>(glfwGetWindowUserPointer(w));
        if (self && fbW > 0 && fbH > 0) {
            self->m_width = static_cast<uint32_t>(fbW);
            self->m_height = static_cast<uint32_t>(fbH);
            if (self->m_cb.onResize) self->m_cb.onResize(self->m_width, self->m_height);
        }
    });

    glfwSetWindowContentScaleCallback(m_window, [](GLFWwindow* w, float xscale, float) {
        auto* self = static_cast<VulkanGraphicsBackend*>(glfwGetWindowUserPointer(w));
        if (self) {
            self->m_dpiScale = std::clamp(xscale, 1.0f, 2.5f);
            if (self->m_cb.onDpiChanged) self->m_cb.onDpiChanged(self->m_dpiScale);
        }
    });

    glfwSetWindowCloseCallback(m_window, [](GLFWwindow* w) {
        auto* self = static_cast<VulkanGraphicsBackend*>(glfwGetWindowUserPointer(w));
        if (self && self->m_cb.onCloseRequested && !self->m_cb.onCloseRequested()) {
            glfwSetWindowShouldClose(w, GLFW_FALSE);
        }
    });

    float sx = 1.0f, sy = 1.0f;
    glfwGetWindowContentScale(m_window, &sx, &sy);
    m_dpiScale = std::clamp(sx, 1.0f, 2.5f);

    int fbW = 0, fbH = 0;
    glfwGetFramebufferSize(m_window, &fbW, &fbH);
    m_width  = static_cast<uint32_t>(std::max(64, fbW));
    m_height = static_cast<uint32_t>(std::max(64, fbH));

    // Set Linux window icon from assets/app_icon.png
    RgbaImage iconImg;
    const auto p1 = GetLinuxExeDir() / "assets" / "app_icon.png";
    const auto p2 = GetLinuxExeDir().parent_path() / "assets" / "app_icon.png";
    const auto p3 = std::filesystem::path("/usr/share/camera-screen/assets/app_icon.png");
    if (LoadPngRgba(p1, iconImg) || LoadPngRgba(p2, iconImg) || LoadPngRgba(p3, iconImg)) {
        GLFWimage gimg{};
        gimg.width  = static_cast<int>(iconImg.width);
        gimg.height = static_cast<int>(iconImg.height);
        gimg.pixels = iconImg.pixels.data();
        glfwSetWindowIcon(m_window, 1, &gimg);
    }

    if (!CreateVulkanInstance()) return false;
    if (glfwCreateWindowSurface(m_instance, m_window, nullptr, &m_surface) != VK_SUCCESS) {
        CSLOG_ERROR("glfwCreateWindowSurface failed.");
        return false;
    }
    if (!PickPhysicalDevice()) return false;
    if (!CreateLogicalDevice()) return false;
    if (!CreateSwapChain(m_width, m_height, true)) return false;
    if (!CreateSyncObjects()) return false;

    m_teleRunning.store(true, std::memory_order_release);
    m_teleThread = std::thread(&VulkanGraphicsBackend::TelemetryWorker, this);

    CSLOG_INFO("Vulkan initialized on %s (%ux%u, DMA-BUF=%s)",
              m_adapterName.c_str(), m_width, m_height, m_supportsDmaBuf ? "YES" : "NO");
    return true;
}

bool VulkanGraphicsBackend::CreateVulkanInstance() {
    uint32_t glfwExtCount = 0;
    const char** glfwExts = glfwGetRequiredInstanceExtensions(&glfwExtCount);
    std::vector<const char*> exts(glfwExts, glfwExts + glfwExtCount);

    uint32_t availCount = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &availCount, nullptr);
    std::vector<VkExtensionProperties> avail(availCount);
    vkEnumerateInstanceExtensionProperties(nullptr, &availCount, avail.data());
    auto tryAddInstExt = [&](const char* name) {
        for (const auto& a : avail) {
            if (std::strcmp(a.extensionName, name) == 0) {
                exts.push_back(name);
                return;
            }
        }
    };
    tryAddInstExt(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
    tryAddInstExt(VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME);

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Camera-Screen";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "Camera-Screen";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &appInfo;
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.ppEnabledExtensionNames = exts.data();

    return vkCreateInstance(&ci, nullptr, &m_instance) == VK_SUCCESS;
}

bool VulkanGraphicsBackend::PickPhysicalDevice() {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
    if (count == 0) return false;

    std::vector<VkPhysicalDevice> devs(count);
    vkEnumeratePhysicalDevices(m_instance, &count, devs.data());

    int bestScore = -1;
    for (VkPhysicalDevice d : devs) {
        if (!HasDeviceExtension(d, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;

        uint32_t qCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qCount, nullptr);
        std::vector<VkQueueFamilyProperties> qProps(qCount);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qCount, qProps.data());

        int chosenQ = -1;
        for (uint32_t i = 0; i < qCount; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(d, i, m_surface, &present);
            if ((qProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
                (qProps[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && present) {
                chosenQ = static_cast<int>(i);
                break;
            }
        }
        if (chosenQ < 0) continue;

        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(d, &props);
        int score = (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) ? 1000 :
                    (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) ? 500 : 100;
        if (HasDeviceExtension(d, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME)) score += 50;

        if (score > bestScore) {
            bestScore = score;
            m_physDevice = d;
            m_queueFamily = static_cast<uint32_t>(chosenQ);
            m_adapterName = props.deviceName;
        }
    }

    if (m_physDevice == VK_NULL_HANDLE) return false;
    m_supportsDmaBuf      = HasDeviceExtension(m_physDevice, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) &&
                            HasDeviceExtension(m_physDevice, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
    m_supportsDrmModifier = HasDeviceExtension(m_physDevice, VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME);
    m_supportsMemBudget   = HasDeviceExtension(m_physDevice, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    return true;
}

bool VulkanGraphicsBackend::CreateLogicalDevice() {
    std::vector<const char*> exts = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    if (m_supportsDmaBuf) {
        exts.push_back(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
        exts.push_back(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
    }
    if (m_supportsDrmModifier) {
        exts.push_back(VK_KHR_BIND_MEMORY_2_EXTENSION_NAME);
        exts.push_back(VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME);
        exts.push_back(VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME);
        exts.push_back(VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME);
    }

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = m_queueFamily;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;

    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    dci.ppEnabledExtensionNames = exts.data();

    if (vkCreateDevice(m_physDevice, &dci, nullptr, &m_device) != VK_SUCCESS) return false;
    vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_graphicsQueue);

    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.queueFamilyIndex = m_queueFamily;
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if (vkCreateCommandPool(m_device, &cpci, nullptr, &m_cmdPool) != VK_SUCCESS) return false;

    VkDescriptorPoolSize poolSizes[] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64 },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 16 }
    };
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpci.maxSets = 64;
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = poolSizes;
    if (vkCreateDescriptorPool(m_device, &dpci, nullptr, &m_imguiDescPool) != VK_SUCCESS) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return vkCreateSampler(m_device, &sci, nullptr, &m_linearSampler) == VK_SUCCESS;
}

bool VulkanGraphicsBackend::CreateSwapChain(uint32_t width, uint32_t height, bool vsync) {
    m_vsync = vsync;
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physDevice, m_surface, &caps);

    uint32_t fmtCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physDevice, m_surface, &fmtCount, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(fmtCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physDevice, m_surface, &fmtCount, fmts.data());

    VkSurfaceFormatKHR chosenFmt = fmts[0];
    for (const auto& f : fmts) {
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosenFmt = f;
            break;
        }
    }
    m_swapFormat = chosenFmt.format;

    m_swapExtent.width  = std::clamp(width,  caps.minImageExtent.width,  caps.maxImageExtent.width);
    m_swapExtent.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
    if (m_swapExtent.width == 0 || m_swapExtent.height == 0) return false;

    uint32_t imgCount = std::max(caps.minImageCount + 1, 3u);
    if (caps.maxImageCount > 0 && imgCount > caps.maxImageCount) imgCount = caps.maxImageCount;

    VkSwapchainCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface = m_surface;
    sci.minImageCount = imgCount;
    sci.imageFormat = chosenFmt.format;
    sci.imageColorSpace = chosenFmt.colorSpace;
    sci.imageExtent = m_swapExtent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = vsync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_IMMEDIATE_KHR;
    sci.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(m_device, &sci, nullptr, &m_swapchain) != VK_SUCCESS) return false;

    uint32_t actualCount = 0;
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &actualCount, nullptr);
    m_swapImages.resize(actualCount);
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &actualCount, m_swapImages.data());

    VkAttachmentDescription att{};
    att.format = m_swapFormat;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;
    if (vkCreateRenderPass(m_device, &rpci, nullptr, &m_renderPass) != VK_SUCCESS) return false;

    m_swapViews.resize(actualCount);
    m_framebuffers.resize(actualCount);
    for (uint32_t i = 0; i < actualCount; ++i) {
        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = m_swapImages[i];
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = m_swapFormat;
        ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        if (vkCreateImageView(m_device, &ivci, nullptr, &m_swapViews[i]) != VK_SUCCESS) return false;

        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = m_renderPass;
        fbci.attachmentCount = 1;
        fbci.pAttachments = &m_swapViews[i];
        fbci.width = m_swapExtent.width;
        fbci.height = m_swapExtent.height;
        fbci.layers = 1;
        if (vkCreateFramebuffer(m_device, &fbci, nullptr, &m_framebuffers[i]) != VK_SUCCESS) return false;
    }

    m_width = m_swapExtent.width;
    m_height = m_swapExtent.height;
    return true;
}

void VulkanGraphicsBackend::DestroySwapChain() {
    if (!m_device) return;
    for (auto fb : m_framebuffers) vkDestroyFramebuffer(m_device, fb, nullptr);
    m_framebuffers.clear();
    for (auto iv : m_swapViews) vkDestroyImageView(m_device, iv, nullptr);
    m_swapViews.clear();
    m_swapImages.clear();
    if (m_renderPass) { vkDestroyRenderPass(m_device, m_renderPass, nullptr); m_renderPass = VK_NULL_HANDLE; }
    if (m_swapchain)  { vkDestroySwapchainKHR(m_device, m_swapchain, nullptr); m_swapchain = VK_NULL_HANDLE; }
}

bool VulkanGraphicsBackend::CreateSyncObjects() {
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = m_cmdPool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = kMaxFramesInFlight;
    if (vkAllocateCommandBuffers(m_device, &cbai, m_cmdBufs.data()) != VK_SUCCESS) return false;

    VkSemaphoreCreateInfo sci{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0 };
    VkFenceCreateInfo fci{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT };
    for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        if (vkCreateSemaphore(m_device, &sci, nullptr, &m_imageAvailSem[i]) != VK_SUCCESS ||
            vkCreateSemaphore(m_device, &sci, nullptr, &m_renderDoneSem[i]) != VK_SUCCESS ||
            vkCreateFence(m_device, &fci, nullptr, &m_inFlightFences[i]) != VK_SUCCESS) {
            return false;
        }
    }
    return true;
}

uint32_t VulkanGraphicsBackend::FindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(m_physDevice, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return 0;
}

VkCommandBuffer VulkanGraphicsBackend::BeginOneShotCmd() {
    VkCommandBufferAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = m_cmdPool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(m_device, &ai, &cmd);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

void VulkanGraphicsBackend::EndOneShotCmd(VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    {
        std::lock_guard<std::mutex> ql(m_queueMutex);
        vkQueueSubmit(m_graphicsQueue, 1, &si, VK_NULL_HANDLE);
        vkQueueWaitIdle(m_graphicsQueue);
    }
    vkFreeCommandBuffers(m_device, m_cmdPool, 1, &cmd);
}

void VulkanGraphicsBackend::TransitionImageLayout(VkCommandBuffer cmd, VkImage img,
                                                  VkImageLayout oldLayout, VkImageLayout newLayout,
                                                  VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.oldLayout = oldLayout;
    b.newLayout = newLayout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

bool VulkanGraphicsBackend::UploadAppIconTexture() {
    RgbaImage img;
    const auto p1 = GetLinuxExeDir() / "assets" / "app_icon.png";
    const auto p2 = GetLinuxExeDir().parent_path() / "assets" / "app_icon.png";
    const auto p3 = std::filesystem::path("/usr/share/camera-screen/assets/app_icon.png");
    if (!LoadPngRgba(p1, img) && !LoadPngRgba(p2, img) && !LoadPngRgba(p3, img)) {
        return false;
    }

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = { img.width, img.height, 1 };
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (vkCreateImage(m_device, &ici, nullptr, &m_iconImage) != VK_SUCCESS) return false;

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(m_device, m_iconImage, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = FindMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(m_device, &mai, nullptr, &m_iconMem) != VK_SUCCESS) return false;
    vkBindImageMemory(m_device, m_iconImage, m_iconMem, 0);

    VkBuffer stageBuf = VK_NULL_HANDLE;
    VkDeviceMemory stageMem = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = img.pixels.size();
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    vkCreateBuffer(m_device, &bci, nullptr, &stageBuf);
    VkMemoryRequirements bmr{};
    vkGetBufferMemoryRequirements(m_device, stageBuf, &bmr);
    VkMemoryAllocateInfo bmai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, bmr.size,
                               FindMemoryType(bmr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    vkAllocateMemory(m_device, &bmai, nullptr, &stageMem);
    vkBindBufferMemory(m_device, stageBuf, stageMem, 0);

    void* dst = nullptr;
    vkMapMemory(m_device, stageMem, 0, img.pixels.size(), 0, &dst);
    std::memcpy(dst, img.pixels.data(), img.pixels.size());
    vkUnmapMemory(m_device, stageMem);

    VkCommandBuffer cmd = BeginOneShotCmd();
    TransitionImageLayout(cmd, m_iconImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent = { img.width, img.height, 1 };
    vkCmdCopyBufferToImage(cmd, stageBuf, m_iconImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    TransitionImageLayout(cmd, m_iconImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    EndOneShotCmd(cmd);

    vkDestroyBuffer(m_device, stageBuf, nullptr);
    vkFreeMemory(m_device, stageMem, nullptr);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = m_iconImage;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCreateImageView(m_device, &ivci, nullptr, &m_iconView);

    m_iconDesc = ImGui_ImplVulkan_AddTexture(m_linearSampler, m_iconView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return m_iconDesc != VK_NULL_HANDLE;
}

bool VulkanGraphicsBackend::InitImGuiBackend() {
    if (m_imguiInit) return true;
    if (!ImGui_ImplGlfw_InitForVulkan(m_window, true)) return false;

    ImGui_ImplVulkan_InitInfo info{};
    info.Instance        = m_instance;
    info.PhysicalDevice  = m_physDevice;
    info.Device          = m_device;
    info.QueueFamily     = m_queueFamily;
    info.Queue           = m_graphicsQueue;
    info.DescriptorPool  = m_imguiDescPool;
    info.RenderPass      = m_renderPass;
    info.MinImageCount   = 2;
    info.ImageCount      = static_cast<uint32_t>(m_swapImages.size());
    info.MSAASamples     = VK_SAMPLE_COUNT_1_BIT;

    if (!ImGui_ImplVulkan_Init(&info)) {
        ImGui_ImplGlfw_Shutdown();
        return false;
    }
    ImGui_ImplVulkan_CreateFontsTexture();
    UploadAppIconTexture();
    m_imguiInit = true;
    return true;
}

void VulkanGraphicsBackend::ShutdownImGuiBackend() {
    if (!m_imguiInit) return;
    WaitIdle();
    if (m_iconDesc) {
        ImGui_ImplVulkan_RemoveTexture(m_iconDesc);
        m_iconDesc = VK_NULL_HANDLE;
    }
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    m_imguiInit = false;
}

void VulkanGraphicsBackend::NewImGuiFrame() {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
}

void VulkanGraphicsBackend::RebuildImGuiFontTexture() {
    if (!m_imguiInit) return;
    WaitIdle();
    ImGui_ImplVulkan_DestroyFontsTexture();
    ImGui_ImplVulkan_CreateFontsTexture();
}

void VulkanGraphicsBackend::HandleBorderlessMouseDrag() {
    if (!m_window || IsMaximized()) {
        m_draggingWindow = false;
        return;
    }
    double mx = 0.0, my = 0.0;
    glfwGetCursorPos(m_window, &mx, &my);
    int winW = 0, winH = 0;
    glfwGetWindowSize(m_window, &winW, &winH);

    const bool lmbDown = glfwGetMouseButton(m_window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
    const bool inTitleDrag = (my >= 0.0 && my < static_cast<double>(m_titlebarHeightPx) &&
                              mx >= 0.0 && mx < static_cast<double>(winW - m_titlebarRightButtonsPx));

    if (lmbDown && !m_draggingWindow && inTitleDrag && !ImGui::IsAnyItemHovered()) {
        m_draggingWindow = true;
        m_dragStartX = mx;
        m_dragStartY = my;
    } else if (!lmbDown) {
        m_draggingWindow = false;
    }

    if (m_draggingWindow) {
        int wx = 0, wy = 0;
        glfwGetWindowPos(m_window, &wx, &wy);
        glfwSetWindowPos(m_window,
                         wx + static_cast<int>(mx - m_dragStartX),
                         wy + static_cast<int>(my - m_dragStartY));
    }
}

bool VulkanGraphicsBackend::PollEvents(bool& outQuit) {
    outQuit = false;
    glfwPollEvents();
    HandleBorderlessMouseDrag();
    if (!m_window || glfwWindowShouldClose(m_window)) {
        outQuit = true;
        return false;
    }
    return true;
}

void VulkanGraphicsBackend::Show() {
    if (!m_window) return;
    glfwShowWindow(m_window);
    glfwRestoreWindow(m_window);
    glfwFocusWindow(m_window);
    m_visible = true;
}

void VulkanGraphicsBackend::HideToTray() {
    if (!m_window) return;
    glfwHideWindow(m_window);
    m_visible = false;
}

void VulkanGraphicsBackend::Minimize() {
    if (m_window) glfwIconifyWindow(m_window);
}

void VulkanGraphicsBackend::ToggleMaximize() {
    if (!m_window) return;
    if (IsMaximized()) glfwRestoreWindow(m_window);
    else               glfwMaximizeWindow(m_window);
}

void VulkanGraphicsBackend::RequestClose() {
    if (m_window) glfwSetWindowShouldClose(m_window, GLFW_TRUE);
}

bool VulkanGraphicsBackend::IsMaximized() const {
    return m_window && glfwGetWindowAttrib(m_window, GLFW_MAXIMIZED) != 0;
}

bool VulkanGraphicsBackend::IsMinimized() const {
    return m_window && glfwGetWindowAttrib(m_window, GLFW_ICONIFIED) != 0;
}

bool VulkanGraphicsBackend::IsVisible() const {
    return m_window && m_visible;
}

void VulkanGraphicsBackend::SetTitlebarDragMetrics(int heightPx, int rightButtonsWidthPx) {
    m_titlebarHeightPx = heightPx;
    m_titlebarRightButtonsPx = rightButtonsWidthPx;
}

bool VulkanGraphicsBackend::Resize(uint32_t width, uint32_t height) {
    if (!m_device || width == 0 || height == 0) return false;
    WaitIdle();
    for (auto fb : m_framebuffers) vkDestroyFramebuffer(m_device, fb, nullptr);
    m_framebuffers.clear();
    for (auto iv : m_swapViews) vkDestroyImageView(m_device, iv, nullptr);
    m_swapViews.clear();
    m_swapImages.clear();
    if (m_swapchain) { vkDestroySwapchainKHR(m_device, m_swapchain, nullptr); m_swapchain = VK_NULL_HANDLE; }
    // Keep m_renderPass alive across resize if format matches so ImGui_ImplVulkan pipeline stays valid
    VkRenderPass oldRp = m_renderPass;
    m_renderPass = VK_NULL_HANDLE;
    bool ok = CreateSwapChain(width, height, m_vsync);
    if (oldRp) vkDestroyRenderPass(m_device, oldRp, nullptr);
    if (ok && m_imguiInit) {
        ImGui_ImplVulkan_SetMinImageCount(static_cast<uint32_t>(std::max<size_t>(2, m_swapImages.size())));
    }
    return ok;
}

void VulkanGraphicsBackend::WaitForPreviewFence(const CapturedFrameView&) {
    // DMA-BUF / staging uploads synchronize on our Vulkan graphics queue prior to publishing the slot.
}

bool VulkanGraphicsBackend::BeginFrame(const float clearColor[4]) {
    if (m_deviceLost) return false;
    if (!m_swapchain) {
        int fbw = 0, fbh = 0;
        if (m_window) glfwGetFramebufferSize(m_window, &fbw, &fbh);
        if (fbw <= 0 || fbh <= 0) return false;
        if (!Resize(static_cast<uint32_t>(fbw), static_cast<uint32_t>(fbh))) return false;
    }

    vkWaitForFences(m_device, 1, &m_inFlightFences[m_frameIdx], VK_TRUE, UINT64_MAX);
    VkResult res = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX,
                                         m_imageAvailSem[m_frameIdx], VK_NULL_HANDLE, &m_currentImageIdx);
    if (res == VK_ERROR_OUT_OF_DATE_KHR) {
        int fbw = 0, fbh = 0;
        if (m_window) glfwGetFramebufferSize(m_window, &fbw, &fbh);
        if (fbw > 0 && fbh > 0) Resize(static_cast<uint32_t>(fbw), static_cast<uint32_t>(fbh));
        return false;
    }
    if (res == VK_ERROR_DEVICE_LOST) {
        m_deviceLost = true;
        return false;
    }
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) return false;

    vkResetFences(m_device, 1, &m_inFlightFences[m_frameIdx]);
    VkCommandBuffer cmd = m_cmdBufs[m_frameIdx];
    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
    vkBeginCommandBuffer(cmd, &bi);

    VkClearValue cv{};
    cv.color.float32[0] = clearColor[0];
    cv.color.float32[1] = clearColor[1];
    cv.color.float32[2] = clearColor[2];
    cv.color.float32[3] = clearColor[3];

    VkRenderPassBeginInfo rpbi{};
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = m_renderPass;
    rpbi.framebuffer = m_framebuffers[m_currentImageIdx];
    rpbi.renderArea = { {0, 0}, m_swapExtent };
    rpbi.clearValueCount = 1;
    rpbi.pClearValues = &cv;
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    m_frameStarted = true;
    return true;
}

void VulkanGraphicsBackend::RenderImGuiDrawData() {
    if (!m_frameStarted) return;
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), m_cmdBufs[m_frameIdx]);
}

bool VulkanGraphicsBackend::EndFrame(bool) {
    if (!m_frameStarted) return false;
    m_frameStarted = false;

    VkCommandBuffer cmd = m_cmdBufs[m_frameIdx];
    vkCmdEndRenderPass(cmd);
    vkEndCommandBuffer(cmd);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &m_imageAvailSem[m_frameIdx];
    si.pWaitDstStageMask = &waitStage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &m_renderDoneSem[m_frameIdx];

    VkResult res = VK_SUCCESS;
    {
        std::lock_guard<std::mutex> ql(m_queueMutex);
        res = vkQueueSubmit(m_graphicsQueue, 1, &si, m_inFlightFences[m_frameIdx]);
        if (res == VK_SUCCESS) {
            VkPresentInfoKHR pi{};
            pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            pi.waitSemaphoreCount = 1;
            pi.pWaitSemaphores = &m_renderDoneSem[m_frameIdx];
            pi.swapchainCount = 1;
            pi.pSwapchains = &m_swapchain;
            pi.pImageIndices = &m_currentImageIdx;
            res = vkQueuePresentKHR(m_graphicsQueue, &pi);
        }
    }

    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
        Resize(m_width, m_height);
    } else if (res == VK_ERROR_DEVICE_LOST) {
        m_deviceLost = true;
        return false;
    }

    m_frameIdx = (m_frameIdx + 1) % kMaxFramesInFlight;
    return true;
}

void VulkanGraphicsBackend::WaitIdle() {
    if (m_device) {
        std::lock_guard<std::mutex> ql(m_queueMutex);
        vkDeviceWaitIdle(m_device);
    }
}

bool VulkanGraphicsBackend::RecoverDevice() {
    CSLOG_WARN("Recovering Vulkan swapchain/device...");
    m_deviceLost = false;
    return Resize(m_width, m_height);
}

uint64_t VulkanGraphicsBackend::AppIconTextureId() const {
    return reinterpret_cast<uint64_t>(m_iconDesc);
}

bool VulkanGraphicsBackend::ImportDmaBufPreview(int dmabufFd, uint32_t width, uint32_t height,
                                                uint32_t stride, uint64_t drmModifier, bool isRgba,
                                                CapturedFrameView& outView) {
    if (!m_supportsDmaBuf || dmabufFd < 0 || width == 0 || height == 0 || !m_device) {
        return false;
    }

    int dupFd = dup(dmabufFd);
    if (dupFd < 0) return false;

    std::lock_guard<std::mutex> lock(m_previewMutex);
    const int writeSlot = (m_activePreviewSlot < 0) ? 0 : ((m_activePreviewSlot + 1) % kPreviewSlots);
    LinuxVulkanFrame& slot = m_previewSlots[writeSlot];

    // Release previous slot image cleanly (wait for in-flight graphics queue before freeing old DMA-BUF)
    if (slot.image || slot.imguiDesc) {
        std::lock_guard<std::mutex> ql(m_queueMutex);
        vkQueueWaitIdle(m_graphicsQueue);
    }
    if (slot.imguiDesc) { ImGui_ImplVulkan_RemoveTexture(slot.imguiDesc); slot.imguiDesc = VK_NULL_HANDLE; }
    if (slot.view)      { vkDestroyImageView(m_device, slot.view, nullptr); slot.view = VK_NULL_HANDLE; }
    if (slot.image)     { vkDestroyImage(m_device, slot.image, nullptr); slot.image = VK_NULL_HANDLE; }
    if (slot.memory)    { vkFreeMemory(m_device, slot.memory, nullptr); slot.memory = VK_NULL_HANDLE; }

    VkExternalMemoryImageCreateInfo extImg{};
    extImg.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    extImg.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

    VkSubresourceLayout planeLayout{};
    planeLayout.offset = 0;
    planeLayout.rowPitch = stride;

    VkImageDrmFormatModifierExplicitCreateInfoEXT modInfo{};
    modInfo.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT;
    modInfo.drmFormatModifier = drmModifier;
    modInfo.drmFormatModifierPlaneCount = 1;
    modInfo.pPlaneLayouts = &planeLayout;

    const bool useExplicitMod = m_supportsDrmModifier && (drmModifier != 0x00FFFFFFFFFFFFFFULL); // != DRM_FORMAT_MOD_INVALID
    if (useExplicitMod) {
        extImg.pNext = &modInfo;
    }

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.pNext = &extImg;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = isRgba ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
    ici.extent = { width, height, 1 };
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = useExplicitMod ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT : VK_IMAGE_TILING_LINEAR;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(m_device, &ici, nullptr, &slot.image) != VK_SUCCESS) {
        close(dupFd);
        return false;
    }

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(m_device, slot.image, &mr);

    VkImportMemoryFdInfoKHR importInfo{};
    importInfo.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
    importInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    importInfo.fd = dupFd;

    VkMemoryDedicatedAllocateInfo dedInfo{};
    dedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedInfo.pNext = &importInfo;
    dedInfo.image = slot.image;

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.pNext = &dedInfo;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = FindMemoryType(mr.memoryTypeBits, 0);

    if (vkAllocateMemory(m_device, &mai, nullptr, &slot.memory) != VK_SUCCESS) {
        vkDestroyImage(m_device, slot.image, nullptr);
        slot.image = VK_NULL_HANDLE;
        close(dupFd);
        return false;
    }
    // Ownership of dupFd transferred to Vulkan upon successful vkAllocateMemory
    vkBindImageMemory(m_device, slot.image, slot.memory, 0);

    VkCommandBuffer cmd = BeginOneShotCmd();
    TransitionImageLayout(cmd, slot.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    EndOneShotCmd(cmd);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = slot.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = ici.format;
    ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCreateImageView(m_device, &ivci, nullptr, &slot.view);

    slot.imguiDesc = ImGui_ImplVulkan_AddTexture(m_linearSampler, slot.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    slot.width = width;
    slot.height = height;
    slot.isDmaBuf = true;
    slot.isRgba = isRgba;
    m_activePreviewSlot = writeSlot;

    outView.gpuResource    = &slot;
    outView.imguiTextureId = reinterpret_cast<uint64_t>(slot.imguiDesc);
    outView.width          = width;
    outView.height         = height;
    outView.captureTimeNs  = MasterClock::NowNs();
    outView.frameSeq       = ++m_previewSeq;
    return true;
}

bool VulkanGraphicsBackend::UploadHostBgraPreview(const uint8_t* pixels, uint32_t width, uint32_t height,
                                                  uint32_t stride, bool isRgba, CapturedFrameView& outView) {
    if (!pixels || width == 0 || height == 0 || !m_device) return false;

    std::lock_guard<std::mutex> lock(m_previewMutex);
    const int writeSlot = (m_activePreviewSlot < 0) ? 0 : ((m_activePreviewSlot + 1) % kPreviewSlots);
    LinuxVulkanFrame& slot = m_previewSlots[writeSlot];

    const VkFormat fmt = isRgba ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
    if (slot.image == VK_NULL_HANDLE || slot.width != width || slot.height != height || slot.isDmaBuf || slot.isRgba != isRgba) {
        if (slot.image || slot.imguiDesc) {
            std::lock_guard<std::mutex> ql(m_queueMutex);
            vkQueueWaitIdle(m_graphicsQueue);
        }
        if (slot.imguiDesc) { ImGui_ImplVulkan_RemoveTexture(slot.imguiDesc); slot.imguiDesc = VK_NULL_HANDLE; }
        if (slot.view)      { vkDestroyImageView(m_device, slot.view, nullptr); slot.view = VK_NULL_HANDLE; }
        if (slot.image)     { vkDestroyImage(m_device, slot.image, nullptr); slot.image = VK_NULL_HANDLE; }
        if (slot.memory)    { vkFreeMemory(m_device, slot.memory, nullptr); slot.memory = VK_NULL_HANDLE; }

        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = fmt;
        ici.extent = { width, height, 1 };
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (vkCreateImage(m_device, &ici, nullptr, &slot.image) != VK_SUCCESS) return false;

        VkMemoryRequirements mr{};
        vkGetImageMemoryRequirements(m_device, slot.image, &mr);
        VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size,
                                  FindMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        if (vkAllocateMemory(m_device, &mai, nullptr, &slot.memory) != VK_SUCCESS) return false;
        vkBindImageMemory(m_device, slot.image, slot.memory, 0);

        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = slot.image;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = fmt;
        ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCreateImageView(m_device, &ivci, nullptr, &slot.view);

        slot.imguiDesc = ImGui_ImplVulkan_AddTexture(m_linearSampler, slot.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        slot.width = width;
        slot.height = height;
        slot.isDmaBuf = false;
        slot.isRgba = isRgba;
    }

    const size_t tightBytes = static_cast<size_t>(width) * height * 4;
    if (m_uploadStageCap < tightBytes) {
        if (m_uploadStageMapped) { vkUnmapMemory(m_device, m_uploadStageMem); m_uploadStageMapped = nullptr; }
        if (m_uploadStageBuf)    { vkDestroyBuffer(m_device, m_uploadStageBuf, nullptr); m_uploadStageBuf = VK_NULL_HANDLE; }
        if (m_uploadStageMem)    { vkFreeMemory(m_device, m_uploadStageMem, nullptr); m_uploadStageMem = VK_NULL_HANDLE; }

        VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, tightBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr };
        vkCreateBuffer(m_device, &bci, nullptr, &m_uploadStageBuf);
        VkMemoryRequirements mr{};
        vkGetBufferMemoryRequirements(m_device, m_uploadStageBuf, &mr);
        VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size,
                                  FindMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
        vkAllocateMemory(m_device, &mai, nullptr, &m_uploadStageMem);
        vkBindBufferMemory(m_device, m_uploadStageBuf, m_uploadStageMem, 0);
        vkMapMemory(m_device, m_uploadStageMem, 0, tightBytes, 0, &m_uploadStageMapped);
        m_uploadStageCap = tightBytes;
    }

    auto* dst = static_cast<uint8_t*>(m_uploadStageMapped);
    const size_t rowBytes = static_cast<size_t>(width) * 4;
    for (uint32_t y = 0; y < height; ++y) {
        std::memcpy(dst + y * rowBytes, pixels + static_cast<size_t>(y) * stride, rowBytes);
    }

    VkCommandBuffer cmd = BeginOneShotCmd();
    TransitionImageLayout(cmd, slot.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent = { width, height, 1 };
    vkCmdCopyBufferToImage(cmd, m_uploadStageBuf, slot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    TransitionImageLayout(cmd, slot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    EndOneShotCmd(cmd);

    m_activePreviewSlot = writeSlot;
    outView.gpuResource    = &slot;
    outView.imguiTextureId = reinterpret_cast<uint64_t>(slot.imguiDesc);
    outView.width          = width;
    outView.height         = height;
    outView.captureTimeNs  = MasterClock::NowNs();
    outView.frameSeq       = ++m_previewSeq;
    return true;
}

void VulkanGraphicsBackend::ReleasePreviewResources() {
    WaitIdle();
    std::lock_guard<std::mutex> lock(m_previewMutex);
    m_activePreviewSlot = -1;
    for (auto& s : m_previewSlots) {
        if (s.imguiDesc) { ImGui_ImplVulkan_RemoveTexture(s.imguiDesc); s.imguiDesc = VK_NULL_HANDLE; }
        if (s.view)      { vkDestroyImageView(m_device, s.view, nullptr); s.view = VK_NULL_HANDLE; }
        if (s.image)     { vkDestroyImage(m_device, s.image, nullptr); s.image = VK_NULL_HANDLE; }
        if (s.memory)    { vkFreeMemory(m_device, s.memory, nullptr); s.memory = VK_NULL_HANDLE; }
        s = {};
    }
    if (m_uploadStageMapped) { vkUnmapMemory(m_device, m_uploadStageMem); m_uploadStageMapped = nullptr; }
    if (m_uploadStageBuf)    { vkDestroyBuffer(m_device, m_uploadStageBuf, nullptr); m_uploadStageBuf = VK_NULL_HANDLE; }
    if (m_uploadStageMem)    { vkFreeMemory(m_device, m_uploadStageMem, nullptr); m_uploadStageMem = VK_NULL_HANDLE; }
    m_uploadStageCap = 0;
}

bool VulkanGraphicsBackend::InitColorConverter(uint32_t dstWidth, uint32_t dstHeight, void*) {
    ShutdownColorConverter();
    m_nv12Width  = std::max(64u, dstWidth & ~1u);
    m_nv12Height = std::max(64u, dstHeight & ~1u);

    const auto spv1 = GetLinuxExeDir() / "shaders" / "bgra_to_nv12.comp.spv";
    const auto spv2 = GetLinuxExeDir().parent_path() / "shaders" / "bgra_to_nv12.comp.spv";
    const auto spv3 = std::filesystem::path("/usr/share/camera-screen/shaders/bgra_to_nv12.comp.spv");
    auto spirv = LoadSpirvFile(spv1);
    if (spirv.empty()) spirv = LoadSpirvFile(spv2);
    if (spirv.empty()) spirv = LoadSpirvFile(spv3);
    if (spirv.empty()) {
        CSLOG_ERROR("Vulkan Compute Shader SPIR-V not found: %s", spv1.c_str());
        return false;
    }

    VkShaderModuleCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = spirv.size() * sizeof(uint32_t);
    smci.pCode = spirv.data();
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(m_device, &smci, nullptr, &mod) != VK_SUCCESS) return false;

    VkDescriptorSetLayoutBinding bindings[3]{};
    bindings[0] = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
    bindings[1] = { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
    bindings[2] = { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };

    VkDescriptorSetLayoutCreateInfo dslci{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 3, bindings };
    vkCreateDescriptorSetLayout(m_device, &dslci, nullptr, &m_compDescLayout);

    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(VkConvertPushConstants) };
    VkPipelineLayoutCreateInfo plci{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &m_compDescLayout, 1, &pcr };
    vkCreatePipelineLayout(m_device, &plci, nullptr, &m_compPipeLayout);

    VkComputePipelineCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = mod;
    cpci.stage.pName = "main";
    cpci.layout = m_compPipeLayout;
    VkResult pres = vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpci, nullptr, &m_compPipeline);
    vkDestroyShaderModule(m_device, mod, nullptr);
    if (pres != VK_SUCCESS) return false;

    VkDescriptorPoolSize sizes[2] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 }
    };
    VkDescriptorPoolCreateInfo dpci{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2, 2, sizes };
    vkCreateDescriptorPool(m_device, &dpci, nullptr, &m_compDescPool);

    VkDescriptorSetAllocateInfo dsai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, m_compDescPool, 1, &m_compDescLayout };
    vkAllocateDescriptorSets(m_device, &dsai, &m_compDescSet);

    auto createStorageImage = [&](uint32_t w, uint32_t h, VkFormat fmt, VkImage& img, VkDeviceMemory& mem, VkImageView& view) {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = fmt;
        ici.extent = { w, h, 1 };
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        vkCreateImage(m_device, &ici, nullptr, &img);
        VkMemoryRequirements mr{};
        vkGetImageMemoryRequirements(m_device, img, &mr);
        VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size,
                                  FindMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        vkAllocateMemory(m_device, &mai, nullptr, &mem);
        vkBindImageMemory(m_device, img, mem, 0);
        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = img;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = fmt;
        ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCreateImageView(m_device, &ivci, nullptr, &view);
    };

    createStorageImage(m_nv12Width, m_nv12Height, VK_FORMAT_R8_UNORM, m_yImage, m_yMem, m_yView);
    createStorageImage(m_nv12Width / 2, m_nv12Height / 2, VK_FORMAT_R8G8_UNORM, m_uvImage, m_uvMem, m_uvView);

    const size_t yBytes  = static_cast<size_t>(m_nv12Width) * m_nv12Height;
    const size_t uvBytes = yBytes / 2;
    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, yBytes + uvBytes,
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr };
    vkCreateBuffer(m_device, &bci, nullptr, &m_nv12ReadBuf);
    VkMemoryRequirements bmr{};
    vkGetBufferMemoryRequirements(m_device, m_nv12ReadBuf, &bmr);
    VkMemoryAllocateInfo bmai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, bmr.size,
                               FindMemoryType(bmr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    vkAllocateMemory(m_device, &bmai, nullptr, &m_nv12ReadMem);
    vkBindBufferMemory(m_device, m_nv12ReadBuf, m_nv12ReadMem, 0);
    vkMapMemory(m_device, m_nv12ReadMem, 0, yBytes + uvBytes, 0, reinterpret_cast<void**>(&m_nv12ReadMapped));

    VkCommandPoolCreateInfo cmdPci{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, m_queueFamily };
    vkCreateCommandPool(m_device, &cmdPci, nullptr, &m_compCmdPool);
    VkCommandBufferAllocateInfo cbai{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, m_compCmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    vkAllocateCommandBuffers(m_device, &cbai, &m_compCmdBuf);
    VkFenceCreateInfo fci{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0 };
    vkCreateFence(m_device, &fci, nullptr, &m_compFence);

    CSLOG_INFO("Vulkan Compute BGRA->NV12 pipeline ready (%ux%u)", m_nv12Width, m_nv12Height);
    return true;
}

bool VulkanGraphicsBackend::ConvertFrameToNv12(const CapturedFrameView& srcFrame,
                                               const CropUvRect& crop,
                                               ConvertedNv12Frame& outNv12) {
    if (!m_compPipeline || !srcFrame.gpuResource || !m_nv12ReadMapped) return false;
    auto* frame = static_cast<LinuxVulkanFrame*>(srcFrame.gpuResource);
    if (!frame->view) return false;

    VkDescriptorImageInfo srcInfo{ m_linearSampler, frame->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo yInfo  { VK_NULL_HANDLE, m_yView,  VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorImageInfo uvInfo { VK_NULL_HANDLE, m_uvView, VK_IMAGE_LAYOUT_GENERAL };

    VkWriteDescriptorSet writes[3]{};
    writes[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_compDescSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &srcInfo, nullptr, nullptr };
    writes[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_compDescSet, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &yInfo, nullptr, nullptr };
    writes[2] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_compDescSet, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &uvInfo, nullptr, nullptr };
    vkUpdateDescriptorSets(m_device, 3, writes, 0, nullptr);

    vkResetCommandBuffer(m_compCmdBuf, 0);
    VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
    vkBeginCommandBuffer(m_compCmdBuf, &bi);

    TransitionImageLayout(m_compCmdBuf, m_yImage,  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    TransitionImageLayout(m_compCmdBuf, m_uvImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

    vkCmdBindPipeline(m_compCmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, m_compPipeline);
    vkCmdBindDescriptorSets(m_compCmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, m_compPipeLayout, 0, 1, &m_compDescSet, 0, nullptr);

    VkConvertPushConstants pc{};
    pc.uvOffsetX = crop.u0;
    pc.uvOffsetY = crop.v0;
    pc.uvScaleX  = crop.uSize;
    pc.uvScaleY  = crop.vSize;
    pc.dstWidth  = m_nv12Width;
    pc.dstHeight = m_nv12Height;
    pc.swapRB    = 0;
    vkCmdPushConstants(m_compCmdBuf, m_compPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);

    vkCmdDispatch(m_compCmdBuf, ((m_nv12Width / 2u) + 7u) / 8u, ((m_nv12Height / 2u) + 7u) / 8u, 1);

    TransitionImageLayout(m_compCmdBuf, m_yImage,  VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    TransitionImageLayout(m_compCmdBuf, m_uvImage, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkBufferImageCopy yCopy{};
    yCopy.bufferOffset = 0;
    yCopy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    yCopy.imageExtent = { m_nv12Width, m_nv12Height, 1 };
    vkCmdCopyImageToBuffer(m_compCmdBuf, m_yImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_nv12ReadBuf, 1, &yCopy);

    const size_t yBytes = static_cast<size_t>(m_nv12Width) * m_nv12Height;
    VkBufferImageCopy uvCopy{};
    uvCopy.bufferOffset = yBytes;
    uvCopy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    uvCopy.imageExtent = { m_nv12Width / 2, m_nv12Height / 2, 1 };
    vkCmdCopyImageToBuffer(m_compCmdBuf, m_uvImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_nv12ReadBuf, 1, &uvCopy);

    vkEndCommandBuffer(m_compCmdBuf);

    VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &m_compCmdBuf, 0, nullptr };
    {
        std::lock_guard<std::mutex> ql(m_queueMutex);
        vkResetFences(m_device, 1, &m_compFence);
        vkQueueSubmit(m_graphicsQueue, 1, &si, m_compFence);
    }
    vkWaitForFences(m_device, 1, &m_compFence, VK_TRUE, 2000000000ULL);

    outNv12.width       = m_nv12Width;
    outNv12.height      = m_nv12Height;
    outNv12.yPlaneData  = m_nv12ReadMapped;
    outNv12.yStride     = m_nv12Width;
    outNv12.uvPlaneData = m_nv12ReadMapped + yBytes;
    outNv12.uvStride    = m_nv12Width;
    return true;
}

void VulkanGraphicsBackend::ShutdownColorConverter() {
    if (!m_device) return;
    WaitIdle();
    if (m_compFence)      { vkDestroyFence(m_device, m_compFence, nullptr); m_compFence = VK_NULL_HANDLE; }
    if (m_compCmdPool)    { vkDestroyCommandPool(m_device, m_compCmdPool, nullptr); m_compCmdPool = VK_NULL_HANDLE; }
    if (m_nv12ReadMapped) { vkUnmapMemory(m_device, m_nv12ReadMem); m_nv12ReadMapped = nullptr; }
    if (m_nv12ReadBuf)    { vkDestroyBuffer(m_device, m_nv12ReadBuf, nullptr); m_nv12ReadBuf = VK_NULL_HANDLE; }
    if (m_nv12ReadMem)    { vkFreeMemory(m_device, m_nv12ReadMem, nullptr); m_nv12ReadMem = VK_NULL_HANDLE; }
    if (m_yView)          { vkDestroyImageView(m_device, m_yView, nullptr); m_yView = VK_NULL_HANDLE; }
    if (m_yImage)         { vkDestroyImage(m_device, m_yImage, nullptr); m_yImage = VK_NULL_HANDLE; }
    if (m_yMem)           { vkFreeMemory(m_device, m_yMem, nullptr); m_yMem = VK_NULL_HANDLE; }
    if (m_uvView)         { vkDestroyImageView(m_device, m_uvView, nullptr); m_uvView = VK_NULL_HANDLE; }
    if (m_uvImage)        { vkDestroyImage(m_device, m_uvImage, nullptr); m_uvImage = VK_NULL_HANDLE; }
    if (m_uvMem)          { vkFreeMemory(m_device, m_uvMem, nullptr); m_uvMem = VK_NULL_HANDLE; }
    if (m_compPipeline)   { vkDestroyPipeline(m_device, m_compPipeline, nullptr); m_compPipeline = VK_NULL_HANDLE; }
    if (m_compPipeLayout) { vkDestroyPipelineLayout(m_device, m_compPipeLayout, nullptr); m_compPipeLayout = VK_NULL_HANDLE; }
    if (m_compDescPool)   { vkDestroyDescriptorPool(m_device, m_compDescPool, nullptr); m_compDescPool = VK_NULL_HANDLE; }
    if (m_compDescLayout) { vkDestroyDescriptorSetLayout(m_device, m_compDescLayout, nullptr); m_compDescLayout = VK_NULL_HANDLE; }
}

GpuVideoCapabilities VulkanGraphicsBackend::ProbeVideoCapabilities() {
    GpuVideoCapabilities caps{};
    caps.supportsVaapi       = (avcodec_find_encoder_by_name("h264_vaapi") != nullptr) && ProbeFfmpegHwDevice(AV_HWDEVICE_TYPE_VAAPI);
    caps.supportsNvenc       = (avcodec_find_encoder_by_name("h264_nvenc") != nullptr) && ProbeFfmpegHwDevice(AV_HWDEVICE_TYPE_CUDA);
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(56, 39, 100)
    caps.supportsVulkanVideo = (avcodec_find_encoder_by_name("h264_vulkan") != nullptr) && ProbeFfmpegHwDevice(AV_HWDEVICE_TYPE_VULKAN);
#endif

    if (caps.supportsNvenc) {
        caps.hwH264 = true;
        caps.h264EncoderName = "h264_nvenc (NVENC)";
        caps.hwHevc = avcodec_find_encoder_by_name("hevc_nvenc") != nullptr;
        caps.hevcEncoderName = caps.hwHevc ? "hevc_nvenc (NVENC)" : "HEVC недоступен";
        caps.apiSummary = "Vulkan + NVENC";
    } else if (caps.supportsVaapi) {
        caps.hwH264 = true;
        caps.h264EncoderName = "h264_vaapi (VA-API)";
        caps.hwHevc = avcodec_find_encoder_by_name("hevc_vaapi") != nullptr;
        caps.hevcEncoderName = caps.hwHevc ? "hevc_vaapi (VA-API)" : "HEVC недоступен";
        caps.apiSummary = "Vulkan + VA-API";
    } else if (caps.supportsVulkanVideo) {
        caps.hwH264 = true;
        caps.h264EncoderName = "h264_vulkan (Vulkan Video)";
        caps.hwHevc = avcodec_find_encoder_by_name("hevc_vulkan") != nullptr;
        caps.hevcEncoderName = caps.hwHevc ? "hevc_vulkan (Vulkan Video)" : "HEVC недоступен";
        caps.apiSummary = "Vulkan Video";
    } else {
        caps.h264EncoderName = "libx264 (CPU fallback)";
        caps.hevcEncoderName = "libx265 (CPU fallback)";
        caps.apiSummary = "Vulkan + Software Fallback";
    }

    CSLOG_INFO("Linux GPU Encoders: VA-API=%d NVENC=%d VulkanVideo=%d (%s)",
              caps.supportsVaapi ? 1 : 0, caps.supportsNvenc ? 1 : 0,
              caps.supportsVulkanVideo ? 1 : 0, caps.h264EncoderName.c_str());
    return caps;
}

TelemetrySnapshot VulkanGraphicsBackend::QueryTelemetry() const {
    TelemetrySnapshot s;
    s.gpuLoadPercent = m_gpuLoad.load(std::memory_order_relaxed);
    s.cpuLoadPercent = m_cpuLoad.load(std::memory_order_relaxed);
    s.vramUsedMB     = m_vramUsedMB.load(std::memory_order_relaxed);
    s.vramBudgetMB   = m_vramBudgetMB.load(std::memory_order_relaxed);
    return s;
}

void VulkanGraphicsBackend::TelemetryWorker() {
    while (m_teleRunning.load(std::memory_order_acquire)) {
        for (int i = 0; i < 10 && m_teleRunning.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!m_teleRunning.load(std::memory_order_acquire)) break;

        // 1. AMD/Intel Linux DRM sysfs gpu_busy_percent
        for (int card = 0; card < 4; ++card) {
            std::string p = "/sys/class/drm/card" + std::to_string(card) + "/device/gpu_busy_percent";
            std::ifstream f(p);
            int pct = 0;
            if (f >> pct) {
                m_gpuLoad.store(static_cast<float>(std::clamp(pct, 0, 100)), std::memory_order_relaxed);
                break;
            }
        }

        // 2. Vulkan VK_EXT_memory_budget VRAM telemetry
        if (m_physDevice && m_supportsMemBudget) {
            VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{};
            budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
            VkPhysicalDeviceMemoryProperties2 props2{};
            props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
            props2.pNext = &budget;
            vkGetPhysicalDeviceMemoryProperties2(m_physDevice, &props2);

            uint64_t used = 0, total = 0;
            for (uint32_t i = 0; i < props2.memoryProperties.memoryHeapCount; ++i) {
                if (props2.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                    used  += budget.heapUsage[i];
                    total += budget.heapBudget[i];
                }
            }
            m_vramUsedMB.store(used / (1024 * 1024), std::memory_order_relaxed);
            m_vramBudgetMB.store(total / (1024 * 1024), std::memory_order_relaxed);
        }
    }
}

bool VulkanGraphicsBackend::SaveBackbufferBmp(const std::filesystem::path& path) {
    if (!m_device || m_swapImages.empty() || m_width == 0 || m_height == 0) return false;
    WaitIdle();

    const size_t imgBytes = static_cast<size_t>(m_width) * m_height * 4;
    VkBuffer rbBuf = VK_NULL_HANDLE;
    VkDeviceMemory rbMem = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, imgBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr };
    if (vkCreateBuffer(m_device, &bci, nullptr, &rbBuf) != VK_SUCCESS) return false;

    VkMemoryRequirements mr{};
    vkGetBufferMemoryRequirements(m_device, rbBuf, &mr);
    VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size,
                              FindMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    vkAllocateMemory(m_device, &mai, nullptr, &rbMem);
    vkBindBufferMemory(m_device, rbBuf, rbMem, 0);

    VkImage srcImg = m_swapImages[m_currentImageIdx];
    VkCommandBuffer cmd = BeginOneShotCmd();
    TransitionImageLayout(cmd, srcImg, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent = { m_width, m_height, 1 };
    vkCmdCopyImageToBuffer(cmd, srcImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbBuf, 1, &region);
    TransitionImageLayout(cmd, srcImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    EndOneShotCmd(cmd);

    const uint8_t* mapped = nullptr;
    vkMapMemory(m_device, rbMem, 0, imgBytes, 0, reinterpret_cast<void**>(const_cast<uint8_t**>(&mapped)));

    const uint32_t bmpRow = (m_width * 3u + 3u) & ~3u;
    const uint32_t dataSz = bmpRow * m_height;
    uint8_t hdr[54]{};
    hdr[0] = 'B'; hdr[1] = 'M';
    uint32_t fileSz = 54 + dataSz;
    std::memcpy(hdr + 2, &fileSz, 4);
    uint32_t off = 54;
    std::memcpy(hdr + 10, &off, 4);
    uint32_t ihSz = 40;
    std::memcpy(hdr + 14, &ihSz, 4);
    std::memcpy(hdr + 18, &m_width, 4);
    std::memcpy(hdr + 22, &m_height, 4);
    uint16_t planes = 1, bpp = 24;
    std::memcpy(hdr + 26, &planes, 2);
    std::memcpy(hdr + 28, &bpp, 2);
    std::memcpy(hdr + 34, &dataSz, 4);

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    bool ok = ofs.is_open();
    if (ok) {
        ofs.write(reinterpret_cast<const char*>(hdr), 54);
        std::vector<uint8_t> row(bmpRow, 0);
        const bool isBgra = (m_swapFormat == VK_FORMAT_B8G8R8A8_UNORM || m_swapFormat == VK_FORMAT_B8G8R8A8_SRGB);
        for (int y = static_cast<int>(m_height) - 1; y >= 0; --y) {
            const uint8_t* src = mapped + static_cast<size_t>(y) * m_width * 4;
            for (uint32_t x = 0; x < m_width; ++x) {
                row[x * 3 + 0] = isBgra ? src[x * 4 + 0] : src[x * 4 + 2];
                row[x * 3 + 1] = src[x * 4 + 1];
                row[x * 3 + 2] = isBgra ? src[x * 4 + 2] : src[x * 4 + 0];
            }
            ofs.write(reinterpret_cast<const char*>(row.data()), bmpRow);
        }
        ok = ofs.good();
    }

    vkUnmapMemory(m_device, rbMem);
    vkDestroyBuffer(m_device, rbBuf, nullptr);
    vkFreeMemory(m_device, rbMem, nullptr);
    return ok;
}

void VulkanGraphicsBackend::Shutdown() {
    m_teleRunning.store(false, std::memory_order_release);
    if (m_teleThread.joinable()) m_teleThread.join();

    ClearBackgroundImage();
    ShutdownColorConverter();
    ReleasePreviewResources();
    ShutdownImGuiBackend();

    if (m_device) {
        WaitIdle();
        if (m_iconView)  { vkDestroyImageView(m_device, m_iconView, nullptr); m_iconView = VK_NULL_HANDLE; }
        if (m_iconImage) { vkDestroyImage(m_device, m_iconImage, nullptr); m_iconImage = VK_NULL_HANDLE; }
        if (m_iconMem)   { vkFreeMemory(m_device, m_iconMem, nullptr); m_iconMem = VK_NULL_HANDLE; }
        for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            if (m_imageAvailSem[i]) { vkDestroySemaphore(m_device, m_imageAvailSem[i], nullptr); m_imageAvailSem[i] = VK_NULL_HANDLE; }
            if (m_renderDoneSem[i]) { vkDestroySemaphore(m_device, m_renderDoneSem[i], nullptr); m_renderDoneSem[i] = VK_NULL_HANDLE; }
            if (m_inFlightFences[i]){ vkDestroyFence(m_device, m_inFlightFences[i], nullptr); m_inFlightFences[i] = VK_NULL_HANDLE; }
        }
        DestroySwapChain();
        if (m_linearSampler) { vkDestroySampler(m_device, m_linearSampler, nullptr); m_linearSampler = VK_NULL_HANDLE; }
        if (m_imguiDescPool) { vkDestroyDescriptorPool(m_device, m_imguiDescPool, nullptr); m_imguiDescPool = VK_NULL_HANDLE; }
        if (m_cmdPool)       { vkDestroyCommandPool(m_device, m_cmdPool, nullptr); m_cmdPool = VK_NULL_HANDLE; }
        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }
    if (m_surface)  { vkDestroySurfaceKHR(m_instance, m_surface, nullptr); m_surface = VK_NULL_HANDLE; }
    if (m_instance) { vkDestroyInstance(m_instance, nullptr); m_instance = VK_NULL_HANDLE; }
    if (m_window)   { glfwDestroyWindow(m_window); m_window = nullptr; glfwTerminate(); }
}

void VulkanGraphicsBackend::ClearBackgroundImage() {
    if (m_device) WaitIdle();
    if (m_bgDesc && m_imguiInit) {
        ImGui_ImplVulkan_RemoveTexture(m_bgDesc);
    }
    m_bgDesc = VK_NULL_HANDLE;
    if (m_device) {
        if (m_bgView)  { vkDestroyImageView(m_device, m_bgView, nullptr); m_bgView = VK_NULL_HANDLE; }
        if (m_bgImage) { vkDestroyImage(m_device, m_bgImage, nullptr); m_bgImage = VK_NULL_HANDLE; }
        if (m_bgMem)   { vkFreeMemory(m_device, m_bgMem, nullptr); m_bgMem = VK_NULL_HANDLE; }
    }
    m_bgSrcRgba.clear();
    m_bgWidth = 0;
    m_bgHeight = 0;
}

bool VulkanGraphicsBackend::UploadBgRgbaToGpu(const uint8_t* rgba, uint32_t w, uint32_t h) {
    if (!m_device || !rgba || w == 0 || h == 0) return false;
    WaitIdle();
    if (m_bgDesc && m_imguiInit) {
        ImGui_ImplVulkan_RemoveTexture(m_bgDesc);
        m_bgDesc = VK_NULL_HANDLE;
    }
    if (m_bgView)  { vkDestroyImageView(m_device, m_bgView, nullptr); m_bgView = VK_NULL_HANDLE; }
    if (m_bgImage) { vkDestroyImage(m_device, m_bgImage, nullptr); m_bgImage = VK_NULL_HANDLE; }
    if (m_bgMem)   { vkFreeMemory(m_device, m_bgMem, nullptr); m_bgMem = VK_NULL_HANDLE; }

    const VkDeviceSize byteSize = static_cast<VkDeviceSize>(w) * h * 4;
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = { w, h, 1 };
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(m_device, &ici, nullptr, &m_bgImage) != VK_SUCCESS) return false;

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(m_device, m_bgImage, &mr);
    VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size,
                              FindMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    if (vkAllocateMemory(m_device, &mai, nullptr, &m_bgMem) != VK_SUCCESS) return false;
    vkBindImageMemory(m_device, m_bgImage, m_bgMem, 0);

    VkBuffer stageBuf = VK_NULL_HANDLE;
    VkDeviceMemory stageMem = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, byteSize,
                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr };
    vkCreateBuffer(m_device, &bci, nullptr, &stageBuf);
    VkMemoryRequirements bmr{};
    vkGetBufferMemoryRequirements(m_device, stageBuf, &bmr);
    VkMemoryAllocateInfo bmai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, bmr.size,
                               FindMemoryType(bmr.memoryTypeBits,
                                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    vkAllocateMemory(m_device, &bmai, nullptr, &stageMem);
    vkBindBufferMemory(m_device, stageBuf, stageMem, 0);

    void* dst = nullptr;
    vkMapMemory(m_device, stageMem, 0, byteSize, 0, &dst);
    std::memcpy(dst, rgba, static_cast<size_t>(byteSize));
    vkUnmapMemory(m_device, stageMem);

    VkCommandBuffer cmd = BeginOneShotCmd();
    TransitionImageLayout(cmd, m_bgImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent = { w, h, 1 };
    vkCmdCopyBufferToImage(cmd, stageBuf, m_bgImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    TransitionImageLayout(cmd, m_bgImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    EndOneShotCmd(cmd);

    vkDestroyBuffer(m_device, stageBuf, nullptr);
    vkFreeMemory(m_device, stageMem, nullptr);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = m_bgImage;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCreateImageView(m_device, &ivci, nullptr, &m_bgView);

    if (m_imguiInit) {
        m_bgDesc = ImGui_ImplVulkan_AddTexture(m_linearSampler, m_bgView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    return m_bgDesc != VK_NULL_HANDLE;
}

bool VulkanGraphicsBackend::LoadBackgroundImage(const std::filesystem::path& path, float blurAmount) {
    RgbaImage img{};
    if (!LoadImageRgba(path, img, 2560)) return false;
    ClearBackgroundImage();
    m_bgWidth   = img.width;
    m_bgHeight  = img.height;
    m_bgSrcRgba = std::move(img.pixels);
    UpdateBackgroundBlur(blurAmount);
    return m_bgDesc != VK_NULL_HANDLE;
}

void VulkanGraphicsBackend::UpdateBackgroundBlur(float blurAmount) {
    if (m_bgSrcRgba.empty() || m_bgWidth == 0 || m_bgHeight == 0) return;
    if (blurAmount <= 0.005f) {
        UploadBgRgbaToGpu(m_bgSrcRgba.data(), m_bgWidth, m_bgHeight);
        return;
    }
    // Fast separable 2-pass box/Gaussian blur approximation cached into GPU VkImage
    const int radius = std::clamp(static_cast<int>(blurAmount * 18.0f), 1, 18);
    const int w = static_cast<int>(m_bgWidth);
    const int h = static_cast<int>(m_bgHeight);
    std::vector<uint8_t> tmp(m_bgSrcRgba.size());
    std::vector<uint8_t> out(m_bgSrcRgba.size());

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int r = 0, g = 0, b = 0, cnt = 0;
            const int x0 = std::max(0, x - radius);
            const int x1 = std::min(w - 1, x + radius);
            for (int k = x0; k <= x1; ++k) {
                const size_t idx = (static_cast<size_t>(y) * w + k) * 4;
                r += m_bgSrcRgba[idx + 0];
                g += m_bgSrcRgba[idx + 1];
                b += m_bgSrcRgba[idx + 2];
                ++cnt;
            }
            const size_t dst = (static_cast<size_t>(y) * w + x) * 4;
            tmp[dst + 0] = static_cast<uint8_t>(r / cnt);
            tmp[dst + 1] = static_cast<uint8_t>(g / cnt);
            tmp[dst + 2] = static_cast<uint8_t>(b / cnt);
            tmp[dst + 3] = 255;
        }
    }
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int r = 0, g = 0, b = 0, cnt = 0;
            const int y0 = std::max(0, y - radius);
            const int y1 = std::min(h - 1, y + radius);
            for (int k = y0; k <= y1; ++k) {
                const size_t idx = (static_cast<size_t>(k) * w + x) * 4;
                r += tmp[idx + 0];
                g += tmp[idx + 1];
                b += tmp[idx + 2];
                ++cnt;
            }
            const size_t dst = (static_cast<size_t>(y) * w + x) * 4;
            out[dst + 0] = static_cast<uint8_t>(r / cnt);
            out[dst + 1] = static_cast<uint8_t>(g / cnt);
            out[dst + 2] = static_cast<uint8_t>(b / cnt);
            out[dst + 3] = 255;
        }
    }
    UploadBgRgbaToGpu(out.data(), m_bgWidth, m_bgHeight);
}

} // namespace camscreen
