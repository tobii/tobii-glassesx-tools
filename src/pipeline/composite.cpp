#include "pipeline/composite.hpp"

extern "C"
{
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

namespace ggo::pipeline
{
namespace
{

struct SwsDeleter
{
    void operator()(SwsContext* context) const { sws_freeContext(context); }
};

using SwsPtr = std::unique_ptr<SwsContext, SwsDeleter>;

/// Round down to an even number: chroma is subsampled by two, so an odd offset would
/// address half a chroma sample.
int alignDown(int value)
{
    return value & ~1;
}

/// Round up to an even number, without exceeding a limit that is already even.
int alignUp(int value, int limit)
{
    return std::min((value + 1) & ~1, limit);
}

/// Spare bytes on the end of every row, and after the last one.
///
/// Scaling writes in vector-sized pieces and reaches past the last byte a row strictly
/// needs, so each row has to have somewhere for that to land.
///
/// A margin rather than a rounded-up stride. Rounding up looks equivalent and is not:
/// when it happens to land the stride only a few bytes above the row, scaling declines
/// to write the row's last pixels at all rather than overrun what it was given, and
/// those pixels keep whatever the buffer held before. Converting to RGB with the stride
/// rounded up to 64 leaves a row's last twelve bytes unwritten at one width in sixteen
/// -- for a marker of radius 40 on this frame, two columns of the region came out
/// black. A fixed margin always leaves room, and nothing is left unwritten at any
/// width.
constexpr int kRowSlack{64};
constexpr std::size_t kSlack{64};

int strideFor(int bytes)
{
    return bytes + kRowSlack;
}

std::uint8_t blend(std::uint8_t under, std::uint8_t over, std::uint8_t alpha)
{
    const int result{((static_cast<int>(over) * alpha) + (static_cast<int>(under) * (255 - alpha)) + 127) / 255};
    return static_cast<std::uint8_t>(result);
}

} // namespace

TouchedRegion composite(const FrameView& frame, const marker::Image& image, marker::Placement at)
{
    if (image.empty())
    {
        return {};
    }

    if (frame.format != PixelFormat::Yuv420p)
    {
        throw std::runtime_error{"cannot composite onto this frame: unsupported pixel layout"};
    }

    // Clip the marker to the frame, then widen to even bounds for the chroma planes.
    const int left{alignDown(std::max(at.x, 0))};
    const int top{alignDown(std::max(at.y, 0))};
    const int right{alignUp(std::min(at.x + image.width(), frame.width), alignDown(frame.width))};
    const int bottom{alignUp(std::min(at.y + image.height(), frame.height), alignDown(frame.height))};

    const int width{right - left};
    const int height{bottom - top};
    if (width <= 0 || height <= 0)
    {
        return {};
    }

    // The frame's planes, offset to the region rather than copied.
    std::uint8_t* const planes[3]{
        frame.luma + (static_cast<std::ptrdiff_t>(top) * frame.lumaStride) + left,
        frame.chromaBlue + (static_cast<std::ptrdiff_t>(top / 2) * frame.chromaBlueStride) + (left / 2),
        frame.chromaRed + (static_cast<std::ptrdiff_t>(top / 2) * frame.chromaRedStride) + (left / 2),
    };
    const int strides[3]{frame.lumaStride, frame.chromaBlueStride, frame.chromaRedStride};

    const SwsPtr toRgb{sws_getContext(width, height, AV_PIX_FMT_YUV420P, width, height, AV_PIX_FMT_RGB24, SWS_BILINEAR,
                                      nullptr, nullptr, nullptr)};
    const SwsPtr toYuv{sws_getContext(width, height, AV_PIX_FMT_RGB24, width, height, AV_PIX_FMT_YUV420P, SWS_BILINEAR,
                                      nullptr, nullptr, nullptr)};
    if (toRgb == nullptr || toYuv == nullptr)
    {
        throw std::runtime_error{"cannot prepare color conversion"};
    }

    // Scaling writes in vector-sized pieces and may reach past the last byte a row
    // strictly needs, so the stride is aligned and the buffer carries slack. Sizing
    // this to the exact pixel count corrupts the heap.
    const int rgbStride{strideFor(width * 3)};
    std::vector<std::uint8_t> rgb((static_cast<std::size_t>(rgbStride) * static_cast<std::size_t>(height)) + kSlack);
    std::uint8_t* rgbPlanes[1]{rgb.data()};
    const int rgbStrides[1]{rgbStride};

    sws_scale(toRgb.get(), planes, strides, 0, height, rgbPlanes, rgbStrides);

    // Blend, in the marker's own color space.
    for (int y{0}; y < height; ++y)
    {
        for (int x{0}; x < width; ++x)
        {
            const marker::Rgba ink{image.at(left + x - at.x, top + y - at.y)};
            if (ink.a == 0)
            {
                continue;
            }

            std::uint8_t* pixel{rgb.data() + (static_cast<std::ptrdiff_t>(y) * rgbStride) + (x * 3)};
            pixel[0] = blend(pixel[0], ink.r, ink.a);
            pixel[1] = blend(pixel[1], ink.g, ink.a);
            pixel[2] = blend(pixel[2], ink.b, ink.a);
        }
    }

    // Converted into buffers of our own and then copied back, rather than straight into
    // the frame. Scaling writes in vector-sized pieces and reaches past the last byte a
    // row strictly needs; writing directly into the frame put those extra bytes into
    // real pixels, a few columns beyond the region, where they showed as a faint stripe
    // beside the marker.
    const int stagedLuma{strideFor(width)};
    const int stagedChroma{strideFor(width / 2)};
    std::vector<std::uint8_t> luma((static_cast<std::size_t>(stagedLuma) * static_cast<std::size_t>(height)) + kSlack);
    std::vector<std::uint8_t> chromaBlue(
        (static_cast<std::size_t>(stagedChroma) * static_cast<std::size_t>(height / 2)) + kSlack);
    std::vector<std::uint8_t> chromaRed(
        (static_cast<std::size_t>(stagedChroma) * static_cast<std::size_t>(height / 2)) + kSlack);

    std::uint8_t* staged[3]{luma.data(), chromaBlue.data(), chromaRed.data()};
    const int stagedStrides[3]{stagedLuma, stagedChroma, stagedChroma};

    const std::uint8_t* constRgbPlanes[1]{rgb.data()};
    sws_scale(toYuv.get(), constRgbPlanes, rgbStrides, 0, height, staged, stagedStrides);

    for (int row{0}; row < height; ++row)
    {
        std::memcpy(planes[0] + (static_cast<std::ptrdiff_t>(row) * strides[0]),
                    luma.data() + (static_cast<std::ptrdiff_t>(row) * stagedLuma), static_cast<std::size_t>(width));
    }
    for (int row{0}; row < height / 2; ++row)
    {
        std::memcpy(planes[1] + (static_cast<std::ptrdiff_t>(row) * strides[1]),
                    chromaBlue.data() + (static_cast<std::ptrdiff_t>(row) * stagedChroma),
                    static_cast<std::size_t>(width / 2));
        std::memcpy(planes[2] + (static_cast<std::ptrdiff_t>(row) * strides[2]),
                    chromaRed.data() + (static_cast<std::ptrdiff_t>(row) * stagedChroma),
                    static_cast<std::size_t>(width / 2));
    }

    return TouchedRegion{left, top, width, height};
}

} // namespace ggo::pipeline
