/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "hooks.hpp"
#include "logger.hpp"

#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>
#include <vk>

#include <vulkan/vulkan_to_string.hpp>

using namespace lsfgvk;

namespace {
    // (forward decls)
    struct InstanceData;
    struct DeviceData;
    struct SwapchainData;

    /// Layer-wide global info
    struct GlobalInfo {
        std::shared_mutex mutex;

        /// VkInstance <-> instance data
        std::unordered_map<VkInstance, std::unique_ptr<InstanceData>> instances;
        /// VkPhysicalDevice <-> VkInstance
        std::unordered_map<VkPhysicalDevice, VkInstance> physicalDeviceMap;

        /// VkDevice <-> device data
        std::unordered_map<VkDevice, std::unique_ptr<DeviceData>> devices;

        /// VkSwapchainKHR <-> swapchain data
        std::unordered_map<VkSwapchainKHR, std::unique_ptr<SwapchainData>> swapchains;

        /// Layer-implemented function pointers
        std::unordered_map<std::string_view, PFN_vkVoidFunction> funcMap;

        std::unique_ptr<layer::Layer> layer;
    }* global{nullptr}; // NOLINT (global variable)


#define ASSERT_FATAL(cond, msg) \
    if (!(cond)) { \
        LOG(Error) << (msg); \
        return VK_ERROR_INITIALIZATION_FAILED; \
    }

    /// Data associated with each instance
    struct InstanceData {
        VkInstance instance;
        std::vector<VkPhysicalDevice> physicalDevices;
        PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
        PFN_vkDestroyInstance DestroyInstance;
        std::unique_ptr<layer::Instance> layer;

        PFN_vkGetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceSupportKHR;
    };

    /// Create instance
    VkResult myvkCreateInstance(
        const VkInstanceCreateInfo* info,
        const VkAllocationCallbacks* alloc,
        VkInstance* instance
    ) noexcept {
        // Apply layer chaining
        const auto* chain{static_cast<const VkLayerInstanceCreateInfo*>(info->pNext)};
        while (chain && (chain->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO
                || chain->function != VK_LAYER_LINK_INFO)) {
            chain = static_cast<const VkLayerInstanceCreateInfo*>(chain->pNext);
        }
        ASSERT_FATAL(chain, "Unable to find layer instance create info in pNext chain")

        const auto* layerInfo{chain->u.pLayerInfo};
        ASSERT_FATAL(layerInfo, "Instance layer info is null")

        PFN_vkGetInstanceProcAddr gipa{layerInfo->pfnNextGetInstanceProcAddr};
        ASSERT_FATAL(gipa, "Function pointer to vkGetInstanceProcAddr is null")

        const_cast<VkLayerInstanceCreateInfo*>(chain)->u.pLayerInfo = layerInfo->pNext;

        auto* CreateInstance{reinterpret_cast<PFN_vkCreateInstance>(
            gipa(VK_NULL_HANDLE, "vkCreateInstance"))};
        ASSERT_FATAL(CreateInstance, "Failed to fetch vkCreateInstance")

        // If requested, return version info
        const auto* chain2{static_cast<const VkLSFGVersionInfo*>(info->pNext)};
        while (chain2 && (chain2->sType != VK_LSFGVK_STRUCTURE_TYPE_VERSION_INFO)) {
            chain2 = static_cast<const VkLSFGVersionInfo*>(chain2->pNext);
        }
        if (chain2) {
            const_cast<VkLSFGVersionInfo*>(chain2)->version = LSFGVK_VERSION;
        }

        // Create instance
        std::unique_ptr<layer::Instance> layerInstance;
        if (layer::supportsInstance(*info)) {
            try {
                std::unique_ptr<layer::Instance> newInstance{
                    std::make_unique<layer::Instance>(
                        gipa, CreateInstance,
                        *global->layer,
                        *info, alloc, instance
                    )
                };
                layerInstance.swap(newInstance); // Required due to no-move constraint
            } catch (const std::exception& e) {
                LOG(Error) << "An error occured while initializing the lsfg-vk instance:";
                LOG(Error) << "- " << e.what();
                return VK_ERROR_INITIALIZATION_FAILED;
            }
        } else {
            auto result{CreateInstance(info, alloc, instance)};
            if (result != VK_SUCCESS) {
                // Caused by the application, no need to log
                return result;
            }
        }

        // Emplace instance data
        auto* DestroyInstance{reinterpret_cast<PFN_vkDestroyInstance>(
            gipa(*instance, "vkDestroyInstance"))};
        ASSERT_FATAL(DestroyInstance, "Failed to fetch vkDestroyInstance")

        try {
            auto* EnumeratePhysicalDevices{reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
                gipa(*instance, "vkEnumeratePhysicalDevices"))};
            if (!EnumeratePhysicalDevices) {
                throw std::runtime_error("Failed to fetch vkEnumeratePhysicalDevices");
            }

            uint32_t physdevCount{};
            auto result{EnumeratePhysicalDevices(*instance, &physdevCount, VK_NULL_HANDLE)};
            if (result != VK_SUCCESS) {
                throw std::runtime_error("Failed to enumerate physical devices");
            }

            std::vector<VkPhysicalDevice> physdevs(physdevCount);
            result = EnumeratePhysicalDevices(*instance, &physdevCount, physdevs.data());
            if (result != VK_SUCCESS) {
                throw std::runtime_error("Failed to enumerate physical devices");
            }

            const std::unique_lock<std::shared_mutex> lock(global->mutex);

            for (const auto& physdev : physdevs) {
                global->physicalDeviceMap.emplace(physdev, *instance);
            }

            global->instances.emplace(*instance, std::make_unique<InstanceData>(InstanceData {
                .instance = *instance,
                .physicalDevices = std::move(physdevs),
                .GetInstanceProcAddr = gipa,
                .DestroyInstance = DestroyInstance,
                .layer = std::move(layerInstance),

                .GetPhysicalDeviceSurfaceSupportKHR =
                    reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceSupportKHR>(
                        gipa(*instance, "vkGetPhysicalDeviceSurfaceSupportKHR"))
            }));
        } catch (const std::exception& e) {
            LOG(Error) << "An error occured while initializing the lsfg-vk instance:";
            LOG(Error) << "- " << e.what();

            DestroyInstance(*instance, alloc);
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        return VK_SUCCESS;
    }

