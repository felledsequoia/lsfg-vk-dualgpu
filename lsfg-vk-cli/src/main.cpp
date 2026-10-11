/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include "benchmark.hpp"
#include "debug.hpp"
#include "healthcheck.hpp"
#include "validate.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <string>

#include <getopt.h>

using namespace lsfgvk;

namespace {
    /// Print usage information
    void usage(const std::string& prog) {
        std::cerr <<
R"(Validate, benchmark, and debug lsfg-vk.

USAGE:
    )" << prog << R"( <COMMAND> [OPTIONS] [ARGS]

COMMANDS:
    validate     Validate a configuration file
    healthcheck  Check the health of the lsfg-vk installation
    benchmark    Run a benchmark
    debug        Run lsfg-vk on a set of images

SUBCOMMAND OPTIONS:

    validate
        -c, --config <PATH>             Optional path to the configuration file
        -p, --print                     Print the parsed configuration file

    healthcheck
        -l, --list                      List all installed files

    benchmark & debug
        -d, --dll <PATH>                Path to lsfg-vk.dll
        -a, --no-fp16                   Disable FP16 acceleration
        -w, --width <INT>               Width of the input frames
        -h, --height <INT>              Height of the input frames
        -f, --flow <FLOAT>              Flow scale
        -m, --multiplier <INT>          Multiplier
        -p, --performance-mode          Use performance mode
        -g, --gpu <STRING>              GPU to use

    benchmark
        -t, --duration <SECONDS>        Benchmark duration in seconds

    debug
        <folder>                        Path to the debug frames)" << '\n';
    }

    /// Parse the validate command options
    [[noreturn]] void on_validate(int argc, char** argv) {
        cli::ValidateOptions opts{};

        const std::array<option, 3> GETOPT {{
            { "config", required_argument, nullptr, 'c' },
            { "print",        no_argument, nullptr, 'p' },
            { nullptr,        no_argument, nullptr,  0  }
        }};

        int c{0};
        while ((c = getopt_long(argc, argv, "c:p", GETOPT.data(), nullptr)) != -1) {
            switch (c) {
                case 'c':
                    opts.config.emplace(optarg);
                    break;
                case 'p':
                    opts.print = true;
                    break;
                case '?':
                default:
                    usage(*argv);
                    std::exit(EXIT_FAILURE);
            }
        }

        if (optind < argc) {
            usage(*argv);
            std::exit(EXIT_FAILURE);
        }

        std::exit(cli::validate(opts));
    }

    /// Parse the healthcheck command options
    [[noreturn]] void on_healthcheck(int argc, char** argv) {
        cli::HealthcheckOptions opts{};

        const std::array<option, 2> GETOPT {{
            { "list",  no_argument, nullptr, 'l' },
            { nullptr, no_argument, nullptr,  0  }
        }};

        int c{0};
        while ((c = getopt_long(argc, argv, "l", GETOPT.data(), nullptr)) != -1) {
            switch (c) {
                case 'l':
                    opts.list = true;
                    break;
                case '?':
                default:
                    usage(*argv);
                    std::exit(EXIT_FAILURE);
            }
        }

        if (optind < argc) {
            usage(*argv);
            std::exit(EXIT_FAILURE);
        }

        std::exit(cli::healthcheck(opts));
    }

    /// Parse the benchmark command options
    [[noreturn]] void on_benchmark(int argc, char** argv) {
        cli::BenchmarkOptions opts{};

        const std::array<option, 10> GETOPT {{
            { "dll",              required_argument, nullptr, 'd' },
            { "no-fp16",                no_argument, nullptr, 'a' },
            { "width",            required_argument, nullptr, 'w' },
            { "height",           required_argument, nullptr, 'h' },
            { "flow",             required_argument, nullptr, 'f' },
            { "multiplier",       required_argument, nullptr, 'm' },
            { "performance-mode",       no_argument, nullptr, 'p' },
            { "gpu",              required_argument, nullptr, 'g' },
            { "duration",         required_argument, nullptr, 't' },
            { nullptr,                  no_argument, nullptr,  0  }
        }};

        int c{0};
        while ((c = getopt_long(argc, argv, "d:aw:h:f:m:pg:t:", GETOPT.data(), nullptr)) != -1) {
            switch (c) {
                case 'd':
                    opts.dll.emplace(optarg);
                    break;
                case 'a':
                    opts.disableHalfPrecision = true;
                    break;
                case 'w':
                    opts.width = std::stoi(optarg);
                    break;
                case 'h':
                    opts.height = std::stoi(optarg);
                    break;
                case 'f':
                    opts.flow = std::stof(optarg);
                    break;
                case 'm':
                    opts.multiplier = std::stoi(optarg);
                    break;
                case 'p':
                    opts.performanceMode = true;
                    break;
                case 'g':
                    opts.gpu.emplace(optarg);
                    break;
                case 't':
                    opts.duration = std::stoi(optarg);
                    break;
                case '?':
                default:
                    usage(*argv);
                    std::exit(EXIT_FAILURE);
            }
        }

        if (optind < argc) {
            usage(*argv);
            std::exit(EXIT_FAILURE);
        }

        std::exit(cli::benchmark(opts));
    }

    /// Parse the debug command options
    [[noreturn]] void on_debug(int argc, char** argv) {
        cli::DebugOptions opts{};

        const std::array<option, 9> GETOPT {{
            { "dll",              required_argument, nullptr, 'd' },
            { "no-fp16",                no_argument, nullptr, 'a' },
            { "width",            required_argument, nullptr, 'w' },
            { "height",           required_argument, nullptr, 'h' },
            { "flow",             required_argument, nullptr, 'f' },
            { "multiplier",       required_argument, nullptr, 'm' },
            { "performance-mode",       no_argument, nullptr, 'p' },
            { "gpu",              required_argument, nullptr, 'g' },
            { nullptr,                  no_argument, nullptr,  0  }
        }};

        int c{0};
        while ((c = getopt_long(argc, argv, "d:aw:h:f:m:pg:", GETOPT.data(), nullptr)) != -1) {
            switch (c) {
                case 'd':
                    opts.dll.emplace(optarg);
                    break;
                case 'a':
                    opts.disableHalfPrecision = true;
                    break;
                case 'w':
                    opts.width = std::stoi(optarg);
                    break;
                case 'h':
                    opts.height = std::stoi(optarg);
                    break;
                case 'f':
                    opts.flow = std::stof(optarg);
                    break;
                case 'm':
                    opts.multiplier = std::stoi(optarg);
                    break;
                case 'p':
                    opts.performanceMode = true;
                    break;
                case 'g':
                    opts.gpu.emplace(optarg);
                    break;
                case '?':
                default:
                    usage(*argv);
                    std::exit(EXIT_FAILURE);
            }
        }

        if ((optind + 1) != argc) {
            usage(*argv);
            std::exit(EXIT_FAILURE);
        }

        opts.path = argv[optind];

        std::exit(cli::debug(opts));
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        usage(*argv);
        return EXIT_FAILURE;
    }

    const std::string command{argv[1]};
    if (command == "validate")
        on_validate(argc - 1, argv + 1);
    else if (command == "healthcheck")
        on_healthcheck(argc - 1, argv + 1);
    else if (command == "benchmark")
        on_benchmark(argc - 1, argv + 1);
    else if (command == "debug")
        on_debug(argc - 1, argv + 1);

    usage(*argv);
    return EXIT_FAILURE;
}
