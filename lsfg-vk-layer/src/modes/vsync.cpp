/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "vsync.hpp"
#include "../hooks.hpp"
#include "../wrapper.hpp"

#include "lsfg-vk-helper/vkhelper.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <vk>

using namespace lsfgvk::layer;

namespace {
    /// Modify swapchain create info
    VkSwapchainCreateInfoKHR modifySwapchainCreateInfo(
        VkSwapchainCreateInfoKHR info,
        const Layer& layerHook,
        const Device& deviceHook
    ) {
        const auto& profile{layerHook.profile()};

        // Allow reading and writing from swapchain images
        info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

        // Increase swapchain image count
        if (!profile.preserveSwapchainImageCount) {
            const auto surfaceCaps{deviceHook.physdev().getSurfaceCapabilitiesKHR(
                static_cast<vk::SurfaceKHR>(info.surface),
                deviceHook.dld()
            )};
            info.minImageCount += (profile.multiplier - 1) + 1; // Inserted frames + delayed frame
            info.minImageCount = std::min({
                info.minImageCount,
                8U,
                surfaceCaps.maxImageCount == 0 ? 999U : surfaceCaps.maxImageCount
            });
        }

        // Override the present mode if requested
        if (profile.overridePresentMode) {
            info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        }

        return info;
    }
}

VsyncSwapchain::VsyncSwapchain(
    PFN_vkCreateSwapchainKHR createFunc,
    Layer& layerHook,
    Instance& instanceHook,
    Device& deviceHook,
    VkSwapchainCreateInfoKHR info,
    const VkAllocationCallbacks* alloc,
    VkSwapchainKHR* swapchain
) : Swapchain(
        createFunc,
        layerHook,
        instanceHook,
        deviceHook,
        modifySwapchainCreateInfo(
            info,
            layerHook,
            deviceHook
        ),
        alloc,
        swapchain
) {
    this->m_syncPasses.resize(this->m_swapchainImages.size());
    for (auto& syncPass : this->m_syncPasses) {
        syncPass.copyCmdbuf = vkhelper::createCommandBuffer(
            deviceHook.dld(),
            deviceHook.device(),
            *deviceHook.commandPool()
        );
        deviceHook.setDeviceLoaderData()(deviceHook.device(), *syncPass.copyCmdbuf);
        syncPass.presentSemaphore = vkhelper::createSemaphore(
            deviceHook.dld(),
            deviceHook.device()
        );
    }

    const auto& profile{layerHook.profile()};
    this->resizeInnerSyncPasses(profile.multiplier - 1);
}

void VsyncSwapchain::resizeInnerSyncPasses(size_t minSize) {
    const auto& deviceHook{this->m_device.get()};

    for (auto& syncPass : this->m_syncPasses) {
        if (syncPass.innerSyncPasses.size() >= minSize) {
            continue;
        }

        syncPass.innerSyncPasses.resize(minSize);
        for (auto& innerSyncPass : syncPass.innerSyncPasses) {
            if (innerSyncPass.copyCmdbuf) { // Is initialized already
                continue;
            }

            innerSyncPass.copyCmdbuf = vkhelper::createCommandBuffer(
                deviceHook.dld(),
                deviceHook.device(),
                *deviceHook.commandPool()
            );
            deviceHook.setDeviceLoaderData()(deviceHook.device(), *innerSyncPass.copyCmdbuf);
            innerSyncPass.acquireSemaphore = vkhelper::createSemaphore(
                deviceHook.dld(),
                deviceHook.device()
            );
            innerSyncPass.copySemaphore = vkhelper::createSemaphore(
                deviceHook.dld(),
                deviceHook.device()
            );
        }
    }
}

namespace {
    /// Convert present info semaphores into C++ representation
    std::vector<vk::Semaphore> intoCpp(const VkPresentInfoKHR& info) {
        std::vector<vk::Semaphore> waitSemaphores;
        waitSemaphores.reserve(info.waitSemaphoreCount);

        for (size_t i = 0; i < info.waitSemaphoreCount; i++) {
            waitSemaphores.emplace_back(info.pWaitSemaphores[i]);
        }

        return waitSemaphores;
    }
}

