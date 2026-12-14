#pragma once

#include "marker/marker.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace ggo::pipeline
{

/// One transcode to perform.
struct TranscodeRequest
{
    std::filesystem::path recording;

    /// Where to write. Empty means the default name beside the recording (SPEC 8).
    std::filesystem::path output;

    marker::Style marker;

    /// Clip bounds, in seconds from the start of the recording (SPEC 8.1).
    std::optional<double> startSeconds;
    std::optional<double> stopSeconds;

    /// Encoder rate. Empty means aim at the source's own quality (SPEC 8).
    std::optional<int> bitsPerSecond;

    /// Aim at the source's own rate rather than above it, so the output comes out about
    /// the size of the recording. Ignored when a rate is given outright.
    bool matchSize{false};

    /// At most this many frames between key frames. Empty means follow the source's
    /// own spacing.
    std::optional<int> keyFrameInterval;

    /// Encoder backend. Empty means the platform's default.
    std::string encoder;

    bool overwrite{false};

    /// Called as frames are done, with how many and how many there are.
    ///
    /// Called from the thread performing the transcode, once per frame, so a caller
    /// running several at once must expect it from several threads and must not do
    /// anything slow in it. Empty means nobody is watching, which costs nothing.
    std::function<void(std::size_t done, std::size_t total)> onProgress;
};

/// What one transcode produced.
struct TranscodeResult
{
    std::filesystem::path output;
    std::size_t framesWritten{0};
    std::size_t framesWithMarker{0};
    std::size_t audioFramesCopied{0};
};

/// The default output path for a request, without performing it.
[[nodiscard]] std::filesystem::path defaultOutputPath(const TranscodeRequest& request);

/// Keep FFmpeg's libraries from writing to the terminal anything short of an error.
///
/// They log notices of their own straight to stderr, and some come once per frame:
/// on Apple Silicon, color conversion announces that it has no accelerated path every
/// time a marker is drawn. What the program says is set by --quiet and --verbose, and
/// its failures are reported per recording (SPEC 9), so their notices and warnings are
/// not for the user.
/// The level is process-wide; call this once, before any transcode.
void quietLibraryLogging();

/// Perform one transcode.
///
/// Throws std::runtime_error naming the specific cause for any of the conditions in
/// SPEC 10.
TranscodeResult transcode(const TranscodeRequest& request);

} // namespace ggo::pipeline
