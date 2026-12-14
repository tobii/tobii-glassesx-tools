#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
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

/// What a container's configuration record says, read back: the reverse of
/// configurationRecord, for handing a stored stream to a decoder.
struct Configuration
{
    /// How many bytes each unit's length takes in the container's samples: one, two or
    /// four.
    std::size_t lengthSize{4};

    /// Sequence parameter sets, then picture parameter sets, without start codes.
    std::vector<std::vector<std::uint8_t>> parameterSets;
};

/// Read a configuration record. Nothing if it is not one, or is cut short.
[[nodiscard]] std::optional<Configuration> parseConfigurationRecord(std::span<const std::uint8_t> record);

/// Append the parameter sets as a byte stream, each behind a four-byte start code.
void appendParameterSets(std::vector<std::uint8_t>& out, const Configuration& configuration);

/// Append a container's length-prefixed sample as a byte stream: the form a decoder
/// that reads a raw stream takes. False, with `out` partly written, if a length runs
/// past the end of the sample.
[[nodiscard]] bool appendAnnexB(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> sample,
                                std::size_t lengthSize);

/// Whether a length-prefixed sample carries a sequence parameter set of its own.
[[nodiscard]] bool carriesParameterSets(std::span<const std::uint8_t> sample, std::size_t lengthSize);

} // namespace ggo::pipeline::h264
