#include "pipeline/h264.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

namespace
{

using namespace ggo::pipeline;

/// A unit preceded by a start code of the given length.
void appendUnit(std::vector<std::uint8_t>& out, std::size_t startCodeLength, std::uint8_t nalType,
                std::initializer_list<std::uint8_t> payload)
{
    if (startCodeLength == 4)
    {
        out.push_back(0);
    }
    out.insert(out.end(), {0, 0, 1});
    out.push_back(nalType); // type in the low five bits
    out.insert(out.end(), payload);
}

std::size_t lengthAt(const std::vector<std::uint8_t>& data, std::size_t at)
{
    return (std::size_t{data[at]} << 24) | (std::size_t{data[at + 1]} << 16) | (std::size_t{data[at + 2]} << 8) |
           std::size_t{data[at + 3]};
}

} // namespace

TEST_CASE("start codes of both lengths are recognized")
{
    const std::vector<std::uint8_t> three{0, 0, 1, 0x65};
    const std::vector<std::uint8_t> four{0, 0, 0, 1, 0x65};
    const std::vector<std::uint8_t> neither{1, 2, 3, 4};

    REQUIRE(h264::startCodeLength(three.data(), three.size()) == 3);
    REQUIRE(h264::startCodeLength(four.data(), four.size()) == 4);
    REQUIRE(h264::startCodeLength(neither.data(), neither.size()) == 0);
}

TEST_CASE("a four-byte start code is not mistaken for a three-byte one")
{
    // Its second byte begins a valid three-byte code. Anything scanning a stream has to
    // step over the whole code, or it reads the same unit twice.
    const std::vector<std::uint8_t> four{0, 0, 0, 1, 0x65};
    REQUIRE(h264::startCodeLength(four.data() + 1, four.size() - 1) == 3);
}

TEST_CASE("units are rewritten with their lengths in front")
{
    std::vector<std::uint8_t> stream;
    appendUnit(stream, 4, h264::kIdrSlice, {0xAA, 0xBB});
    appendUnit(stream, 3, h264::kSlice, {0xCC});

    const h264::Repacked repacked{h264::repack(stream)};

    // Three bytes for the first unit (type plus two), two for the second.
    REQUIRE(lengthAt(repacked.data, 0) == 3);
    REQUIRE(lengthAt(repacked.data, 4 + 3) == 2);
    REQUIRE(repacked.data.size() == (4 + 3) + (4 + 2));
}

TEST_CASE("parameter sets are collected rather than written through")
{
    // They belong in the container's configuration record, not in the frame data.
    std::vector<std::uint8_t> stream;
    appendUnit(stream, 4, h264::kSps, {0x42, 0x00, 0x1F, 0x99});
    appendUnit(stream, 4, h264::kPps, {0xCE, 0x3C});
    appendUnit(stream, 4, h264::kIdrSlice, {0x11, 0x22});

    const h264::Repacked repacked{h264::repack(stream)};

    REQUIRE_FALSE(repacked.sps.empty());
    REQUIRE_FALSE(repacked.pps.empty());
    REQUIRE(repacked.keyFrame);

    // Only the slice is in the frame data.
    REQUIRE(repacked.data.size() == 4 + 3);
    REQUIRE(lengthAt(repacked.data, 0) == 3);
}

TEST_CASE("a stream with no key frame is not reported as one")
{
    std::vector<std::uint8_t> stream;
    appendUnit(stream, 4, h264::kSlice, {0x11});
    REQUIRE_FALSE(h264::repack(stream).keyFrame);
}

TEST_CASE("the configuration record carries the profile and both parameter sets")
{
    const std::vector<std::uint8_t> sps{0x67, 0x42, 0xC0, 0x1F, 0xAA};
    const std::vector<std::uint8_t> pps{0x68, 0xCE, 0x3C};

    const std::vector<std::uint8_t> record{h264::configurationRecord(sps, pps)};

    REQUIRE(record[0] == 1);          // version
    REQUIRE(record[1] == sps[1]);     // profile, taken from the parameter set
    REQUIRE(record[2] == sps[2]);     // compatibility
    REQUIRE(record[3] == sps[3]);     // level
    REQUIRE((record[4] & 0x03) == 3); // lengths are four bytes

    REQUIRE(record.size() == 6 + 2 + sps.size() + 1 + 2 + pps.size());
}

TEST_CASE("a configuration record cannot be built without both parameter sets")
{
    const std::vector<std::uint8_t> sps{0x67, 0x42, 0xC0, 0x1F};
    REQUIRE(h264::configurationRecord(sps, {}).empty());
    REQUIRE(h264::configurationRecord({}, {0x68}).empty());
    REQUIRE(h264::configurationRecord({0x67}, {0x68}).empty());
}
