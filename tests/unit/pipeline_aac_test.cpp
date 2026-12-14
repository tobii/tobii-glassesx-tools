#include "pipeline/aac.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

using ggo::pipeline::aac::frameSize;

TEST_CASE("low complexity AAC frames are 1024 samples")
{
    // Object type 2, 48 kHz (index 3), stereo, frame length flag clear: what the
    // glasses record.
    const std::vector<std::uint8_t> config{0x11, 0x90};
    REQUIRE(frameSize(config, 48000) == 1024);
}

TEST_CASE("the frame length flag selects 960")
{
    const std::vector<std::uint8_t> config{0x11, 0x94};
    REQUIRE(frameSize(config, 48000) == 960);
}

TEST_CASE("an escaped sampling frequency is stepped over")
{
    // Object type 2, frequency index 15 followed by 24 bits of frequency (48000), mono,
    // then the frame length flag set.
    //   00010 1111 000000001011101110000000 0001 1 ...
    const std::vector<std::uint8_t> config{0x17, 0x80, 0x5D, 0xC0, 0x0C, 0x00};
    REQUIRE(frameSize(config, 48000) == 960);
}

TEST_CASE("spectral band replication doubles the core's frame")
{
    // Object type 5, 24 kHz core (index 6), stereo, extension at 48 kHz (index 3), core
    // object type 2, frame length flag clear.
    //   00101 0110 0010 0011 00010 0 ...
    const std::vector<std::uint8_t> config{0x2B, 0x11, 0x88, 0x00};
    REQUIRE(frameSize(config, 48000) == 2048);
}

TEST_CASE("replication that keeps the core's rate keeps the core's frame")
{
    // As above, but the extension is at the core's own 24 kHz: the audio comes out at
    // the core's rate, a frame of it as long as the core's.
    //   00101 0110 0010 0110 00010 0 ...
    const std::vector<std::uint8_t> config{0x2B, 0x13, 0x08};
    REQUIRE(frameSize(config, 24000) == 1024);
}

TEST_CASE("replication signalled at the end of a low complexity configuration doubles the frame")
{
    // Object type 2, 24 kHz (index 6), stereo, the general audio flags all clear, then
    // the extension: sync word 0x2b7, object type 5, present, at 48 kHz (index 3). A
    // reader that understands it gives the track 48 kHz; one that does not, 24 kHz.
    //   00010 0110 0010 0 0 0 01010110111 00101 1 0011
    const std::vector<std::uint8_t> config{0x13, 0x10, 0x56, 0xE5, 0x98};
    REQUIRE(frameSize(config, 48000) == 2048);
    REQUIRE(frameSize(config, 24000) == 1024);
}

TEST_CASE("bit-sliced coding under replication has its extension channels stepped over")
{
    // Object type 5, 24 kHz core, stereo, extension at 48 kHz, core object type 22,
    // four bits of extension channel configuration, then the frame length flag set.
    //   00101 0110 0010 0011 10110 0010 1
    const std::vector<std::uint8_t> config{0x2B, 0x11, 0xD8, 0xA0};
    REQUIRE(frameSize(config, 48000) == 1920);
}

TEST_CASE("a configuration that is cut short or of an unknown kind gives nothing")
{
    REQUIRE_FALSE(frameSize(std::vector<std::uint8_t>{}, 48000).has_value());
    REQUIRE_FALSE(frameSize(std::vector<std::uint8_t>{0x11}, 48000).has_value());

    // Object type 8, CELP speech: its frame length is not given this way.
    REQUIRE_FALSE(frameSize(std::vector<std::uint8_t>{0x41, 0x90}, 48000).has_value());
}
