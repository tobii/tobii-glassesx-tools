#include "cli/progress.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace ggo::cli;

TEST_CASE("a duration reads the way somebody would say it")
{
    CHECK(spokenDuration(0.0) == "0s");
    CHECK(spokenDuration(9.4) == "9s");
    CHECK(spokenDuration(59.6) == "1m00s");
    CHECK(spokenDuration(80.0) == "1m20s");

    // Padded, because "1h5m" reads as an hour and fifty minutes at a glance.
    CHECK(spokenDuration(3900.0) == "1h05m");
    CHECK(spokenDuration(7200.0) == "2h00m");

    // Nothing sensible to say rather than a number that is not one.
    CHECK(spokenDuration(-1.0) == "?");
}

TEST_CASE("one recording is reported as a share of itself")
{
    const std::string line{progressLine(50, 200, 0, 1, 2.0)};

    CHECK(line.find("25%") != std::string::npos);
    CHECK(line.find("50/200 frames") != std::string::npos);
    CHECK(line.find("25 fps") != std::string::npos);
    CHECK(line.find("6s left") != std::string::npos);

    // Meaningless with one, and it would push everything else along the line.
    CHECK(line.find("recordings") == std::string::npos);
}

TEST_CASE("several recordings are counted as well as their frames")
{
    const std::string line{progressLine(300, 1200, 2, 6, 10.0)};

    CHECK(line.find("2/6 recordings") != std::string::npos);
    CHECK(line.find("25%") != std::string::npos);
    CHECK(line.find("300/1200 frames") != std::string::npos);
}

TEST_CASE("a total nobody knows yet is left out rather than guessed at")
{
    // What the batch reports before every recording has said how long it is. A share of
    // a total that is still growing would read high and then fall as the rest begin.
    const std::string line{progressLine(300, 0, 1, 6, 10.0)};

    CHECK(line.find("300 frames") != std::string::npos);
    CHECK(line.find("30 fps") != std::string::npos);
    CHECK(line.find("%") == std::string::npos);
    CHECK(line.find("left") == std::string::npos);
}

TEST_CASE("a rate is withheld until it would mean something")
{
    // Immediately after the first frame the figure describes when that frame happened to
    // land, not how fast the work is going.
    const std::string early{progressLine(1, 353, 0, 1, 0.05)};
    CHECK(early.find("fps") == std::string::npos);
    CHECK(early.find("1/353 frames") != std::string::npos);

    const std::string later{progressLine(100, 353, 0, 1, 4.0)};
    CHECK(later.find("25 fps") != std::string::npos);
}

TEST_CASE("one frame is one frame")
{
    CHECK(progressLine(1, 0, 0, 1, 0.0).find("1 frame") != std::string::npos);
    CHECK(progressLine(2, 0, 0, 1, 0.0).find("2 frames") != std::string::npos);
}

TEST_CASE("nothing is left to estimate once the work is done")
{
    const std::string line{progressLine(353, 353, 1, 1, 10.0)};

    CHECK(line.find("100%") != std::string::npos);
    CHECK(line.find("left") == std::string::npos);
}
