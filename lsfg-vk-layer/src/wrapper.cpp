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
    const utils::Configuration& config,
    vk::Queue layerQueue
) : m_dld(dld), m_device(device), m_physdev(physdev), m_layerQueue(layerQueue) {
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
        double busySeconds{0.0}; // Time spent inside dispatch()/acquire()
        double acquireSeconds{0.0}; // Time spent in vkAcquireNextImageKHR (layer)
        double presentSeconds{0.0}; // Time spent in vkQueuePresentKHR (driver)
        double gameSeconds{0.0}; // Time between present calls (game)
        std::chrono::steady_clock::time_point lastPresentEnd{};

        void tick(bool isReal, double callSeconds) {
            if (!this->enabled)
                return;
            (isReal ? this->real : this->generated)++;
            this->busySeconds += callSeconds;
            const auto now{std::chrono::steady_clock::now()};
            const double secs{std::chrono::duration<double>(now - this->start).count()};
            if (secs < 2.0)
                return;
            LOG(Info) << "Stats: " << std::fixed << std::setprecision(1)
                << (static_cast<double>(this->real) / secs) << " real fps, "
                << (static_cast<double>(this->generated) / secs) << " generated fps, "
                << (static_cast<double>(this->real + this->generated) / secs) << " total fps, "
                << std::setprecision(2)
                << (this->real ? (this->busySeconds * 1000.0 / static_cast<double>(this->real)) : 0.0)
                << " ms in layer per real frame";
            if (this->real) {
                const double perReal{1000.0 / static_cast<double>(this->real)};
                LOG(Info) << "Stats: per real frame: game " << std::fixed << std::setprecision(2)
                    << (this->gameSeconds * perReal) << " ms, acquire "
                    << (this->acquireSeconds * perReal) << " ms, driver present "
                    << (this->presentSeconds * perReal) << " ms";
            }
            this->start = now;
            this->real = 0;
            this->generated = 0;
            this->busySeconds = 0.0;
            this->acquireSeconds = 0.0;
            this->presentSeconds = 0.0;
            this->gameSeconds = 0.0;
        }
    };
    FrameStats& frameStats() {
        static FrameStats stats;
        return stats;
    }
}

void layer::recordAcquireTime(double seconds) {
    frameStats().acquireSeconds += seconds;
}

void layer::recordPresentTime(double seconds) {
    frameStats().presentSeconds += seconds;
}

void layer::recordPresentCall(bool begin) {
    auto& stats{frameStats()};
    const auto now{std::chrono::steady_clock::now()};
    if (begin) {
        if (stats.lastPresentEnd.time_since_epoch().count() != 0)
            stats.gameSeconds += std::chrono::duration<double>(now - stats.lastPresentEnd).count();
    } else {
        stats.lastPresentEnd = now;
    }
}

namespace {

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

    /// Create a binary semaphore that can be exported/imported as a SYNC_FD
    vk::UniqueSemaphore createSyncFdSemaphore(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::Device& device
    ) {
        const vk::ExportSemaphoreCreateInfo exportInfo{
            .handleTypes = vk::ExternalSemaphoreHandleTypeFlagBits::eSyncFd
        };
        return device.createSemaphoreUnique(
            {
                .pNext = &exportInfo
            },
            nullptr,
            dld
        );
    }

