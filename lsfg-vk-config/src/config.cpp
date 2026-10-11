/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "lsfg-vk-utils/config.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <linux/limits.h>
#include <sys/inotify.h>
#include <sys/poll.h>
#include <sys/types.h>
#include <unistd.h>

using namespace lsfgvk;
using namespace lsfgvk::utils;

std::filesystem::path utils::defaultConfigPath() {
    std::filesystem::path path{"/etc/lsfg-vk/conf.toml"};

    const char* home{std::getenv("HOME")};
    if (home && *home != '\0') {
        path = std::filesystem::path(home) / ".config" / "lsfg-vk" / "conf.toml";
    }

    const bool isFlatpak{std::getenv("LSFGVK_FLATPAK") != nullptr};

    const char* xdgConfigHome{std::getenv("XDG_CONFIG_HOME")};
    if (xdgConfigHome && *xdgConfigHome != '\0' && !isFlatpak) {
        path = std::filesystem::path(xdgConfigHome) / "lsfg-vk" / "conf.toml";
    }

    const char* envPath{std::getenv("LSFGVK_CONFIG")};
    if (envPath && *envPath != '\0') {
        path = envPath;
    }

    return path;
}

namespace {
    /// Parse the pacing mode from a string
    PacingMode parsePacingMode(std::string str) {
        std::ranges::transform(str, str.begin(), [](char& c) { return std::tolower(c); });
        if (str == "vsync" || str == "none")
            return PacingMode::Vsync;

        throw std::runtime_error("Invalid pacing mode: " + str);
    }
    /// Parse the log level from a string
    LogLevel parseLogLevel(std::string str) {
        std::ranges::transform(str, str.begin(), [](char& c) { return std::tolower(c); });
        if (str == "debug")
            return LogLevel::Debug;
        if (str == "info")
            return LogLevel::Info;
        if (str == "warning")
            return LogLevel::Warning;
        if (str == "error")
            return LogLevel::Error;

        throw std::runtime_error("Invalid log level: " + str);
    }
    /// Parse all global environment variables and override the configuration
    void parseGlobalEnv(Configuration& config) {
        const char* dllPath{std::getenv("LSFGVK_DLL_PATH")};
        if (dllPath && *dllPath != '\0')
            config.dll = std::filesystem::path(dllPath);
        const char* noFP16{std::getenv("LSFGVK_NO_FP16")};
        if (noFP16 && *noFP16 != '\0')
            config.allowHalfPrecision = std::string(noFP16) != "1";
        const char* logLevel{std::getenv("LSFGVK_LOG_LEVEL")};
        if (logLevel && *logLevel != '\0')
            config.logLevel = parseLogLevel(std::string(logLevel));
        const char* logFile{std::getenv("LSFGVK_LOG_FILE")};
        if (logFile && *logFile != '\0')
            config.logFile = std::filesystem::path(logFile);
    }
}

