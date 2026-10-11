/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "hooks.hpp"
#include "logger.hpp"
#include "modes/vsync.hpp"
#include "wrapper.hpp"

#include "lsfg-vk-helper/vkhelper.hpp"
#include "lsfg-vk-utils/config.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <ios>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vk>

using namespace lsfgvk;
using namespace lsfgvk::layer;

layer::Layer::Layer() : m_configuration(utils::getOrDefault()) {
    auto result{utils::identifyProcess(this->m_configuration)};
    if (!result.has_value()) // If no profile exists, the layer will be unloaded
        return;
    this->m_profile = std::move(result->second);
    this->m_hasProfile = true;

    layer::setLevel(this->m_configuration.logLevel);

    const auto& logFile{this->m_configuration.logFile};
    if (logFile.has_value())
        layer::redirectLogs(*logFile);

    LOG(Info) << "Loaded lsfg-vk layer version " << LSFGVK_VERSION;
    LOG(Info) << "Using profile with name '" << this->m_profile.name << "' "
        << [&]() {
            switch (result->first) {
                case utils::IdentifyMethod::Environment:
                    return "(identified via environment)";
                case utils::IdentifyMethod::Executable:
                    return "(identified via executable)";
                case utils::IdentifyMethod::WineExecutable:
                    return "(identified via wine executable)";
                case utils::IdentifyMethod::ProcessName:
                    return "(identified via process name)";
                case utils::IdentifyMethod::SteamAppId:
                    return "(identified via Steam App ID)";
            }
            return "(identified via unknown method)";
        }();

    LOG(Info) << "  Multiplier: " << this->m_profile.multiplier;
    LOG(Info) << "  Flow scale: "<< std::fixed << std::setprecision(2)
        << this->m_profile.flowScale;
    LOG(Info) << "  Performance mode: " << (this->m_profile.performanceMode ? "true" : "false");

    if (std::getenv("LSFGVK_ENV")) // No need to watch an environment variable
        return;
    this->m_watcher.emplace(utils::defaultConfigPath());
}

bool Layer::update() {
    if (!this->m_watcher) {
        return false;
    }

    auto config{this->m_watcher->checkAndReload()};
    if (!config.has_value()) {
        return false;
    }

    LOG(Info) << "Configuration file has changed, reloading...";

    for (const auto& profile : config->profiles) {
        if (profile.name != this->m_profile.name)
            continue;
        this->m_profile.multiplier = profile.multiplier;
        this->m_profile.flowScale = profile.flowScale;
        this->m_profile.performanceMode = profile.performanceMode;
        this->m_configuration = std::move(*config);

        layer::setLevel(this->m_configuration.logLevel);

        return true;
    }

    return false; // Profile no longer exists, keep using the old one.
}

namespace {
    /// Helper function to add extensions
    std::vector<const char*> addExtensions(
        const char* const* existingExtensions,
        size_t existingExtensionsCount,
        const std::vector<const char*>& requiredExtensions
    ) {
        std::vector<const char*> extensions(existingExtensionsCount);
        std::copy_n(existingExtensions, existingExtensionsCount, extensions.data());

        for (const auto& requiredExtension : requiredExtensions) {
            auto it = std::ranges::find_if(extensions,
                [requiredExtension](const char* extension) {
                    return std::string(extension) == std::string(requiredExtension);
                });
            if (it == extensions.end())
                extensions.push_back(requiredExtension);
        }

        return extensions;
    }
}

bool layer::supportsInstance(const VkInstanceCreateInfo& info) noexcept {
    if (info.enabledExtensionCount == 0 || !info.ppEnabledExtensionNames)
        return false;

    std::vector<const char*> extensions(info.enabledExtensionCount);
    std::copy_n(info.ppEnabledExtensionNames, info.enabledExtensionCount, extensions.data());

    bool hasSurfaceExt{false};
    for (const auto* extension : extensions) {
        const std::string_view view{extension};
        hasSurfaceExt |= view == vk::KHRSurfaceExtensionName;
    }

    return hasSurfaceExt;
}

