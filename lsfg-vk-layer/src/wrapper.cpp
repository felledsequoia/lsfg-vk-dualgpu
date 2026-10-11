/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "wrapper.hpp"

#include "logger.hpp"
#include "lsfg-vk-helper/vkhelper.hpp"
#include "lsfg-vk-utils/config.hpp"
#include "lsfg-vk/lsfgvk.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <ios>
#include <iostream>
#include <memory>
#include <optional>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <vk>

using namespace lsfgvk;
using namespace lsfgvk::layer;

namespace {
    /// Identify the current Vulkan device
    std::string identifyDevice(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::PhysicalDevice& physdev
    ) {
        // Check for VK_EXT_pci_bus_info
        bool supportsPCIEXT{false};
        for (const auto& ext : physdev.enumerateDeviceExtensionProperties(nullptr, dld)) {
            if (std::string(ext.extensionName) != vk::EXTPciBusInfoExtensionName)
                continue;

            supportsPCIEXT = true;
            break;
        }

        // Fetch properties
        vk::PhysicalDevicePCIBusInfoPropertiesEXT busInfo{};
        vk::PhysicalDeviceProperties2KHR info{
            .pNext = supportsPCIEXT ? &busInfo : nullptr
        };
        physdev.getProperties2KHR(&info, dld);

        auto& props{info.properties};

        // 1. PCI bus ID
        if (supportsPCIEXT) {
            std::ostringstream pciss;
            pciss << std::hex << std::setfill('0')
                << std::setw(4) << busInfo.pciDomain << ":"
                << std::setw(2) << busInfo.pciBus << ":"
                << std::setw(2) << busInfo.pciDevice << "."
                << std::setw(1) << busInfo.pciFunction;
            return pciss.str();
        }

        // 2. Device name
        props.deviceName.back() = '\0'; // Ensure null-termination
        if (props.deviceName && *props.deviceName != '\0') {
            return{props.deviceName};
        }

        // 3. Vendor ID + Device ID
        std::ostringstream gpuss;
        gpuss << std::hex << std::setfill('0')
            << std::setw(4) << props.vendorID << ":"
            << std::setw(4) << props.deviceID;
        return gpuss.str();
    }

    /// Minimum alignment for imported host pointers on a device
    vk::DeviceSize hostPointerAlignment(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::PhysicalDevice& physdev
    ) {
        vk::PhysicalDeviceExternalMemoryHostPropertiesEXT hostProps{};
        vk::PhysicalDeviceProperties2 info{
            .pNext = &hostProps
        };
        if (dld.vkGetPhysicalDeviceProperties2KHR)
            physdev.getProperties2KHR(&info, dld);
        else
            physdev.getProperties2(&info, dld); // Core in Vulkan 1.1+
        return std::max<vk::DeviceSize>(hostProps.minImportedHostPointerAlignment, 4096);
    }

    /// Create the Vulkan device on the frame generation GPU used for frame transfers
    BridgeDevice* createBridgeDevice(const std::string& deviceId) {
        auto* bridge{new BridgeDevice()};

        auto instance{vkhelper::createInstance(
            bridge->dld,
            "lsfg-vk-bridge",
            vk::ApiVersion12
        )};
        bridge->instance = instance.release();
        bridge->physdev = vkhelper::findPhysicalDevice(bridge->dld, bridge->instance, deviceId);
        bridge->qfi = vkhelper::findQueueFamilyIndex(
            bridge->dld,
            bridge->physdev,
            vk::QueueFlagBits::eGraphics
        );

        constexpr std::array<const char*, 4> EXTENSIONS{
            vk::KHRExternalMemoryFdExtensionName,
            vk::KHRExternalSemaphoreFdExtensionName,
            vk::EXTExternalMemoryHostExtensionName,
            vk::KHRSynchronization2ExtensionName
        };
        const vk::PhysicalDeviceVulkan12Features vk12Info{
            .timelineSemaphore = vk::True
        };
        const float queuePriority{1.0F};
        const vk::DeviceQueueCreateInfo queueInfo{
            .queueFamilyIndex = bridge->qfi,
            .queueCount = 1,
            .pQueuePriorities = &queuePriority
        };
        const vk::DeviceCreateInfo deviceInfo{
            .pNext = &vk12Info,
            .queueCreateInfoCount = 1,
            .pQueueCreateInfos = &queueInfo,
            .enabledExtensionCount = static_cast<uint32_t>(EXTENSIONS.size()),
            .ppEnabledExtensionNames = EXTENSIONS.data()
        };
        bridge->device = bridge->physdev.createDevice(deviceInfo, nullptr, bridge->dld);
        bridge->dld.init(bridge->device);
        bridge->queue = bridge->device.getQueue(bridge->qfi, 0, bridge->dld);

        bridge->commandPool = bridge->device.createCommandPool(
            {
                .flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
                .queueFamilyIndex = bridge->qfi
            },
            nullptr,
            bridge->dld
        );
        bridge->hostAlignment = hostPointerAlignment(bridge->dld, bridge->physdev);

        return bridge;
    }
}