    ///
    /// Move the pending signal of a binary semaphore on one device to a binary
    /// semaphore on another device (SYNC_FD export + temporary import).
    ///
    /// Must be called after the signal operation has been submitted. Exporting resets
    /// the source semaphore; the destination semaphore returns to its permanent
    /// (unsignaled) payload once a wait on it completes.
    ///
    void transferSemaphore(
        const vk::detail::DispatchLoaderDynamic& srcDld,
        const vk::Device& srcDevice,
        const vk::Semaphore& srcSemaphore,
        const vk::detail::DispatchLoaderDynamic& dstDld,
        const vk::Device& dstDevice,
        const vk::Semaphore& dstSemaphore
    ) {
        const int fd{srcDevice.getSemaphoreFdKHR(
            {
                .semaphore = srcSemaphore,
                .handleType = vk::ExternalSemaphoreHandleTypeFlagBits::eSyncFd
            },
            srcDld
        )};
        dstDevice.importSemaphoreFdKHR(
            {
                .semaphore = dstSemaphore,
                .flags = vk::SemaphoreImportFlagBits::eTemporary,
                .handleType = vk::ExternalSemaphoreHandleTypeFlagBits::eSyncFd,
                .fd = fd // Ownership moves to the implementation (-1 = already signaled)
            },
            dstDld
        );
    }

