#pragma once

#include "recording/types.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ggo::timeline
{

/// The recording origin: the timestamp of the collecting-started event.
///
/// The first video sample corresponds exactly to this instant. Throws
/// std::runtime_error if the recording has no such event, which SPEC 5.1 requires.
///
/// Events with no variant set are skipped rather than rejected, and the absence of a
/// collecting-stopped event is not a problem: duration comes from the media, never from
/// a start and stop pair.
std::int64_t originOf(std::span<const recording::Event> events);

/// Whether this recording reports dropped frames, which decides whether the correction
/// of SPEC 5.3 applies.
bool reportsDroppedFrames(std::span<const recording::Event> events);

/// Maps video samples to the instants they were captured.
///
/// Container sample positions do not always mean what they appear to. In recordings
/// produced to date each sample carries the interval that *ended* at it, while a
/// container sample duration denotes the interval to the *next* sample, so the stored
/// timeline lags the captured one by a sample. Where the recording reports dropped
/// frames that lag reaches a whole frame interval and matters; elsewhere it is tens of
/// microseconds against a ten millisecond matching window and does not.
class FrameTimes
{
 public:
    /// Build from the container's own timeline.
    ///
    /// `positionsUs` are sample positions in microseconds, relative to the first sample,
    /// in presentation order. `applyLagCorrection` selects the correction of SPEC 5.3;
    /// pass what `reportsDroppedFrames` returned.
    static FrameTimes from(std::int64_t originUs, std::span<const std::int64_t> positionsUs, bool applyLagCorrection);

    /// The instant frame `index` was captured, on the recording's clock.
    [[nodiscard]] std::int64_t captureTimeUs(std::size_t index) const { return captureTimes_.at(index); }

    /// Capture time relative to the origin. Frame zero is always zero.
    [[nodiscard]] std::int64_t relativeUs(std::size_t index) const { return captureTimeUs(index) - originUs_; }

    [[nodiscard]] std::size_t frameCount() const { return captureTimes_.size(); }
    [[nodiscard]] std::int64_t originUs() const { return originUs_; }

    /// Whether the correction of SPEC 5.3 was applied.
    [[nodiscard]] bool lagCorrected() const { return lagCorrected_; }

 private:
    std::int64_t originUs_{0};
    std::vector<std::int64_t> captureTimes_;
    bool lagCorrected_{false};
};

} // namespace ggo::timeline
