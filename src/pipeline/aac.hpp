#pragma once

#include <cstdint>
#include <optional>
#include <span>

namespace ggo::pipeline::aac
{

/// Samples per channel in each frame of an AAC track, read from its configuration (the
/// AudioSpecificConfig a container stores for it).
///
/// The audio is copied, never decoded, but the writer still has to tell the container
/// how long a frame is, or the last one is cut short. The container's own durations
/// cannot stand in for it: they vary from packet to packet in real recordings.
///
/// `trackRate` is the track's sample rate as the container's reader gives it. Where
/// spectral band replication doubles the rate, the frame doubles with it, and the
/// reader's rate says whether it did whichever way the configuration signals it.
///
/// Nothing when the configuration cannot be read or describes a kind of AAC whose frame
/// length is not given there.
[[nodiscard]] std::optional<int> frameSize(std::span<const std::uint8_t> configuration, int trackRate);

} // namespace ggo::pipeline::aac
