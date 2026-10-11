/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "debug.hpp"

#include "lsfg-vk-helper/vkhelper.hpp"
#include "lsfg-vk-utils/config.hpp"

#define LSFGVK_EXPOSE_VULKAN 1
#include "lsfg-vk/lsfgvk.hpp"

#include <array>
#include <algorithm>
#include <bitset>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vk>

#include <dlfcn.h>
#include <renderdoc/renderdoc_app.h>

using namespace lsfgvk;

namespace {
    /// Create a Vulkan device
    vk::UniqueDevice createDevice(
        vk::detail::DispatchLoaderDynamic& dld,
        const vk::PhysicalDevice& physdev
    ) {
        constexpr std::array<const char*, 2> extensions{
            vk::KHRExternalMemoryFdExtensionName,
            vk::KHRExternalSemaphoreFdExtensionName
        };

        vk::PhysicalDeviceVulkan14Features vk14Info{
            .hostImageCopy = vk::True,
        };
        const vk::PhysicalDeviceVulkan12Features vk12Info{
            .pNext = &vk14Info,
            .timelineSemaphore = vk::True
        };
        const float queuePriority{1.0F};
        const vk::DeviceQueueCreateInfo queueInfo{
            .queueFamilyIndex = 0, // Will nearly always be graphics
            .queueCount = 1,
            .pQueuePriorities = &queuePriority
        };
        const vk::DeviceCreateInfo deviceInfo{
            .pNext = &vk12Info,
            .queueCreateInfoCount = 1,
            .pQueueCreateInfos = &queueInfo,
            .enabledExtensionCount = static_cast<uint32_t>(extensions.size()),
            .ppEnabledExtensionNames = extensions.data(),
        };
        auto device{physdev.createDeviceUnique(deviceInfo, nullptr, dld)};
        dld.init(*device);

        return device;
    }

    /// Import an image
    std::pair<vk::UniqueImage, vk::UniqueDeviceMemory> importImage(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::Device& device,
        const vk::PhysicalDevice& physdev,
        uint32_t width,
        uint32_t height,
        vk::Format format,
        uint32_t count,
        int fd
    ) {
        auto image{vkhelper::createImage(
            dld,
            device,
            { width, height },
            format,
            count,
            vk::ImageUsageFlagBits::eHostTransfer,
            true
        )};
        const auto requirements{device.getImageMemoryRequirements(*image, dld)};

        const vk::MemoryDedicatedAllocateInfo dedicatedInfo{
            .image = *image
        };
        const vk::ImportMemoryFdInfoKHR importInfo{
            .pNext = &dedicatedInfo,
            .handleType = vk::ExternalMemoryHandleTypeFlagBits::eOpaqueFd,
            .fd = fd
        };
        auto memory{vkhelper::allocateMemory(
            dld,
            device,
            physdev,
            requirements.size,
            requirements.memoryTypeBits,
            false,
            &importInfo
        )};

        device.bindImageMemory(*image, *memory, 0, dld);

        return {
            std::move(image),
            std::move(memory)
        };
    }

    /// Upload a DDS file via host image copy
    void uploadDDS(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::Device& device,
        const std::filesystem::path& path,
        const vk::Image& image,
        uint32_t width,
        uint32_t height,
        uint32_t layer
    ) {
        // Read image data
        std::ifstream file;
        file.exceptions(std::ifstream::failbit | std::ifstream::badbit);
        file.open(path, std::ios::binary | std::ios::ate);

        std::streamsize size{static_cast<std::streamsize>(file.tellg())};
        size -= 124 + 4; // DDS header and magic bytes

        std::vector<char> dds(static_cast<size_t>(size));
        file.seekg(124 + 4, std::ios::beg);
        file.read(dds.data(), size);

        file.close();

        // Transition image to general layout
        const vk::HostImageLayoutTransitionInfo transitionInfo{
            .image = image,
            .newLayout = vk::ImageLayout::eGeneral,
            .subresourceRange = {
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .levelCount = 1,
                .baseArrayLayer = layer,
                .layerCount = 1
            }
        };
        device.transitionImageLayout(transitionInfo, dld);

        // Copy data to image
        const vk::MemoryToImageCopy imageInfo{
            .pHostPointer = dds.data(),
            .imageSubresource = {
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .baseArrayLayer = layer,
                .layerCount = 1,
            },
            .imageExtent = {
                width,
                height,
                1
            }
        };
        const vk::CopyMemoryToImageInfo copyInfo{
            .dstImage = image,
            .dstImageLayout = vk::ImageLayout::eGeneral,
            .regionCount = 1,
            .pRegions = &imageInfo
        };
        device.copyMemoryToImage(copyInfo, dld);
    }
}