std::optional<std::string> layer::requestedFrameGenerationGpu() {
    const char* value{std::getenv("LSFGVK_FG_GPU")};
    if (!value || *value == '\0')
        return std::nullopt;
    return std::string(value);
}

InstanceWrapper::InstanceWrapper(
    const vk::detail::DispatchLoaderDynamic& dld,
    const vk::Device& device,
    const vk::PhysicalDevice& physdev,
    const utils::Configuration& config
) : m_dld(dld), m_device(device), m_physdev(physdev) {
    // Check for cross-GPU mode
    const std::string renderDeviceId{identifyDevice(dld, physdev)};
    const auto fgDeviceId{requestedFrameGenerationGpu()};
    this->m_fgDeviceId = renderDeviceId;

    if (fgDeviceId.has_value() && *fgDeviceId != renderDeviceId) {
        if (!dld.vkGetMemoryHostPointerPropertiesEXT) {
            LOG(Error) << "LSFGVK_FG_GPU is set, but VK_EXT_external_memory_host is not "
                "available on the render device. Using the render device for frame generation.";
        } else {
            this->m_crossGpu = true;
            this->m_fgDeviceId = *fgDeviceId;
            this->m_hostAlignment = hostPointerAlignment(dld, physdev);
            LOG(Info) << "Cross-GPU mode: rendering on " << renderDeviceId
                << ", frame generation on " << *fgDeviceId;
        }
    }

    // Setup lazy initializer for lsfg-vk instance creation
    this->m_lazyInitializer = [config, this]() {
        setenv("DISABLE_LSFGVK", "1", 1); // NOLINT (broken IWYU)

        std::filesystem::path dllPath{""};
        if (const auto configDllPath = config.dll)
            dllPath = utils::fixDllPath(*configDllPath);
        else if (const auto foundDllPath = utils::findDll())
            dllPath = *foundDllPath;

        LOG(Info) << "Initializing lsfg-vk instance with half precision "
            << (config.allowHalfPrecision ? "enabled" : "disabled");

        this->m_lsfgvkInstance = std::make_unique<lsfgvk::Instance>(
            this->m_fgDeviceId,
            dllPath,
            config.allowHalfPrecision,
            true, // Workaround a loader bug
            [](const std::string& message) {
                LOG(Debug) << message;
            }
        );

        if (this->m_crossGpu && !this->m_bridge) {
            this->m_bridge = createBridgeDevice(this->m_fgDeviceId);
            this->m_hostAlignment = std::max(this->m_hostAlignment, this->m_bridge->hostAlignment);
            LOG(Info) << "Created transfer device on frame generation GPU";
        }

        unsetenv("DISABLE_LSFGVK"); // NOLINT (broken IWYU)
    };
}

std::unique_ptr<ContextWrapper> InstanceWrapper::createPipeline(
    const utils::Profile& profile,
    uint32_t width,
    uint32_t height
) {
    return std::unique_ptr<ContextWrapper>(new ContextWrapper(*this, profile, width, height));
}

