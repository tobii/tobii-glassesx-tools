#pragma once

#include "marker/marker.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace ggo::cli
{

/// What one invocation was asked to do.
struct Options
{
    std::vector<std::filesystem::path> recordings;

    /// Empty means the default name beside each recording.
    std::filesystem::path output;

    std::optional<double> startSeconds;
    std::optional<double> stopSeconds;

    marker::Style marker;

    /// Empty means aim at the source's own measured bitrate, with a margin.
    std::optional<int> bitsPerSecond;

    /// Drop that margin, so the output comes out about the size of the recording.
    bool matchSize{false};

    /// At most this many frames between key frames. Empty means follow the source's
    /// own spacing.
    std::optional<int> keyFrameInterval;

    /// Empty means the platform's default encoder.
    std::string encoder;

    /// Zero means choose from the machine.
    unsigned jobs{0};

    bool overwrite{false};

    /// Report progress while running. Off unless asked for: a program that says nothing
    /// until it is finished can be run from a script without its output being a
    /// surprise, and someone who wants to watch can say so.
    bool wantProgress{false};

    /// Negative is quiet, zero is normal, positive is more detail.
    int verbosity{0};

    bool wantVersion{false};
    bool wantHelp{false};

    /// How many workers to actually run.
    [[nodiscard]] unsigned workerCount() const;
};

/// Parse command-line arguments, or explain why they cannot be.
///
/// The message is what a person reads, so it names the argument at fault rather than
/// restating the usage and leaving them to find it.
[[nodiscard]] std::variant<Options, std::string> parseOptions(std::span<char* const> args);

/// Parse a color written as #rrggbb or as one of a few names.
[[nodiscard]] std::optional<marker::Rgba> parseColor(std::string_view text);

/// Parse a rate written as a number, optionally suffixed k or M.
[[nodiscard]] std::optional<int> parseRate(std::string_view text);

} // namespace ggo::cli
