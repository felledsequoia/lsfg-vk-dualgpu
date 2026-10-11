/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "logger.hpp"
#include "lsfg-vk-utils/config.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <ostream>
#include <string>
#include <string_view>

using namespace lsfgvk;
using namespace lsfgvk::layer;

namespace {
    /// Get the current minimum log level
    utils::LogLevel& currentLevel() {
        static utils::LogLevel level{utils::LogLevel::Debug};
        return level;
    }
    /// Get the current log file stream
    std::ofstream& currentLogFile() {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wexit-time-destructors"
        static std::ofstream logFile;
#pragma clang diagnostic pop
        return logFile;
    }
    /// Format a log level as a string
    constexpr std::string_view formatLevel(utils::LogLevel level) {
        switch (level) {
            case utils::LogLevel::Debug:
                return "DEBUG";
            case utils::LogLevel::Info:
                return "INFO";
            case utils::LogLevel::Warning:
                return "WARN";
            case utils::LogLevel::Error:
                return "ERROR";
        }
        return "???";
    }
}

void layer::log(utils::LogLevel level, const std::string& message) {
    std::cerr << "(lsfg-vk) " << "[" << formatLevel(level) << "]: "
        << message << std::endl; // NOLINT (std::endl-usage)

    auto& logFile = currentLogFile();
    if (!logFile.is_open())
        return;

    logFile << "(lsfg-vk) " << "[" << formatLevel(level) << "]: "
        << message << std::endl; // NOLINT (std::endl-usage)
}

void layer::setLevel(utils::LogLevel level) {
    currentLevel() = level;
}

utils::LogLevel layer::getLevel() {
    return currentLevel();
}

void layer::redirectLogs(const std::filesystem::path& file) {
    currentLogFile().open(file, std::ios::app);
}