    /// Get instance-level function pointers
    PFN_vkVoidFunction myvkGetInstanceProcAddr(VkInstance instance, const char* name) noexcept {
        if (!name) {
            return nullptr;
        }

        // Pre-instance functions
        const std::string_view view{name};
        if (view == "vkGetInstanceProcAddr") {
            return reinterpret_cast<PFN_vkVoidFunction>(myvkGetInstanceProcAddr);
        }
        if (view == "vkCreateInstance") {
            return reinterpret_cast<PFN_vkVoidFunction>(myvkCreateInstance);
        }

        if (!instance) {
            return nullptr; // Unable to query next layer without instance
        }

        // Instance functions
        PFN_vkGetInstanceProcAddr GetInstanceProcAddr{nullptr};
        {
            const std::shared_lock<std::shared_mutex> lock(global->mutex);

            const auto it{global->instances.find(instance)};
            if (it == global->instances.end()) {
                return nullptr;
            }

            const auto funcIt{global->funcMap.find(view)};
            if (funcIt != global->funcMap.end()) {
                return funcIt->second;
            }

            GetInstanceProcAddr = it->second->GetInstanceProcAddr;
        }

        return GetInstanceProcAddr(instance, name);
    }

    /// Destroy instance
    void myvkDestroyInstance(VkInstance instance, const VkAllocationCallbacks* alloc) noexcept {
        PFN_vkDestroyInstance DestroyInstance{nullptr};
        {
            const std::unique_lock<std::shared_mutex> lock(global->mutex);

            const auto it{global->instances.find(instance)};
            if (it == global->instances.end()) {
                return;
            }

            DestroyInstance = it->second->DestroyInstance;

            for (const auto& physicalDevice : it->second->physicalDevices)
                global->physicalDeviceMap.erase(physicalDevice);
            global->instances.erase(it);
        }

        DestroyInstance(instance, alloc);
    }

