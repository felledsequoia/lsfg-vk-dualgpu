/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lsfgvk::utils {

    struct [[gnu::visibility("default")]] Profile;

    /// Various levels for log messages
    enum class LogLevel : uint8_t {
        /// Detailed debugging information
        Debug,
        /// General informational messages
        Info,
        /// Potentially problematic situations
        Warning,
        /// Irrecoverable errors
        Error
    };

    ///
    /// Root configuration object for conf.toml
    ///
    struct [[gnu::visibility("default")]] Configuration {
        std::optional<std::filesystem::path> dll; //!< Override path to lsfg-vk.dll
        bool allowHalfPrecision{true}; //!< Is half precision (fp16) allowed to be used
        std::vector<Profile> profiles;
        LogLevel logLevel{LogLevel::Info};
        std::optional<std::filesystem::path> logFile;
    };

    /// Methods of frame pacing/insertion
    enum class [[gnu::visibility("default")]] PacingMode : uint8_t {
        /// Perform no frame pacing, rely on vertical sync
        Vsync
    };

    ///
    /// Profile configuration object for conf.toml
    ///
    struct [[gnu::visibility("default")]] Profile {
        std::string name;
        std::vector<std::string> activeIn; //!< List of game identifiers associated with profile
        PacingMode pacingMode{PacingMode::Vsync}; //!< Method of frame pacing/insertion
        uint32_t multiplier{2};
        float flowScale{1.0F};
        bool performanceMode{false};

        bool overridePresentMode{true}; //!< When using "Vsync" pacing mode, override to fifo
        bool preserveSwapchainImageCount{false}; //!< When using "Vsync" pacing mode, don't edit
    };

    ///
    /// Return the path to the configuration file
    ///
    [[gnu::visibility("default")]]
    std::filesystem::path defaultConfigPath();

    ///
    /// Read configuration from a TOML file
    ///
    /// @param path Path to the TOML file
    /// @throws std::runtime_error on failure
    ///
    [[gnu::visibility("default")]]
    Configuration readConfig(const std::filesystem::path& path);

    ///
    /// Write configuration to a TOML file
    ///
    /// @param path Path to the TOML file
    /// @param config Configuration to write
    /// @throws std::ios_base::failure on failure
    /// @throws std::filesystem::filesystem_error on failure
    ///
    [[gnu::visibility("default")]]
    void writeConfig(const std::filesystem::path& path, const Configuration& config);

    ///
    /// Get the configuration or return a default configuration
    ///
    /// If `LSFGVK_CONFIG` is not set, the default configuration will also be saved to
    /// the configuration file.
    ///
    /// @throws std::runtime_error on failure
    /// @throws std::ios_base::failure on failure
    /// @throws std::filesystem::filesystem_error on failure
    ///
    [[gnu::visibility("default")]]
    Configuration getOrDefault();

    ///
    /// Class for watching the configuration file for changes and reloading it
    ///
    class [[gnu::visibility("default")]] ConfigWatcher {
    public:
        ///
        /// Create a configuration watcher
        ///
        /// @param path Path to the configuration file
        /// @throws std::system_error on failure
        ///
        ConfigWatcher(std::filesystem::path path);

        ///
        /// Check if the configuration file has changed and reload it
        ///
        /// @return The new configuration if it has changed, or std::nullopt
        /// @throws std::system_error on failure
        /// @throws std::runtime_error on failure
        ///
        [[nodiscard]] std::optional<Configuration> checkAndReload();
    private:
        std::filesystem::path m_path;
        std::shared_ptr<std::pair<int, int>> m_fd;
    };

    ///
    /// Find the lsfg-vk.dll file on the system
    ///
    [[gnu::visibility("default")]]
    std::optional<std::filesystem::path> findDll();

    /// Methods of identification
    enum class [[gnu::visibility("default")]] IdentifyMethod : uint8_t {
        /// Identified by environment (when `LSFGVK_ENV` or `LSFGVK_PROFILE` is set)
        Environment,
        /// Identified by executable (suffix match from `readlink(/proc/self/exe)`)
        Executable,
        /// Identified by wine executable (suffix match from proc maps)
        WineExecutable,
        /// Identified by process name (from `/proc/self/comm`)
        ProcessName,
        /// Identified by steam appid (from `SteamAppId`)
        SteamAppId
    };

    ///
    /// Identify the current process and pick the corresponding profile
    ///
    [[gnu::visibility("default")]]
    std::optional<std::pair<IdentifyMethod, Profile>> identifyProcess(const Configuration& config);

    ///
    /// Attempt to correct the lsfg-vk.dll path in case it's invalid in a known way
    ///
    [[gnu::visibility("default")]]
    std::filesystem::path fixDllPath(const std::filesystem::path& path);

}
