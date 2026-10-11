/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "configuration.hpp"

#include "lsfg-vk-utils/config.hpp"

#include <chrono>
#include <exception>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <thread>

using namespace lsfgvk::ui;

ConfigurationManager::ConfigurationManager() noexcept {
    try {
        this->m_config = utils::getOrDefault();
    } catch (...) {
        std::cerr << "The existing configuration file is invalid, "
            << "it will be backed up to '.old'\n";

        const auto path{utils::defaultConfigPath()};
        if (std::filesystem::exists(path)) {
            std::filesystem::rename(path, path.string() + ".old");
        }

        this->m_config = utils::getOrDefault();
    }

    // Spawn thread to write configuration to disk
    this->m_thread = std::thread([this]() {
        while (true) {
            // Wait until the configuration is dirty
            std::unique_lock<std::mutex> lock{this->m_mutex};
            this->m_cv.wait(lock, [&] { return this->m_exit || this->m_writeAt.has_value(); });

            if (this->m_exit) {
                return;
            }

            // Wait until the deadline has passed
            while (true) {
                const auto deadline{this->m_writeAt};
                if (!deadline) {
                    break;
                }

                const bool predicate{this->m_cv.wait_until(lock, *deadline, [&] {
                    return this->m_exit || this->m_writeAt != deadline; })};
                if (predicate) {
                    if (this->m_exit) {
                        return;
                    }

                    continue; // Deadline changed, wait again
                }

                // Write the configuration to disk
                try {
                    utils::writeConfig(utils::defaultConfigPath(), this->m_config);
                    this->m_writeAt.reset();
                } catch (const std::exception& e) {
                    std::cerr << "Failed to write configuration file: " << e.what() << "\n";
                }
            }
        }
    });
}

void ConfigurationManager::update(const utils::Configuration& config) noexcept {
    {
        const std::unique_lock<std::mutex> lock{this->m_mutex};
        this->m_config = config;
        this->m_writeAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    }

    this->m_cv.notify_one();
}

ConfigurationManager::~ConfigurationManager() {
    {
        const std::unique_lock<std::mutex> lock{this->m_mutex};
        this->m_exit = true;
    }

    this->m_cv.notify_one();
    this->m_thread.join();
}
