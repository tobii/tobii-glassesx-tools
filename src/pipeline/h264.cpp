#include "pipeline/h264.hpp"

namespace ggo::pipeline::h264
{
namespace
{

void appendBigEndian32(std::vector<std::uint8_t>& out, std::size_t value)
{
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void appendBigEndian16(std::vector<std::uint8_t>& out, std::size_t value)
{
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

constexpr std::uint8_t kStartCode[]{0, 0, 0, 1};

/// The length in front of the unit at `at`, or nothing if it does not fit.
std::optional<std::size_t> readLength(std::span<const std::uint8_t> sample, std::size_t at, std::size_t lengthSize)
{
    if (lengthSize == 0 || lengthSize > 4 || at + lengthSize > sample.size())
    {
        return std::nullopt;
    }

    std::size_t length{0};
    for (std::size_t i{0}; i < lengthSize; ++i)
    {
        length = (length << 8) | sample[at + i];
    }
    return length;
}

} // namespace

std::size_t startCodeLength(const std::uint8_t* data, std::size_t size)
{
    if (size >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1)
    {
        return 4;
    }
    if (size >= 3 && data[0] == 0 && data[1] == 0 && data[2] == 1)
    {
        return 3;
    }
    return 0;
}

Repacked repack(std::span<const std::uint8_t> annexB)
{
    Repacked out;

    std::size_t position{0};
    while (position < annexB.size())
    {
        const std::size_t prefix{startCodeLength(annexB.data() + position, annexB.size() - position)};
        if (prefix == 0)
        {
            ++position;
            continue;
        }

        const std::size_t begin{position + prefix};

        // The unit runs to the next start code, or to the end.
        std::size_t end{annexB.size()};
        for (std::size_t scan{begin}; scan + 2 < annexB.size(); ++scan)
        {
            if (startCodeLength(annexB.data() + scan, annexB.size() - scan) != 0)
            {
                end = scan;
                break;
            }
        }

        if (end > begin)
        {
            const std::uint8_t type{static_cast<std::uint8_t>(annexB[begin] & kTypeMask)};
            const std::size_t size{end - begin};

            if (type == kSps)
            {
                out.sps.clear();
                appendBytes(out.sps, annexB.data() + begin, size);
            }
            else if (type == kPps)
            {
                out.pps.clear();
                appendBytes(out.pps, annexB.data() + begin, size);
            }
            else
            {
                if (type == kIdrSlice)
                {
                    out.keyFrame = true;
                }
                appendBigEndian32(out.data, size);
                appendBytes(out.data, annexB.data() + begin, size);
            }
        }

        position = end;
    }

    return out;
}

std::vector<std::uint8_t> configurationRecord(const std::vector<std::uint8_t>& sps,
                                              const std::vector<std::uint8_t>& pps)
{
    if (sps.size() < 4 || pps.empty())
    {
        return {};
    }

    std::vector<std::uint8_t> record;
    record.push_back(1);      // configuration version
    record.push_back(sps[1]); // profile
    record.push_back(sps[2]); // profile compatibility
    record.push_back(sps[3]); // level
    record.push_back(0xFF);   // six reserved bits, then lengths are four bytes
    record.push_back(0xE1);   // three reserved bits, then one parameter set follows
    appendBigEndian16(record, sps.size());
    appendBytes(record, sps.data(), sps.size());
    record.push_back(1); // one picture parameter set
    appendBigEndian16(record, pps.size());
    appendBytes(record, pps.data(), pps.size());
    return record;
}

std::optional<Configuration> parseConfigurationRecord(std::span<const std::uint8_t> record)
{
    // Version, profile, compatibility, level, length size, count of sequence sets.
    if (record.size() < 7 || record[0] != 1)
    {
        return std::nullopt;
    }

    Configuration configuration;
    configuration.lengthSize = static_cast<std::size_t>(record[4] & 0x03) + 1;
    if (configuration.lengthSize == 3)
    {
        // Two bits allow it, the format does not.
        return std::nullopt;
    }

    std::size_t at{5};

    // Sequence sets first, counted in five bits; then picture sets, counted in eight.
    for (const std::uint8_t countMask : {std::uint8_t{0x1F}, std::uint8_t{0xFF}})
    {
        if (at >= record.size())
        {
            return std::nullopt;
        }
        const std::size_t count{static_cast<std::size_t>(record[at] & countMask)};
        ++at;

        for (std::size_t i{0}; i < count; ++i)
        {
            if (at + 2 > record.size())
            {
                return std::nullopt;
            }
            const std::size_t size{(std::size_t{record[at]} << 8) | record[at + 1]};
            at += 2;
            if (size == 0 || at + size > record.size())
            {
                return std::nullopt;
            }
            configuration.parameterSets.emplace_back(record.begin() + static_cast<std::ptrdiff_t>(at),
                                                     record.begin() + static_cast<std::ptrdiff_t>(at + size));
            at += size;
        }
    }

    // Anything after the picture sets belongs to the higher profiles' extensions, which
    // carry nothing a decoder needs from here.
    return configuration;
}

void appendParameterSets(std::vector<std::uint8_t>& out, const Configuration& configuration)
{
    for (const std::vector<std::uint8_t>& set : configuration.parameterSets)
    {
        appendBytes(out, kStartCode, sizeof(kStartCode));
        appendBytes(out, set.data(), set.size());
    }
}

bool appendAnnexB(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> sample, std::size_t lengthSize)
{
    std::size_t at{0};
    while (at < sample.size())
    {
        const std::optional<std::size_t> length{readLength(sample, at, lengthSize)};
        if (!length.has_value() || at + lengthSize + *length > sample.size())
        {
            return false;
        }
        at += lengthSize;

        // A four-byte start code in front of every unit, not only the first of a
        // picture: always correct, and nothing has to tell the units apart to do it.
        appendBytes(out, kStartCode, sizeof(kStartCode));
        appendBytes(out, sample.data() + at, *length);
        at += *length;
    }
    return true;
}

bool carriesParameterSets(std::span<const std::uint8_t> sample, std::size_t lengthSize)
{
    std::size_t at{0};
    while (at < sample.size())
    {
        const std::optional<std::size_t> length{readLength(sample, at, lengthSize)};
        if (!length.has_value() || *length == 0 || at + lengthSize + *length > sample.size())
        {
            return false;
        }
        if ((sample[at + lengthSize] & kTypeMask) == kSps)
        {
            return true;
        }
        at += lengthSize + *length;
    }
    return false;
}

} // namespace ggo::pipeline::h264
