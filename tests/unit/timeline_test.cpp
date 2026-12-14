#include "timeline/timeline.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{

using ggo::recording::Event;
using ggo::recording::EventKind;
using ggo::timeline::FrameTimes;

constexpr std::int64_t kOrigin{40177793927};

/// Sample positions for a constant frame interval, as a container stores them.
std::vector<std::int64_t> regular(std::size_t count, std::int64_t intervalUs)
{
    std::vector<std::int64_t> positions;
    positions.reserve(count);
    for (std::size_t i{0}; i < count; ++i)
    {
        positions.push_back(static_cast<std::int64_t>(i) * intervalUs);
    }
    return positions;
}

} // namespace

TEST_CASE("the origin is the collecting-started event")
{
    const std::vector<Event> events{
        {kOrigin - 5000, EventKind::Other},
        {kOrigin, EventKind::CollectingStarted},
        {kOrigin + 9000, EventKind::Other},
    };

    REQUIRE(ggo::timeline::originOf(events) == kOrigin);
}

TEST_CASE("an event with no variant set does not stop the origin being found")
{
    const std::vector<Event> events{
        {kOrigin - 1, EventKind::None},
        {kOrigin, EventKind::CollectingStarted},
    };

    REQUIRE(ggo::timeline::originOf(events) == kOrigin);
}

TEST_CASE("a recording with no collecting-started event has no origin")
{
    const std::vector<Event> events{{1, EventKind::Other}, {2, EventKind::None}};

    try
    {
        (void)ggo::timeline::originOf(events);
        FAIL("expected a rejection");
    }
    catch (const std::runtime_error& error)
    {
        REQUIRE(std::string{error.what()}.find("collecting-started") != std::string::npos);
    }
}

TEST_CASE("a missing collecting-stopped event is not a problem")
{
    // Real recordings end without one. Nothing here consults it.
    const std::vector<Event> events{{kOrigin, EventKind::CollectingStarted}, {kOrigin + 100, EventKind::None}};

    REQUIRE(ggo::timeline::originOf(events) == kOrigin);
    REQUIRE_FALSE(ggo::timeline::reportsDroppedFrames(events));
}

TEST_CASE("dropped frames are reported only when an event says so")
{
    REQUIRE_FALSE(ggo::timeline::reportsDroppedFrames(std::vector<Event>{{1, EventKind::CollectingStarted}}));
    REQUIRE(ggo::timeline::reportsDroppedFrames(
        std::vector<Event>{{1, EventKind::CollectingStarted}, {2, EventKind::FrameDropped}}));
}

TEST_CASE("without correction, capture time is the origin plus the container position")
{
    const auto positions = regular(4, 33333);
    const auto times = FrameTimes::from(kOrigin, positions, /*applyLagCorrection=*/false);

    REQUIRE(times.frameCount() == 4);
    REQUIRE_FALSE(times.lagCorrected());
    REQUIRE(times.captureTimeUs(0) == kOrigin);
    REQUIRE(times.captureTimeUs(3) == kOrigin + 99999);
}

TEST_CASE("frame zero is always at the origin")
{
    for (bool correct : {false, true})
    {
        const auto times = FrameTimes::from(kOrigin, regular(5, 33333), correct);
        REQUIRE(times.relativeUs(0) == 0);
        REQUIRE(times.captureTimeUs(0) == kOrigin);
    }
}

TEST_CASE("under a constant interval the correction changes almost nothing")
{
    const auto positions = regular(10, 33333);
    const auto plain = FrameTimes::from(kOrigin, positions, false);
    const auto corrected = FrameTimes::from(kOrigin, positions, true);

    REQUIRE(corrected.lagCorrected());
    for (std::size_t i{0}; i < plain.frameCount(); ++i)
    {
        REQUIRE(corrected.captureTimeUs(i) == plain.captureTimeUs(i));
    }
}

TEST_CASE("at a dropped frame the correction moves the affected sample by a frame")
{
    // One frame missing between the second and third sample: the stored interval there
    // is twice nominal. Stored positions lag the captured ones by a sample, so without
    // the correction the third sample is placed a whole frame interval early.
    const std::vector<std::int64_t> stored{0, 33333, 66666, 133332, 166665};
    const auto plain = FrameTimes::from(kOrigin, stored, false);
    const auto corrected = FrameTimes::from(kOrigin, stored, true);

    REQUIRE(plain.relativeUs(2) == 66666);
    REQUIRE(corrected.relativeUs(2) == 99999);

    // A whole frame interval, which is the point: this is the one case where the lag
    // is visible rather than a rounding-sized difference.
    REQUIRE(corrected.relativeUs(2) - plain.relativeUs(2) == 33333);

    // And it self-corrects: the sample after the gap agrees either way.
    REQUIRE(corrected.relativeUs(3) == 133332);
}

TEST_CASE("the final sample falls back to the interval before it")
{
    const std::vector<std::int64_t> stored{0, 1000, 2000, 3000};
    const auto corrected = FrameTimes::from(kOrigin, stored, true);

    REQUIRE(corrected.frameCount() == stored.size());
    // Frames 0..2 take their successor's position less the synthetic first duration.
    REQUIRE(corrected.relativeUs(2) == 2000);
    // The last has no successor, so it continues the preceding interval.
    REQUIRE(corrected.relativeUs(3) == 3000);
}

TEST_CASE("degenerate inputs do not crash")
{
    REQUIRE(FrameTimes::from(kOrigin, std::vector<std::int64_t>{}, true).frameCount() == 0);

    const auto single = FrameTimes::from(kOrigin, std::vector<std::int64_t>{0}, true);
    REQUIRE(single.frameCount() == 1);
    REQUIRE(single.relativeUs(0) == 0);
    REQUIRE_FALSE(single.lagCorrected());
}