VkResult VsyncSwapchain::QueuePresentKHR(
    PFN_vkQueuePresentKHR fetchFunc,
    VkQueue queue,
    const VkPresentInfoKHR* presentInfo
) {
    const auto status{Swapchain::QueuePresentKHR(fetchFunc, queue, presentInfo)};
    if (!this->m_lsfgvkContext) {
        return fetchFunc(queue, presentInfo);
    }

    const auto& layerHook{this->m_layer.get()};
    const auto& deviceHook{this->m_device.get()};

    const auto& profile{layerHook.profile()};
    layer::recordPresentCall(true);
    const auto timed = [](auto&& fn) {
        const auto t0{std::chrono::steady_clock::now()};
        auto r{fn()};
        return std::pair{std::move(r), std::chrono::duration<double>(
            std::chrono::steady_clock::now() - t0).count()};
    };

    if (status == VK_ERROR_OUT_OF_DATE_KHR) {
        this->resizeInnerSyncPasses(profile.multiplier - 1);
    }

    const vk::Queue presentQueue{queue};
    const auto& presentImage{this->m_swapchainImages.at(*presentInfo->pImageIndices)};
    const auto& syncPass{this->m_syncPasses.at(*presentInfo->pImageIndices)};

    // Update present mode if requested
    const VkPresentModeKHR presentMode{VK_PRESENT_MODE_FIFO_KHR};

    if (profile.overridePresentMode) {
        auto* nextInfo{static_cast<VkBaseOutStructure*>(const_cast<void*>(presentInfo->pNext))};
        while (nextInfo) {
            if (nextInfo->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT) {
                reinterpret_cast<VkSwapchainPresentModeInfoEXT*>(
                    nextInfo
                )->pPresentModes = &presentMode;
            }

            nextInfo = nextInfo->pNext;
        }
    }

    // Dispatch frame generation
    const uint32_t imagesToInsert{profile.multiplier - 1};

    this->m_lsfgvkContext->dispatch(
        *syncPass.copyCmdbuf,
        presentQueue,
        presentImage,
        intoCpp(*presentInfo),
        imagesToInsert
    );

    // Insert generated frames into swapchain
    for (size_t i = 0; i < imagesToInsert; i++) {
        const auto& innerSyncPass{syncPass.innerSyncPasses.at(i)};

        // Acquire swapchain image
        const auto [acquireResult, acquireTime]{timed([&]() {
            return deviceHook.device().acquireNextImageKHR(
               this->m_swapchain,
               UINT64_MAX,
               *innerSyncPass.acquireSemaphore,
               nullptr,
               deviceHook.dld()
            );
        })};
        layer::recordAcquireTime(acquireTime);

        // Copy generated frame into swapchain image
        const auto& swapchainImage{this->m_swapchainImages.at(acquireResult.value)};

        std::vector<vk::Semaphore> signalSemaphores = { *innerSyncPass.copySemaphore };
        if (i == (imagesToInsert - 1)) {
            signalSemaphores.push_back(*syncPass.presentSemaphore);
        }

        this->m_lsfgvkContext->acquire(
            *innerSyncPass.copyCmdbuf,
            presentQueue,
            swapchainImage,
            { *innerSyncPass.acquireSemaphore },
            signalSemaphores
        );

        // Present swapchain image
        VkSemaphore copySemaphore2{*innerSyncPass.copySemaphore}; // NOLINT (32-bit const)
        const VkPresentInfoKHR presentInfo2{
            .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
            .pNext = (i == 0) ? static_cast<const void*>(presentInfo->pNext) : nullptr,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores = &copySemaphore2,
            .swapchainCount = 1,
            .pSwapchains = presentInfo->pSwapchains,
            .pImageIndices = &acquireResult.value
        };
        const auto [result, presentTime]{timed([&]() { return fetchFunc(queue, &presentInfo2); })};
        layer::recordPresentTime(presentTime);
        if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
            throw vk::SystemError(result, vk::errorCategory());
        }
    }

    // Present the original image
    VkSemaphore presentSemaphore2{*syncPass.presentSemaphore}; // NOLINT (32-bit const)
    const VkPresentInfoKHR presentInfo2{
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &presentSemaphore2,
        .swapchainCount = 1,
        .pSwapchains = presentInfo->pSwapchains,
        .pImageIndices = presentInfo->pImageIndices
    };
    const auto [result, presentTime]{timed([&]() { return fetchFunc(queue, &presentInfo2); })};
    layer::recordPresentTime(presentTime);
    layer::recordPresentCall(false);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        throw vk::SystemError(result, vk::errorCategory());
    }

    return result;
}
