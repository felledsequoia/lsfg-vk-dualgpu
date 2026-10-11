/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "benchmark.hpp"

#include "lsfg-vk-utils/config.hpp"

#define LSFGVK_EXPOSE_VULKAN 1
#include "lsfg-vk/lsfgvk.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <ios>
#include <iostream>
#include <optional>
#include <ostream>
#include <string>

#include <sched.h>

using namespace lsfgvk;

int cli::benchmark(const BenchmarkOptions& opts) {
    // Validate the options
    if (opts.flow < 0.25F || opts.flow > 1.0F) {
        std::cerr << "Flow must be between 0.25 and 1.0.\n";
        return EXIT_FAILURE;
    }
    if (opts.multiplier < 2) {
        std::cerr << "Multiplier must be at least 2.\n";
        return EXIT_FAILURE;
    }
    if (opts.width <= 0 || opts.height <= 0) {
        std::cerr << "Width and height must be positive integers.\n";
        return EXIT_FAILURE;
    }
    if (opts.duration <= 0) {
        std::cerr << "Duration must be valid.\n";
        return EXIT_FAILURE;
    }

    // For convenience, if no dll path is specified check the configuration.
    std::optional<std::string> dll{opts.dll};
    try {
        if (!dll.has_value()) {
            dll = utils::getOrDefault().dll;
        }
    } catch (...) { // NOLINT (empty catch)
        // Ignore errors, we will just not have a dll path.
    }
    if (!dll.has_value()) {
        const auto searchResult{utils::findDll()};
        if (!searchResult.has_value()) {
            std::cerr << "Unable to find lsfg-vk.dll.\n";
            return EXIT_FAILURE;
        }
        dll = searchResult->string();
    }

    try {
        const lsfgvk::Instance lsfgvk{
            opts.gpu.value_or(""),
            std::filesystem::path(*dll),
            !opts.disableHalfPrecision
        };
        lsfgvk::Context ctx{
            lsfgvk,
            static_cast<uint32_t>(opts.width),
            static_cast<uint32_t>(opts.height),
            opts.flow,
            opts.performanceMode
        };

        // Try to get real-time scheduling
        const sched_param sched{
            .sched_priority = 40
        };
        if (sched_setscheduler(0, SCHED_FIFO, &sched) != 0) {
            std::cerr << "Warning: Unable to set real-time scheduling. "
                << "This may affect benchmark results.\n";
        }

        // Benchmark the pipeline
        const auto startTime{std::chrono::high_resolution_clock::now()};
        const auto endTime{startTime + std::chrono::seconds(opts.duration)};
        auto reportTime{startTime + std::chrono::seconds(1)};
        auto now{startTime};

        const uint32_t imageCount{static_cast<uint32_t>(opts.multiplier) - 1};
        uint64_t totalIterations{0};

        while ((now = std::chrono::high_resolution_clock::now()) < endTime) {
            ctx.dispatch(imageCount, true);
            for (size_t i = 0; i < imageCount; i++)
                ctx.acquire(true);

            totalIterations++;

            if (now >= reportTime) {
                reportTime += std::chrono::seconds(1);
                std::cerr << "." << std::flush;
            }
        }

        std::cerr << (opts.duration < 32 ? "\r" : "\n") << std::flush;

        // Report results
        const auto elapsed{
            std::chrono::duration_cast<std::chrono::duration<double>>(now - startTime).count()
        };
        const double totalIterations2{static_cast<double>(totalIterations)};
        std::cerr << std::fixed << std::setprecision(2)
            << "Benchmark results for lsfg-vk\n"
            << "-----------------------------\n"
            << "Iterations           : " << totalIterations << '\n'
            << "Images per iteration : " << imageCount << '\n'
            << "Total images         : " << (totalIterations * imageCount) << '\n'
            << "\n"
            << "Elapsed time         : " << elapsed << " seconds\n"
            << "Throughput           : "
                << (totalIterations2 * imageCount / elapsed)
                << " images per second\n"
            << "Time per iteration   : "
                << (elapsed / totalIterations2) * 1000.0 << " ms\n"
            << "\n"
            << "Base FPS             : "
                << (totalIterations2 / elapsed) << " fps\n"
            << "Output FPS           : "
                << (totalIterations2 / elapsed) * (imageCount + 1) << " fps\n";
    } catch (const std::exception& e) {
        std::cerr << "An error occured during the benchmark:\n"
            "- " << e.what() << '\n';
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
