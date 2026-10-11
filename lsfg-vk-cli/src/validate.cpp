/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "validate.hpp"

#include "lsfg-vk-utils/config.hpp"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

using namespace lsfgvk;

int cli::validate(const ValidateOptions& opts) {
    auto path{utils::defaultConfigPath()};
    if (opts.config.has_value())
        path = *opts.config;

    std::cerr << "Validating configuration file: " << path << '\n';
    if (!std::filesystem::exists(path)) {
        std::cerr << "The file does not exist.\n";
        return EXIT_FAILURE;
    }

    utils::Configuration config{};
    try {
        config = utils::readConfig(path);
        std::cerr << "The configuration file is valid.\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return EXIT_FAILURE;
    }

    std::cerr << '\n';

    if (config.dll.has_value() && !std::filesystem::exists(*config.dll)) {
        std::cerr << "! The DLL file does not exist: " << *config.dll << '\n';
        std::cerr << '\n';
    }

    if (!opts.print) {
        std::cerr << "Use the -p / --print option to print the parsed configuration.\n";
        return EXIT_SUCCESS;
    }

    std::cerr << "Your configuration:\n";
    std::cerr << "  DLL override: "
        << (config.dll.has_value() ? config.dll->string() : "(none)") << '\n';
    std::cerr << "  Allow half precision: "
        << (config.allowHalfPrecision ? "true" : "false") << '\n';
    std::cerr << "  Log level: ";
    switch (config.logLevel) {
        case utils::LogLevel::Error:
            std::cerr << "Error";
            break;
        case utils::LogLevel::Warning:
            std::cerr << "Warning";
            break;
        case utils::LogLevel::Info:
            std::cerr << "Info";
            break;
        case utils::LogLevel::Debug:
            std::cerr << "Debug";
            break;
    }
    std::cerr << '\n';
    if (config.profiles.empty()) {
        std::cerr << "  No profiles defined.\n";
    } else {
        std::cerr << "  Profiles:\n";
        for (const auto& profile : config.profiles) {
            std::cerr << "  - Name: " << profile.name << '\n';
            std::cerr << "    Active in: ";
            if (profile.activeIn.empty())
                std::cerr << "(none)";
            else
                for (const auto& game : profile.activeIn)
                    std::cerr << game << ' ';
            std::cerr << '\n';
            std::cerr << "    Pacing mode: ";
            switch (profile.pacingMode) {
                case utils::PacingMode::Vsync:
                    std::cerr << "Vsync";
                    break;
            }
            std::cerr << '\n';
            std::cerr << "    Multiplier: " << profile.multiplier << '\n';
            std::cerr << "    Flow scale: " << profile.flowScale << '\n';
            std::cerr << "    Performance mode: "
                << (profile.performanceMode ? "true" : "false") << '\n';
        }
    }
    return EXIT_SUCCESS;
}