    /// Wait for and reset a fence, if it is pending
    void waitIfPending(
        const vk::detail::DispatchLoaderDynamic& dld,
        const vk::Device& device,
        const vk::Fence& fence,
        bool& pending
    ) {
        if (!pending)
            return;
        waitAndReset(dld, device, fence);
        pending = false;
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
    for (auto& slot : state->uploads) {
        slot.buffer = createHostBuffer(instance, instance.m_dld, instance.m_device,
            instance.m_physdev, bridge, instance.m_hostAlignment, frameSize);
        slot.renderDone = createSyncFdSemaphore(instance.m_dld, instance.m_device);
        slot.bridgeWait = createSyncFdSemaphore(bridge.dld, bridge.device);
        slot.bridgeCmdbuf = vkhelper::createCommandBuffer(bridge.dld, bridge.device,
            bridge.commandPool);
        slot.bridgeFence = vkhelper::createFence(bridge.dld, bridge.device);
    }
    for (auto& slot : state->downloads) {
        slot.buffer = createHostBuffer(instance, instance.m_dld, instance.m_device,
            instance.m_physdev, bridge, instance.m_hostAlignment, frameSize);
        slot.bridgeDone = createSyncFdSemaphore(bridge.dld, bridge.device);
        slot.renderWait = createSyncFdSemaphore(instance.m_dld, instance.m_device);
        slot.bridgeCmdbuf = vkhelper::createCommandBuffer(bridge.dld, bridge.device,
            bridge.commandPool);
        slot.bridgeFence = vkhelper::createFence(bridge.dld, bridge.device);
        slot.renderFence = vkhelper::createFence(instance.m_dld, instance.m_device);
    }

    state->uploadImage = createLocalImage(instance.m_dld, instance.m_device,
        instance.m_physdev, this->m_extent);
    state->downloadImage = createLocalImage(instance.m_dld, instance.m_device,
        instance.m_physdev, this->m_extent);

    this->m_cross = std::move(state);
}

ContextWrapper::~ContextWrapper() {
    if (!this->m_cross)
        return;

    // Make sure no transfer still uses the host memory or semaphores before they are
    // destroyed. Only our own fences are waited on, since vkDeviceWaitIdle would race
    // with the game's queues.
    const auto& instance{this->m_instance.get()};
    auto& cross{*this->m_cross};
    try {
        for (auto& slot : cross.downloads) {
            waitIfPending(instance.m_dld, instance.m_device, *slot.renderFence,
                slot.renderPending);
            if (instance.m_bridge)
                waitIfPending(instance.m_bridge->dld, instance.m_bridge->device,
                    *slot.bridgeFence, slot.bridgePending);
        }
        for (auto& slot : cross.uploads) {
            if (instance.m_bridge)
                waitIfPending(instance.m_bridge->dld, instance.m_bridge->device,
                    *slot.bridgeFence, slot.bridgePending);
        }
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
    const auto callStart{std::chrono::steady_clock::now()};
    const auto tickOnExit = [&callStart]() {
        frameStats().tick(true, std::chrono::duration<double>(
            std::chrono::steady_clock::now() - callStart).count());
    };
    if (this->m_cross) {
        this->dispatchCross(cmdbuf, queue, swapchainImage,
            std::move(waitSemaphores), imagesToInsert);
        tickOnExit();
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
    tickOnExit();
}

void ContextWrapper::acquire(
    const vk::CommandBuffer& cmdbuf,
    const vk::Queue& queue,
    const vk::Image& swapchainImage,
    std::vector<vk::Semaphore> waitSemaphores,
    std::vector<vk::Semaphore> signalSemaphores
) {
    const auto callStart{std::chrono::steady_clock::now()};
    const auto tickOnExit = [&callStart]() {
        frameStats().tick(false, std::chrono::duration<double>(
            std::chrono::steady_clock::now() - callStart).count());
    };
    if (this->m_cross) {
        this->acquireCross(cmdbuf, queue, swapchainImage,
            std::move(waitSemaphores), std::move(signalSemaphores));
        tickOnExit();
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
    tickOnExit();
}

void ContextWrapper::dispatchCross(
    const vk::CommandBuffer& cmdbuf,
    const vk::Queue& gameQueue,
    const vk::Image& swapchainImage,
    std::vector<vk::Semaphore> waitSemaphores,
    uint32_t imagesToInsert
) {
    const auto& instance{this->m_instance.get()};
    const auto& bridge{*instance.m_bridge};
    auto& cross{*this->m_cross};
    // Submit on the layer's own queue when there is one: the waits for the other GPU
    // must not stall the game's queue.
    const vk::Queue queue{instance.m_layerQueue ? instance.m_layerQueue : gameQueue};

    auto& slot{cross.uploads.at(cross.uploadIndex)};
    cross.uploadIndex = (cross.uploadIndex + 1) % UPLOAD_SLOTS;

    // The frame generation GPU must be done with this slot before it is reused
    waitIfPending(bridge.dld, bridge.device, *slot.bridgeFence, slot.bridgePending);

    // 1. Render GPU: swapchain image -> RGBA8 image -> host memory
    cmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        instance.m_dld
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer, // Previous copy from the intermediate (WAR)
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
                vk::AccessFlagBits::eTransferWrite,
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
        *slot.buffer.renderBuffer,
        copyRegion(this->m_extent, 0),
        instance.m_dld
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eHost,
        {}, {},
        { hostReadBarrier(*slot.buffer.renderBuffer) },
        {},
        instance.m_dld
    );
    cmdbuf.end(instance.m_dld);

    const std::vector<vk::PipelineStageFlags> waitStages{
        waitSemaphores.size(),
        vk::PipelineStageFlagBits::eTopOfPipe
    };
    const vk::Semaphore renderDone{*slot.renderDone};
    queue.submit(
        {{
            .waitSemaphoreCount = static_cast<uint32_t>(waitSemaphores.size()),
            .pWaitSemaphores = waitSemaphores.data(),
            .pWaitDstStageMask = waitStages.data(),
            .commandBufferCount = 1,
            .pCommandBuffers = &cmdbuf,
            .signalSemaphoreCount = 1,
            .pSignalSemaphores = &renderDone
        }},
        nullptr,
        instance.m_dld
    );
    transferSemaphore(instance.m_dld, instance.m_device, renderDone,
        bridge.dld, bridge.device, *slot.bridgeWait);

    // 2. Frame generation GPU: host memory -> lsfg-vk source image, then start generation
    const auto& bridgeCmdbuf{*slot.bridgeCmdbuf};
    bridgeCmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        bridge.dld
    );
    bridgeCmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer, // Previous upload into this layer (WAW)
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                *this->m_sourceImage.first,
                vk::AccessFlagBits::eTransferWrite,
                vk::AccessFlagBits::eTransferWrite,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eGeneral,
                this->m_iteration % 2, 1
            )
        },
        bridge.dld
    );
    bridgeCmdbuf.copyBufferToImage(
        *slot.buffer.bridgeBuffer,
        *this->m_sourceImage.first,
        vk::ImageLayout::eGeneral,
        copyRegion(this->m_extent, static_cast<uint32_t>(this->m_iteration % 2)),
        bridge.dld
    );
    bridgeCmdbuf.end(bridge.dld);

    const vk::Semaphore bridgeWait{*slot.bridgeWait};
    const vk::PipelineStageFlags bridgeWaitStage{vk::PipelineStageFlagBits::eTransfer};
    const uint64_t binaryValue{0}; // Ignored for binary semaphores
    const uint64_t nextSyncValue{this->m_syncSemaphore.second + 1};
    const vk::Semaphore syncSemaphore{*this->m_syncSemaphore.first};
    const vk::TimelineSemaphoreSubmitInfo timelineInfo{
        .waitSemaphoreValueCount = 1,
        .pWaitSemaphoreValues = &binaryValue,
        .signalSemaphoreValueCount = 1,
        .pSignalSemaphoreValues = &nextSyncValue
    };
    bridge.queue.submit(
        {{
            .pNext = &timelineInfo,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores = &bridgeWait,
            .pWaitDstStageMask = &bridgeWaitStage,
            .commandBufferCount = 1,
            .pCommandBuffers = &bridgeCmdbuf,
            .signalSemaphoreCount = 1,
            .pSignalSemaphores = &syncSemaphore
        }},
        *slot.bridgeFence,
        bridge.dld
    );
    slot.bridgePending = true;

    // Debug dump (blocks, only when LSFGVK_DUMP_DIR is set)
    if ((this->m_iteration == 119 || this->m_iteration == 120) && std::getenv("LSFGVK_DUMP_DIR")) {
        waitIfPending(bridge.dld, bridge.device, *slot.bridgeFence, slot.bridgePending);
        dumpFrame(slot.buffer.memory.get(), this->m_extent,
            "real-" + std::to_string(this->m_iteration));
    }

    // Dispatch lsfg-vk context
    this->m_lsfgvkContext->dispatch(imagesToInsert);

    // Update state
    this->m_remainingImages = imagesToInsert;
    this->m_syncSemaphore.second++;
    this->m_iteration++;
}

