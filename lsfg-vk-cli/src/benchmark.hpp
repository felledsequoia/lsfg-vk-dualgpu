/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

#include <optional>
#include <string>

namespace lsfgvk::cli {

    ///
    /// Options for the "benchmark" command
    ///
    struct BenchmarkOptions {
        std::optional<std::string> dll;
        bool disableHalfPrecision{false};
        int width{1920};
        int height{1080};

        float flow{1.0F};
        int multiplier{2};
        bool performanceMode{false};

        std::optional<std::string> gpu;
        int duration{10};
    };

    ///
    /// Run the "benchmark" command
    ///
    /// @param opts Command options
    /// @return Exit code
    ///
    int benchmark(const BenchmarkOptions& opts);

}
