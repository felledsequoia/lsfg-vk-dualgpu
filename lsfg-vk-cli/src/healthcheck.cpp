/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "healthcheck.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>
#include <vk>

using namespace lsfgvk;

namespace {
    enum class Era : uint8_t { LD_PRELOAD, VK_LAYER, V1, V2_DEV, V2 };
    enum class Type : uint8_t { LIBRARY, FILE, FOLDER };
}

/// List of files installed by lsfg-vk at various points in time
const std::array<std::tuple<Era, Type, bool, const char*>, 26> FILES{{
// The first time lsfg-vk became buildable was with commit bc5a63b.
// It would install the following libraries:
// - libpe-parse.so
// - libdxvk_d3d11.so.0
// - libdxvk_dxgi.so.0
// - libdxvkinternals.so
// - liblsfg-vk.so
// - liblsfg-vk-gen.so
//
// In ccf7123 some changes were done to DXVK and `libdxvkinternals.so`
// was replaced with `libdxbc.so`.
//
// In b2e0f2c, the build was made mostly static and only
// relied on a single file:
// - liblsfg-vk.so
//
// Before this, files could be installed anywhere, specifically `~/.lsfg-vk` was
// commonly used.
    // Cannot be distinguished: { "libpe-parse.so" },
    { Era::LD_PRELOAD, Type::LIBRARY, false, "libdxvk_d3d11.so.0" },
    { Era::LD_PRELOAD, Type::LIBRARY, false, "libdxvk_dxgi.so.0" },
    { Era::LD_PRELOAD, Type::LIBRARY, false, "libdxvkinternals.so" },
    { Era::LD_PRELOAD, Type::LIBRARY, false, "libdxbc.so" },
    { Era::LD_PRELOAD, Type::LIBRARY, false, "liblsfg-vk-gen.so" },
    // Exists in later eras: { "liblsfg-vk.so" },

// Finally in 307485c lsfg-vk was transitioned into a Vulkan layer:
// - liblsfg-vk.so
// - (explicit_layer.d) VkLayer_LS_frame_generation.json
//
// Then in 2fbdacc the layer was made implicit, therefore moving the manifest:
// - (implicit_layer.d) VkLayer_LS_frame_generation.json
//
// In 8823dea a install script was added, which writes the installed hash:
// - (share) lsfg-vk.sha
    // Exists in later eras: { "liblsfg-vk.so" },
    { Era::VK_LAYER, Type::FILE, false,
        "share/vulkan/explicit_layer.d/VkLayer_LS_frame_generation.json" },
    // Exists in later eras: { "share/vulkan/implicit_layer.d/VkLayer_LS_frame_generation.json" },
    { Era::VK_LAYER, Type::FILE, false, "share/lsfg-vk.sha" },

// A while later, the ui was added which in 402a246 was added to the prebuilt zip:
// - (bin) lsfg-vk-ui
//
// Finally the relevant desktop files were added to the binaries in f7c88e2:
// - (share/applications) lsfg-vk-ui.desktop
//
// And in c7ed0e3 the icon as well:
// - (share/icons/hicolor/256x256/apps) gay.pancake.lsfg-vk-ui.png
//
// Then lsfg-vk v0.9 and v1.0 released with unchanged files.
    { Era::V1, Type::LIBRARY, false, "liblsfg-vk.so" },
    // Exists in later eras:  { "bin/lsfg-vk-ui" },
    { Era::V1, Type::FILE, false,
        "share/vulkan/implicit_layer.d/VkLayer_LS_frame_generation.json" },
    { Era::V1, Type::FILE, false, "share/applications/lsfg-vk-ui.desktop" },
    // Exists in later eras:  { "share/icons/hicolor/256x256/apps/gay.pancake.lsfg-vk-ui.png" },

// After the massive rewrite into v2 development builds, packages were dropped
// and files remained mostly static but different nonetheless. Internal
// files and xdg files required manual enabling, but ultimately resulted in these files.
    { Era::V2_DEV, Type::LIBRARY, false, "liblsfg-vk-backend.a" },
    { Era::V2_DEV, Type::LIBRARY, false, "liblsfg-vk-common.a" },
    // Exists in later eras: { "liblsfg-vk-layer.so" },
    { Era::V2_DEV, Type::FOLDER, false, "include/lsfg-vk-backend" },
    { Era::V2_DEV, Type::FOLDER, false, "include/lsfg-vk-common" },
    // Exists in later eras: { "share/vulkan/implicit_layer.d/VkLayer_LSFGVK_frame_generation.json" },
    // Exists in later eras: { "share/applications/gay.pancake.lsfg-vk-ui.desktop" },
    // Exists in later eras: { "share/icons/hicolor/256x256/apps/gay.pancake.lsfg-vk-ui.png" },
    // Exists in later eras: { "bin/lsfg-vk-cli" },
    // Exists in later eras: { "bin/lsfg-vk-ui" },

// Finally, lsfg-vk v2 released and changed the installed files yet again, though
// hopefully for the last time.
    { Era::V2, Type::LIBRARY, true, "liblsfg-vk-pipeline.a" },
    { Era::V2, Type::LIBRARY, true, "liblsfg-vk-config.a" },
    { Era::V2, Type::LIBRARY, false, "liblsfg-vk-layer.so" },
    { Era::V2, Type::LIBRARY, true, "liblsfg-vk-layer.x86.so" },
    { Era::V2, Type::FOLDER, true, "include/lsfg-vk" },
    { Era::V2, Type::FOLDER, true, "include/lsfg-vk-utils" },
    { Era::V2, Type::FILE, false,
        "share/vulkan/implicit_layer.d/VkLayer_LSFGVK_frame_generation.json" },
    { Era::V2, Type::FILE, true,
        "share/vulkan/implicit_layer.d/VkLayer_LSFGVK_frame_generation.x86.json" },
    { Era::V2, Type::FILE, false, "share/applications/gay.pancake.lsfg-vk-ui.desktop" },
    { Era::V2, Type::FILE, false, "share/icons/hicolor/256x256/apps/gay.pancake.lsfg-vk-ui.png" },
    { Era::V2, Type::FILE, false, "bin/lsfg-vk-cli" },
    { Era::V2, Type::FILE, false, "bin/lsfg-vk-ui" },
}};