void ContextWrapper::acquireCross(
    const vk::CommandBuffer& cmdbuf,
    const vk::Queue& gameQueue,
    const vk::Image& swapchainImage,
    std::vector<vk::Semaphore> waitSemaphores,
    std::vector<vk::Semaphore> signalSemaphores
) {
    const auto& instance{this->m_instance.get()};
    const auto& bridge{*instance.m_bridge};
    auto& cross{*this->m_cross};
    // Submit on the layer's own queue when there is one: the waits for the other GPU
    // must not stall the game's queue.
    const vk::Queue queue{instance.m_layerQueue ? instance.m_layerQueue : gameQueue};

    auto& slot{cross.downloads.at(cross.downloadIndex)};
    cross.downloadIndex = (cross.downloadIndex + 1) % DOWNLOAD_SLOTS;

    // Both GPUs must be done with this slot before it is reused
    waitIfPending(instance.m_dld, instance.m_device, *slot.renderFence, slot.renderPending);
    waitIfPending(bridge.dld, bridge.device, *slot.bridgeFence, slot.bridgePending);

    // 1. Frame generation GPU: generated image -> host memory
    const auto& bridgeCmdbuf{*slot.bridgeCmdbuf};
    bridgeCmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        bridge.dld
    );
    bridgeCmdbuf.pipelineBarrier(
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
    bridgeCmdbuf.copyImageToBuffer(
        *this->m_destinationImage.first,
        vk::ImageLayout::eGeneral,
        *slot.buffer.bridgeBuffer,
        copyRegion(this->m_extent, 0),
        bridge.dld
    );
    bridgeCmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eHost,
        {}, {},
        { hostReadBarrier(*slot.buffer.bridgeBuffer) },
        {},
        bridge.dld
    );
    bridgeCmdbuf.end(bridge.dld);

    const vk::Semaphore syncSemaphore{*this->m_syncSemaphore.first};
    const vk::Semaphore bridgeDone{*slot.bridgeDone};
    const uint64_t waitValue{this->m_syncSemaphore.second + 1};
    const bool signalNext{this->m_remainingImages > 1};
    const vk::PipelineStageFlags waitStage{vk::PipelineStageFlagBits::eTransfer};

    // Signal the lsfg-vk timeline (destination image read) and the cross-GPU semaphore
    std::vector<vk::Semaphore> bridgeSignals;
    std::vector<uint64_t> bridgeSignalValues;
    if (signalNext) {
        bridgeSignals.push_back(syncSemaphore);
        bridgeSignalValues.push_back(this->m_syncSemaphore.second + 2);
    }
    bridgeSignals.push_back(bridgeDone);
    bridgeSignalValues.push_back(0); // Ignored for binary semaphores

    const vk::TimelineSemaphoreSubmitInfo timelineInfo{
        .waitSemaphoreValueCount = 1,
        .pWaitSemaphoreValues = &waitValue,
        .signalSemaphoreValueCount = static_cast<uint32_t>(bridgeSignalValues.size()),
        .pSignalSemaphoreValues = bridgeSignalValues.data()
    };
    bridge.queue.submit(
        {{
            .pNext = &timelineInfo,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores = &syncSemaphore,
            .pWaitDstStageMask = &waitStage,
            .commandBufferCount = 1,
            .pCommandBuffers = &bridgeCmdbuf,
            .signalSemaphoreCount = static_cast<uint32_t>(bridgeSignals.size()),
            .pSignalSemaphores = bridgeSignals.data()
        }},
        *slot.bridgeFence,
        bridge.dld
    );
    slot.bridgePending = true;
    transferSemaphore(bridge.dld, bridge.device, bridgeDone,
        instance.m_dld, instance.m_device, *slot.renderWait);

    // Acquire next frame from lsfg-vk context
    this->m_lsfgvkContext->acquire();

    // Debug dump (blocks, only when LSFGVK_DUMP_DIR is set)
    if (this->m_iteration == 121 && std::getenv("LSFGVK_DUMP_DIR")) {
        waitIfPending(bridge.dld, bridge.device, *slot.bridgeFence, slot.bridgePending);
        dumpFrame(slot.buffer.memory.get(), this->m_extent,
            "generated-120-" + std::to_string(this->m_remainingImages));
    }

    // 2. Render GPU: host memory -> RGBA8 image -> swapchain image
    cmdbuf.begin(
        {
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        },
        instance.m_dld
    );
    cmdbuf.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer, // Previous blit from the intermediate (WAR)
        vk::PipelineStageFlagBits::eTransfer,
        {}, {}, {},
        {
            vkhelper::barrier(
                *cross.downloadImage.first,
                vk::AccessFlagBits::eTransferWrite,
                vk::AccessFlagBits::eTransferWrite,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eGeneral
            )
        },
        instance.m_dld
    );
    cmdbuf.copyBufferToImage(
        *slot.buffer.renderBuffer,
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

    // Wait for the swapchain image (game semaphores) and for the download (cross-GPU)
    std::vector<vk::PipelineStageFlags> waitStages{
        waitSemaphores.size(),
        vk::PipelineStageFlagBits::eTopOfPipe
    };
    waitSemaphores.push_back(*slot.renderWait);
    waitStages.push_back(vk::PipelineStageFlagBits::eTransfer);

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
        *slot.renderFence,
        instance.m_dld
    );
    slot.renderPending = true;

    // Update state
    this->m_remainingImages--;
    this->m_syncSemaphore.second++;
    if (this->m_remainingImages > 0) {
        this->m_syncSemaphore.second++;
    }
}