int cli::debug(const DebugOptions& opts) {
    // Validate the options
    if (opts.flow < 0.25F || opts.flow > 1.0F) {
        std::cerr << "Flow must be between 0.25 and 1.0.\n";
        return EXIT_FAILURE;
    }
    if (opts.multiplier < 2) {
        std::cerr << "Multiplier must be at least 2.\n";
        return EXIT_FAILURE;
    }
    if (opts.width <= 0 || opts.height <= 0) {
        std::cerr << "Width and height must be positive integers.\n";
        return EXIT_FAILURE;
    }
    if (!std::filesystem::exists(opts.path)) {
        std::cerr << "Debug path does not exist: " << opts.path << '\n';
        return EXIT_FAILURE;
    }
    std::cerr << "! This tool is designed for troubleshooting the lsfg-vk pipeline itself.\n"
        << "  If you are not a programmer, then you shouldn't be using this tool.\n";

    // For convenience, if no dll path is specified check the configuration.
    std::optional<std::string> dll{opts.dll};
    try {
        if (!dll.has_value()) {
            dll = utils::getOrDefault().dll;
        }
    } catch (...) { // NOLINT (empty catch)
        // Ignore errors, we will just not have a dll path.
    }
    if (!dll.has_value()) {
        const auto searchResult{utils::findDll()};
        if (!searchResult.has_value()) {
            std::cerr << "Unable to find lsfg-vk.dll.\n";
            return EXIT_FAILURE;
        }
        dll = searchResult->string();
    }

    // Sort debug files by name
    std::vector<std::filesystem::path> paths{};
    for (const auto& entry : std::filesystem::directory_iterator(opts.path)) {
        if (!entry.is_regular_file())
            continue;
        paths.push_back(entry.path());
    }
    std::ranges::sort(paths, [](const std::filesystem::path& a, const std::filesystem::path& b) {
        auto fa = a.filename().string();
        auto fb = b.filename().string();

        auto norm_a = fa.find_first_of('.');
        if (norm_a == std::string::npos)
            throw std::runtime_error("Invalid debug file name: " + fa);
        auto norm_b = fb.find_first_of('.');
        if (norm_b == std::string::npos)
            throw std::runtime_error("Invalid debug file name: " + fb);

        return std::stoi(fa.substr(0, norm_a)) < std::stoi(fb.substr(0, norm_b));
    });

    try {
        // Create debugging device
        vk::detail::DispatchLoaderDynamic dld{};
        auto instance{vkhelper::createInstance(
            dld,
            "lsfg-vk-debug",
            vk::ApiVersion14 // Might not be supported, but that is fine.
        )};
        auto physdev{vkhelper::findPhysicalDevice(dld, *instance, opts.gpu.value_or(""))};
        auto device{createDevice(dld, physdev)};

        // Create lsfg-vk context
        const lsfgvk::Instance lsfgvk{
            opts.gpu.value_or(""),
            std::filesystem::path(*dll),
            !opts.disableHalfPrecision
        };
        lsfgvk::Context ctx{
            lsfgvk,
            static_cast<uint32_t>(opts.width),
            static_cast<uint32_t>(opts.height),
            opts.flow,
            opts.performanceMode
        };

        // Import resources into debugging device
        const auto fds{ctx.exportFds()};

        const auto semaphore{vkhelper::createSemaphore(
            dld,
            *device,
            true,
            true
        )};
        vkhelper::importSemaphoreFd(dld, *device, *semaphore, fds.syncFd);
        const auto [source, sourceMemory] = importImage(
            dld, *device, physdev,
            static_cast<uint32_t>(opts.width),
            static_cast<uint32_t>(opts.height),
            vk::Format::eR8G8B8A8Unorm,
            2,
            fds.sourceFd
        );
        const auto [destination, destinationMemory] = importImage(
            dld, *device, physdev,
            static_cast<uint32_t>(opts.width),
            static_cast<uint32_t>(opts.height),
            vk::Format::eR8G8B8A8Unorm,
            1,
            fds.destinationFd
        );

        // Open RenderDoc
        RENDERDOC_API_1_0_0* rdoc{nullptr};
        RENDERDOC_DevicePointer rdocDevice{nullptr};
        if (void* module = dlopen("librenderdoc.so", RTLD_NOW | RTLD_NOLOAD)) {
            auto* GetAPI{reinterpret_cast<pRENDERDOC_GetAPI>( // NOLINT (reinterpret cast)
                dlsym(module, "RENDERDOC_GetAPI")
            )};
            GetAPI(
                eRENDERDOC_API_Version_1_0_0,
                reinterpret_cast<void**>(&rdoc) // NOLINT (reinterpret cast)
            );

            rdocDevice = RENDERDOC_DEVICEPOINTER_FROM_VKINSTANCE(lsfgvk._instance());
        }

        // Perform debug rendering
        const uint32_t imageCount{static_cast<uint32_t>(opts.multiplier) - 1};
        uint64_t timelineValue{1};

        for (size_t i = 0; i < paths.size(); i++) {
            uploadDDS(
                dld,
                *device,
                paths.at(i),
                *source,
                static_cast<uint32_t>(opts.width),
                static_cast<uint32_t>(opts.height),
                i % 2
            );

            if (rdoc) {
                rdoc->StartFrameCapture(rdocDevice, nullptr);
            }

            // Signal & wait from another thread, as the main thread will block
            // on the context dispatch call due to renderdoc capturing.
            std::thread signalThread([&]{
                for (size_t j = 0; j < imageCount; j++) {
                    const vk::SemaphoreSignalInfo signalInfo{
                        .semaphore = *semaphore,
                        .value = timelineValue++
                    };
                    device->signalSemaphore(signalInfo, dld);

                    const vk::SemaphoreWaitInfo waitInfo{
                        .semaphoreCount = 1,
                        .pSemaphores = &*semaphore,
                        .pValues = &timelineValue
                    };
                    auto _ = device->waitSemaphores(waitInfo, UINT64_MAX, dld);
                    timelineValue++;
                }
            });

            ctx.dispatch(imageCount); // This may block
            for (size_t j = 0; j < imageCount; j++) {
                ctx.acquire();
            }

            if (rdoc) {
                rdoc->EndFrameCapture(rdocDevice, nullptr);
            }

            signalThread.join();
        }
    } catch (const std::exception& e) {
        std::cerr << "An error occured during debugging:\n"
            "- " << e.what() << '\n';
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
