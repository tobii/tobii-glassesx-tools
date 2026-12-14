#pragma once

#include "recording/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ggo::gaze
{

/// A gaze position, normalized to the frame: (0,0) top-left, (1,1) bottom-right.
///
/// Positions outside that range are legitimate — the wearer can look past the edge of
/// what the scene camera sees — and are not clamped here.
struct Position
{
    float x{0.0F};
    float y{0.0F};
};

/// A sample must be strictly nearer than this to a frame to be used for it. A sample
/// exactly this far away is rejected.
inline constexpr std::int64_t kMatchWindowUs{10'000};

/// Chooses the gaze position for a frame.
///
/// Built once per recording, then asked for each frame. Construction excludes samples
/// that cannot be used and puts the rest in order; asking is a binary search.
class Selector
{
 public:
    /// Take the recorded samples, keep the usable ones, and sort them.
    ///
    /// A sample is usable when its coordinates are finite and the recording does not
    /// mark it invalid. Sorting is explicit because the file's order is not guaranteed:
    /// two earlier implementations of this behavior searched an array they assumed was
    /// ordered and never sorted.
    explicit Selector(std::span<const recording::GazeSample> samples);

    /// The position for a frame captured at `timeUs`, on the recording's clock.
    ///
    /// Returns nothing when the nearest usable sample is `kMatchWindowUs` or further
    /// away, which is not an error: blinks and tracking loss leave frames with no gaze,
    /// and those frames carry no marker.
    [[nodiscard]] std::optional<Position> at(std::int64_t timeUs) const;

    /// How many of the recorded samples were usable.
    [[nodiscard]] std::size_t usableCount() const { return samples_.size(); }

 private:
    /// Usable samples, ordered by timestamp.
    std::vector<recording::GazeSample> samples_;
};

} // namespace ggo::gaze
