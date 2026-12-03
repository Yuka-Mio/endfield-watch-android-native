/**
 * @file vk_source_graphics.hpp
 * @brief Android Vulkan 宿主机 (VkAndroidHost) 接口声明
 *
 * 封装 Android 平台 Vulkan 1.1/1.3 底层图形上下文：
 * - VkInstance / VK_KHR_android_surface (ANativeWindow 绑定)
 * - VkPhysicalDevice 硬件能力探测（含 textureCompressionBC 支持检测）
 * - VkDevice / 图形队列 / Swapchain / Depth-Stencil 缓冲 / RenderPass / Framebuffer
 * - 帧同步原语（ImageAvailable / RenderFinished Semaphore & InFlight Fence）与一次性命令提交
 *
 * 配套实现见 vk_source_graphics.cpp；依赖 Khronos Vulkan-Headers 与 Android NDK。
 */
#pragma once
#include <android/native_window.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace endfield::android_vk {

class VkAndroidHost final {
public:
    VkAndroidHost(ANativeWindow* window, std::filesystem::path spvDir);
    ~VkAndroidHost();

    VkAndroidHost(const VkAndroidHost&) = delete;
    VkAndroidHost& operator=(const VkAndroidHost&) = delete;

    void resize(uint32_t width, uint32_t height);
    bool valid() const noexcept { return device_ != VK_NULL_HANDLE && swapchain_ != VK_NULL_HANDLE; }

    VkPhysicalDevice physicalDevice() const noexcept { return physicalDevice_; }
    VkDevice device() const noexcept { return device_; }
    VkQueue graphicsQueue() const noexcept { return graphicsQueue_; }
    uint32_t graphicsFamily() const noexcept { return graphicsFamily_; }
    VkCommandPool commandPool() const noexcept { return commandPool_; }
    VkRenderPass renderPass() const noexcept { return renderPass_; }
    VkSwapchainKHR swapchain() const noexcept { return swapchain_; }
    VkFormat colorFormat() const noexcept { return colorFormat_; }
    VkFormat depthFormat() const noexcept { return depthFormat_; }
    VkExtent2D extent() const noexcept { return extent_; }
    bool supportsBC() const noexcept { return supportsBC_; }
    const std::filesystem::path& spvDir() const noexcept { return spvDir_; }

    const std::vector<VkFramebuffer>& framebuffers() const noexcept { return framebuffers_; }
    VkSemaphore imageAvailableSem() const noexcept { return imageAvailableSem_; }
    VkSemaphore renderFinishedSem() const noexcept { return renderFinishedSem_; }
    VkFence inFlightFence() const noexcept { return inFlightFence_; }
    VkCommandBuffer frameCmd() const noexcept { return frameCmd_; }

    uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props) const;
    VkCommandBuffer beginOneTimeCommands();
    void endOneTimeCommands(VkCommandBuffer cmd);

private:
    void createInstance();
    void pickPhysicalDevice();
    void createDevice();
    void createSwapchainResources();
    void destroySwapchainResources();

    ANativeWindow* window_{nullptr};
    std::filesystem::path spvDir_;
    VkInstance instance_{VK_NULL_HANDLE};
    VkSurfaceKHR surface_{VK_NULL_HANDLE};
    VkPhysicalDevice physicalDevice_{VK_NULL_HANDLE};
    VkDevice device_{VK_NULL_HANDLE};
    VkQueue graphicsQueue_{VK_NULL_HANDLE};
    uint32_t graphicsFamily_{0};
    bool supportsBC_{false};

    VkCommandPool commandPool_{VK_NULL_HANDLE};
    VkCommandBuffer frameCmd_{VK_NULL_HANDLE};
    VkSemaphore imageAvailableSem_{VK_NULL_HANDLE};
    VkSemaphore renderFinishedSem_{VK_NULL_HANDLE};
    VkFence inFlightFence_{VK_NULL_HANDLE};

    VkSwapchainKHR swapchain_{VK_NULL_HANDLE};
    VkFormat colorFormat_{VK_FORMAT_R8G8B8A8_SRGB};
    VkFormat depthFormat_{VK_FORMAT_D24_UNORM_S8_UINT};
    VkExtent2D extent_{0, 0};
    std::vector<VkImage> swapImages_;
    std::vector<VkImageView> swapViews_;
    VkImage depthImage_{VK_NULL_HANDLE};
    VkDeviceMemory depthMemory_{VK_NULL_HANDLE};
    VkImageView depthView_{VK_NULL_HANDLE};
    VkRenderPass renderPass_{VK_NULL_HANDLE};
    std::vector<VkFramebuffer> framebuffers_;
};

} // namespace endfield::android_vk
