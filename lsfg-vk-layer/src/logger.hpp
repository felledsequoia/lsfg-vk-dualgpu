/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

#include "lsfg-vk-utils/config.hpp"

#include <filesystem>
#include <iostream>
#include <ostream>
#include <sstream>
#include <string>

namespace lsfgvk::layer {

    ///
    /// Print a log message directly
    ///
    void log(utils::LogLevel level, const std::string& message);

    /// Set the log level
    void setLevel(utils::LogLevel level);

    /// Get the log level
    utils::LogLevel getLevel();

    /// Redirect logs to a file
    void redirectLogs(const std::filesystem::path& file);

    /// Stream-like interface for logging messages which prints
    /// the message on destruction
    class LogStream {
    public:
        /// Construct a log stream for a specific level and module
        LogStream(utils::LogLevel level)
            : m_level(level) {}

        // Stream operator for various types
        template<typename T>
        LogStream& operator<<(const T& value) {
            this->m_stream << value; // NOLINT (treats const char* as array, not string)
            return *this;
        }

        // Stream operator for manipulators
        LogStream& operator<<(std::ostream& (*manip)(std::ostream&)) {
            this->m_stream << manip;
            return *this;
        }

        // Non-copyable, moveable
        LogStream(const LogStream&) = delete;
        LogStream& operator=(const LogStream&) = delete;
        LogStream(LogStream&&) noexcept = default;
        LogStream& operator=(LogStream&&) noexcept = default;
        ~LogStream() { log(this->m_level, this->m_stream.str()); }
    private:
        utils::LogLevel m_level;
        std::ostringstream m_stream;
    };

#define LOG(level) \
    if (static_cast<uint8_t>(layer::getLevel()) <= static_cast<uint8_t>(utils::LogLevel::level)) \
        layer::LogStream(utils::LogLevel::level)

}