Configuration utils::getOrDefault() {
    // Parse from environment variables if present
    if (std::getenv("LSFGVK_ENV")) {
        Configuration config{};
        parseGlobalEnv(config);

        Profile& profile{config.profiles.emplace_back()};
        profile.name = "(environment)";

        const char* multiplier{std::getenv("LSFGVK_MULTIPLIER")};
        if (multiplier && *multiplier != '\0')
            profile.multiplier = static_cast<uint32_t>(std::stoul(multiplier));
        const char* flowScale{std::getenv("LSFGVK_FLOW_SCALE")};
        if (flowScale && *flowScale != '\0')
            profile.flowScale = std::stof(flowScale);
        const char* performanceMode{std::getenv("LSFGVK_PERFORMANCE_MODE")};
        if (performanceMode && *performanceMode != '\0')
            profile.performanceMode = std::string(performanceMode) == "1";
        const char* pacingMode{std::getenv("LSFGVK_PACING_MODE")};
        if (pacingMode && *pacingMode != '\0')
            profile.pacingMode = parsePacingMode(std::string(pacingMode));
        const char* overridePresentMode{std::getenv("LSFGVK_OVERRIDE_PRESENT_MODE")};
        if (overridePresentMode && *overridePresentMode != '\0')
            profile.overridePresentMode = std::string(overridePresentMode) == "1";
        const char* preserveSwapchainImageCount{std::getenv("LSFGVK_PRESERVE_SWAPCHAIN_IMAGE_COUNT")};
        if (preserveSwapchainImageCount && *preserveSwapchainImageCount != '\0')
            profile.preserveSwapchainImageCount = std::string(preserveSwapchainImageCount) == "1";

        if (profile.multiplier <= 1) {
            throw std::runtime_error("LSFGVK_MULTIPLIER must be greater than 1");
        }
        if (profile.flowScale < 0.25F || profile.flowScale > 1.0F) {
            throw std::runtime_error("LSFGVK_FLOW_SCALE must be between 0.25 and 1.0");
        }

        return config;
    }

    // Read existing configuration if it exists
    const std::filesystem::path path{defaultConfigPath()};
    if (std::filesystem::exists(path)) {
        Configuration config{readConfig(path)};
        parseGlobalEnv(config);

        return config;
    }

    // Fail if a specific file was requested but does not exist
    const char* envPath{std::getenv("LSFGVK_CONFIG")};
    if (envPath && *envPath != '\0') {
        throw std::runtime_error("LSFGVK_CONFIG is set but file does not exist: " + path.string());
    }

    const Configuration defaultConfig{
        .dll = std::nullopt,
        .allowHalfPrecision = true,
        .profiles = {
            {
                .name = "4x FG / 85% [Performance]",
                .activeIn = {
                    "vkcube",
                    "vkcubepp"
                },
                .pacingMode = PacingMode::Vsync,
                .multiplier = 4,
                .flowScale = 0.85F,
                .performanceMode = true
            },
            {
                .name = "2x FG / 100%",
                .activeIn = {
                    "GenshinImpact.exe",
                }
            }
        }
    };

    // Write the default configuration to disk
    const auto parentPath{path.parent_path()};
    if (!std::filesystem::exists(parentPath)) {
        std::filesystem::create_directories(parentPath);
    }

    utils::writeConfig(path, defaultConfig);

    // Then just return the default configuration
    return defaultConfig;
}

namespace {
    /// Get a value and throw if it has the wrong type
    template<typename T>
    T get(const toml::key& key, const toml::node& node) {
        auto value{node.value<T>()};
        if (!value) // If the value is invalid, throw
            throw std::runtime_error("Invalid type for value '" + std::string(key) + "'");
        return value.value(); // Else, try to parse
    }
    /// Expand `~` to the home directory if present
    std::filesystem::path expandHome(const std::string& path) {
        if (!path.starts_with('~'))
            return path;

        const char* home{std::getenv("HOME")};
        if (!home || *home == '\0')
            return path;

        return home + path.substr(1);
    }
}

