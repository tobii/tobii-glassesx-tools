#include "marker/marker.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <limits>

namespace
{

using Catch::Matchers::WithinAbs;
using ggo::marker::Image;
using ggo::marker::Rgba;
using ggo::marker::Style;

constexpr Rgba kRed{255, 0, 0, 255};

/// Count the pixels the marker actually painted.
std::size_t painted(const Image& image)
{
    std::size_t count{0};
    for (const Rgba& pixel : image.pixels())
    {
        count += pixel.a > 0 ? 1 : 0;
    }
    return count;
}

} // namespace

TEST_CASE("the defaults are a red ring of radius 60 and thickness 10")
{
    const Style style;
    REQUIRE(style.radius == 60.0F);
    REQUIRE(style.thickness == 10.0F);
    REQUIRE(style.color == kRed);
    REQUIRE(style.opacity == 1.0F);
    REQUIRE(style.innerRadius() == 50.0F);
}

TEST_CASE("a rendered ring is hollow, and its geometry can be read back")
{
    const Style style{20.0F, 5.0F, kRed, 1.0F};
    const Image image{ggo::marker::render(style)};

    REQUIRE_FALSE(image.empty());
    REQUIRE(image.width() == 41);
    REQUIRE(image.height() == 41);

    // The middle is untouched: this is a ring, not a disc.
    REQUIRE(image.at(20, 20).a == 0);

    const auto geometry = ggo::marker::recover(image);
    REQUIRE(geometry.has_value());
    REQUIRE_THAT(geometry->centerX, WithinAbs(20.0, 0.5));
    REQUIRE_THAT(geometry->centerY, WithinAbs(20.0, 0.5));
    REQUIRE_THAT(geometry->outerRadius, WithinAbs(20.0, 1.0));
    REQUIRE_THAT(geometry->thickness, WithinAbs(5.0, 1.0));
}

TEST_CASE("a thickness at or beyond the radius gives a filled disc")
{
    for (float thickness : {20.0F, 25.0F, 1000.0F})
    {
        const Style style{20.0F, thickness, kRed, 1.0F};
        REQUIRE(style.innerRadius() == 0.0F);

        const Image image{ggo::marker::render(style)};
        REQUIRE(image.at(20, 20).a == 255);

        const auto geometry = ggo::marker::recover(image);
        REQUIRE(geometry.has_value());
        // Filled: the nearest painted pixel is the center itself.
        REQUIRE_THAT(geometry->thickness, WithinAbs(geometry->outerRadius, 0.001));
    }
}

TEST_CASE("a ring is thinner than a disc of the same radius")
{
    const Image ring{ggo::marker::render(Style{20.0F, 5.0F, kRed, 1.0F})};
    const Image disc{ggo::marker::render(Style{20.0F, 20.0F, kRed, 1.0F})};

    REQUIRE(painted(ring) < painted(disc));
}

TEST_CASE("nothing is drawn when the style cannot be seen")
{
    REQUIRE(ggo::marker::render(Style{0.0F, 10.0F, kRed, 1.0F}).empty());
    REQUIRE(ggo::marker::render(Style{20.0F, 0.0F, kRed, 1.0F}).empty());
    REQUIRE(ggo::marker::render(Style{20.0F, 5.0F, kRed, 0.0F}).empty());
    REQUIRE(ggo::marker::render(Style{20.0F, 5.0F, Rgba{255, 0, 0, 0}, 1.0F}).empty());

    constexpr float nan{std::numeric_limits<float>::quiet_NaN()};
    REQUIRE(ggo::marker::render(Style{nan, 5.0F, kRed, 1.0F}).empty());
    REQUIRE(ggo::marker::render(Style{20.0F, nan, kRed, 1.0F}).empty());
}

TEST_CASE("opacity scales the marker's alpha and leaves its color alone")
{
    const Image image{ggo::marker::render(Style{20.0F, 5.0F, kRed, 0.5F})};
    const Rgba edge{image.at(20, 0)};

    REQUIRE(edge.r == 255);
    REQUIRE(edge.g == 0);
    REQUIRE(edge.b == 0);
    REQUIRE(edge.a == 128);
}

TEST_CASE("the marker is placed so its center lands on the gaze position")
{
    const Style style{20.0F, 5.0F, kRed, 1.0F};

    const auto middle = ggo::marker::placeIn(style, 0.5F, 0.5F, 1000, 600);
    REQUIRE(middle.x == 500 - 20);
    REQUIRE(middle.y == 300 - 20);

    const auto corner = ggo::marker::placeIn(style, 0.0F, 0.0F, 1000, 600);
    REQUIRE(corner.x == -20);
    REQUIRE(corner.y == -20);
}

TEST_CASE("a gaze position outside the frame is placed outside it, not clamped")
{
    const Style style{20.0F, 5.0F, kRed, 1.0F};

    const auto before = ggo::marker::placeIn(style, -0.25F, 1.75F, 1000, 600);
    REQUIRE(before.x == -250 - 20);
    REQUIRE(before.y == 1050 - 20);
}

TEST_CASE("placement follows the frame's own size")
{
    // Recordings exist at more than one resolution, so nothing here may be assumed.
    const Style style{20.0F, 5.0F, kRed, 1.0F};

    REQUIRE(ggo::marker::placeIn(style, 0.5F, 0.5F, 2560, 1440).x == 1280 - 20);
    REQUIRE(ggo::marker::placeIn(style, 0.5F, 0.5F, 1920, 1080).x == 960 - 20);
}

TEST_CASE("an image with no marker in it recovers nothing")
{
    REQUIRE(ggo::marker::recover(Image{}) == std::nullopt);
    REQUIRE(ggo::marker::recover(Image{10, 10}) == std::nullopt);
}

TEST_CASE("recovery reads back what was asked for, across sizes")
{
    for (float radius : {5.0F, 20.0F, 60.0F, 100.0F})
    {
        const Style style{radius, 10.0F, kRed, 1.0F};
        const auto geometry = ggo::marker::recover(ggo::marker::render(style));

        REQUIRE(geometry.has_value());
        REQUIRE_THAT(geometry->outerRadius, WithinAbs(radius, 1.0));
        REQUIRE_THAT(geometry->thickness, WithinAbs(std::min(10.0F, radius), 1.5));
    }
}