/// List of possible installations paths
const std::array<const char*, 3> PATHS{{
    "/usr", "/usr/local", "~/.local"
}};

/// List of lib dirs used by various distros
const std::array<const char*, 3> LIBDIRS{{
    "lib", "lib32", "lib64"
}};

namespace {
    /// Check if a file exists and return its canonical path if it does.
    std::unordered_set<std::filesystem::path> findFile(Type type, const std::string& path) {
        std::unordered_set<std::filesystem::path> foundFiles;
        for (const char* base : PATHS) {
            std::filesystem::path basePath{base};
            if (*base == '~') basePath = std::getenv("HOME") + std::string(base + 1);

            if (type == Type::LIBRARY) {
                // For libraries, check all existing library directories
                for (const char* libdir : LIBDIRS) {
                    const std::filesystem::path target{basePath / libdir / path};
                    if (!std::filesystem::exists(target))
                        continue;
                    foundFiles.insert(std::filesystem::canonical(target));
                }
            } else {
                const std::filesystem::path target{basePath / path};
                if (!std::filesystem::exists(target))
                    continue;
                foundFiles.insert(std::filesystem::canonical(target));
            }
        }

        return foundFiles;
    }

    /// Print all legacy files to the user with a warning to delete them.
    bool printLegacyFiles() {
        std::vector<std::filesystem::path> legacyFiles;
        for (const auto [era, type, _, path] : FILES) {
            if (era == Era::V2)
                continue;

            const auto targets = findFile(type, path);
            for (const auto& target : targets) {
                legacyFiles.emplace_back(target);
            }
        }

        if (legacyFiles.empty())
            return false;

        std::cerr << "Healtcheck was able to find files from old lsfg-vk installations:\n";
        for (const auto& file : legacyFiles) {
            std::cerr << "- " << file.string() << '\n';
        }
        std::cerr << '\n';

        return true;
    }

