#include "pipeline/aac.hpp"

#include <array>
#include <cstddef>

namespace ggo::pipeline::aac
{
namespace
{

/// Reads bits from the front of a buffer, most significant first.
class BitReader
{
 public:
    explicit BitReader(std::span<const std::uint8_t> data) : data_{data} {}

    /// The next `count` bits, or nothing if the buffer runs out first.
    std::optional<std::uint32_t> read(int count)
    {
        std::uint32_t value{0};
        for (int i{0}; i < count; ++i)
        {
            const std::size_t byte{position_ / 8};
            if (byte >= data_.size())
            {
                return std::nullopt;
            }
            const int shift{7 - static_cast<int>(position_ % 8)};
            value = (value << 1) | ((data_[byte] >> shift) & 1U);
            ++position_;
        }
        return value;
    }

 private:
    std::span<const std::uint8_t> data_;
    std::size_t position_{0};
};

/// The audio object type, which takes five bits or, escaped, eleven.
std::optional<std::uint32_t> readObjectType(BitReader& bits)
{
    const std::optional<std::uint32_t> type{bits.read(5)};
    if (!type.has_value() || *type != 31)
    {
        return type;
    }
    const std::optional<std::uint32_t> extended{bits.read(6)};
    if (!extended.has_value())
    {
        return std::nullopt;
    }
    return 32 + *extended;
}

/// A sampling frequency in samples a second: an index into the standard table or,
/// escaped, the frequency itself. Nothing for the two reserved indexes.
std::optional<std::uint32_t> readFrequency(BitReader& bits)
{
    static constexpr std::array<std::uint32_t, 13> kRates{96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                                          22050, 16000, 12000, 11025, 8000,  7350};
    const std::optional<std::uint32_t> index{bits.read(4)};
    if (!index.has_value())
    {
        return std::nullopt;
    }
    if (*index == 15)
    {
        return bits.read(24);
    }
    if (*index >= kRates.size())
    {
        return std::nullopt;
    }
    return kRates[*index];
}

/// The object types whose configuration is the general audio one, which opens with the
/// frame length flag (ISO/IEC 14496-3, 1.6.2.1).
bool isGeneralAudio(std::uint32_t type)
{
    switch (type)
    {
    case 1:  // main
    case 2:  // low complexity
    case 3:  // scalable sample rate
    case 4:  // long term prediction
    case 6:  // scalable
    case 7:  // TwinVQ
    case 17: // error resilient low complexity
    case 19: // error resilient long term prediction
    case 20: // error resilient scalable
    case 21: // error resilient TwinVQ
    case 22: // error resilient BSAC
    case 23: // error resilient low delay
        return true;
    default:
        return false;
    }
}

} // namespace

std::optional<int> frameSize(std::span<const std::uint8_t> configuration, int trackRate)
{
    BitReader bits{configuration};

    std::optional<std::uint32_t> type{readObjectType(bits)};
    const std::optional<std::uint32_t> coreRate{readFrequency(bits)};
    if (!type.has_value() || !coreRate.has_value() || !bits.read(4).has_value()) // channel configuration
    {
        return std::nullopt;
    }

    // Spectral band replication and parametric stereo wrap a core object type, given
    // after the rate the replication brings the audio out at.
    if (*type == 5 || *type == 29)
    {
        if (!readFrequency(bits).has_value())
        {
            return std::nullopt;
        }
        type = readObjectType(bits);
        if (!type.has_value())
        {
            return std::nullopt;
        }
        // Bit-sliced arithmetic coding names its own channel configuration for the
        // extension here, before its general audio configuration.
        if (*type == 22 && !bits.read(4).has_value())
        {
            return std::nullopt;
        }
    }

    if (!isGeneralAudio(*type))
    {
        return std::nullopt;
    }

    const std::optional<std::uint32_t> shortFrames{bits.read(1)};
    if (!shortFrames.has_value())
    {
        return std::nullopt;
    }

    // Low delay has its own lengths: 480 and 512 rather than 960 and 1024.
    const int base{*type == 23 ? (*shortFrames != 0 ? 480 : 512) : (*shortFrames != 0 ? 960 : 1024)};

    // A frame lasts as long as the core's frame at the core's rate. Spectral band
    // replication brings the audio out at twice that rate, which doubles how many
    // samples the frame holds in the track's clock. However the replication is
    // signalled -- by its own object type, by an extension at the end of the
    // configuration, or not at all -- the track's rate is the one the container's
    // reader settled on, so it, and not the signalling, decides.
    if (trackRate > 0 && static_cast<std::uint32_t>(trackRate) == 2 * *coreRate)
    {
        return base * 2;
    }
    return base;
}

} // namespace ggo::pipeline::aac