namespace {
    /// Import an image
    std::pair<vk::UniqueImage, vk::UniqueDeviceMemory> importImage(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::Device& device,
        const vk::PhysicalDevice& physdev,
        uint32_t width,
        uint32_t height,
        vk::Format format,
        vk::ImageUsageFlags usage,
        uint32_t count,
        int fd
    ) {
        auto image{vkhelper::createImage(
            dld,
            device,
            { width, height },
            format,
            count,
            usage,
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

    /// Create a device-local RGBA8 image used as a transfer intermediate
    std::pair<vk::UniqueImage, vk::UniqueDeviceMemory> createLocalImage(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::Device& device,
        const vk::PhysicalDevice& physdev,
        vk::Extent2D extent
    ) {
        auto image{vkhelper::createImage(
            dld,
            device,
            extent,
            vk::Format::eR8G8B8A8Unorm,
            1,
            vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst
        )};
        const auto requirements{device.getImageMemoryRequirements(*image, dld)};
        auto memory{vkhelper::allocateMemory(
            dld,
            device,
            physdev,
            requirements.size,
            requirements.memoryTypeBits
        )};
        device.bindImageMemory(*image, *memory, 0, dld);

        return {
            std::move(image),
            std::move(memory)
        };
    }

    /// Import a host allocation as a buffer into a device
    std::pair<vk::UniqueBuffer, vk::UniqueDeviceMemory> importHostBuffer(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::Device& device,
        const vk::PhysicalDevice& physdev,
        void* pointer,
        vk::DeviceSize size
    ) {
        const vk::ExternalMemoryBufferCreateInfo externalInfo{
            .handleTypes = vk::ExternalMemoryHandleTypeFlagBits::eHostAllocationEXT
        };
        auto buffer{device.createBufferUnique(
            {
                .pNext = &externalInfo,
                .size = size,
                .usage = vk::BufferUsageFlagBits::eTransferSrc
                    | vk::BufferUsageFlagBits::eTransferDst,
                .sharingMode = vk::SharingMode::eExclusive
            },
            nullptr,
            dld
        )};
        const auto requirements{device.getBufferMemoryRequirements(*buffer, dld)};
        const auto hostProps{device.getMemoryHostPointerPropertiesEXT(
            vk::ExternalMemoryHandleTypeFlagBits::eHostAllocationEXT,
            pointer,
            dld
        )};

        const uint32_t types{requirements.memoryTypeBits & hostProps.memoryTypeBits};
        if (types == 0)
            throw std::runtime_error("No memory type supports importing the host allocation");

        const vk::ImportMemoryHostPointerInfoEXT importInfo{
            .handleType = vk::ExternalMemoryHandleTypeFlagBits::eHostAllocationEXT,
            .pHostPointer = pointer
        };
        auto memory{vkhelper::allocateMemory(
            dld,
            device,
            physdev,
            size,
            types,
            false,
            &importInfo
        )};
        device.bindBufferMemory(*buffer, *memory, 0, dld);

        return {
            std::move(buffer),
            std::move(memory)
        };
    }

    /// Allocate host memory shared between the render and frame generation devices
    HostBuffer createHostBuffer(
        const InstanceWrapper& unused,
        const vk::detail::DispatchLoaderDynamic& renderDld,
        const vk::Device& renderDevice,
        const vk::PhysicalDevice& renderPhysdev,
        const BridgeDevice& bridge,
        vk::DeviceSize alignment,
        vk::DeviceSize size
    ) {
        (void)unused;

        HostBuffer result{};
        result.size = vkhelper::align(size, alignment);
        result.memory.reset(std::aligned_alloc(alignment, result.size));
        if (!result.memory)
            throw std::runtime_error("Unable to allocate host transfer memory");

        auto [renderBuffer, renderMemory] = importHostBuffer(
            renderDld, renderDevice, renderPhysdev,
            result.memory.get(), result.size
        );
        auto [bridgeBuffer, bridgeMemory] = importHostBuffer(
            bridge.dld, bridge.device, bridge.physdev,
            result.memory.get(), result.size
        );
        result.renderBuffer = std::move(renderBuffer);
        result.renderMemory = std::move(renderMemory);
        result.bridgeBuffer = std::move(bridgeBuffer);
        result.bridgeMemory = std::move(bridgeMemory);

        return result;
    }

    /// Buffer <-> image copy region for a full RGBA8 image layer
    vk::BufferImageCopy copyRegion(vk::Extent2D extent, uint32_t layer) {
        return {
            .bufferOffset = 0,
            .bufferRowLength = 0,
            .bufferImageHeight = 0,
            .imageSubresource = {
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = layer,
                .layerCount = 1
            },
            .imageOffset = { 0, 0, 0 },
            .imageExtent = { extent.width, extent.height, 1 }
        };
    }

    /// Barrier making transfer writes to a host buffer visible to the host
    vk::BufferMemoryBarrier hostReadBarrier(const vk::Buffer& buffer) {
        return {
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eHostRead,
            .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
            .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
            .buffer = buffer,
            .offset = 0,
            .size = vk::WholeSize
        };
    }

    /// Wait for and reset a fence
    void waitAndReset(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::Device& device,
        const vk::Fence& fence
    ) {
        const auto result{device.waitForFences(fence, vk::True, 5'000'000'000, dld)};
        if (result != vk::Result::eSuccess)
            throw std::runtime_error("Timed out waiting for a cross-GPU transfer");
        device.resetFences(fence, dld);
    }

    /// Optional statistics (LSFGVK_STATS=1): real/generated frames per second
    struct FrameStats {
        bool enabled{std::getenv("LSFGVK_STATS") != nullptr};
        std::chrono::steady_clock::time_point start{std::chrono::steady_clock::now()};
        uint64_t real{0};
        uint64_t generated{0};

        void tick(bool isReal) {
            if (!this->enabled)
                return;
            (isReal ? this->real : this->generated)++;
            const auto now{std::chrono::steady_clock::now()};
            const double secs{std::chrono::duration<double>(now - this->start).count()};
            if (secs < 2.0)
                return;
            LOG(Info) << "Stats: " << std::fixed << std::setprecision(1)
                << (static_cast<double>(this->real) / secs) << " real fps, "
                << (static_cast<double>(this->generated) / secs) << " generated fps, "
                << (static_cast<double>(this->real + this->generated) / secs) << " total fps";
            this->start = now;
            this->real = 0;
            this->generated = 0;
        }
    };
    FrameStats& frameStats() {
        static FrameStats stats;
        return stats;
    }

    /// Optional debug dump (LSFGVK_DUMP_DIR=<dir>): write a host frame as a PPM image
    void dumpFrame(const void* rgba, vk::Extent2D extent, const std::string& name) {
        const char* dir{std::getenv("LSFGVK_DUMP_DIR")};
        if (!dir)
            return;
        std::ofstream file(std::string(dir) + "/" + name + ".ppm", std::ios::binary);
        file << "P6\n" << extent.width << " " << extent.height << "\n255\n";
        const auto* pixels{static_cast<const uint8_t*>(rgba)};
        const size_t count{static_cast<size_t>(extent.width) * extent.height};
        for (size_t i = 0; i < count; i++)
            file.write(reinterpret_cast<const char*>(pixels + (i * 4)), 3);
        LOG(Info) << "Dumped frame " << name;
    }
}

ContextWrapper::ContextWrapper(
    InstanceWrapper& instance,
    const utils::Profile& profile,
    uint32_t width,
    uint32_t height
) : m_instance(instance), m_extent{width, height} {
    // Create lsfg-vk instance (emplace late; loader bug)
    if (!instance.m_lsfgvkInstance) {
        instance.m_lazyInitializer();
    }

    // Create lsfg-vk context
    this->m_lsfgvkContext = std::make_unique<lsfgvk::Context>(
        *instance.m_lsfgvkInstance,
        width,
        height,
        profile.flowScale,
        profile.performanceMode
    );

    // Import pipeline objects, either into the render device or into the
    // bridge device on the frame generation GPU (cross-GPU mode).
    const lsfgvk::FileDescriptors fds{this->m_lsfgvkContext->exportFds()};

    const bool cross{instance.m_crossGpu};
    const auto& importDld{cross ? instance.m_bridge->dld : instance.m_dld};
    const auto& importDevice{cross ? instance.m_bridge->device : instance.m_device};
    const auto& importPhysdev{cross ? instance.m_bridge->physdev : instance.m_physdev};

    this->m_syncSemaphore = {
        vkhelper::createSemaphore(
            importDld,
            importDevice,
            true,
            true
        ),
        0
    };
    vkhelper::importSemaphoreFd(
        importDld,
        importDevice,
        *this->m_syncSemaphore.first,
        fds.syncFd
    );

    this->m_sourceImage = importImage(
        importDld,
        importDevice,
        importPhysdev,
        width,
        height,
        vk::Format::eR8G8B8A8Unorm,
        vk::ImageUsageFlagBits::eTransferDst,
        2,
        fds.sourceFd
    );
    this->m_destinationImage = importImage(
        importDld,
        importDevice,
        importPhysdev,
        width,
        height,
        vk::Format::eR8G8B8A8Unorm,
        vk::ImageUsageFlagBits::eTransferSrc,
        1,
        fds.destinationFd
    );
    this->m_completionFence = vkhelper::createFence(
        instance.m_dld,
        instance.m_device
    );

    if (!cross)
        return;

    // Cross-GPU transfer resources
    const auto& bridge{*instance.m_bridge};
    const vk::DeviceSize frameSize{static_cast<vk::DeviceSize>(width) * height * 4};

    auto state{std::make_unique<CrossState>()};
    state->upload = createHostBuffer(instance, instance.m_dld, instance.m_device,
        instance.m_physdev, bridge, instance.m_hostAlignment, frameSize);
    for (auto& download : state->download) {
        download = createHostBuffer(instance, instance.m_dld, instance.m_device,
            instance.m_physdev, bridge, instance.m_hostAlignment, frameSize);
    }

    state->uploadImage = createLocalImage(instance.m_dld, instance.m_device,
        instance.m_physdev, this->m_extent);
    state->downloadImage = createLocalImage(instance.m_dld, instance.m_device,
        instance.m_physdev, this->m_extent);
    state->uploadFence = vkhelper::createFence(instance.m_dld, instance.m_device);
    for (auto& fence : state->downloadFences) {
        fence = vkhelper::createFence(instance.m_dld, instance.m_device);
    }

    state->uploadCmdbuf = vkhelper::createCommandBuffer(bridge.dld, bridge.device,
        bridge.commandPool);
    state->downloadCmdbuf = vkhelper::createCommandBuffer(bridge.dld, bridge.device,
        bridge.commandPool);
    state->bridgeUploadFence = vkhelper::createFence(bridge.dld, bridge.device);
    state->bridgeDownloadFence = vkhelper::createFence(bridge.dld, bridge.device);

    this->m_cross = std::move(state);
}

ContextWrapper::~ContextWrapper() {
    if (!this->m_cross)
        return;

    // Make sure no transfer still uses the host memory before it is freed. Only our own
    // fences are waited on, since vkDeviceWaitIdle would race with the game's queues.
    const auto& instance{this->m_instance.get()};
    auto& cross{*this->m_cross};
    try {
        for (size_t i = 0; i < cross.downloadFences.size(); i++) {
            if (cross.downloadPending.at(i))
                waitAndReset(instance.m_dld, instance.m_device, *cross.downloadFences.at(i));
        }
        if (cross.bridgeUploadPending && instance.m_bridge)
            waitAndReset(instance.m_bridge->dld, instance.m_bridge->device,
                *cross.bridgeUploadFence);
    } catch (const std::exception& e) {
        LOG(Error) << "Failed to wait for cross-GPU transfers: " << e.what();
    }
}

void ContextWrapper::dispatch(
    const vk::CommandBuffer& cmdbuf,
    const vk::Queue& queue,
    const vk::Image& swapchainImage,
    std::vector<vk::Semaphore> waitSemaphores,
    uint32_t imagesToInsert
) {
    frameStats().tick(true);
    if (this->m_cross) {
        this->dispatchCross(cmdbuf, queue, swapchainImage,
            std::move(waitSemaphores), imagesToInsert);
        return;
    }

    const auto& instance{this->m_instance.get()};

    // Wait for any previous frame to finish
    if (this->m_iteration != 0) {
        const auto _{instance.m_device.waitForFences(
            *this->m_completionFence,
            vk::True,
            1'000'000'000, // 1 second timeout
            instance.m_dld
        )};
        instance.m_device.resetFences(
            *this->m_completionFence,
            instance.m_dld
        );
    }

    // Copy swapchain image into lsfg-vk context
    cmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        instance.m_dld
    );

    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTopOfPipe,
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                swapchainImage,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferRead,
                vk::ImageLayout::ePresentSrcKHR,
                vk::ImageLayout::eGeneral
            ),
            vkhelper::barrier(
                *this->m_sourceImage.first,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferWrite,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eGeneral,
                this->m_iteration % 2, 1
            ),
        },
        instance.m_dld
    );

    vkhelper::blitImage(
        instance.m_dld,
        cmdbuf,
        swapchainImage, 0,
        *this->m_sourceImage.first, this->m_iteration % 2,
        this->m_extent
    );

    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eBottomOfPipe,
        {}, {}, {},
        {
            vkhelper::barrier(
                swapchainImage,
                vk::AccessFlagBits::eTransferRead,
                vk::AccessFlagBits::eNone,
                vk::ImageLayout::eGeneral,
                vk::ImageLayout::ePresentSrcKHR
            )
        },
        instance.m_dld
    );