    /// Data associated with each device
    struct DeviceData {
        VkDevice device;
        VkPhysicalDevice physicalDevice;
        PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
        PFN_vkSetDeviceLoaderData SetDeviceLoaderData;
        PFN_vkDestroyDevice DestroyDevice;
        std::unique_ptr<layer::Device> layer;
    };

    /// Create device
    VkResult myvkCreateDevice(
        VkPhysicalDevice physicalDevice,
        const VkDeviceCreateInfo* info,
        const VkAllocationCallbacks* alloc,
        VkDevice* device
    ) noexcept {
        // Apply layer chaining
        const auto* chain{static_cast<const VkLayerDeviceCreateInfo*>(info->pNext)};
        while (chain && (chain->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO
                || chain->function != VK_LAYER_LINK_INFO)) {
            chain = static_cast<const VkLayerDeviceCreateInfo*>(chain->pNext);
        }
        ASSERT_FATAL(chain, "Unable to find layer device create info in pNext chain")

        const auto* layerInfo{chain->u.pLayerInfo};
        ASSERT_FATAL(layerInfo, "Device layer info is null")

        PFN_vkGetDeviceProcAddr gdpa{layerInfo->pfnNextGetDeviceProcAddr};
        ASSERT_FATAL(gdpa, "Function pointer to vkGetDeviceProcAddr is null")

        const_cast<VkLayerDeviceCreateInfo*>(chain)->u.pLayerInfo = layerInfo->pNext;

        // Fetch loader functions
        chain = static_cast<const VkLayerDeviceCreateInfo*>(info->pNext);
        while (chain && (chain->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO
                || chain->function != VK_LOADER_DATA_CALLBACK)) {
            chain = static_cast<const VkLayerDeviceCreateInfo*>(chain->pNext);
        }
        ASSERT_FATAL(chain, "Unable to find loader data callback in pNext chain")

        PFN_vkSetDeviceLoaderData SetDeviceLoaderData{chain->u.pfnSetDeviceLoaderData};
        ASSERT_FATAL(SetDeviceLoaderData, "Function pointer to vkSetDeviceLoaderData is null")

        // Fetch instance data
        PFN_vkGetInstanceProcAddr gipa{nullptr};
        VkInstance instance{VK_NULL_HANDLE};
        layer::Instance* layerInstance{};

        {
            const std::shared_lock<std::shared_mutex> lock(global->mutex);

            const auto it{global->physicalDeviceMap.find(physicalDevice)};
            ASSERT_FATAL(it != global->physicalDeviceMap.end(), "Physical device not found in map")

            const auto instanceIt{global->instances.find(it->second)};
            ASSERT_FATAL(instanceIt != global->instances.end(), "Instance data not found in map")

            const auto& data{instanceIt->second};
            gipa = data->GetInstanceProcAddr;
            instance = data->instance;
            if (data->layer)
                layerInstance = &*data->layer;
        }

        auto* CreateDevice{reinterpret_cast<PFN_vkCreateDevice>(
            gipa(instance, "vkCreateDevice"))};
        ASSERT_FATAL(CreateDevice, "Failed to fetch vkCreateDevice")

        // Create device
        std::unique_ptr<layer::Device> layerDevice;
        if (layerInstance && layer::supportsDevice(*info)) {
            try {
                std::unique_ptr<layer::Device> newDevice{
                    std::make_unique<layer::Device>(
                        gdpa, CreateDevice, SetDeviceLoaderData,
                        *global->layer, *layerInstance,
                        physicalDevice, *info, alloc, device
                    )
                };
                layerDevice.swap(newDevice); // Required due to no-move constraint
            } catch (const std::exception& e) {
                LOG(Error) << "An error occured while initializing the lsfg-vk device:";
                LOG(Error) << "- " << e.what();
                return VK_ERROR_INITIALIZATION_FAILED;
            }
        } else {
            auto result{CreateDevice(physicalDevice, info, alloc, device)};
            if (result != VK_SUCCESS) {
                // Caused by the application, no need to log
                return result;
            }
        }

        // Emplace device data
        auto* DestroyDevice{reinterpret_cast<PFN_vkDestroyDevice>(
            gdpa(*device, "vkDestroyDevice"))};
        ASSERT_FATAL(DestroyDevice, "Failed to fetch vkDestroyDevice")

        try {
            const std::unique_lock<std::shared_mutex> lock(global->mutex);

            global->devices.emplace(*device, std::make_unique<DeviceData>(DeviceData {
                .device = *device,
                .physicalDevice = physicalDevice,
                .GetDeviceProcAddr = gdpa,
                .SetDeviceLoaderData = SetDeviceLoaderData,
                .DestroyDevice = DestroyDevice,
                .layer = std::move(layerDevice),
            }));
        } catch (const std::exception& e) {
            LOG(Error) << "An error occured while initializing the lsfg-vk device:";
            LOG(Error) << "- " << e.what();

            DestroyDevice(*device, alloc);
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        return VK_SUCCESS;
    }

    /// Get device-level function pointers
    PFN_vkVoidFunction myvkGetDeviceProcAddr(VkDevice device, const char* name) noexcept {
        if (!name || !device) {
            return nullptr;
        }

        PFN_vkGetDeviceProcAddr GetDeviceProcAddr{nullptr};
        {
            const std::shared_lock<std::shared_mutex> lock(global->mutex);

            const auto it{global->devices.find(device)};
            if (it == global->devices.end()) {
                return nullptr;
            }

            const auto funcIt{global->funcMap.find(std::string_view(name))};
            if (funcIt != global->funcMap.end()) {
                return funcIt->second;
            }

            GetDeviceProcAddr = it->second->GetDeviceProcAddr;
        }

        return GetDeviceProcAddr(device, name);
    }

    /// Destroy device
    void myvkDestroyDevice(VkDevice device, const VkAllocationCallbacks* alloc) noexcept {
        PFN_vkDestroyDevice DestroyDevice{nullptr};
        {
            const std::unique_lock<std::shared_mutex> lock(global->mutex);

            const auto it{global->devices.find(device)};
            if (it == global->devices.end()) {
                return;
            }

            DestroyDevice = it->second->DestroyDevice;

            global->devices.erase(it);
        }

        DestroyDevice(device, alloc);
    }

    /// Data associated with each swapchain
    struct SwapchainData {
        VkSwapchainKHR swapchain;
        PFN_vkDestroySwapchainKHR DestroySwapchain;
        std::unique_ptr<layer::Swapchain> layer;

        PFN_vkQueuePresentKHR QueuePresentKHR;
    };

    /// Create swapchain
    VkResult myvkCreateSwapchainKHR(
        VkDevice device,
        const VkSwapchainCreateInfoKHR* info,
        const VkAllocationCallbacks* alloc,
        VkSwapchainKHR* swapchain
    ) noexcept {
        // Fetch device & instance data
        PFN_vkGetDeviceProcAddr gdpa{nullptr};
        layer::Device* layerDevice{};

        {
            const std::shared_lock<std::shared_mutex> lock(global->mutex);

            const auto it{global->devices.find(device)};
            ASSERT_FATAL(it != global->devices.end(), "Device not found in map")

            const auto& data{it->second};
            gdpa = data->GetDeviceProcAddr;
            if (data->layer)
                layerDevice = &*data->layer;
        }

        auto* CreateSwapchain{reinterpret_cast<PFN_vkCreateSwapchainKHR>(
            gdpa(device, "vkCreateSwapchainKHR"))};
        ASSERT_FATAL(CreateSwapchain, "Failed to fetch vkCreateSwapchainKHR")

        // Create swapchain
        std::unique_ptr<layer::Swapchain> layerSwapchain;
        if (layerDevice) {
            try {
                std::unique_ptr<layer::Swapchain> newSwapchain{
                    layerDevice->createSwapchain(CreateSwapchain, *info, alloc, swapchain)
                };
                layerSwapchain.swap(newSwapchain); // Required due to no-move constraint
            } catch (const std::exception& e) {
                LOG(Error) << "An error occured while initializing the lsfg-vk swapchain:";
                LOG(Error) << "- " << e.what();
                return VK_ERROR_INITIALIZATION_FAILED;
            }
        } else {
            auto res{CreateSwapchain(device, info, alloc, swapchain)};
            if (res != VK_SUCCESS) {
                // Caused by the application, no need to log
                return res;
            }
        }

        // Emplace swapchain data
        auto* DestroySwapchain{reinterpret_cast<PFN_vkDestroySwapchainKHR>(
            gdpa(device, "vkDestroySwapchainKHR"))};
        ASSERT_FATAL(DestroySwapchain, "Failed to fetch vkDestroySwapchainKHR")

        try {
            const std::unique_lock<std::shared_mutex> lock(global->mutex);

            global->swapchains.emplace(*swapchain, std::make_unique<SwapchainData>(SwapchainData {
                .swapchain = *swapchain,
                .DestroySwapchain = DestroySwapchain,
                .layer = std::move(layerSwapchain),

                .QueuePresentKHR = reinterpret_cast<PFN_vkQueuePresentKHR>(
                    gdpa(device, "vkQueuePresentKHR"))
            }));
        } catch (const std::exception& e) {
            LOG(Error) << "An error occured while initializing the lsfg-vk swapchain:";
            LOG(Error) << "- " << e.what();

            DestroySwapchain(device, *swapchain, alloc);
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        return VK_SUCCESS;
    }

    /// Destroy swapchain
    void myvkDestroySwapchainKHR(
        VkDevice device,
        VkSwapchainKHR swapchain,
        const VkAllocationCallbacks* alloc
    ) noexcept {
        PFN_vkDestroySwapchainKHR DestroySwapchain{nullptr};
        {
            const std::unique_lock<std::shared_mutex> lock(global->mutex);

            const auto it{global->swapchains.find(swapchain)};
            if (it == global->swapchains.end()) {
                return;
            }

            DestroySwapchain = it->second->DestroySwapchain;

            global->swapchains.erase(it);
        }

        DestroySwapchain(device, swapchain, alloc);
    }
}

namespace {
    #define X_DECL(type, name) type name
    #define X_NAME(type, name) name

    #define MAKE_FN(obj, ret, name, err) \
        ret myvk##name(ARGS(X_DECL)) { \
            return forward<ret>( \
                &obj##Data::name, \
                &layer::obj::name, \
                err, \
                #name, \
                ARGS(X_NAME) \
            ); \
        } \
        static_assert(std::is_same_v<decltype(&myvk##name), PFN_vk##name>);

    template<typename Ret, typename... Args, typename V, typename V2,
        typename S, typename P, typename F, typename C, typename... Params>
    inline Ret forward(P S::*pointer, F (C::*method)(P, V, Params...), Ret err,
            const char* name, V vktype0, V2 vktype1, Args&&... args) {
        // NOTE: It is assumed that the Vulkan API externally synchronizes any access
        // that could modify the objects being used. Therefore, only a shared lock is used.
        const std::shared_lock<std::shared_mutex> lock(global->mutex);

#define RETURN(val) \
    if constexpr (std::is_same_v<Ret, VkResult>) { \
        return val; \
    } else { \
        return; \
    }

        // Acquire XData data from VkX
        S* data{nullptr};
#define FIND(name, map, key) \
    const auto name{(map).find(key)}; \
    if ((name) == (map).end()) { \
        RETURN(VK_ERROR_INITIALIZATION_FAILED) \
    }
        if constexpr (std::is_same_v<V, VkPhysicalDevice>) {
            FIND(it0, global->physicalDeviceMap, vktype0)
            FIND(it1, global->instances, it0->second)
            data = &*it1->second;
        } else if constexpr (std::is_same_v<V2, const VkPresentInfoKHR*>) {
            FIND(it1, global->swapchains, *vktype1->pSwapchains)
            data = &*it1->second;
        }
#undef FIND

        // If disabled, call the next layer's function directly
        const P ptr{data->*pointer};
        if (!data->layer) {
            return ptr(vktype0, vktype1, std::forward<Args>(args)...);
        }

        // Try call and return appropriately
        try {
            C& obj{*data->layer};
            if constexpr (std::is_same_v<Ret, F>) {
                return (obj.*method)(ptr, vktype0, vktype1, std::forward<Args>(args)...);
            } else if constexpr (std::is_same_v<Ret, VkResult>) {
                (obj.*method)(ptr, vktype0, vktype1, std::forward<Args>(args)...);
                return VK_SUCCESS;
            }
        } catch (const vk::SystemError& e) {
            if (e.code() != vk::Result::eErrorOutOfDateKHR) {
                LOG(Warning) << "A Vulkan error occured while calling " << name;
                LOG(Warning) << "- " << vk::to_string(vk::Result(e.code().value()));
            }
            RETURN(err)
        } catch (const std::exception& e) {
            LOG(Warning) << "An error occured while calling " << name;
            LOG(Warning) << "- " << e.what();
            RETURN(err)
        }
#undef RETURN
    }

    #define ARGS(X) \
        X(VkPhysicalDevice, physicalDevice), \
        X(uint32_t, queueFamilyIndex), \
        X(VkSurfaceKHR, surface), \
        X(VkBool32*, supported)
    MAKE_FN(Instance, VkResult, GetPhysicalDeviceSurfaceSupportKHR, VK_ERROR_UNKNOWN)
    #undef ARGS

    #define ARGS(X) \
        X(VkQueue, queue), \
        X(const VkPresentInfoKHR*, info)
    MAKE_FN(Swapchain, VkResult, QueuePresentKHR, VK_ERROR_OUT_OF_DATE_KHR)
    #undef ARGS
}

/// Vulkan layer entrypoint
__attribute__((visibility("default")))
VkResult vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* pVersionStruct) {
    // Ensure loader compatibility
    if (!pVersionStruct
        || pVersionStruct->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT
        || pVersionStruct->loaderLayerInterfaceVersion < 2)
        return VK_ERROR_INITIALIZATION_FAILED;

    // If the layer has already been initialized, skip
    if (global) {
        pVersionStruct->loaderLayerInterfaceVersion = 2;
        pVersionStruct->pfnGetPhysicalDeviceProcAddr = nullptr;
        pVersionStruct->pfnGetDeviceProcAddr = myvkGetDeviceProcAddr;
        pVersionStruct->pfnGetInstanceProcAddr = myvkGetInstanceProcAddr;
        return VK_SUCCESS;
    }

    // Initialize global info
    try {
        global = new GlobalInfo { // NOLINT (memory management)
            #define VK(val) reinterpret_cast<PFN_vkVoidFunction>(val)
            .funcMap = {
                { "vkGetDeviceProcAddr", VK(
                    myvkGetDeviceProcAddr) },

                { "vkDestroyInstance", VK(
                    myvkDestroyInstance) },
                { "vkCreateDevice",  VK(
                    myvkCreateDevice) },
                { "vkDestroyDevice", VK(
                    myvkDestroyDevice) },
                { "vkCreateSwapchainKHR", VK(
                    myvkCreateSwapchainKHR) },
                { "vkDestroySwapchainKHR", VK(
                    myvkDestroySwapchainKHR) },

                { "vkGetPhysicalDeviceSurfaceSupportKHR", VK(
                    myvkGetPhysicalDeviceSurfaceSupportKHR) },
                { "vkQueuePresentKHR", VK(
                    myvkQueuePresentKHR) }
            },
            .layer = std::make_unique<layer::Layer>()
        };

        if (!global->layer->active()) { // No profile available
            delete global; // NOLINT (memory management)
            global = nullptr;

            return VK_ERROR_INITIALIZATION_FAILED;
        }
    } catch (const std::exception& e) {
        LOG(Error) << "Failed to initialize global info:";
        LOG(Error) << "- " << e.what();
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    // Emplace function pointers/version
    pVersionStruct->loaderLayerInterfaceVersion = 2;
    pVersionStruct->pfnGetPhysicalDeviceProcAddr = nullptr;
    pVersionStruct->pfnGetDeviceProcAddr = myvkGetDeviceProcAddr;
    pVersionStruct->pfnGetInstanceProcAddr = myvkGetInstanceProcAddr;
    return VK_SUCCESS;
}
