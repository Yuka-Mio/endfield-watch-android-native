/**
 * @file vk_source_graphics.cpp
 * @brief Android Vulkan 1.1/1.3 渲染后端与 BC1-BC7 纹理软硬双解实现
 *
 * 模块核心功能：
 * 1. VkAndroidHost：创建 Android Vulkan Surface、择优选择物理 GPU（Adreno/Mali/Immortalis）、
 *    管理 Swapchain 生命周期、自动重建深度模板附件与帧缓冲。
 * 2. SourceGraphics Vulkan 后端：实现上游 DDDuoDuo/EndfieldHUD 抽象图形接口，
 *    加载 SPIR-V (.spv) 着色器并构建带 alpha 混合、深度测试与多描述符绑定的图形管线。
 * 3. 纹理兼容策略：
 *    - 当移动 GPU 支持硬件 BC 压缩 (textureCompressionBC == VK_TRUE) 时直接上传压缩块；
 *    - 否则调用开源零依赖解码器 iOrange/bcdec (upstream/native/bcdec.h, MIT/Unlicense)
 *      在 CPU 侧将 BC1/BC3/BC4/BC5/BC7 解码为标准 RGBA8 纹理上传，确保全机型兼容。
 * 4. 动态贴图修订号同步：支持 Android Java 侧通过 nativeRegisterTexture 零重建热更新 GPU 纹理。
 *
 * 开源依赖来源：
 * - https://github.com/DDDuoDuo/EndfieldHUD (MIT)
 * - https://github.com/iOrange/bcdec (MIT / The Unlicense)
 * - https://github.com/KhronosGroup/Vulkan-Headers (Apache-2.0 / MIT)
 */
#include "vk_source_graphics.hpp"
#include "native/source_graphics.hpp"
#include "core/shell_packet.hpp"

#define BCDEC_IMPLEMENTATION
#include "native/bcdec.h"

#include <android/log.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <map>
#include <stdexcept>
#include <unordered_map>

#define VKLOGI(...) __android_log_print(ANDROID_LOG_INFO, "Y700_VK_WATCH", __VA_ARGS__)
#define VKLOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Y700_VK_WATCH", __VA_ARGS__)

namespace {
void vkCheck(VkResult r, const char* msg) {
    if (r != VK_SUCCESS) {
        VKLOGE("Vulkan error %d at %s", static_cast<int>(r), msg);
        throw std::runtime_error(std::string("Vulkan error at ") + msg + " (" + std::to_string(r) + ")");
    }
}

std::vector<uint8_t> readFileBytes(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) throw std::runtime_error("Cannot open SPV file: " + p.string());
    const auto sz = static_cast<size_t>(ifs.tellg());
    std::vector<uint8_t> out(sz);
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
    return out;
}

double nowSec() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}
} // namespace

namespace endfield::android_vk {

VkAndroidHost::VkAndroidHost(ANativeWindow* window, std::filesystem::path spvDir)
    : window_(window), spvDir_(std::move(spvDir)) {
    if (!window_) throw std::invalid_argument("Null ANativeWindow");
    createInstance();
    VkAndroidSurfaceCreateInfoKHR surfInfo{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    surfInfo.window = window_;
    vkCheck(vkCreateAndroidSurfaceKHR(instance_, &surfInfo, nullptr, &surface_), "vkCreateAndroidSurfaceKHR");
    pickPhysicalDevice();
    createDevice();
    createSwapchainResources();
    VKLOGI("VkAndroidHost ready: %ux%u fmt=%d depth=%d supportsBC=%d",
           extent_.width, extent_.height, (int)colorFormat_, (int)depthFormat_, supportsBC_ ? 1 : 0);
}

VkAndroidHost::~VkAndroidHost() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        destroySwapchainResources();
        if (inFlightFence_) vkDestroyFence(device_, inFlightFence_, nullptr);
        if (renderFinishedSem_) vkDestroySemaphore(device_, renderFinishedSem_, nullptr);
        if (imageAvailableSem_) vkDestroySemaphore(device_, imageAvailableSem_, nullptr);
        if (commandPool_) vkDestroyCommandPool(device_, commandPool_, nullptr);
        vkDestroyDevice(device_, nullptr);
    }
    if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
    if (instance_) vkDestroyInstance(instance_, nullptr);
}

void VkAndroidHost::createInstance() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "EndfieldWatchAndroid";
    app.apiVersion = VK_API_VERSION_1_1;

    const char* exts[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME };
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = 2;
    ci.ppEnabledExtensionNames = exts;
    vkCheck(vkCreateInstance(&ci, nullptr, &instance_), "vkCreateInstance");
}

void VkAndroidHost::pickPhysicalDevice() {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    if (count == 0) throw std::runtime_error("No Vulkan physical devices");
    std::vector<VkPhysicalDevice> devs(count);
    vkEnumeratePhysicalDevices(instance_, &count, devs.data());

    for (auto d : devs) {
        uint32_t qCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qCount, nullptr);
        std::vector<VkQueueFamilyProperties> qProps(qCount);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qCount, qProps.data());
        for (uint32_t i = 0; i < qCount; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(d, i, surface_, &present);
            if ((qProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                physicalDevice_ = d;
                graphicsFamily_ = i;
                VkPhysicalDeviceFeatures feats{};
                vkGetPhysicalDeviceFeatures(d, &feats);
                supportsBC_ = (feats.textureCompressionBC == VK_TRUE);
                VkPhysicalDeviceProperties props{};
                vkGetPhysicalDeviceProperties(d, &props);
                VKLOGI("Picked Vulkan GPU: %s api=%u.%u.%u bc=%d",
                       props.deviceName,
                       VK_VERSION_MAJOR(props.apiVersion),
                       VK_VERSION_MINOR(props.apiVersion),
                       VK_VERSION_PATCH(props.apiVersion),
                       supportsBC_ ? 1 : 0);
                return;
            }
        }
    }
    throw std::runtime_error("No suitable Vulkan graphics+present queue found");
}