    /// Print all duplicate files to the user with a warning to delete them.
    bool printDuplicateFiles() {
        std::vector<std::unordered_set<std::filesystem::path>> duplicateFiles;
        for (const auto [era, type, _, path] : FILES) {
            if (era != Era::V2)
                continue;

            auto targets = findFile(type, path);
            if (targets.size() <= 1)
                continue;
            duplicateFiles.emplace_back(std::move(targets));
        }

        if (duplicateFiles.empty())
            return false;

        std::cerr << "Healtcheck was able to find duplicate lsfg-vk installations:\n";
        for (const auto& files : duplicateFiles) {
            bool isFirst{true};
            for (const auto& file : files) {
                std::cerr << (isFirst ? "- " : "  - ") << file.string() << '\n';
                isFirst = false;
            }
        }
        std::cerr << '\n';

        return true;
    }

    /// Print missing files
    [[maybe_unused]]
    bool printMissingFiles() {
        std::vector<std::string> missingFiles;
        for (const auto [era, type, optional, path] : FILES) {
            if (era != Era::V2)
                continue;

            if (optional)
                continue;

            const auto targets = findFile(type, path);
            if (targets.empty()) {
                missingFiles.emplace_back(path);
            }
        }

        if (missingFiles.empty())
            return false;

        std::cerr << "Healtcheck encountered files missing from the lsfg-vk installation:\n";
        for (const auto& file : missingFiles) {
            std::cerr << "- " << file << '\n';
        }
        std::cerr << '\n';

        return true;
    }
}

namespace {
    /// Identify the installed lsfg-vk layer version
    std::string identifyLayer() {
        vk::detail::DispatchLoaderDynamic dld{};
        dld.init();

        // Skip reading the config file and force layer initialization
        setenv("LSFGVK_ENV", "1", 1);

        // Make lsfg-vk quiet
        setenv("LSFGVK_LOG_LEVEL", "error", 1);

        // Create dummy instance with version info struct
        VkLSFGVersionInfo versionInfo{
            .sType = VK_LSFGVK_STRUCTURE_TYPE_VERSION_INFO
        };
        const VkInstanceCreateInfo instanceInfo{
            .pNext = &versionInfo,
        };
        VkInstance instance{};
        const auto result{dld.vkCreateInstance(&instanceInfo, nullptr, &instance)};

        std::string version{versionInfo.version ? std::string(versionInfo.version) : "(unknown)"};

        if (result == VK_SUCCESS) {
            dld.init(vk::Instance(instance));
            dld.vkDestroyInstance(instance, nullptr);
        }

        return version;
    }
}

int cli::healthcheck(const HealthcheckOptions& opts) {
    bool isDirty{false};
    isDirty |= printLegacyFiles();
    isDirty |= printDuplicateFiles();
#if !LSFGVK_MANAGED
    isDirty |= printMissingFiles();
#endif

    if (opts.list) {
        std::cerr << "Listing all files from the lsfg-vk installation"
#if LSFGVK_MANAGED
            " (may be inaccurate due to managed installation)"
#endif
            ":\n";
        for (const auto [era, type, _, path] : FILES) {
            if (era != Era::V2)
                continue;

            const auto targets = findFile(type, path);
            if (targets.empty())
                continue;

            std::cerr << "- " << targets.begin()->string() << '\n';
        }
        std::cerr << '\n';
    }

    if (isDirty) {
        std::cerr << "Healthcheck found issues with the lsfg-vk installation.\n";
    } else {
        std::cerr << "Healthcheck did not find any issues with the lsfg-vk installation.\n";
    }

    std::cerr << '\n';

    std::cerr << "Installed lsfg-vk-cli version:   " << LSFGVK_VERSION << '\n';
    std::cerr << "Installed lsfg-vk-layer version: " << identifyLayer() << '\n';

    return EXIT_SUCCESS;
}