    cmdbuf.end(instance.m_dld);

    // Submit command buffer and signal begin of frame generation
    const uint64_t nextSyncValue{this->m_syncSemaphore.second + 1};

    const std::vector<vk::PipelineStageFlags> waitStages{
        waitSemaphores.size(),
        vk::PipelineStageFlagBits::eTopOfPipe
    };
    const std::vector<vk::Semaphore> signalSemaphores = { *this->m_syncSemaphore.first };

    const vk::TimelineSemaphoreSubmitInfo timelineInfo{
        .signalSemaphoreValueCount = 1,
        .pSignalSemaphoreValues = &nextSyncValue
    };
    queue.submit(
        {{
            .pNext = &timelineInfo,
            .waitSemaphoreCount = static_cast<uint32_t>(waitSemaphores.size()),
            .pWaitSemaphores = waitSemaphores.data(),
            .pWaitDstStageMask = waitStages.data(),
            .commandBufferCount = 1,
            .pCommandBuffers = &cmdbuf,
            .signalSemaphoreCount = 1,
            .pSignalSemaphores = signalSemaphores.data()
        }},
        nullptr,
        instance.m_dld
    );

    // Dispatch lsfg-vk context
    this->m_lsfgvkContext->dispatch(imagesToInsert);

    // Update state
    this->m_remainingImages = imagesToInsert;
    this->m_syncSemaphore.second++;
    this->m_iteration++;
}

