/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

#include <optional>
#include <string>

namespace lsfgvk::cli {

    ///
    /// Options for the "validate" command
    ///
    struct ValidateOptions {
        std::optional<std::string> config;
        bool print{false};
    };

    ///
    /// Run the "validate" command
    ///
    /// @param opts Command options
    /// @return Exit code
    ///
    int validate(const ValidateOptions& opts);

}
