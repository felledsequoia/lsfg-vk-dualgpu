/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

#include "../hooks.hpp"

#include <cstddef>
#include <vector>
#include <vk>

namespace lsfgvk::layer {

    ///
    /// A vsync-paced swapchain implementation.
    ///
    /// This swapchain inserts a fixed amount of frames without performing any frame pacing,
    /// instead relying on the Vsync present mode to pace frames to the display's refresh rate.
    ///
    /// This results in perfect frame pacing, if the game runs at a steady framerate and the target
    /// fps is exactly the same as the display's refresh rate. In any other scenario however,
    /// this will caused stuttery and incorrect frame pacing.
    ///
    class VsyncSwapchain : public Swapchain {
    public:
        /// See hooks.hpp
        VsyncSwapchain(
            PFN_vkCreateSwapchainKHR createFunc,
            Layer& layerHook,
            Instance& instanceHook,
            Device& deviceHook,
            VkSwapchainCreateInfoKHR info,
            const VkAllocationCallbacks* alloc,
            VkSwapchainKHR* swapchain
        );

        /// Reimplement vkQueuePresentKHR
        VkResult QueuePresentKHR(
            PFN_vkQueuePresentKHR fetchFunc,
            VkQueue queue,
            const VkPresentInfoKHR* presentInfo
        ) override;
    private:
        struct SyncPass {
            vk::UniqueCommandBuffer copyCmdbuf;
            vk::UniqueSemaphore presentSemaphore;
            struct InnerSyncPass {
                vk::UniqueCommandBuffer copyCmdbuf;
                vk::UniqueSemaphore acquireSemaphore;
                vk::UniqueSemaphore copySemaphore;
            };
            std::vector<InnerSyncPass> innerSyncPasses;
        };
        std::vector<SyncPass> m_syncPasses;

        void resizeInnerSyncPasses(size_t minSize);
    };

}
