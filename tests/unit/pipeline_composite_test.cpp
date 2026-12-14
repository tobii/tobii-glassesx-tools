#include "pipeline/composite.hpp"

#include "marker/marker.hpp"
#include "pipeline/frame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <stdexcept>
#include <vector>

namespace
{

using ggo::marker::Placement;
using ggo::marker::Rgba;
using ggo::marker::Style;
using ggo::pipeline::FrameView;
using ggo::pipeline::PixelFormat;

constexpr Rgba kRed{255, 0, 0, 255};

/// A frame of flat mid-gray, owning its planes.
class TestFrame
{
 public:
    TestFrame(int width, int height)
        : width_{width}, height_{height},
          luma_(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 128),
          blue_(static_cast<std::size_t>(width / 2) * static_cast<std::size_t>(height / 2), 128),
          red_(static_cast<std::size_t>(width / 2) * static_cast<std::size_t>(height / 2), 128)
    {
    }

    [[nodiscard]] FrameView view()
    {
        FrameView frame;
        frame.width = width_;
        frame.height = height_;
        frame.format = PixelFormat::Yuv420p;
        frame.luma = luma_.data();
        frame.chromaBlue = blue_.data();
        frame.chromaRed = red_.data();
        frame.lumaStride = width_;
        frame.chromaBlueStride = width_ / 2;
        frame.chromaRedStride = width_ / 2;
        return frame;
    }

    [[nodiscard]] std::uint8_t lumaAt(int x, int y) const
    {
        return luma_[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)];
    }

    /// Whether anything at all changed at this pixel, chroma included.
    ///
    /// Chroma has to be looked at: it is subsampled, so a defect there covers twice the
    /// area in each direction while leaving luma untouched, and a test that reads only
    /// luma will not see it.
    [[nodiscard]] bool changedAt(int x, int y) const
    {
        const std::size_t luma{(static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                               static_cast<std::size_t>(x)};
        const std::size_t chroma{(static_cast<std::size_t>(y / 2) * static_cast<std::size_t>(width_ / 2)) +
                                 static_cast<std::size_t>(x / 2)};
        return luma_[luma] != 128 || blue_[chroma] != 128 || red_[chroma] != 128;
    }

    [[nodiscard]] const std::vector<std::uint8_t>& luma() const { return luma_; }

 private:
    int width_;
    int height_;
    std::vector<std::uint8_t> luma_;
    std::vector<std::uint8_t> blue_;
    std::vector<std::uint8_t> red_;
};

} // namespace

TEST_CASE("compositing changes the frame where the marker is")
{
    TestFrame frame{160, 120};
    auto view = frame.view();
    const auto image = ggo::marker::render(Style{20.0F, 5.0F, kRed, 1.0F});

    const auto touched = ggo::pipeline::composite(view, image, Placement{60, 40});

    REQUIRE_FALSE(touched.empty());
    // A pixel on the ring: 20 to the right of center, which is at (80, 60).
    REQUIRE(frame.lumaAt(100, 60) != 128);
}

TEST_CASE("nothing outside the marker's own region is touched")
{
    // Scaling writes in vector-sized pieces and reaches past the last byte a row needs.
    // Writing straight into the frame put those bytes into real pixels a few columns
    // beyond the region, where they showed as a stripe beside the marker -- in chroma
    // only, which an earlier version of this test could not see because it read luma.
    TestFrame frame{160, 120};
    auto view = frame.view();
    const auto image = ggo::marker::render(Style{20.0F, 5.0F, kRed, 1.0F});

    const auto touched = ggo::pipeline::composite(view, image, Placement{60, 40});

    for (int y{0}; y < 120; ++y)
    {
        for (int x{0}; x < 160; ++x)
        {
            const bool inside{x >= touched.x && x < touched.x + touched.width && y >= touched.y &&
                              y < touched.y + touched.height};
            if (!inside)
            {
                REQUIRE_FALSE(frame.changedAt(x, y));
            }
        }
    }
}

TEST_CASE("the touched region is aligned to even coordinates")
{
    // Chroma is subsampled by two, so an odd offset would address half a sample.
    TestFrame frame{160, 120};
    auto view = frame.view();
    const auto image = ggo::marker::render(Style{20.0F, 5.0F, kRed, 1.0F});

    const auto touched = ggo::pipeline::composite(view, image, Placement{61, 43});

    REQUIRE(touched.x % 2 == 0);
    REQUIRE(touched.y % 2 == 0);
    REQUIRE(touched.width % 2 == 0);
    REQUIRE(touched.height % 2 == 0);
}

TEST_CASE("a marker overlapping an edge is clipped, not refused")
{
    TestFrame frame{160, 120};
    auto view = frame.view();
    const auto image = ggo::marker::render(Style{20.0F, 5.0F, kRed, 1.0F});

    const auto touched = ggo::pipeline::composite(view, image, Placement{-10, -10});

    REQUIRE_FALSE(touched.empty());
    REQUIRE(touched.x == 0);
    REQUIRE(touched.y == 0);
    REQUIRE(touched.x + touched.width <= 160);
    REQUIRE(touched.y + touched.height <= 120);
}

TEST_CASE("a marker entirely outside the frame changes nothing")
{
    TestFrame frame{160, 120};
    const std::vector<std::uint8_t> before{frame.luma()};

    auto view = frame.view();
    const auto image = ggo::marker::render(Style{20.0F, 5.0F, kRed, 1.0F});

    REQUIRE(ggo::pipeline::composite(view, image, Placement{500, 500}).empty());
    REQUIRE(ggo::pipeline::composite(view, image, Placement{-500, -500}).empty());
    REQUIRE(frame.luma() == before);
}

TEST_CASE("an empty marker changes nothing")
{
    TestFrame frame{160, 120};
    const std::vector<std::uint8_t> before{frame.luma()};

    auto view = frame.view();
    REQUIRE(ggo::pipeline::composite(view, ggo::marker::Image{}, Placement{10, 10}).empty());
    REQUIRE(frame.luma() == before);
}

TEST_CASE("a frame in a layout we cannot read is reported, not guessed at")
{
    TestFrame frame{160, 120};
    auto view = frame.view();
    view.format = PixelFormat::Unsupported;

    REQUIRE_THROWS_AS(ggo::pipeline::composite(view, ggo::marker::render(Style{}), Placement{10, 10}),
                      std::runtime_error);
}

TEST_CASE("inside the region, what is not the marker is left as the scene")
{
    // The region is widened to even bounds and so reaches past the marker image, and
    // the image's own corners are transparent. Every pixel the marker does not cover
    // has to come back as the scene it started as. Radius 40 on this frame makes the
    // region 82 wide, which is the size that showed this up.
    TestFrame frame{160, 120};
    auto view = frame.view();
    const auto image = ggo::marker::render(Style{40.0F, 12.0F, kRed, 1.0F});

    const auto touched = ggo::pipeline::composite(view, image, Placement{8, 20});

    int black{0};
    for (int y{touched.y}; y < touched.y + touched.height; ++y)
    {
        for (int x{touched.x}; x < touched.x + touched.width; ++x)
        {
            // Nothing in a mid-gray scene with a red marker on it is near black.
            if (frame.lumaAt(x, y) < 40)
            {
                ++black;
            }
        }
    }
    CHECK(black == 0);
}
