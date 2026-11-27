#pragma once

#include <cstddef>
#include <cstdint>

namespace ggo::pipeline
{

/// The pixel layouts this tool handles.
///
/// Anything else is reported rather than guessed at: reading planes in a layout they
/// are not in produces a picture that is wrong in ways nobody would attribute to the
/// pixel format.
enum class PixelFormat
{
    Yuv420p,
    Unsupported,
};

/// A borrowed view of one decoded frame's planar image data.
///
/// This is a view, not an owner: it is valid only for as long as the decoder holds the
/// frame, which is until the next one is asked for. Nothing here copies pixels, because
/// at these frame sizes copying them is the expensive part.
struct FrameView
{
    int width{0};
    int height{0};
    PixelFormat format{PixelFormat::Unsupported};

    /// Luma and the two chroma planes, with their row strides. The chroma planes are
    /// subsampled by two in each direction.
    std::uint8_t* luma{nullptr};
    std::uint8_t* chromaBlue{nullptr};
    std::uint8_t* chromaRed{nullptr};
    int lumaStride{0};
    int chromaBlueStride{0};
    int chromaRedStride{0};

    /// Position on the container's timeline, in microseconds relative to the first
    /// sample. Turning this into a capture time is the timeline module's business.
    std::int64_t positionUs{0};

    /// Index in presentation order, counting from zero.
    std::size_t index{0};
};

} // namespace ggo::pipeline
