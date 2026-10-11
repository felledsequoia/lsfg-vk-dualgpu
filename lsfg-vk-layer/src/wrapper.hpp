/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

#include "lsfg-vk/lsfgvk.hpp"
#include "lsfg-vk-utils/config.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vk>

namespace lsfgvk::layer {

    class ContextWrapper;

    ///
    /// Return the frame generation GPU requested through LSFGVK_FG_GPU, if any.
    ///
    std::optional<std::string> requestedFrameGenerationGpu();

    ///
    /// Vulkan device on the frame generation GPU, used to move frames between GPUs
    /// (only exists in cross-GPU mode).
    ///
    struct BridgeDevice {
        vk::detail::DispatchLoaderDynamic dld;
        vk::Instance instance;
        vk::PhysicalDevice physdev;
        vk::Device device;
        vk::Queue queue;
        uint32_t qfi{0};
        vk::CommandPool commandPool;
        vk::DeviceSize hostAlignment{4096};
    };

    ///
    /// Frame generation instance wrapper
    ///
    /// @throws vk::SystemError on failure
    /// @throws std::runtime_error on failure
    ///
    class InstanceWrapper {
        friend class ContextWrapper;
    public:
        ///
        /// Create a instance wrapper for lsfg-vk
        ///
        InstanceWrapper(
            const vk::detail::DispatchLoaderDynamic& dld,
            const vk::Device& device,
            const vk::PhysicalDevice& physdev,
            const utils::Configuration& config
        );

        ///
        /// Create a new pipeline
        ///
        std::unique_ptr<ContextWrapper> createPipeline(
            const utils::Profile& profile,
            uint32_t width,
            uint32_t height
        );

        // Non-copyable, non-movable
        InstanceWrapper(const InstanceWrapper&) = delete;
        InstanceWrapper& operator=(const InstanceWrapper&) = delete;
        InstanceWrapper(InstanceWrapper&&) = delete;
        InstanceWrapper& operator=(InstanceWrapper&&) = delete;
        ~InstanceWrapper() = default;
    private:
        vk::detail::DispatchLoaderDynamic m_dld;
        vk::Device m_device;
        vk::PhysicalDevice m_physdev;

        std::unique_ptr<lsfgvk::Instance> m_lsfgvkInstance;
        std::function<void()> m_lazyInitializer;

        // Cross-GPU mode (frame generation on another GPU than rendering)
        bool m_crossGpu{false};
        std::string m_fgDeviceId;
        BridgeDevice* m_bridge{nullptr}; // Intentionally leaked (like the lsfg-vk instance)
        vk::DeviceSize m_hostAlignment{4096};
    };

    ///
    /// Host allocation imported into both the render and the frame generation device
    ///
    struct HostBuffer {
        std::unique_ptr<void, decltype(&std::free)> memory{nullptr, &std::free};
        vk::DeviceSize size{0};
        vk::UniqueBuffer renderBuffer;
        vk::UniqueDeviceMemory renderMemory;
        vk::UniqueBuffer bridgeBuffer;
        vk::UniqueDeviceMemory bridgeMemory;
    };

    ///
    /// Frame generation context wrapper
    ///
    /// @throws vk::SystemError on failure
    /// @throws std::runtime_error on failure
    ///
    class ContextWrapper {
        friend class InstanceWrapper;
    public:
        ///
        /// Dispatch frame generation based on a swapchain image
        ///
        /// This will copy the swapchain image into the lsfg-vk context, dispatch generation
        /// of the specified number of frames.
        ///
        /// Will block until the previous dispatch has been exhausted.
        ///
        void dispatch(
            const vk::CommandBuffer& cmdbuf,
            const vk::Queue& queue,
            const vk::Image& swapchainImage,
            std::vector<vk::Semaphore> waitSemaphores,
            uint32_t imagesToInsert
        );

        ///
        /// Acquire a generated image
        ///
        /// This will copy the current generated image from the lsfg-vk context
        /// into the specified swapchain image and trigger generation of the next frame.
        ///
        void acquire(
            const vk::CommandBuffer& cmdbuf,
            const vk::Queue& queue,
            const vk::Image& swapchainImage,
            std::vector<vk::Semaphore> waitSemaphores,
            std::vector<vk::Semaphore> signalSemaphores
        );

        // Non-copyable, non-movable
        ContextWrapper(const ContextWrapper&) = delete;
        ContextWrapper& operator=(const ContextWrapper&) = delete;
        ContextWrapper(ContextWrapper&&) = delete;
        ContextWrapper& operator=(ContextWrapper&&) = delete;
        ~ContextWrapper();
    private:
        std::reference_wrapper<InstanceWrapper> m_instance;

        std::unique_ptr<lsfgvk::Context> m_lsfgvkContext;
        uint64_t m_iteration{0};
        uint32_t m_remainingImages{0};

        std::pair<vk::UniqueSemaphore, uint64_t> m_syncSemaphore;
        std::pair<vk::UniqueImage, vk::UniqueDeviceMemory> m_sourceImage;
        std::pair<vk::UniqueImage, vk::UniqueDeviceMemory> m_destinationImage;
        vk::UniqueFence m_completionFence;
        vk::Extent2D m_extent;

        // Cross-GPU mode state. In this mode m_syncSemaphore, m_sourceImage and
        // m_destinationImage live on the bridge device (frame generation GPU).
        struct CrossState {
            HostBuffer upload; // render GPU -> frame generation GPU
            std::array<HostBuffer, 2> download; // frame generation GPU -> render GPU
            uint32_t downloadIndex{0};

            // Render device resources
            std::pair<vk::UniqueImage, vk::UniqueDeviceMemory> uploadImage;
            std::pair<vk::UniqueImage, vk::UniqueDeviceMemory> downloadImage;
            vk::UniqueFence uploadFence;
            std::array<vk::UniqueFence, 2> downloadFences;
            std::array<bool, 2> downloadPending{false, false};

            // Bridge device resources
            vk::UniqueCommandBuffer uploadCmdbuf;
            vk::UniqueCommandBuffer downloadCmdbuf;
            vk::UniqueFence bridgeUploadFence;
            vk::UniqueFence bridgeDownloadFence;
            bool bridgeUploadPending{false};
        };
        std::unique_ptr<CrossState> m_cross;

        ContextWrapper(
            InstanceWrapper& instance,
            const utils::Profile& profile,
            uint32_t width,
            uint32_t height
        );

        void dispatchCross(
            const vk::CommandBuffer& cmdbuf,
            const vk::Queue& queue,
            const vk::Image& swapchainImage,
            std::vector<vk::Semaphore> waitSemaphores,
            uint32_t imagesToInsert
        );

        void acquireCross(
            const vk::CommandBuffer& cmdbuf,
            const vk::Queue& queue,
            const vk::Image& swapchainImage,
            std::vector<vk::Semaphore> waitSemaphores,
            std::vector<vk::Semaphore> signalSemaphores
        );
    };

}