layer::Instance::Instance(
    PFN_vkGetInstanceProcAddr gipa,
    PFN_vkCreateInstance createFunc,
    Layer& layerHook,
    VkInstanceCreateInfo info,
    const VkAllocationCallbacks* alloc,
    VkInstance* instance
) : m_layer(layerHook) {
    LOG(Info) << "Hooked new Vulkan instance creation";

    // Add required extensions
    auto extensions{addExtensions(
        info.ppEnabledExtensionNames,
        info.enabledExtensionCount,
        {
            vk::KHRGetPhysicalDeviceProperties2ExtensionName,
            vk::KHRExternalMemoryCapabilitiesExtensionName,
            vk::KHRExternalSemaphoreCapabilitiesExtensionName
        }
    )};
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();

    // Create the instance
    const auto result{createFunc(&info, alloc, instance)};
    if (result != VK_SUCCESS) {
        throw vk::SystemError(result, vk::errorCategory());
    }

    this->m_dld = vk::detail::DispatchLoaderDynamic(*instance, gipa);
    this->m_instance = vk::Instance(*instance);

    // Use KHR functions for compatibility
    this->m_dld.vkGetPhysicalDeviceProperties2 =
        this->m_dld.vkGetPhysicalDeviceProperties2KHR;
    this->m_dld.vkGetPhysicalDeviceFeatures2 =
        this->m_dld.vkGetPhysicalDeviceFeatures2KHR;
}

VkResult layer::Instance::GetPhysicalDeviceSurfaceSupportKHR(
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR fetchFunc,
    VkPhysicalDevice physicalDevice,
    uint32_t queueFamilyIndex,
    VkSurfaceKHR surface,
    VkBool32* supported
) {
    const auto result{fetchFunc(physicalDevice, queueFamilyIndex, surface, supported)};
    if (result != VK_SUCCESS || !*supported) {
        return result;
    }

    // Support only graphics queues, since we need to blit images to the swapchain
    const vk::PhysicalDevice physdev{physicalDevice};

    const auto family{physdev.getQueueFamilyProperties(this->m_dld).at(queueFamilyIndex)};
    *supported = (family.queueFlags & vk::QueueFlagBits::eGraphics) ? VK_TRUE : VK_FALSE;

    return VK_SUCCESS;
}

bool layer::supportsDevice(const VkDeviceCreateInfo& info) noexcept {
    if (info.enabledExtensionCount == 0 || !info.ppEnabledExtensionNames)
        return false;

    std::vector<const char*> extensions(info.enabledExtensionCount);
    std::copy_n(info.ppEnabledExtensionNames, info.enabledExtensionCount, extensions.data());

    bool hasSwapchainExt{false};
    for (const auto* extension : extensions) {
        const std::string_view view{extension};
        hasSwapchainExt |= view == vk::KHRSwapchainExtensionName;
    }

    return hasSwapchainExt;
}

