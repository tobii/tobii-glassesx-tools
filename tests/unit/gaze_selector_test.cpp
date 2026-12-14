#include "gaze/selector.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace
{

using ggo::gaze::kMatchWindowUs;
using ggo::gaze::Selector;
using ggo::recording::GazeSample;

GazeSample sample(std::int64_t timestampUs, float x, float y, bool valid = true)
{
    return GazeSample{timestampUs, x, y, valid};
}

} // namespace

TEST_CASE("the nearest sample within the window is chosen")
{
    const std::vector<GazeSample> samples{sample(0, 0.1F, 0.1F), sample(8000, 0.2F, 0.2F), sample(16000, 0.3F, 0.3F)};
    const Selector selector{samples};

    const auto chosen = selector.at(9000);
    REQUIRE(chosen.has_value());
    REQUIRE(chosen->x == 0.2F);
}

TEST_CASE("the matching window is exclusive at exactly ten milliseconds")
{
    const std::vector<GazeSample> samples{sample(0, 0.5F, 0.5F)};
    const Selector selector{samples};

    REQUIRE(selector.at(kMatchWindowUs - 1).has_value());
    REQUIRE_FALSE(selector.at(kMatchWindowUs).has_value());
    REQUIRE_FALSE(selector.at(kMatchWindowUs + 1).has_value());

    // And symmetrically, for a frame before the sample.
    REQUIRE(selector.at(-kMatchWindowUs + 1).has_value());
    REQUIRE_FALSE(selector.at(-kMatchWindowUs).has_value());
}

TEST_CASE("an exact tie chooses the earlier sample")
{
    const std::vector<GazeSample> samples{sample(0, 0.1F, 0.1F), sample(2000, 0.9F, 0.9F)};
    const Selector selector{samples};

    const auto chosen = selector.at(1000);
    REQUIRE(chosen.has_value());
    REQUIRE(chosen->x == 0.1F);
}

TEST_CASE("samples out of order in the file are still matched correctly")
{
    // The recording's order is not guaranteed, and an implementation that binary
    // searches without sorting gets this wrong.
    const std::vector<GazeSample> samples{sample(16000, 0.3F, 0.3F), sample(0, 0.1F, 0.1F), sample(8000, 0.2F, 0.2F)};
    const Selector selector{samples};

    REQUIRE(selector.at(0)->x == 0.1F);
    REQUIRE(selector.at(8000)->x == 0.2F);
    REQUIRE(selector.at(16000)->x == 0.3F);
}

TEST_CASE("samples the recording marks invalid are not used")
{
    const std::vector<GazeSample> samples{sample(0, 0.1F, 0.1F, /*valid=*/false),
                                          sample(11000, 0.2F, 0.2F, /*valid=*/true)};
    const Selector selector{samples};

    REQUIRE(selector.usableCount() == 1);

    // The invalid sample sits exactly on the frame. Were it a candidate this would
    // match it; the only usable sample is outside the window, so nothing matches.
    REQUIRE_FALSE(selector.at(0).has_value());

    REQUIRE(selector.at(11000)->x == 0.2F);
}

TEST_CASE("samples with coordinates that are not finite are not used")
{
    constexpr float nan{std::numeric_limits<float>::quiet_NaN()};
    constexpr float inf{std::numeric_limits<float>::infinity()};

    const std::vector<GazeSample> samples{sample(0, nan, 0.5F), sample(1, 0.5F, inf), sample(2, -inf, -inf),
                                          sample(3, 0.5F, 0.5F)};
    const Selector selector{samples};

    REQUIRE(selector.usableCount() == 1);
    REQUIRE(selector.at(3)->x == 0.5F);
}

TEST_CASE("a gaze position outside the frame is kept, not clamped")
{
    // The wearer can look past what the scene camera sees. Clipping is the marker's
    // business, not the selector's.
    const std::vector<GazeSample> samples{sample(0, -0.25F, 1.75F)};
    const Selector selector{samples};

    const auto chosen = selector.at(0);
    REQUIRE(chosen.has_value());
    REQUIRE(chosen->x == -0.25F);
    REQUIRE(chosen->y == 1.75F);
}

TEST_CASE("timestamps before the origin are ordinary")
{
    // Gaze legitimately begins before the video does, so relative times are negative.
    const std::vector<GazeSample> samples{sample(-710000, 0.1F, 0.1F), sample(-702000, 0.2F, 0.2F)};
    const Selector selector{samples};

    REQUIRE(selector.at(-703000)->x == 0.2F);
    REQUIRE_FALSE(selector.at(0).has_value());
}

TEST_CASE("a frame beyond either end of the samples matches only within the window")
{
    const std::vector<GazeSample> samples{sample(1000, 0.1F, 0.1F), sample(2000, 0.2F, 0.2F)};
    const Selector selector{samples};

    REQUIRE(selector.at(-8000).has_value());
    REQUIRE_FALSE(selector.at(-9500).has_value());
    REQUIRE(selector.at(11000).has_value());
    REQUIRE_FALSE(selector.at(12500).has_value());
}

TEST_CASE("no usable samples means no marker, not a failure")
{
    REQUIRE(Selector{std::vector<GazeSample>{}}.at(0) == std::nullopt);

    const std::vector<GazeSample> allInvalid{sample(0, 0.5F, 0.5F, false), sample(1, 0.5F, 0.5F, false)};
    REQUIRE(Selector{allInvalid}.usableCount() == 0);
    REQUIRE(Selector{allInvalid}.at(0) == std::nullopt);
}

TEST_CASE("samples sharing a timestamp keep the recording's order")
{
    const std::vector<GazeSample> samples{sample(500, 0.11F, 0.11F), sample(500, 0.22F, 0.22F)};
    const Selector selector{samples};

    REQUIRE(selector.at(500)->x == 0.11F);
}
