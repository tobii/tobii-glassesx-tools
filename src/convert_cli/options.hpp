#pragma once

#include "convert/convert.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace ggo::convert_cli
{

/// What one invocation was asked to do.
struct Options
{
    std::vector<std::filesystem::path> recordings;

    /// Empty means beside each recording.
    std::filesystem::path outputDirectory;

    convert::Format format{convert::Format::JsonLines};

    bool overwrite{false};

    /// Negative is quiet, zero is normal, positive is more detail.
    int verbosity{0};

    bool wantVersion{false};
    bool wantHelp{false};
};

/// Parse command-line arguments, or explain why they cannot be, naming the argument at
/// fault.
[[nodiscard]] std::variant<Options, std::string> parseOptions(std::span<char* const> args);

} // namespace ggo::convert_cli