layer::Device::Device(
    PFN_vkGetDeviceProcAddr gdpa,
    PFN_vkCreateDevice createFunc,
    PFN_vkSetDeviceLoaderData loaderData,
    Layer& layerHook,
    Instance& instanceHook,
    VkPhysicalDevice physdev,
    VkDeviceCreateInfo info,
    const VkAllocationCallbacks* alloc,
    VkDevice* device
) : m_layer(layerHook), m_instance(instanceHook), m_setDeviceLoaderData(loaderData) {
    LOG(Info) << "Hooked new Vulkan device creation";

    // Add required extensions
    std::vector<const char*> requiredExtensions{
        vk::KHRExternalMemoryExtensionName,
        vk::KHRExternalMemoryFdExtensionName,
        vk::KHRExternalSemaphoreExtensionName,
        vk::KHRExternalSemaphoreFdExtensionName,
        vk::KHRTimelineSemaphoreExtensionName
    };

    // Cross-GPU frame generation moves frames through imported host memory
    if (layer::requestedFrameGenerationGpu().has_value()) {
        const vk::PhysicalDevice physicalDevice{physdev};
        for (const auto& ext : physicalDevice.enumerateDeviceExtensionProperties(
                nullptr, instanceHook.dld())) {
            if (std::string(ext.extensionName) != vk::EXTExternalMemoryHostExtensionName)
                continue;
            requiredExtensions.push_back(vk::EXTExternalMemoryHostExtensionName);
            break;
        }
    }

    auto extensions{addExtensions(
        info.ppEnabledExtensionNames,
        info.enabledExtensionCount,
        requiredExtensions
    )};
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();

    // Enable the timeline semaphore feature
    bool hasTimelineSemaphore{false};

    auto* nextInfo{static_cast<VkBaseOutStructure*>(const_cast<void*>(info.pNext))};
    while (nextInfo) {
        if (nextInfo->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES_KHR) {
            reinterpret_cast<VkPhysicalDeviceTimelineSemaphoreFeaturesKHR*>(
                nextInfo
            )->timelineSemaphore = VK_TRUE;
            hasTimelineSemaphore = true;
        }

        nextInfo = nextInfo->pNext;
    }

    const VkPhysicalDeviceTimelineSemaphoreFeaturesKHR timelineFeatures{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES_KHR,
        .pNext = const_cast<void*>(info.pNext),
        .timelineSemaphore = VK_TRUE
    };
    if (!hasTimelineSemaphore) {
        info.pNext = &timelineFeatures;
    }

    // Cross-GPU frame generation: request one extra queue in the graphics family, so
    // the layer's transfers (which wait for the other GPU) never block the game's queue.
    std::vector<VkDeviceQueueCreateInfo> queueInfos;
    std::vector<std::vector<float>> queuePriorities;
    std::optional<std::pair<uint32_t, uint32_t>> transferQueue; // family, index
    if (layer::requestedFrameGenerationGpu().has_value() && info.pQueueCreateInfos) {
        const vk::PhysicalDevice physicalDevice{physdev};
        const auto families{physicalDevice.getQueueFamilyProperties(instanceHook.dld())};
        const uint32_t graphicsFamily{vkhelper::findQueueFamilyIndex(
            instanceHook.dld(),
            physicalDevice,
            vk::QueueFlagBits::eGraphics,
            false
        )};

        queueInfos.assign(info.pQueueCreateInfos,
            info.pQueueCreateInfos + info.queueCreateInfoCount);
        queuePriorities.reserve(queueInfos.size() + 1); // Keeps .data() pointers stable

        bool hasGraphicsFamily{false};
        for (auto& queueInfo : queueInfos) {
            if (queueInfo.queueFamilyIndex != graphicsFamily)
                continue;
            hasGraphicsFamily = true;
            if (queueInfo.flags != 0 || queueInfo.queueCount >= families.at(graphicsFamily).queueCount)
                break; // Protected queues or no queue left: use the game's queue instead

            auto& priorities{queuePriorities.emplace_back(
                queueInfo.pQueuePriorities,
                queueInfo.pQueuePriorities + queueInfo.queueCount
            )};
            priorities.push_back(1.0F);
            transferQueue = { graphicsFamily, queueInfo.queueCount };
            queueInfo.queueCount++;
            queueInfo.pQueuePriorities = priorities.data();
            break;
        }
        if (!hasGraphicsFamily) {
            auto& priorities{queuePriorities.emplace_back(1, 1.0F)};
            queueInfos.push_back(VkDeviceQueueCreateInfo{
                .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                .queueFamilyIndex = graphicsFamily,
                .queueCount = 1,
                .pQueuePriorities = priorities.data()
            });
            transferQueue = { graphicsFamily, 0 };
        }

        if (transferQueue.has_value()) {
            info.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size());
            info.pQueueCreateInfos = queueInfos.data();
        }
    }

    // Create the device
    const auto result{createFunc(physdev, &info, alloc, device)};
    if (result != VK_SUCCESS) {
        throw vk::SystemError(result, vk::errorCategory());
    }

    this->m_dld = instanceHook.dld();
    this->m_device = vk::Device(*device);
    this->m_physdev = vk::PhysicalDevice(physdev);

    this->m_dld.vkGetDeviceProcAddr = gdpa;
    this->m_dld.init(this->m_device);

    const uint32_t queueFamily{vkhelper::findQueueFamilyIndex(
        this->m_dld,
        this->m_physdev,
        vk::QueueFlagBits::eGraphics,
        false
    )};
    this->m_commandPool = vkhelper::createCommandPool(
        this->m_dld,
        this->m_device,
        queueFamily,
        true
    );

    // Fetch the layer's own transfer queue (cross-GPU mode)
    vk::Queue layerQueue{};
    if (transferQueue.has_value()) {
        VkQueue queue{VK_NULL_HANDLE};
        this->m_dld.vkGetDeviceQueue(*device, transferQueue->first, transferQueue->second, &queue);
        if (queue != VK_NULL_HANDLE) {
            loaderData(*device, queue);
            layerQueue = vk::Queue(queue);
            LOG(Info) << "Using a dedicated queue (family " << transferQueue->first
                << ", index " << transferQueue->second << ") for cross-GPU transfers";
        }
    }

    // Create lsfg-vk pipeline holder
    this->m_lsfgvkInstance = std::make_unique<InstanceWrapper>(
        this->m_dld,
        this->m_device,
        this->m_physdev,
        layerHook.configuration(),
        layerQueue
    );
}