void ContextWrapper::acquire(
    const vk::CommandBuffer& cmdbuf,
    const vk::Queue& queue,
    const vk::Image& swapchainImage,
    std::vector<vk::Semaphore> waitSemaphores,
    std::vector<vk::Semaphore> signalSemaphores
) {
    frameStats().tick(false);
    if (this->m_cross) {
        this->acquireCross(cmdbuf, queue, swapchainImage,
            std::move(waitSemaphores), std::move(signalSemaphores));
        return;
    }

    const auto& instance{this->m_instance.get()};

    // Copy lsfg-vk context image into swapchain image
    cmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        instance.m_dld
    );

    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTopOfPipe,
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                *this->m_destinationImage.first,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferRead,
                vk::ImageLayout::eGeneral,
                vk::ImageLayout::eGeneral
            ),
            vkhelper::barrier(
                swapchainImage,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferWrite,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eGeneral
            ),
        },
        instance.m_dld
    );
    vkhelper::blitImage(
        instance.m_dld,
        cmdbuf,
        *this->m_destinationImage.first, 0,
        swapchainImage, 0,
        this->m_extent
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eBottomOfPipe,
        {}, {}, {},
        {
            vkhelper::barrier(
                swapchainImage,
                vk::AccessFlagBits::eTransferWrite,
                vk::AccessFlagBits::eMemoryRead,
                vk::ImageLayout::eGeneral,
                vk::ImageLayout::ePresentSrcKHR
            )
        },
        instance.m_dld
    );

    cmdbuf.end(instance.m_dld);

    // Submit command buffer when lsfg-vk context is done and signal next frame generation
    waitSemaphores.insert(waitSemaphores.begin(), *this->m_syncSemaphore.first);
    if (this->m_remainingImages > 1) {
        signalSemaphores.insert(signalSemaphores.begin(), *this->m_syncSemaphore.first);
    }
    const std::vector<vk::PipelineStageFlags> waitStages{
        waitSemaphores.size(),
        vk::PipelineStageFlagBits::eTopOfPipe
    };

    const uint64_t nextWaitSyncValue{this->m_syncSemaphore.second + 1};
    const uint64_t nextSignalSyncValue{this->m_syncSemaphore.second + 2};

    const vk::TimelineSemaphoreSubmitInfo timelineInfo = {
        .waitSemaphoreValueCount = static_cast<uint32_t>(waitSemaphores.size()),
        .pWaitSemaphoreValues = &nextWaitSyncValue,
        .signalSemaphoreValueCount = this->m_remainingImages == 1 ? 0
            : static_cast<uint32_t>(signalSemaphores.size()),
        .pSignalSemaphoreValues = &nextSignalSyncValue
    };

    queue.submit(
        {{
            .pNext = &timelineInfo,
            .waitSemaphoreCount = static_cast<uint32_t>(waitSemaphores.size()),
            .pWaitSemaphores = waitSemaphores.data(),
            .pWaitDstStageMask = waitStages.data(),
            .commandBufferCount = 1,
            .pCommandBuffers = &cmdbuf,
            .signalSemaphoreCount = static_cast<uint32_t>(signalSemaphores.size()),
            .pSignalSemaphores = signalSemaphores.data()
        }},
        this->m_remainingImages == 1 ? *this->m_completionFence : nullptr,
        instance.m_dld
    );

    // Acquire next frame from lsfg-vk context
    this->m_lsfgvkContext->acquire();

    // Update state
    this->m_remainingImages--;
    this->m_syncSemaphore.second++;
    if (this->m_remainingImages > 0) {
        this->m_syncSemaphore.second++;
    }
}

