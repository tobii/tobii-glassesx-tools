#include "pipeline/decoder.hpp"
#include "pipeline/source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{

/// A scene video from the conformance corpus: ten flat mid-gray frames at 30 a second,
/// 160 by 120, stored with B-frames so that decoding order and presentation order differ.
std::filesystem::path caseVideo(const char* name)
{
    return std::filesystem::path{GGO_SOURCE_ROOT} / "tests" / "conformance" / "cases" / name / "recording" /
           "scenevideo.mp4";
}

} // namespace

TEST_CASE("asking for a decoder that is not here names it")
{
    try
    {
        (void)ggo::pipeline::makeDecoder(ggo::pipeline::DecoderSettings{}, "not-a-real-decoder");
        FAIL("expected a refusal");
    }
    catch (const std::runtime_error& error)
    {
        REQUIRE(std::string{error.what()}.find("not-a-real-decoder") != std::string::npos);
    }
}

TEST_CASE("the available decoders are stable within a run")
{
    REQUIRE(ggo::pipeline::availableDecoders() == ggo::pipeline::availableDecoders());
}

TEST_CASE("a build with no decoder says so, rather than pretending")
{
    if (!ggo::pipeline::availableDecoders().empty())
    {
        SKIP("this machine has a decoder");
    }

    try
    {
        auto source = ggo::pipeline::VideoSource::open(caseVideo("stored-out-of-order"));
        (void)source.decode([](const ggo::pipeline::FrameView&) { return true; });
        FAIL("expected a refusal when no decoder is available");
    }
    catch (const std::runtime_error& error)
    {
        // Names what is missing. Each backend adds what to do about it on its own
        // platform, in words of its own, so no particular wording is asserted.
        const std::string what{error.what()};
        REQUIRE(what.find("no H.264 decoder") != std::string::npos);
    }
}

TEST_CASE("every picture comes back once, in presentation order, at its own position")
{
    if (ggo::pipeline::availableDecoders().empty())
    {
        SKIP("no decoder on this machine");
    }

    auto source = ggo::pipeline::VideoSource::open(caseVideo("stored-out-of-order"));

    std::vector<std::int64_t> positions;
    std::vector<std::size_t> indices;
    const std::size_t delivered{source.decode(
        [&](const ggo::pipeline::FrameView& frame)
        {
            REQUIRE(frame.width == 160);
            REQUIRE(frame.height == 120);
            REQUIRE(frame.format == ggo::pipeline::PixelFormat::Yuv420p);

            // Flat mid-gray, give or take what the encoder made of it.
            const int luma{frame.luma[(60 * frame.lumaStride) + 80]};
            REQUIRE(luma > 118);
            REQUIRE(luma < 138);

            // The planes are the caller's to draw into.
            frame.luma[0] = 0;
            frame.chromaBlue[0] = 0;
            frame.chromaRed[0] = 0;

            positions.push_back(frame.positionUs);
            indices.push_back(frame.index);
            return true;
        })};

    REQUIRE(delivered == 10);
    REQUIRE(positions.size() == 10);
    for (std::size_t i{0}; i < positions.size(); ++i)
    {
        REQUIRE(indices[i] == i);
        REQUIRE(positions[i] == static_cast<std::int64_t>((i * 1000000 + 15) / 30));
    }
}

TEST_CASE("decoding stops when asked, part way through")
{
    if (ggo::pipeline::availableDecoders().empty())
    {
        SKIP("no decoder on this machine");
    }

    auto source = ggo::pipeline::VideoSource::open(caseVideo("audio-copied"));

    std::size_t seen{0};
    const std::size_t delivered{source.decode(
        [&](const ggo::pipeline::FrameView&)
        {
            ++seen;
            return seen < 3;
        })};

    REQUIRE(delivered == 3);
    REQUIRE(seen == 3);
}

TEST_CASE("the audio frame length is read without a decoder")
{
    const auto source = ggo::pipeline::VideoSource::open(caseVideo("audio-copied"));
    REQUIRE(source.info().hasAudio);
    REQUIRE(source.info().audioFrameSize == 1024);
    REQUIRE(source.info().audioSampleRate == 48000);
}
