/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

namespace lsfgvk::cli {

    ///
    /// Options for the "healthcheck" command
    ///
    struct HealthcheckOptions {
        bool list{false};
    };

    ///
    /// Run the "healthcheck" command
    ///
    /// @param opts Command options
    /// @return Exit code
    ///
    int healthcheck(const HealthcheckOptions& opts);

}