void ContextWrapper::dispatchCross(
    const vk::CommandBuffer& cmdbuf,
    const vk::Queue& queue,
    const vk::Image& swapchainImage,
    std::vector<vk::Semaphore> waitSemaphores,
    uint32_t imagesToInsert
) {
    const auto& instance{this->m_instance.get()};
    const auto& bridge{*instance.m_bridge};
    auto& cross{*this->m_cross};

    // Wait until the previous frames have been copied into the swapchain
    for (size_t i = 0; i < cross.downloadFences.size(); i++) {
        if (!cross.downloadPending.at(i))
            continue;
        waitAndReset(instance.m_dld, instance.m_device, *cross.downloadFences.at(i));
        cross.downloadPending.at(i) = false;
    }

    // Wait until the previous upload has been read by the frame generation GPU
    if (cross.bridgeUploadPending) {
        waitAndReset(bridge.dld, bridge.device, *cross.bridgeUploadFence);
        cross.bridgeUploadPending = false;
    }

    // 1. Render GPU: swapchain image -> RGBA8 image -> host memory
    cmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        instance.m_dld
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTopOfPipe,
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                swapchainImage,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferRead,
                vk::ImageLayout::ePresentSrcKHR,
                vk::ImageLayout::eGeneral
            ),
            vkhelper::barrier(
                *cross.uploadImage.first,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferWrite,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eGeneral
            ),
        },
        instance.m_dld
    );
    vkhelper::blitImage(
        instance.m_dld,
        cmdbuf,
        swapchainImage, 0,
        *cross.uploadImage.first, 0,
        this->m_extent
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                swapchainImage,
                vk::AccessFlagBits::eTransferRead,
                vk::AccessFlagBits::eNone,
                vk::ImageLayout::eGeneral,
                vk::ImageLayout::ePresentSrcKHR
            ),
            vkhelper::barrier(
                *cross.uploadImage.first,
                vk::AccessFlagBits::eTransferWrite,
                vk::AccessFlagBits::eTransferRead,
                vk::ImageLayout::eGeneral,
                vk::ImageLayout::eGeneral
            )
        },
        instance.m_dld
    );
    cmdbuf.copyImageToBuffer(
        *cross.uploadImage.first,
        vk::ImageLayout::eGeneral,
        *cross.upload.renderBuffer,
        copyRegion(this->m_extent, 0),
        instance.m_dld
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eHost,
        {}, {},
        { hostReadBarrier(*cross.upload.renderBuffer) },
        {},
        instance.m_dld
    );
    cmdbuf.end(instance.m_dld);

    const std::vector<vk::PipelineStageFlags> waitStages{
        waitSemaphores.size(),
        vk::PipelineStageFlagBits::eTopOfPipe
    };
    queue.submit(
        {{
            .waitSemaphoreCount = static_cast<uint32_t>(waitSemaphores.size()),
            .pWaitSemaphores = waitSemaphores.data(),
            .pWaitDstStageMask = waitStages.data(),
            .commandBufferCount = 1,
            .pCommandBuffers = &cmdbuf
        }},
        *cross.uploadFence,
        instance.m_dld
    );
    waitAndReset(instance.m_dld, instance.m_device, *cross.uploadFence);
    if (this->m_iteration == 119 || this->m_iteration == 120)
        dumpFrame(cross.upload.memory.get(), this->m_extent,
            "real-" + std::to_string(this->m_iteration));

    // 2. Frame generation GPU: host memory -> lsfg-vk source image, then start generation
    const auto& uploadCmdbuf{*cross.uploadCmdbuf};
    uploadCmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        bridge.dld
    );
    uploadCmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTopOfPipe,
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                *this->m_sourceImage.first,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferWrite,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eGeneral,
                this->m_iteration % 2, 1
            )
        },
        bridge.dld
    );
    uploadCmdbuf.copyBufferToImage(
        *cross.upload.bridgeBuffer,
        *this->m_sourceImage.first,
        vk::ImageLayout::eGeneral,
        copyRegion(this->m_extent, static_cast<uint32_t>(this->m_iteration % 2)),
        bridge.dld
    );
    uploadCmdbuf.end(bridge.dld);

    const uint64_t nextSyncValue{this->m_syncSemaphore.second + 1};
    const vk::Semaphore syncSemaphore{*this->m_syncSemaphore.first};
    const vk::TimelineSemaphoreSubmitInfo timelineInfo{
        .signalSemaphoreValueCount = 1,
        .pSignalSemaphoreValues = &nextSyncValue
    };
    bridge.queue.submit(
        {{
            .pNext = &timelineInfo,
            .commandBufferCount = 1,
            .pCommandBuffers = &uploadCmdbuf,
            .signalSemaphoreCount = 1,
            .pSignalSemaphores = &syncSemaphore
        }},
        *cross.bridgeUploadFence,
        bridge.dld
    );
    cross.bridgeUploadPending = true;

    // Dispatch lsfg-vk context
    this->m_lsfgvkContext->dispatch(imagesToInsert);

    // Update state
    this->m_remainingImages = imagesToInsert;
    this->m_syncSemaphore.second++;
    this->m_iteration++;
}

