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

} // namespace ggo::pipeline::h264
