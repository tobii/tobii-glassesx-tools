#pragma once

#include "recording/types.hpp"

#include <cstddef>
#include <filesystem>
#include <vector>

namespace ggo::recording
{

/// The files a recording directory must contain, per SPEC 2.
struct RequiredFiles
{
    static constexpr const char* kVideo{"scenevideo.mp4"};
    static constexpr const char* kGaze{"gaze2d.pb.gz"};
    static constexpr const char* kEvents{"glassesevents.pb.gz"};
    static constexpr const char* kSchema{"glassesdata.proto"};
};

/// One recording directory, opened and decoded.
///
/// Opening reads the sidecars and the schema; the video is not opened here, only
/// located. Everything this exposes is plain data, so nothing downstream of this module
/// depends on how a recording is encoded.
class Recording
{
 public:
    /// Open the recording directory at `directory`.
    ///
    /// Throws std::runtime_error naming the specific problem: a missing required file,
    /// a schema that does not parse, or a schema that does not declare what a recording
    /// must declare.
    static Recording open(const std::filesystem::path& directory);

    /// Gaze samples in file order. Not sorted: the file is not guaranteed to be ordered
    /// and callers that need chronological order must sort.
    [[nodiscard]] const std::vector<GazeSample>& gaze() const { return gaze_; }

    /// Events in file order.
    [[nodiscard]] const std::vector<Event>& events() const { return events_; }

    /// The scene video, located but not opened.
    [[nodiscard]] const std::filesystem::path& video() const { return video_; }

    /// The directory this was opened from.
    [[nodiscard]] const std::filesystem::path& directory() const { return directory_; }

    /// Gaze records carrying a timestamp but no position, which are not gaze samples.
    [[nodiscard]] std::size_t gazeRecordsWithoutPosition() const { return withoutPosition_; }

    /// Whether a sidecar ended mid-record. Recordings do end abruptly, so this is
    /// reported rather than treated as a failure.
    [[nodiscard]] bool truncated() const { return truncated_; }

 private:
    Recording() = default;

    std::filesystem::path directory_;
    std::filesystem::path video_;
    std::vector<GazeSample> gaze_;
    std::vector<Event> events_;
    std::size_t withoutPosition_{0};
    bool truncated_{false};
};

} // namespace ggo::recording
