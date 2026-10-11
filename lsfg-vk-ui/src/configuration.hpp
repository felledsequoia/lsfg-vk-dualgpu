/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

#include "lsfg-vk-utils/config.hpp"

#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace lsfgvk::ui {

    ///
    /// Manager for the lsfg-vk configuration file
    ///
    class ConfigurationManager {
    public:
        ConfigurationManager() noexcept;

        /// Get the current configuration
        [[nodiscard]] utils::Configuration now() const noexcept {
            return this->m_config;
        }

        /// Update the configuration
        void update(const utils::Configuration& config) noexcept;

        // Non-copyable, non-movable
        ConfigurationManager(const ConfigurationManager&) = delete;
        ConfigurationManager& operator=(const ConfigurationManager&) = delete;
        ConfigurationManager(ConfigurationManager&&) = delete;
        ConfigurationManager& operator=(ConfigurationManager&&) = delete;
        ~ConfigurationManager();
    private:
        utils::Configuration m_config;

        std::thread m_thread;
        std::mutex m_mutex;
        std::condition_variable m_cv;
        std::optional<std::chrono::steady_clock::time_point> m_writeAt;
        bool m_exit{false};
    };

}