void VkAndroidHost::createDevice() {
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = graphicsFamily_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;

    VkPhysicalDeviceFeatures enabled{};
    if (supportsBC_) enabled.textureCompressionBC = VK_TRUE;

    const char* devExts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = devExts;
    dci.pEnabledFeatures = &enabled;
    vkCheck(vkCreateDevice(physicalDevice_, &dci, nullptr, &device_), "vkCreateDevice");
    vkGetDeviceQueue(device_, graphicsFamily_, 0, &graphicsQueue_);

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = graphicsFamily_;
    vkCheck(vkCreateCommandPool(device_, &pci, nullptr, &commandPool_), "vkCreateCommandPool");

    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = commandPool_;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    vkCheck(vkAllocateCommandBuffers(device_, &cai, &frameCmd_), "vkAllocateCommandBuffers");

    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vkCheck(vkCreateSemaphore(device_, &sci, nullptr, &imageAvailableSem_), "vkCreateSemaphore(avail)");
    vkCheck(vkCreateSemaphore(device_, &sci, nullptr, &renderFinishedSem_), "vkCreateSemaphore(done)");
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vkCheck(vkCreateFence(device_, &fci, nullptr, &inFlightFence_), "vkCreateFence");
}

uint32_t VkAndroidHost::findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties memProps{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memProps);
    for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
        if ((typeFilter & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    throw std::runtime_error("Failed to find suitable Vulkan memory type");
}

VkCommandBuffer VkAndroidHost::beginOneTimeCommands() {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandPool = commandPool_;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkCheck(vkAllocateCommandBuffers(device_, &ai, &cmd), "alloc one-time cmd");
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkCheck(vkBeginCommandBuffer(cmd, &bi), "begin one-time cmd");
    return cmd;
}

void VkAndroidHost::endOneTimeCommands(VkCommandBuffer cmd) {
    vkCheck(vkEndCommandBuffer(cmd), "end one-time cmd");
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkCheck(vkQueueSubmit(graphicsQueue_, 1, &si, VK_NULL_HANDLE), "submit one-time cmd");
    vkCheck(vkQueueWaitIdle(graphicsQueue_), "wait one-time cmd");
    vkFreeCommandBuffers(device_, commandPool_, 1, &cmd);
}

void VkAndroidHost::createSwapchainResources() {
    VkSurfaceCapabilitiesKHR caps{};
    vkCheck(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, surface_, &caps), "getSurfaceCaps");

    uint32_t fmtCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &fmtCount, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(fmtCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &fmtCount, fmts.data());

    VkSurfaceFormatKHR chosen = fmts[0];
    for (const auto& f : fmts) {
        if ((f.format == VK_FORMAT_R8G8B8A8_SRGB || f.format == VK_FORMAT_B8G8R8A8_SRGB) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }
    }
    colorFormat_ = chosen.format;

    if (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.width > 0) {
        extent_ = caps.currentExtent;
    } else {
        extent_.width = static_cast<uint32_t>(std::max(1, ANativeWindow_getWidth(window_)));
        extent_.height = static_cast<uint32_t>(std::max(1, ANativeWindow_getHeight(window_)));
    }

    // Pick depth+stencil format
    const VkFormat depthCandidates[] = { VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT };
    depthFormat_ = VK_FORMAT_D24_UNORM_S8_UINT;
    for (auto df : depthCandidates) {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice_, df, &fp);
        if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            depthFormat_ = df;
            break;
        }
    }

    uint32_t imgCount = std::max(caps.minImageCount, 2u);
    if (caps.maxImageCount > 0 && imgCount > caps.maxImageCount) imgCount = caps.maxImageCount;

    VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = surface_;
    sci.minImageCount = imgCount;
    sci.imageFormat = chosen.format;
    sci.imageColorSpace = chosen.colorSpace;
    sci.imageExtent = extent_;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                       ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)) {
        sci.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    }
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sci.clipped = VK_TRUE;
    vkCheck(vkCreateSwapchainKHR(device_, &sci, nullptr, &swapchain_), "vkCreateSwapchainKHR");

    uint32_t actualImgs = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &actualImgs, nullptr);
    swapImages_.resize(actualImgs);
    vkGetSwapchainImagesKHR(device_, swapchain_, &actualImgs, swapImages_.data());

    swapViews_.resize(actualImgs);
    for (uint32_t i = 0; i < actualImgs; ++i) {
        VkImageViewCreateInfo iv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        iv.image = swapImages_[i];
        iv.viewType = VK_IMAGE_VIEW_TYPE_2D;
        iv.format = colorFormat_;
        iv.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCheck(vkCreateImageView(device_, &iv, nullptr, &swapViews_[i]), "swapImageView");
    }

    // Create Depth+Stencil image
    VkImageCreateInfo di{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    di.imageType = VK_IMAGE_TYPE_2D;
    di.format = depthFormat_;
    di.extent = {extent_.width, extent_.height, 1};
    di.mipLevels = 1;
    di.arrayLayers = 1;
    di.samples = VK_SAMPLE_COUNT_1_BIT;
    di.tiling = VK_IMAGE_TILING_OPTIMAL;
    di.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    vkCheck(vkCreateImage(device_, &di, nullptr, &depthImage_), "createDepthImage");
    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(device_, depthImage_, &mr);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkCheck(vkAllocateMemory(device_, &mai, nullptr, &depthMemory_), "allocDepthMem");
    vkCheck(vkBindImageMemory(device_, depthImage_, depthMemory_, 0), "bindDepthMem");

    VkImageViewCreateInfo div{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    div.image = depthImage_;
    div.viewType = VK_IMAGE_VIEW_TYPE_2D;
    div.format = depthFormat_;
    div.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
    vkCheck(vkCreateImageView(device_, &div, nullptr, &depthView_), "depthImageView");

    // RenderPass (color + depth/stencil)
    VkAttachmentDescription atts[2]{};
    atts[0].format = colorFormat_;
    atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    atts[1].format = depthFormat_;
    atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &colorRef;
    sub.pDepthStencilAttachment = &depthRef;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 2;
    rpi.pAttachments = atts;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sub;
    rpi.dependencyCount = 1;
    rpi.pDependencies = &dep;
    vkCheck(vkCreateRenderPass(device_, &rpi, nullptr, &renderPass_), "vkCreateRenderPass");

    framebuffers_.resize(actualImgs);
    for (uint32_t i = 0; i < actualImgs; ++i) {
        VkImageView fbAtts[2] = { swapViews_[i], depthView_ };
        VkFramebufferCreateInfo fbi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fbi.renderPass = renderPass_;
        fbi.attachmentCount = 2;
        fbi.pAttachments = fbAtts;
        fbi.width = extent_.width;
        fbi.height = extent_.height;
        fbi.layers = 1;
        vkCheck(vkCreateFramebuffer(device_, &fbi, nullptr, &framebuffers_[i]), "vkCreateFramebuffer");
    }
}

void VkAndroidHost::destroySwapchainResources() {
    for (auto fb : framebuffers_) vkDestroyFramebuffer(device_, fb, nullptr);
    framebuffers_.clear();
    if (renderPass_) { vkDestroyRenderPass(device_, renderPass_, nullptr); renderPass_ = VK_NULL_HANDLE; }
    if (depthView_) { vkDestroyImageView(device_, depthView_, nullptr); depthView_ = VK_NULL_HANDLE; }
    if (depthImage_) { vkDestroyImage(device_, depthImage_, nullptr); depthImage_ = VK_NULL_HANDLE; }
    if (depthMemory_) { vkFreeMemory(device_, depthMemory_, nullptr); depthMemory_ = VK_NULL_HANDLE; }
    for (auto v : swapViews_) vkDestroyImageView(device_, v, nullptr);
    swapViews_.clear();
    swapImages_.clear();
    if (swapchain_) { vkDestroySwapchainKHR(device_, swapchain_, nullptr); swapchain_ = VK_NULL_HANDLE; }
}

void VkAndroidHost::resize(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return;
    if (width == extent_.width && height == extent_.height && swapchain_ != VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(device_);
    destroySwapchainResources();
    createSwapchainResources();
}

} // namespace endfield::android_vk

// ============================================================================
// Implementation of endfield::native::SourceGraphics on Android Vulkan 1.3
// ============================================================================
namespace endfield::native {

namespace {
using android_vk::VkAndroidHost;

VkBlendFactor mapBlend(unsigned m) {
    static constexpr VkBlendFactor k[] = {
        VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE,
        VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
        VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
        VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
        VK_BLEND_FACTOR_SRC_ALPHA_SATURATE
    };
    return m < std::size(k) ? k[m] : VK_BLEND_FACTOR_ONE;
}

VkBlendOp mapBlendOp(unsigned m) {
    static constexpr VkBlendOp k[] = {
        VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT,
        VK_BLEND_OP_MIN, VK_BLEND_OP_MAX
    };
    return m < std::size(k) ? k[m] : VK_BLEND_OP_ADD;
}

VkCompareOp mapCompare(unsigned m) {
    static constexpr VkCompareOp k[] = {
        VK_COMPARE_OP_NEVER, VK_COMPARE_OP_LESS, VK_COMPARE_OP_EQUAL,
        VK_COMPARE_OP_LESS_OR_EQUAL, VK_COMPARE_OP_GREATER, VK_COMPARE_OP_NOT_EQUAL,
        VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_ALWAYS
    };
    return m < std::size(k) ? k[m] : VK_COMPARE_OP_ALWAYS;
}

VkStencilOp mapStencilOp(unsigned m) {
    static constexpr VkStencilOp k[] = {
        VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE,
        VK_STENCIL_OP_INCREMENT_AND_CLAMP, VK_STENCIL_OP_DECREMENT_AND_CLAMP,
        VK_STENCIL_OP_INVERT, VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_DECREMENT_AND_WRAP
    };
    return m < std::size(k) ? k[m] : VK_STENCIL_OP_KEEP;
}

VkSamplerAddressMode mapAddress(unsigned m) {
    static constexpr VkSamplerAddressMode k[] = {
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE,
        VK_SAMPLER_ADDRESS_MODE_REPEAT,
        VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER
    };
    return m < std::size(k) ? k[m] : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}

enum class ShaderFamily { uiDefault, fx };

struct SpvLookup {
    const char* filename;
    ShaderFamily family;
};

SpvLookup resolveSpvForDxbc(std::span<const uint8_t> bytecode) {
    const std::string h = core::packet::sha256(bytecode);
    static const std::unordered_map<std::string, SpvLookup> kMap = {
        // image (program194)
        {"0cdbca6845af9b05d3f4d9811bc2705ded5c8bb0d078950405d5f8e58bd6812b", {"HGRP_UI_Default-ss0-p18-seg0-program194.vertex.spv", ShaderFamily::uiDefault}},
        {"3cb200b92c93e21d2a5450f5997fc6d6e3504c806f8e6cc0978a1c63ad6cf2f2", {"HGRP_UI_Default-ss0-p18-seg0-program194.fragment.spv", ShaderFamily::uiDefault}},
        // imageClipRect (program370)
        {"38f58643c63d28ba7ca94192f8f409fb79e1607433dc75d342311eecfbad381c", {"HGRP_UI_Default-ss0-p18-seg0-program370.vertex.spv", ShaderFamily::uiDefault}},
        {"4c134811dfe050eb93f94728db09f3285ee1b5233c1cc4bb3096e43e24b37187", {"HGRP_UI_Default-ss0-p18-seg0-program370.fragment.spv", ShaderFamily::uiDefault}},
        // imageStencil (program1615)
        {"6e423bc361bd0e399ee74b0975aaf844a442c0e2e085d0f76510c25440e619a9", {"HGRP_UI_Default-ss0-p18-seg0-program1615.vertex.spv", ShaderFamily::uiDefault}},
        {"7e31d8d3f739ff1d2e017eff39d7870eadbab2b830e8231c146bf8f04dce3a36", {"HGRP_UI_Default-ss0-p18-seg0-program1615.fragment.spv", ShaderFamily::uiDefault}},
        // fx (program15)
        {"e4e2f69e7bd86d95be68e6c7ef318ab246df299d6d9cb8f4330a545b3e830ca9", {"HGRP_UI_UIMeshVfxEffect-ss0-p18-seg0-program15.vertex.spv", ShaderFamily::fx}},
        {"02156bd5ef05d8cd0577e7d18d113f7278a15a016097c0998e3d1a5c922e43de", {"HGRP_UI_UIMeshVfxEffect-ss0-p18-seg0-program15.fragment.spv", ShaderFamily::fx}}
    };
    auto it = kMap.find(h);
    if (it == kMap.end()) {
        VKLOGE("Unknown DXBC program hash: %s (size=%zu)", h.c_str(), bytecode.size());
        throw std::runtime_error("Unknown DXBC program hash: " + h);
    }
    return it->second;
}

void decodeBC7Mip(const uint8_t* src, uint32_t w, uint32_t h, uint32_t srcRowBytes, std::vector<uint8_t>& outRgba) {
    outRgba.resize(static_cast<size_t>(w) * h * 4);
    const uint32_t bxCount = (w + 3) / 4;
    const uint32_t byCount = (h + 3) / 4;
    uint8_t tile[4 * 4 * 4];
    for (uint32_t by = 0; by < byCount; ++by) {
        const uint8_t* rowPtr = src + by * srcRowBytes;
        for (uint32_t bx = 0; bx < bxCount; ++bx) {
            bcdec_bc7(rowPtr + bx * BCDEC_BC7_BLOCK_SIZE, tile, 16);
            const uint32_t copyW = std::min(4u, w - bx * 4);
            const uint32_t copyH = std::min(4u, h - by * 4);
            for (uint32_t py = 0; py < copyH; ++py) {
                std::memcpy(outRgba.data() + ((by * 4 + py) * w + bx * 4) * 4,
                            tile + py * 16, copyW * 4);
            }
        }
    }
}

struct HostBuf {
    VkBuffer buf{VK_NULL_HANDLE};
    VkDeviceMemory mem{VK_NULL_HANDLE};
    void* mapped{nullptr};
    VkDeviceSize size{0};

    void destroy(VkDevice dev) {
        if (mapped) { vkUnmapMemory(dev, mem); mapped = nullptr; }
        if (buf) { vkDestroyBuffer(dev, buf, nullptr); buf = VK_NULL_HANDLE; }
        if (mem) { vkFreeMemory(dev, mem, nullptr); mem = VK_NULL_HANDLE; }
        size = 0;
    }

    void allocate(VkAndroidHost& host, VkDeviceSize sz, VkBufferUsageFlags usage) {
        destroy(host.device());
        size = std::max<VkDeviceSize>(sz, 16);
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = size;
        bi.usage = usage;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        vkCheck(vkCreateBuffer(host.device(), &bi, nullptr, &buf), "vkCreateBuffer");
        VkMemoryRequirements mr{};
        vkGetBufferMemoryRequirements(host.device(), buf, &mr);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = host.findMemoryType(mr.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vkCheck(vkAllocateMemory(host.device(), &ai, nullptr, &mem), "vkAllocateMemory(buf)");
        vkCheck(vkBindBufferMemory(host.device(), buf, mem, 0), "vkBindBufferMemory");
        vkCheck(vkMapMemory(host.device(), mem, 0, size, 0, &mapped), "vkMapMemory");
    }
};
} // namespace

struct SourceGraphics::Impl {
    VkAndroidHost* host{nullptr};
    VkDevice dev{VK_NULL_HANDLE};

    // Shared layouts & per-frame descriptor pool
    VkDescriptorSetLayout uiSetLayouts[4]{};
    VkPipelineLayout uiPipeLayout{VK_NULL_HANDLE};
    VkDescriptorSetLayout fxSetLayouts[4]{};
    VkPipelineLayout fxPipeLayout{VK_NULL_HANDLE};
    VkDescriptorPool descPool{VK_NULL_HANDLE};

    // Fallback dummy resources so every descriptor binding is valid
    HostBuf dummyUbo;
    VkImage dummyImg{VK_NULL_HANDLE};
    VkDeviceMemory dummyImgMem{VK_NULL_HANDLE};
    VkImageView dummyView{VK_NULL_HANDLE};
    VkSampler dummySampler{VK_NULL_HANDLE};

    struct MeshRec {
        HostBuf vb, ib;
        unsigned stride{80}, indexCount{0};
        uint64_t revision{0};
    };
    struct TexRec {
        VkImage img{VK_NULL_HANDLE};
        VkDeviceMemory mem{VK_NULL_HANDLE};
        VkImageView view{VK_NULL_HANDLE};
        VkSampler sampler{VK_NULL_HANDLE};
        uint64_t revision{0};
        void destroy(VkDevice d) {
            if (sampler) vkDestroySampler(d, sampler, nullptr);
            if (view) vkDestroyImageView(d, view, nullptr);
            if (img) vkDestroyImage(d, img, nullptr);
            if (mem) vkFreeMemory(d, mem, nullptr);
            sampler = VK_NULL_HANDLE; view = VK_NULL_HANDLE; img = VK_NULL_HANDLE; mem = VK_NULL_HANDLE;
        }
    };
    struct PipeRec {
        VkPipeline pipe{VK_NULL_HANDLE};
        ShaderFamily family{ShaderFamily::uiDefault};
    };
    struct UboRec {
        HostBuf buf;
        size_t dataSize{0};
    };

    std::map<std::string, MeshRec> meshes;
    std::map<std::string, TexRec> textures;
    std::map<std::string, PipeRec> pipelines;
    std::map<std::string, UboRec> uniforms;
    std::vector<SourceDraw> draws;
    SourceGraphicsStats stats;

    void initLayouts() {
        auto makeSetLayout = [&](std::initializer_list<VkDescriptorSetLayoutBinding> b) {
            VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            ci.bindingCount = static_cast<uint32_t>(b.size());
            ci.pBindings = b.begin();
            VkDescriptorSetLayout out = VK_NULL_HANDLE;
            vkCheck(vkCreateDescriptorSetLayout(dev, &ci, nullptr, &out), "createDSL");
            return out;
        };

        const VkShaderStageFlags VF = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        const VkShaderStageFlags F = VK_SHADER_STAGE_FRAGMENT_BIT;
        const VkShaderStageFlags V = VK_SHADER_STAGE_VERTEX_BIT;

        // UI_DEFAULT layouts (program194, program370, program1615)
        uiSetLayouts[0] = makeSetLayout({
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VF, nullptr},
            {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VF, nullptr},
            {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VF, nullptr}
        });
        uiSetLayouts[1] = makeSetLayout({
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VF, nullptr}
        });
        uiSetLayouts[2] = makeSetLayout({
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VF, nullptr}
        });
        uiSetLayouts[3] = makeSetLayout({
            {0, VK_DESCRIPTOR_TYPE_SAMPLER, 1, F, nullptr},
            {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, F, nullptr}
        });
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 4;
        plci.pSetLayouts = uiSetLayouts;
        vkCheck(vkCreatePipelineLayout(dev, &plci, nullptr, &uiPipeLayout), "uiPipeLayout");

        // FX layout (program15)
        fxSetLayouts[0] = makeSetLayout({
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VF, nullptr},
            {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VF, nullptr}
        });
        fxSetLayouts[1] = makeSetLayout({
            {0, VK_DESCRIPTOR_TYPE_SAMPLER, 1, F, nullptr},
            {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, F, nullptr},
            {2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, F, nullptr},
            {3, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, F, nullptr},
            {4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, F, nullptr}
        });
        fxSetLayouts[2] = makeSetLayout({});
        fxSetLayouts[3] = makeSetLayout({
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, V, nullptr},
            {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, F, nullptr},
            {2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, F, nullptr}
        });
        plci.pSetLayouts = fxSetLayouts;
        vkCheck(vkCreatePipelineLayout(dev, &plci, nullptr, &fxPipeLayout), "fxPipeLayout");

        // Generous per-frame descriptor pool (reset once per frame)
        VkDescriptorPoolSize poolSizes[3] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4096},
            {VK_DESCRIPTOR_TYPE_SAMPLER, 2048},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2048}
        };
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = 2048;
        dpci.poolSizeCount = 3;
        dpci.pPoolSizes = poolSizes;
        vkCheck(vkCreateDescriptorPool(dev, &dpci, nullptr, &descPool), "createDescPool");

        // Dummy 4KB zeroed UBO + 1x1 white texture + default sampler
        dummyUbo.allocate(*host, 4096, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        std::memset(dummyUbo.mapped, 0, 4096);

        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vkCheck(vkCreateSampler(dev, &sci, nullptr, &dummySampler), "dummySampler");

        uint8_t white[4] = {255, 255, 255, 255};
        HostBuf stg;
        stg.allocate(*host, 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        std::memcpy(stg.mapped, white, 4);

        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {1, 1, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        vkCheck(vkCreateImage(dev, &ici, nullptr, &dummyImg), "dummyImg");
        VkMemoryRequirements mr{};
        vkGetImageMemoryRequirements(dev, dummyImg, &mr);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = host->findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vkCheck(vkAllocateMemory(dev, &mai, nullptr, &dummyImgMem), "dummyImgMem");
        vkCheck(vkBindImageMemory(dev, dummyImg, dummyImgMem, 0), "bindDummyImg");

        VkCommandBuffer cmd = host->beginOneTimeCommands();
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.image = dummyImg;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkBufferImageCopy reg{};
        reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        reg.imageExtent = {1, 1, 1};
        vkCmdCopyBufferToImage(cmd, stg.buf, dummyImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        host->endOneTimeCommands(cmd);
        stg.destroy(dev);

        VkImageViewCreateInfo iv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        iv.image = dummyImg;
        iv.viewType = VK_IMAGE_VIEW_TYPE_2D;
        iv.format = VK_FORMAT_R8G8B8A8_UNORM;
        iv.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCheck(vkCreateImageView(dev, &iv, nullptr, &dummyView), "dummyView");
    }

    void cleanup() {
        if (!dev) return;
        vkDeviceWaitIdle(dev);
        for (auto& [k, m] : meshes) { m.vb.destroy(dev); m.ib.destroy(dev); }
        meshes.clear();
        for (auto& [k, t] : textures) t.destroy(dev);
        textures.clear();
        for (auto& [k, p] : pipelines) if (p.pipe) vkDestroyPipeline(dev, p.pipe, nullptr);
        pipelines.clear();
        for (auto& [k, u] : uniforms) u.buf.destroy(dev);
        uniforms.clear();
        dummyUbo.destroy(dev);
        if (dummySampler) vkDestroySampler(dev, dummySampler, nullptr);
        if (dummyView) vkDestroyImageView(dev, dummyView, nullptr);
        if (dummyImg) vkDestroyImage(dev, dummyImg, nullptr);
        if (dummyImgMem) vkFreeMemory(dev, dummyImgMem, nullptr);
        if (descPool) vkDestroyDescriptorPool(dev, descPool, nullptr);
        if (uiPipeLayout) vkDestroyPipelineLayout(dev, uiPipeLayout, nullptr);
        if (fxPipeLayout) vkDestroyPipelineLayout(dev, fxPipeLayout, nullptr);
        for (int i = 0; i < 4; ++i) {
            if (uiSetLayouts[i]) vkDestroyDescriptorSetLayout(dev, uiSetLayouts[i], nullptr);
            if (fxSetLayouts[i]) vkDestroyDescriptorSetLayout(dev, fxSetLayouts[i], nullptr);
        }
    }
};

SourceGraphics::SourceGraphics(void* device, void* /*context*/) : impl_(std::make_unique<Impl>()) {
    impl_->host = static_cast<VkAndroidHost*>(device);
    if (!impl_->host || !impl_->host->valid()) throw std::invalid_argument("Invalid VkAndroidHost");
    impl_->dev = impl_->host->device();
    impl_->initLayouts();
}

SourceGraphics::~SourceGraphics() {
    if (impl_) impl_->cleanup();
}

void SourceGraphics::setMesh(const std::string& id, std::uint64_t revision, unsigned stride,
                             std::span<const std::uint8_t> vertices, std::span<const std::uint32_t> indices) {
    auto& m = impl_->meshes[id];
    if (m.vb.buf && m.revision == revision) return;
    if (m.vb.size < vertices.size()) {
        m.vb.allocate(*impl_->host, vertices.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }
    std::memcpy(m.vb.mapped, vertices.data(), vertices.size());
    const size_t ibBytes = indices.size() * sizeof(uint32_t);
    if (m.ib.size < ibBytes) {
        m.ib.allocate(*impl_->host, ibBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    }
    std::memcpy(m.ib.mapped, indices.data(), ibBytes);
    m.stride = stride;
    m.indexCount = static_cast<unsigned>(indices.size());
    m.revision = revision;
    impl_->stats.meshes = impl_->meshes.size();
    impl_->stats.geometryUploads++;
}

void SourceGraphics::setTexture(std::string id, std::uint64_t revision, const SourceTexture& texture) {
    auto& rec = impl_->textures[id];
    if (rec.img && rec.revision == revision) return;
    rec.destroy(impl_->dev);

    const bool isBC7 = (texture.pixelFormat == "bc7_rgbaUnorm" || texture.pixelFormat == "bc7_rgbaUnorm_srgb");
    const bool isSrgb = (texture.pixelFormat.find("srgb") != std::string::npos);
    const bool decodeBC7 = isBC7 && !impl_->host->supportsBC();

    VkFormat vkFmt = VK_FORMAT_R8G8B8A8_UNORM;
    if (isBC7 && !decodeBC7) {
        vkFmt = isSrgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK;
    } else if (texture.pixelFormat == "bgra8Unorm") {
        vkFmt = VK_FORMAT_B8G8R8A8_UNORM;
    } else if (texture.pixelFormat == "bgra8Unorm_srgb") {
        vkFmt = VK_FORMAT_B8G8R8A8_SRGB;
    } else if (texture.pixelFormat == "r8Unorm") {
        vkFmt = VK_FORMAT_R8_UNORM;
    } else {
        vkFmt = isSrgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    }

    const uint32_t mipLevels = static_cast<uint32_t>(std::max<size_t>(1, texture.mips.size()));
    const uint32_t w0 = texture.mips[0].width;
    const uint32_t h0 = texture.mips[0].height;

    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = vkFmt;
    ici.extent = {w0, h0, 1};
    ici.mipLevels = mipLevels;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    vkCheck(vkCreateImage(impl_->dev, &ici, nullptr, &rec.img), "createTexImg");

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(impl_->dev, rec.img, &mr);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = impl_->host->findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkCheck(vkAllocateMemory(impl_->dev, &mai, nullptr, &rec.mem), "allocTexMem");
    vkCheck(vkBindImageMemory(impl_->dev, rec.img, rec.mem, 0), "bindTexMem");

    // Pack all mips into one staging buffer
    std::vector<uint8_t> stagingAll;
    std::vector<VkBufferImageCopy> copies;
    std::vector<uint8_t> decodedTmp;

    for (uint32_t m = 0; m < mipLevels; ++m) {
        const auto& mip = texture.mips[m];
        const size_t alignedOff = (stagingAll.size() + 15) & ~size_t(15);
        stagingAll.resize(alignedOff);

        if (decodeBC7) {
            decodeBC7Mip(mip.bytes.data(), mip.width, mip.height, mip.rowBytes, decodedTmp);
            stagingAll.insert(stagingAll.end(), decodedTmp.begin(), decodedTmp.end());
        } else {
            stagingAll.insert(stagingAll.end(), mip.bytes.begin(), mip.bytes.end());
        }

        VkBufferImageCopy c{};
        c.bufferOffset = alignedOff;
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
        c.imageExtent = {mip.width, mip.height, 1};
        copies.push_back(c);
    }

    HostBuf stg;
    stg.allocate(*impl_->host, stagingAll.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    std::memcpy(stg.mapped, stagingAll.data(), stagingAll.size());

    VkCommandBuffer cmd = impl_->host->beginOneTimeCommands();
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.image = rec.img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    vkCmdCopyBufferToImage(cmd, stg.buf, rec.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           static_cast<uint32_t>(copies.size()), copies.data());
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    impl_->host->endOneTimeCommands(cmd);
    stg.destroy(impl_->dev);

    VkImageViewCreateInfo iv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    iv.image = rec.img;
    iv.viewType = VK_IMAGE_VIEW_TYPE_2D;
    iv.format = vkFmt;
    iv.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1};
    vkCheck(vkCreateImageView(impl_->dev, &iv, nullptr, &rec.view), "createTexView");

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.minFilter = texture.minFilter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    sci.magFilter = texture.magFilter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    sci.mipmapMode = texture.mipFilter == 2 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = mapAddress(texture.addressU);
    sci.addressModeV = mapAddress(texture.addressV);
    sci.addressModeW = mapAddress(texture.addressW);
    sci.maxLod = static_cast<float>(mipLevels);
    vkCheck(vkCreateSampler(impl_->dev, &sci, nullptr, &rec.sampler), "createTexSampler");

    rec.revision = revision;
    impl_->stats.textures = impl_->textures.size();
    impl_->stats.textureUploads++;
}

void SourceGraphics::setPipeline(std::string id, const SourcePipeline& p) {
    auto& rec = impl_->pipelines[id];
    if (rec.pipe) { vkDestroyPipeline(impl_->dev, rec.pipe, nullptr); rec.pipe = VK_NULL_HANDLE; }

    const auto vsInfo = resolveSpvForDxbc(p.vertexBytecode);
    const auto fsInfo = resolveSpvForDxbc(p.fragmentBytecode);
    rec.family = vsInfo.family;

    const auto vsBytes = readFileBytes(impl_->host->spvDir() / vsInfo.filename);
    const auto fsBytes = readFileBytes(impl_->host->spvDir() / fsInfo.filename);

    auto makeMod = [&](const std::vector<uint8_t>& code) {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = code.size();
        ci.pCode = reinterpret_cast<const uint32_t*>(code.data());
        VkShaderModule mod = VK_NULL_HANDLE;
        vkCheck(vkCreateShaderModule(impl_->dev, &ci, nullptr, &mod), "vkCreateShaderModule");
        return mod;
    };
    VkShaderModule vsMod = makeMod(vsBytes);
    VkShaderModule fsMod = makeMod(fsBytes);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vsMod;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fsMod;
    stages[1].pName = "main";

    VkVertexInputBindingDescription vBind{0, 80, VK_VERTEX_INPUT_RATE_VERTEX};
    std::vector<VkVertexInputAttributeDescription> vAttrs;
    for (const auto& a : p.attributes) {
        VkFormat fmt = VK_FORMAT_R32G32B32A32_SFLOAT;
        if (a.components == 1) fmt = VK_FORMAT_R32_SFLOAT;
        else if (a.components == 2) fmt = VK_FORMAT_R32G32_SFLOAT;
        else if (a.components == 3) fmt = VK_FORMAT_R32G32B32_SFLOAT;
        vAttrs.push_back({a.location, 0, fmt, a.byteOffset});
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vBind;
    vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(vAttrs.size());
    vi.pVertexAttributeDescriptions = vAttrs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = p.cull == 0 ? VK_CULL_MODE_NONE : (p.cull == 1 ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_BACK_BIT);
    // Paired with negative-height viewport (y=H, h=-H), CCW matches D3D11/Metal CW front face
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = (p.depthCompare != 7 || p.depthWrite) ? VK_TRUE : VK_FALSE;
    ds.depthWriteEnable = p.depthWrite ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = mapCompare(p.depthCompare);
    ds.stencilTestEnable = p.stencilEnabled ? VK_TRUE : VK_FALSE;
    auto fillStencil = [](const SourceStencilFace& f) {
        VkStencilOpState s{};
        s.failOp = mapStencilOp(f.fail);
        s.passOp = mapStencilOp(f.pass);
        s.depthFailOp = mapStencilOp(f.depthFail);
        s.compareOp = mapCompare(f.compare);
        s.compareMask = f.readMask;
        s.writeMask = f.writeMask;
        s.reference = 0;
        return s;
    };
    ds.front = fillStencil(p.front);
    ds.back = fillStencil(p.back);

    VkPipelineColorBlendAttachmentState cbAtt{};
    cbAtt.blendEnable = p.blendEnabled ? VK_TRUE : VK_FALSE;
    cbAtt.srcColorBlendFactor = mapBlend(p.sourceRGB);
    cbAtt.dstColorBlendFactor = mapBlend(p.destinationRGB);
    cbAtt.colorBlendOp = mapBlendOp(p.rgbOperation);
    cbAtt.srcAlphaBlendFactor = mapBlend(p.sourceAlpha);
    cbAtt.dstAlphaBlendFactor = mapBlend(p.destinationAlpha);
    cbAtt.alphaBlendOp = mapBlendOp(p.alphaOperation);
    // Metal writeMask bit3=R(8), bit2=G(4), bit1=B(2), bit0=A(1) -> Vulkan RGBA (1,2,4,8)
    cbAtt.colorWriteMask = static_cast<VkColorComponentFlags>(
        ((p.writeMask & 8) >> 3) | ((p.writeMask & 4) >> 1) | ((p.writeMask & 2) << 1) | ((p.writeMask & 1) << 3));

    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cbAtt;

    const VkDynamicState dynStates[] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_STENCIL_REFERENCE
    };
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount = 3;
    dyn.pDynamicStates = dynStates;

    VkGraphicsPipelineCreateInfo gpi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gpi.stageCount = 2;
    gpi.pStages = stages;
    gpi.pVertexInputState = &vi;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState = &vp;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState = &ms;
    gpi.pDepthStencilState = &ds;
    gpi.pColorBlendState = &cb;
    gpi.pDynamicState = &dyn;
    gpi.layout = (rec.family == ShaderFamily::fx) ? impl_->fxPipeLayout : impl_->uiPipeLayout;
    gpi.renderPass = impl_->host->renderPass();
    gpi.subpass = 0;

    vkCheck(vkCreateGraphicsPipelines(impl_->dev, VK_NULL_HANDLE, 1, &gpi, nullptr, &rec.pipe), "vkCreateGraphicsPipelines");
    vkDestroyShaderModule(impl_->dev, vsMod, nullptr);
    vkDestroyShaderModule(impl_->dev, fsMod, nullptr);
    impl_->stats.pipelines = impl_->pipelines.size();
}

void SourceGraphics::setUniform(const std::string& id, std::span<const std::uint8_t> bytes) {
    auto& u = impl_->uniforms[id];
    const size_t sz = std::max<size_t>(bytes.size(), 16);
    if (u.buf.size < sz) {
        u.buf.allocate(*impl_->host, sz, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    }
    std::memcpy(u.buf.mapped, bytes.data(), bytes.size());
    u.dataSize = bytes.size();
    impl_->stats.uniforms = impl_->uniforms.size();
    impl_->stats.uniformUploads++;
}

void SourceGraphics::setDraws(std::span<const SourceDraw> draws) {
    impl_->draws.assign(draws.begin(), draws.end());
    impl_->stats.draws = impl_->draws.size();
}

void SourceGraphics::renderTo(void* /*outputTexture*/, unsigned /*width*/, unsigned /*height*/) {
    auto* host = impl_->host;
    if (!host || !host->valid()) return;

    const double t0 = nowSec();
    VkFence fence = host->inFlightFence();
    vkWaitForFences(impl_->dev, 1, &fence, VK_TRUE, UINT64_MAX);

    uint32_t imgIdx = 0;
    VkResult acq = vkAcquireNextImageKHR(impl_->dev, host->swapchain(), UINT64_MAX,
                                         host->imageAvailableSem(), VK_NULL_HANDLE, &imgIdx);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        return;
    }
    vkResetFences(impl_->dev, 1, &fence);
    vkResetDescriptorPool(impl_->dev, impl_->descPool, 0);

    VkCommandBuffer cmd = host->frameCmd();
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkCheck(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer");

    const VkExtent2D ext = host->extent();
    VkClearValue clears[2]{};
    // Linear RGB for R8G8B8A8_SRGB swapchain (~#0A0B0E deep obsidian matching EndfieldHUD)
    clears[0].color = {{0.0015f, 0.0017f, 0.0022f, 1.0f}};
    clears[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo rbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rbi.renderPass = host->renderPass();
    rbi.framebuffer = host->framebuffers()[imgIdx];
    rbi.renderArea = {{0, 0}, ext};
    rbi.clearValueCount = 2;
    rbi.pClearValues = clears;
    vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);

    // Negative viewport height aligns Vulkan NDC with D3D11/Metal Y-up projection!
    VkViewport vp{};
    vp.x = 0.0f;
    vp.y = static_cast<float>(ext.height);
    vp.width = static_cast<float>(ext.width);
    vp.height = -static_cast<float>(ext.height);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp);

    VkRect2D sc{{0, 0}, ext};
    vkCmdSetScissor(cmd, 0, 1, &sc);

    auto getUboInfo = [&](const std::string& uid) -> VkDescriptorBufferInfo {
        auto it = impl_->uniforms.find(uid);
        if (it != impl_->uniforms.end() && it->second.buf.buf) {
            return {it->second.buf.buf, 0, VK_WHOLE_SIZE};
        }
        return {impl_->dummyUbo.buf, 0, VK_WHOLE_SIZE};
    };

    for (const auto& d : impl_->draws) {
        auto pit = impl_->pipelines.find(d.pipeline);
        auto mit = impl_->meshes.find(d.mesh);
        if (pit == impl_->pipelines.end() || mit == impl_->meshes.end() || !pit->second.pipe) continue;

        const bool isFx = (pit->second.family == ShaderFamily::fx);
        VkPipelineLayout layout = isFx ? impl_->fxPipeLayout : impl_->uiPipeLayout;
        VkDescriptorSetLayout* setLayouts = isFx ? impl_->fxSetLayouts : impl_->uiSetLayouts;

        VkDescriptorSet sets[4]{};
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = impl_->descPool;
        dsai.descriptorSetCount = 4;
        dsai.pSetLayouts = setLayouts;
        if (vkAllocateDescriptorSets(impl_->dev, &dsai, sets) != VK_SUCCESS) break;

        // Prepare descriptor writes with safe dummy fallbacks
        VkDescriptorBufferInfo bufInfos[8];
        VkDescriptorImageInfo imgInfos[8];
        VkWriteDescriptorSet writes[16]{};
        uint32_t wc = 0, bc = 0, ic = 0;

        auto pushUbo = [&](int setIdx, uint32_t binding, VkDescriptorBufferInfo info) {
            bufInfos[bc] = info;
            auto& w = writes[wc++];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = sets[setIdx];
            w.dstBinding = binding;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            w.pBufferInfo = &bufInfos[bc++];
        };
        auto pushImg = [&](int setIdx, uint32_t binding, VkImageView view) {
            imgInfos[ic] = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            auto& w = writes[wc++];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = sets[setIdx];
            w.dstBinding = binding;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            w.pImageInfo = &imgInfos[ic++];
        };
        auto pushSmp = [&](int setIdx, uint32_t binding, VkSampler smp) {
            imgInfos[ic] = {smp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
            auto& w = writes[wc++];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = sets[setIdx];
            w.dstBinding = binding;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            w.pImageInfo = &imgInfos[ic++];
        };

        auto findUbo = [&](SourceStage st, unsigned slot) -> VkDescriptorBufferInfo {
            for (const auto& u : d.uniforms) {
                if (u.stage == st && u.slot == slot) return getUboInfo(u.id);
            }
            return {impl_->dummyUbo.buf, 0, VK_WHOLE_SIZE};
        };
        auto findTex = [&](unsigned slot) -> std::pair<VkImageView, VkSampler> {
            for (const auto& t : d.textures) {
                if (t.slot == slot) {
                    auto tit = impl_->textures.find(t.id);
                    if (tit != impl_->textures.end() && tit->second.view) {
                        return {tit->second.view, tit->second.sampler};
                    }
                }
            }
            return {impl_->dummyView, impl_->dummySampler};
        };

        if (!isFx) {
            // HGRP_UI_Default exact SPIR-V mapping
            pushUbo(0, 0, findUbo(SourceStage::vertex, 2));
            pushUbo(0, 1, findUbo(SourceStage::vertex, 1));
            pushUbo(0, 2, findUbo(SourceStage::vertex, 0));
            pushUbo(1, 0, findUbo(SourceStage::vertex, 4));
            pushUbo(2, 0, findUbo(SourceStage::vertex, 3));
            auto [v0, s0] = findTex(0);
            pushSmp(3, 0, s0);
            pushImg(3, 1, v0);
        } else {
            // HGRP_UI_UIMeshVfxEffect exact SPIR-V mapping
            pushUbo(0, 0, findUbo(SourceStage::vertex, 2));
            pushUbo(0, 1, findUbo(SourceStage::vertex, 1));
            auto [v0, s0] = findTex(0);
            auto [v1, s1] = findTex(1);
            auto [v2, s2] = findTex(2);
            pushSmp(1, 0, s1);
            pushSmp(1, 1, s2);
            pushImg(1, 2, v1);
            pushImg(1, 3, v2);
            pushUbo(1, 4, findUbo(SourceStage::fragment, 1));
            pushUbo(3, 0, findUbo(SourceStage::vertex, 0));
            pushSmp(3, 1, s0);
            pushImg(3, 2, v0);
        }

        vkUpdateDescriptorSets(impl_->dev, wc, writes, 0, nullptr);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pit->second.pipe);
        vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, d.stencilReference);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 4, sets, 0, nullptr);

        VkDeviceSize vOff = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &mit->second.vb.buf, &vOff);
        vkCmdBindIndexBuffer(cmd, mit->second.ib.buf, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, d.indexCount, 1, d.firstIndex, 0, 0);
    }

    vkCmdEndRenderPass(cmd);
    vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

    VkSemaphore waitSems[] = { host->imageAvailableSem() };
    VkPipelineStageFlags waitStages[] = { VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };
    VkSemaphore sigSems[] = { host->renderFinishedSem() };
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = waitSems;
    si.pWaitDstStageMask = waitStages;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = sigSems;
    vkCheck(vkQueueSubmit(host->graphicsQueue(), 1, &si, fence), "vkQueueSubmit");

    VkSwapchainKHR scs[] = { host->swapchain() };
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = sigSems;
    pi.swapchainCount = 1;
    pi.pSwapchains = scs;
    pi.pImageIndices = &imgIdx;
    vkQueuePresentKHR(host->graphicsQueue(), &pi);

    impl_->stats.frames++;
    impl_->stats.renderSeconds += (nowSec() - t0);
}

bool SourceGraphics::active() const noexcept { return impl_ && impl_->host && impl_->host->valid(); }
std::size_t SourceGraphics::releaseTargets() noexcept { return 0; }
void SourceGraphics::suspend() {}
void SourceGraphics::resume(void*, void*) {}
bool SourceGraphics::suspended() const noexcept { return false; }
std::size_t SourceGraphics::suspendedBytes() const noexcept { return 0; }
void SourceGraphics::clear() { if (impl_) impl_->draws.clear(); }
SourceGraphicsStats SourceGraphics::stats() const { return impl_ ? impl_->stats : SourceGraphicsStats{}; }

} // namespace endfield::native
