#include "convert/sidecars.hpp"

#include <catch2/catch_test_macros.hpp>

using ggo::convert::knownSidecars;
using ggo::convert::outputStem;
using ggo::convert::sidecarNamed;

TEST_CASE("each known data file names its message")
{
    REQUIRE(sidecarNamed("gaze2d.pb.gz") != nullptr);
    CHECK(sidecarNamed("gaze2d.pb.gz")->message == "Gaze2D");
    CHECK(sidecarNamed("glassesevents.pb.gz")->message == "GlassesEvent");
    CHECK(sidecarNamed("geographiccoordinates.pb.gz")->message == "GeographicalCoordinates");
    CHECK(knownSidecars().size() == 9);
}

TEST_CASE("an unknown data file is not guessed at")
{
    CHECK(sidecarNamed("something.pb.gz") == nullptr);
    CHECK(sidecarNamed("gaze2d") == nullptr);
}

TEST_CASE("an output is named after its data file")
{
    CHECK(outputStem(*sidecarNamed("accelerometergyro.pb.gz")) == "accelerometergyro");
}