Configuration utils::readConfig(const std::filesystem::path& path) {
    Configuration config{};

    toml::table table;
    try {
        table = toml::parse_file(path.string());
    } catch (const toml::parse_error& err) {
        std::ostringstream oss;
        oss << err.description() << '\n'
            << "    at " << err.source();
        throw std::runtime_error(oss.str());
    }

    // Validate top-level keys
    int64_t version{};
    for (const auto& [key, value] : table) {
        if (key == "version")
            version = get<int64_t>(key, value);
        else if (key == "global" || key == "profile")
            continue;
        else
            throw std::runtime_error("Unknown key in configuration: " + std::string(key));
    }
    if (version != 2)
        throw std::runtime_error("Unsupported configuration version (must be 2).");

    // Parse global table
    const auto& globalTbl{table["global"]};
    if (!globalTbl.is_table())
        throw std::runtime_error("Invalid global section in configuration");
    for (const auto& [key, value] : globalTbl.is_table() ? *globalTbl.as_table() : toml::table{}) {
        if (key == "allow_fp16")
            config.allowHalfPrecision = get<bool>(key, value);
        else if (key == "dll")
            config.dll = expandHome(get<std::string>(key, value));
        else if (key == "log_level")
            config.logLevel = parseLogLevel(get<std::string>(key, value));
        else if (key == "log_file")
            config.logFile = expandHome(get<std::string>(key, value));
        else
            throw std::runtime_error("Unknown key in [global] section: " + std::string(key));
    }

    // Parse profile table array
    const auto& profiles = table["profile"];
    if (!profiles.is_array_of_tables())
        throw std::runtime_error("Invalid profiles section in configuration");

    for (const auto& profileTbl : profiles.is_array() ? *profiles.as_array() : toml::array{}) {
        Profile& profile{config.profiles.emplace_back()};
        for (const auto& [key, value] : *profileTbl.as_table()) {
            if (key == "name")
                profile.name = get<std::string>(key, value);
            else if (key == "active_in")
                if (value.is_string()) {
                    profile.activeIn.push_back(get<std::string>(key, value));
                } else if (value.is_array()) {
                    for (const auto& entry : *value.as_array()) {
                        profile.activeIn.push_back(get<std::string>(key, entry));
                    }
                } else {
                    throw std::runtime_error("Invalid type for active_in");
                }
            else if (key == "pacing_mode" || key == "pacing")
                profile.pacingMode = parsePacingMode(get<std::string>(key, value));
            else if (key == "multiplier")
                profile.multiplier = get<uint32_t>(key, value);
            else if (key == "flow_scale")
                profile.flowScale = get<float>(key, value);
            else if (key == "performance_mode")
                profile.performanceMode = get<bool>(key, value);
            else if (key == "override_present_mode")
                profile.overridePresentMode = get<bool>(key, value);
            else if (key == "preserve_swapchain_image_count")
                profile.preserveSwapchainImageCount = get<bool>(key, value);
            else
                throw std::runtime_error("Unknown key in profile section: " + std::string(key));
        }

        if (profile.multiplier < 1) {
            throw std::runtime_error("Profile '" + profile.name + "' has multiplier < 1");
        }
        if (profile.flowScale < 0.25F || profile.flowScale > 1.0F) {
            throw std::runtime_error("Profile '" + profile.name + "' has flow_scale out of range "
                "(must be between 0.25 and 1.0)");
        }
    }

    return config;
}

namespace {
    /// Convert the pacing mode to a string
    std::string stringifyPacingMode(PacingMode mode) {
        switch (mode) {
            case PacingMode::Vsync:
                return "vsync";
        }
        throw std::runtime_error("Invalid pacing mode");
    }
    /// Convert the log level to a string
    std::string stringifyLogLevel(LogLevel level) {
        switch (level) {
            case LogLevel::Debug:
                return "debug";
            case LogLevel::Info:
                return "info";
            case LogLevel::Warning:
                return "warning";
            case LogLevel::Error:
                return "error";
        }
        throw std::runtime_error("Invalid log level");
    }
}

void utils::writeConfig(const std::filesystem::path& path, const Configuration& config) {
    toml::table table;
    table.insert("version", 2);

    // Serialize global table
    toml::table globalTbl;
    if (config.dll) globalTbl.insert("dll", config.dll->string());
    globalTbl.insert("allow_fp16", config.allowHalfPrecision);
    globalTbl.insert("log_level", stringifyLogLevel(config.logLevel));
    if (config.logFile) globalTbl.insert("log_file", config.logFile->string());
    table.insert("global", globalTbl);

    // Serialize profile table array
    toml::array profiles;
    for (const auto& profile : config.profiles) {
        toml::table profileTbl;
        profileTbl.insert("name", profile.name);
        if (profile.activeIn.size() == 1) {
            profileTbl.insert("active_in", profile.activeIn.front());
        } else if (profile.activeIn.size() > 1) {
            toml::array activeIn;
            for (const auto& entry : profile.activeIn)
                activeIn.push_back(entry);
            profileTbl.insert("active_in", activeIn);
        }
        profileTbl.insert("pacing_mode", stringifyPacingMode(profile.pacingMode));
        profileTbl.insert("multiplier", static_cast<int64_t>(profile.multiplier));
        profileTbl.insert("flow_scale", profile.flowScale);
        profileTbl.insert("performance_mode", profile.performanceMode);
        profileTbl.insert("override_present_mode", profile.overridePresentMode);
        profileTbl.insert("preserve_swapchain_image_count", profile.preserveSwapchainImageCount);
        profiles.push_back(profileTbl);
    }
    if (!profiles.empty()) {
        table.insert("profile", profiles);
    }

    // Write to file
    const auto parentPath{path.parent_path()};
    if (!std::filesystem::exists(parentPath)) {
        std::filesystem::create_directories(parentPath);
    }

    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(path, std::ios::binary | std::ios::trunc);
    file << toml::toml_formatter(table, toml::v3::format_flags::relaxed_float_precision) << '\n';
    file.close();
}

