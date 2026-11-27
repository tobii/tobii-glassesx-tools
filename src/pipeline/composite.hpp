#pragma once

#include "marker/marker.hpp"
#include "pipeline/frame.hpp"

namespace ggo::pipeline
{

/// The region of a frame a composite touched, in frame pixels.
///
/// Empty when the marker fell entirely outside the frame, which is legitimate: a gaze
/// position can be outside what the scene camera saw.
struct TouchedRegion
{
    int x{0};
    int y{0};
    int width{0};
    int height{0};

    [[nodiscard]] bool empty() const { return width <= 0 || height <= 0; }
};

/// Blend a rendered marker into a decoded frame.
///
/// Only the region the marker covers is converted between the frame's color space and
/// the marker's. Converting whole frames would put a color round trip through every
/// pixel of every frame, nearly all of which the marker never touches; confining it to
/// the marker's own bounding box confines the cost and the loss with it.
///
/// The region is clipped to the frame, and grown to even coordinates because the chroma
/// planes are subsampled and a half-covered chroma sample cannot be addressed.
///
/// Throws std::runtime_error if the frame is in a layout this cannot read.
TouchedRegion composite(const FrameView& frame, const marker::Image& image, marker::Placement at);

} // namespace ggo::pipeline