std::unique_ptr<Swapchain> Device::createSwapchain(
    PFN_vkCreateSwapchainKHR createFunc,
    VkSwapchainCreateInfoKHR info,
    const VkAllocationCallbacks* alloc,
    VkSwapchainKHR* swapchain
) {
    LOG(Debug) << "Hooked new Vulkan swapchain creation";

    auto& layer{this->m_layer.get()};
    auto& instance{this->m_instance.get()};
    auto& device{*this};

    const auto& profile{layer.profile()};

    switch (profile.pacingMode) {
        case utils::PacingMode::Vsync:
            return std::make_unique<VsyncSwapchain>(
                createFunc,
                layer,
                instance,
                device,
                info,
                alloc,
                swapchain
            );
    }
    throw std::runtime_error("Unknown pacing mode");
}

Swapchain::Swapchain(
    PFN_vkCreateSwapchainKHR createFunc,
    Layer& layerHook,
    Instance& instanceHook,
    Device& deviceHook,
    VkSwapchainCreateInfoKHR info,
    const VkAllocationCallbacks* alloc,
    VkSwapchainKHR* swapchain
) : m_layer(layerHook), m_instance(instanceHook), m_device(deviceHook) {
    // Create swapchain (in order to fail early)
    const auto result{createFunc(deviceHook.device(), &info, alloc, swapchain)};
    if (result != VK_SUCCESS) {
        throw vk::SystemError(result, vk::errorCategory());
    }

    // Create lsfg-vk pipeline context
    const auto& profile{layerHook.profile()};

    if (profile.multiplier != 1) {
        this->m_lsfgvkContext = deviceHook.lsfgvkInstance()->createPipeline(
            profile,
            info.imageExtent.width,
            info.imageExtent.height
        );
    }

    this->m_swapchain = vk::SwapchainKHR(*swapchain);
    this->m_swapchainImages =
        deviceHook.device().getSwapchainImagesKHR(this->m_swapchain, deviceHook.dld());
    this->m_extent = vk::Extent2D { info.imageExtent.width, info.imageExtent.height };
}

VkResult Swapchain::QueuePresentKHR(
    PFN_vkQueuePresentKHR,
    VkQueue,
    const VkPresentInfoKHR*
) {
    auto& layer{this->m_layer.get()};
    auto& device{this->m_device.get()};

    // Recreate the lsfg-vk context if the profile has changed
    const bool isOutOfDate{layer.update()};
    if (isOutOfDate) {
        const auto& profile{layer.profile()};

        if (profile.multiplier == 1) {
            LOG(Info) << "  (Disabled)";
            this->m_lsfgvkContext.reset();
        } else {
            LOG(Info) << "  Multiplier: " << profile.multiplier;
            LOG(Info) << "  Flow scale: "<< std::fixed << std::setprecision(2)
                << profile.flowScale;
            LOG(Info) << "  Performance mode: " << (profile.performanceMode ? "true" : "false");

            this->m_lsfgvkContext = device.lsfgvkInstance()->createPipeline(
                profile,
                this->m_extent.width,
                this->m_extent.height
            );
        }

        return VK_ERROR_OUT_OF_DATE_KHR; // Notify swapchain implementation
    }

    return VK_ERROR_UNKNOWN; // This class should never be used directly...
}

Swapchain::~Swapchain() = default;