ConfigWatcher::ConfigWatcher(std::filesystem::path path) : m_path(std::move(path)) {
    const auto parentPath{this->m_path.parent_path()};

    const int fd{inotify_init1(IN_NONBLOCK)};
    if (fd < 0) {
        throw std::system_error(errno, std::generic_category(), "Failed to initialize inotify");
    }

    const int wd{inotify_add_watch(fd, parentPath.c_str(), IN_CLOSE_WRITE | IN_MOVED_TO)};
    if (wd < 0) {
        close(fd);
        throw std::system_error(errno, std::generic_category(), "Failed to add inotify watch");
    }

    this->m_fd = std::shared_ptr<std::pair<int, int>>(
        new std::pair<int, int>(fd, wd),
        [](const std::pair<int, int>* fds) {
            if (fds) {
                inotify_rm_watch(fds->first, fds->second);
                close(fds->first);
            }
        }
    );
}

std::optional<Configuration> ConfigWatcher::checkAndReload() {
    pollfd pfd{
        .fd = this->m_fd->first,
        .events = POLLIN,
    };
    const int result{poll(&pfd, 1, 0)};
    if (result < 0 && errno != EINTR) {
        throw std::system_error(errno, std::generic_category(), "Failed to poll inotify fd");
    }

    if (result == 0) {
        return std::nullopt; // No events
    }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-warning-option"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
    while (true) {
        std::array<char, 16 * (sizeof(inotify_event) + NAME_MAX + 1)> events{};
        const ssize_t readResult{read(this->m_fd->first, events.data(), events.size())};
        if (readResult < 0 && errno != EAGAIN && errno != EINTR) {
            throw std::system_error(errno, std::generic_category(), "Failed to read inotify events");
        }

        if (readResult <= 0) {
            break; // No more events
        }

        for (const char* ptr{events.data()}; ptr < events.data() + readResult; ) {
            inotify_event event{};
            std::memcpy(&event, ptr, offsetof(inotify_event, name));

            const char* namePtr{ptr + offsetof(inotify_event, name)};
            ptr = namePtr + event.len;

            const std::string name{event.len > 0 ? namePtr : ""};
            if (event.mask & (IN_CLOSE_WRITE | IN_MOVED_TO) && name == this->m_path.filename()) {
                Configuration config{utils::readConfig(this->m_path)};
                parseGlobalEnv(config);

                return config;
            }
        }
    }
#pragma clang diagnostic pop

    return std::nullopt; // No relevant events
}

