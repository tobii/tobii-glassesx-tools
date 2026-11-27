#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace ggo::pipeline::h264
{

constexpr std::uint8_t kTypeMask{0x1F};
constexpr std::uint8_t kSps{7};
constexpr std::uint8_t kPps{8};
constexpr std::uint8_t kSlice{1};
constexpr std::uint8_t kIdrSlice{5};

/// Copy raw bytes onto the end of a buffer.
///
/// Written as a resize and a copy rather than an insert over a pair of iterators.
/// Through the iterator form a compiler cannot see how much room the destination has
/// and has to assume the worst of a length it cannot bound; made this way the room
/// exists before the copy does.
inline void appendBytes(std::vector<std::uint8_t>& into, const std::uint8_t* from, std::size_t count)
{
    if (count == 0)
    {
        return;
    }

    const std::size_t at{into.size()};
    into.resize(at + count);
    std::memcpy(into.data() + at, from, count);
}

/// Length of the start code beginning at `data`, or zero if there is none.
///
/// A byte stream separates units with three or four bytes, and both occur in one
/// stream, so the length is read rather than assumed.
[[nodiscard]] std::size_t startCodeLength(const std::uint8_t* data, std::size_t size);

/// Rewrite a byte stream as the length-prefixed form a container stores, collecting the
/// parameter sets rather than writing them through: those belong in the container's own
/// configuration record.
struct Repacked
{
    std::vector<std::uint8_t> data;
    std::vector<std::uint8_t> sps;
    std::vector<std::uint8_t> pps;
    bool keyFrame{false};
};

[[nodiscard]] Repacked repack(std::span<const std::uint8_t> annexB);

/// Build the configuration record a container needs from the parameter sets.
///
/// A player cannot begin decoding without it, and it is not in the frame data once the
/// start codes are gone.
[[nodiscard]] std::vector<std::uint8_t> configurationRecord(const std::vector<std::uint8_t>& sps,
                                                            const std::vector<std::uint8_t>& pps);

} // namespace ggo::pipeline::h264
