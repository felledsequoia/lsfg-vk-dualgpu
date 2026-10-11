/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

#include "wrapper.hpp"

#include "lsfg-vk-utils/config.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <vector>
#include <vk>

namespace lsfgvk::layer {

#define GETTER(name) \
    [[nodiscard]] inline const auto& name() const noexcept { return this->m_##name; }

    ///
    /// Vulkan layer hook
    ///
    /// @throws std::system_error if an internal error occurs
    /// @throws std::runtime_error if an internal error occurs
    ///
    class Layer {
    public:
        ///
        /// Create the layer for lsfg-vk
        ///
        /// @throws std::ios_base::failure if an internal error occurs
        /// @throws std::filesystem::filesystem_error if an internal error occurs
        ///
        Layer();

        ///
        /// Check if the configuration is still up to date and refresh if needed.
        ///
        /// @returns Returns true if the configuration is out of date and has been reloaded.
        ///
        bool update();

        ///
        /// Check if the layer should be active
        ///
        [[nodiscard]] bool active() const noexcept { return this->m_hasProfile; }

        // Various getters
        GETTER(configuration)
        GETTER(profile)

        // Non-copyable, non-movable
        Layer(const Layer&) = delete;
        Layer& operator=(const Layer&) = delete;
        Layer(Layer&&) = delete;
        Layer& operator=(Layer&&) = delete;
        ~Layer() = default;
    private:
        utils::Configuration m_configuration;
        std::optional<utils::ConfigWatcher> m_watcher;

        utils::Profile m_profile;
        bool m_hasProfile{false}; // Always true in Instance / Device / Swapchain
    };

    /// Check if this instance is supported by lsfg-vk
    bool supportsInstance(const VkInstanceCreateInfo& info) noexcept;

    ///
    /// Vulkan instance hook
    ///
    /// @throws vk::SystemError if instance creation fails
    /// @throws std::runtime_error if an internal error occurs
    ///
    class Instance {
    public:
        ///
        /// Create a VkInstance for lsfg-vk
        ///
        Instance(
            PFN_vkGetInstanceProcAddr gipa,
            PFN_vkCreateInstance createFunc,
            Layer& layerHook,
            VkInstanceCreateInfo info,
            const VkAllocationCallbacks* alloc,
            VkInstance* instance
        );

        /// Reimplement vkGetPhysicalDeviceSurfaceSupportKHR
        VkResult GetPhysicalDeviceSurfaceSupportKHR(
            PFN_vkGetPhysicalDeviceSurfaceSupportKHR fetchFunc,
            VkPhysicalDevice physicalDevice,
            uint32_t queueFamilyIndex,
            VkSurfaceKHR surface,
            VkBool32* supported
        );

        // Various getters
        GETTER(dld)
        GETTER(instance)

        // Non-copyable, non-movable
        Instance(const Instance&) = delete;
        Instance& operator=(const Instance&) = delete;
        Instance(Instance&&) = delete;
        Instance& operator=(Instance&&) = delete;
        ~Instance() = default;
    private:
        std::reference_wrapper<Layer> m_layer;

        vk::detail::DispatchLoaderDynamic m_dld; // Instance-level functions only
        vk::Instance m_instance;
    };

    /// Check if this device is supported by lsfg-vk
    bool supportsDevice(const VkDeviceCreateInfo& info) noexcept;

    class Swapchain;

    ///
    /// Vulkan device hook
    ///
    /// @throws vk::SystemError if device creation fails
    /// @throws std::runtime_error if an internal error occurs
    ///
    class Device {
    public:
        ///
        /// Create a VkDevice for lsfg-vk
        ///
        Device(
            PFN_vkGetDeviceProcAddr gdpa,
            PFN_vkCreateDevice createFunc,
            PFN_vkSetDeviceLoaderData loaderData,
            Layer& layerHook,
            Instance& instanceHook,
            VkPhysicalDevice physdev,
            VkDeviceCreateInfo info,
            const VkAllocationCallbacks* alloc,
            VkDevice* device
        );

        ///
        /// Create a VkSwapchain for lsfg-vk
        ///
        std::unique_ptr<Swapchain> createSwapchain(
            PFN_vkCreateSwapchainKHR createFunc,
            VkSwapchainCreateInfoKHR info,
            const VkAllocationCallbacks* alloc,
            VkSwapchainKHR* swapchain
        );

        // Various getters
        GETTER(dld)
        GETTER(device)
        GETTER(physdev)
        GETTER(commandPool)

        GETTER(setDeviceLoaderData)

        GETTER(lsfgvkInstance)

        // Non-copyable, non-movable
        Device(const Device&) = delete;
        Device& operator=(const Device&) = delete;
        Device(Device&&) = delete;
        Device& operator=(Device&&) = delete;
        ~Device() = default;
    private:
        std::reference_wrapper<Layer> m_layer;
        std::reference_wrapper<Instance> m_instance;

        vk::detail::DispatchLoaderDynamic m_dld;
        vk::Device m_device;
        vk::PhysicalDevice m_physdev;
        vk::UniqueCommandPool m_commandPool;

        PFN_vkSetDeviceLoaderData m_setDeviceLoaderData;

        std::unique_ptr<InstanceWrapper> m_lsfgvkInstance;
    };

#undef GETTER

    ///
    /// Vulkan swapchain hook
    ///
    /// @throws vk::SystemError if swapchain creation fails
    /// @throws std::runtime_error if an internal error occurs
    ///
    class Swapchain {
    public:
        /// Reimplement vkQueuePresentKHR
        virtual VkResult QueuePresentKHR(
            PFN_vkQueuePresentKHR fetchFunc,
            VkQueue queue,
            const VkPresentInfoKHR* presentInfo
        );

        // Non-copyable, non-movable
        Swapchain(const Swapchain&) = delete;
        Swapchain& operator=(const Swapchain&) = delete;
        Swapchain(Swapchain&&) = delete;
        Swapchain& operator=(Swapchain&&) = delete;
        virtual ~Swapchain();
    protected:
        std::reference_wrapper<Layer> m_layer;
        std::reference_wrapper<Instance> m_instance;
        std::reference_wrapper<Device> m_device;

        std::unique_ptr<ContextWrapper> m_lsfgvkContext;

        vk::SwapchainKHR m_swapchain;
        std::vector<vk::Image> m_swapchainImages;
        vk::Extent2D m_extent;

        Swapchain(
            PFN_vkCreateSwapchainKHR createFunc,
            Layer& layerHook,
            Instance& instanceHook,
            Device& deviceHook,
            VkSwapchainCreateInfoKHR info,
            const VkAllocationCallbacks* alloc,
            VkSwapchainKHR* swapchain
        );
    };

}