std::optional<std::filesystem::path> utils::findDll() {
    const std::vector<std::filesystem::path> steamPaths{{
        ".local/share/Steam/steamapps/common",
        ".steam/steam/steamapps/common",
        ".steam/debian-installation/steamapps/common",
        ".var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common",
        "snap/steam/common/.local/share/Steam/steamapps/common"
    }};

    // Check XDG overridden location
    const char* xdgPath{std::getenv("XDG_DATA_HOME")};
    if (xdgPath && *xdgPath != '\0') {
        const auto prefix{std::filesystem::path(xdgPath)};

        for (const auto& steam : steamPaths) {
            const auto path{prefix / steam / "Lossless Scaling" / "lsfg-vk.dll"};
            if (std::filesystem::exists(path))
                return{path};
        }
    }

    // Check home directory
    const char* homePath{std::getenv("HOME")};
    if (homePath && *homePath != '\0') {
        const auto prefix{std::filesystem::path(homePath)};

        for (const auto& steam : steamPaths) {
            const auto path{prefix / steam / "Lossless Scaling" / "lsfg-vk.dll"};
            if (std::filesystem::exists(path))
                return{path};
        }
    }

    // Fallback to same directory
    const auto local = std::filesystem::current_path() / "lsfg-vk.dll";
    if (std::filesystem::exists(local))
        return{local};

    return std::nullopt;
}

std::optional<std::pair<IdentifyMethod, Profile>> utils::identifyProcess(
    const Configuration& config
) {
    // Check for `LSFGVK_ENV`
    if (std::getenv("LSFGVK_ENV")) {
        return std::make_pair(IdentifyMethod::Environment, config.profiles.front());
    }

    // Check for `LSFGVK_PROFILE`
    const char* envProfile{std::getenv("LSFGVK_PROFILE")};
    if (envProfile && *envProfile != '\0') {
        const std::string envProfileStr{envProfile};

        for (const auto& profile : config.profiles) {
            if (profile.name != envProfileStr)
                continue;
            return std::make_pair(IdentifyMethod::Environment, profile);
        }
    }

    // Check the executable filename
    const std::string executable{std::filesystem::read_symlink("/proc/self/exe")};
    for (const auto& profile : config.profiles) {
        for (const auto& active : profile.activeIn) {
            if (!executable.ends_with(active))
                continue;
            return std::make_pair(IdentifyMethod::Executable, profile);
        }
    }

    // Try to check for wine/proton executable
    if (executable.find("wine") != std::string::npos || executable.find("proton")) {
        std::ifstream maps("/proc/self/maps"); // Shouldn't throw exceptions

        std::string line;
        while (maps.is_open() && std::getline(maps, line)) {
            if (!line.ends_with(".exe"))
                continue;

            size_t pathBegin{line.find_first_of('/')};
            if (pathBegin == std::string::npos) {
                pathBegin = line.find_first_of(' ');
                if (pathBegin == std::string::npos)
                    continue;
            }

            const std::string wineExecutable = line.substr(pathBegin);
            if (wineExecutable.empty())
                continue;

            for (const auto& profile : config.profiles) {
                for (const auto& active : profile.activeIn) {
                    if (!wineExecutable.ends_with(active))
                        continue;
                    return std::make_pair(IdentifyMethod::WineExecutable, profile);
                }
            }
        }
    }

    // Check for process name
    std::ifstream comm("/proc/self/comm");
    if (comm.is_open()) {
        std::string line;
        std::getline(comm, line);

        for (const auto& profile : config.profiles) {
            for (const auto& active : profile.activeIn) {
                if (line != active)
                    continue;
                return std::make_pair(IdentifyMethod::ProcessName, profile);
            }
        }
    }

    // Check for steam appid
    const char* steamAppId{std::getenv("SteamAppId")};
    if (steamAppId && *steamAppId != '\0') {
        const std::string steamAppIdStr{steamAppId};

        for (const auto& profile : config.profiles) {
            for (const auto& active : profile.activeIn) {
                if (steamAppIdStr != active)
                    continue;
                return std::make_pair(IdentifyMethod::SteamAppId, profile);
            }
        }
    }

    return std::nullopt; // No matching profile found
}

std::filesystem::path utils::fixDllPath(const std::filesystem::path& path) {
    const std::string filename{path.filename().string()};
    if (filename == "Lossless Scaling") {
        return path / "lsfg-vk.dll";
    }
    const std::string parent{path.parent_path().filename().string()};
    if (filename == "Lossless.dll" || filename == "LosslessScaling.dll"
            || (filename.empty() && parent == "Lossless Scaling")) {
        return path.parent_path() / "lsfg-vk.dll";
    }
    return path;
}