void ContextWrapper::acquireCross(
    const vk::CommandBuffer& cmdbuf,
    const vk::Queue& queue,
    const vk::Image& swapchainImage,
    std::vector<vk::Semaphore> waitSemaphores,
    std::vector<vk::Semaphore> signalSemaphores
) {
    const auto& instance{this->m_instance.get()};
    const auto& bridge{*instance.m_bridge};
    auto& cross{*this->m_cross};

    const uint32_t index{cross.downloadIndex};
    cross.downloadIndex = (cross.downloadIndex + 1) % 2;
    auto& download{cross.download.at(index)};

    // The render GPU must be done reading this host buffer before it is overwritten
    if (cross.downloadPending.at(index)) {
        waitAndReset(instance.m_dld, instance.m_device, *cross.downloadFences.at(index));
        cross.downloadPending.at(index) = false;
    }

    // 1. Frame generation GPU: generated image -> host memory
    const auto& downloadCmdbuf{*cross.downloadCmdbuf};
    downloadCmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        bridge.dld
    );
    downloadCmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTopOfPipe,
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                *this->m_destinationImage.first,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferRead,
                vk::ImageLayout::eGeneral,
                vk::ImageLayout::eGeneral
            )
        },
        bridge.dld
    );
    downloadCmdbuf.copyImageToBuffer(
        *this->m_destinationImage.first,
        vk::ImageLayout::eGeneral,
        *download.bridgeBuffer,
        copyRegion(this->m_extent, 0),
        bridge.dld
    );
    downloadCmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eHost,
        {}, {},
        { hostReadBarrier(*download.bridgeBuffer) },
        {},
        bridge.dld
    );
    downloadCmdbuf.end(bridge.dld);

    const vk::Semaphore syncSemaphore{*this->m_syncSemaphore.first};
    const uint64_t waitValue{this->m_syncSemaphore.second + 1};
    const uint64_t signalValue{this->m_syncSemaphore.second + 2};
    const bool signalNext{this->m_remainingImages > 1};
    const vk::PipelineStageFlags waitStage{vk::PipelineStageFlagBits::eTransfer};

    const vk::TimelineSemaphoreSubmitInfo timelineInfo{
        .waitSemaphoreValueCount = 1,
        .pWaitSemaphoreValues = &waitValue,
        .signalSemaphoreValueCount = signalNext ? 1U : 0U,
        .pSignalSemaphoreValues = &signalValue
    };
    bridge.queue.submit(
        {{
            .pNext = &timelineInfo,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores = &syncSemaphore,
            .pWaitDstStageMask = &waitStage,
            .commandBufferCount = 1,
            .pCommandBuffers = &downloadCmdbuf,
            .signalSemaphoreCount = signalNext ? 1U : 0U,
            .pSignalSemaphores = signalNext ? &syncSemaphore : nullptr
        }},
        *cross.bridgeDownloadFence,
        bridge.dld
    );

    // Acquire next frame from lsfg-vk context (lets the next generation overlap the transfer)
    this->m_lsfgvkContext->acquire();

    waitAndReset(bridge.dld, bridge.device, *cross.bridgeDownloadFence);
    if (this->m_iteration == 121) // Generated between real frames 119 and 120
        dumpFrame(download.memory.get(), this->m_extent,
            "generated-120-" + std::to_string(this->m_remainingImages));

    // 2. Render GPU: host memory -> RGBA8 image -> swapchain image
    cmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        instance.m_dld
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer, // Previous blit from this image (WAR)
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                *cross.downloadImage.first,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferWrite,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eGeneral
            )
        },
        instance.m_dld
    );
    cmdbuf.copyBufferToImage(
        *download.renderBuffer,
        *cross.downloadImage.first,
        vk::ImageLayout::eGeneral,
        copyRegion(this->m_extent, 0),
        instance.m_dld
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                *cross.downloadImage.first,
                vk::AccessFlagBits::eTransferWrite,
                vk::AccessFlagBits::eTransferRead,
                vk::ImageLayout::eGeneral,
                vk::ImageLayout::eGeneral
            ),
            vkhelper::barrier(
                swapchainImage,
                vk::AccessFlagBits::eNone,
                vk::AccessFlagBits::eTransferWrite,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eGeneral
            )
        },
        instance.m_dld
    );
    vkhelper::blitImage(
        instance.m_dld,
        cmdbuf,
        *cross.downloadImage.first, 0,
        swapchainImage, 0,
        this->m_extent
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eBottomOfPipe,
        {}, {}, {},
        {
            vkhelper::barrier(
                swapchainImage,
                vk::AccessFlagBits::eTransferWrite,
                vk::AccessFlagBits::eMemoryRead,
                vk::ImageLayout::eGeneral,
                vk::ImageLayout::ePresentSrcKHR
            )
        },
        instance.m_dld
    );
    cmdbuf.end(instance.m_dld);

    const std::vector<vk::PipelineStageFlags> waitStages{
        waitSemaphores.size(),
        vk::PipelineStageFlagBits::eTopOfPipe
    };
    queue.submit(
        {{
            .waitSemaphoreCount = static_cast<uint32_t>(waitSemaphores.size()),
            .pWaitSemaphores = waitSemaphores.data(),
            .pWaitDstStageMask = waitStages.data(),
            .commandBufferCount = 1,
            .pCommandBuffers = &cmdbuf,
            .signalSemaphoreCount = static_cast<uint32_t>(signalSemaphores.size()),
            .pSignalSemaphores = signalSemaphores.data()
        }},
        *cross.downloadFences.at(index),
        instance.m_dld
    );
    cross.downloadPending.at(index) = true;

    // Update state
    this->m_remainingImages--;
    this->m_syncSemaphore.second++;
    if (this->m_remainingImages > 0) {
        this->m_syncSemaphore.second++;
    }
}
