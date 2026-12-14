#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ggo::marker
{

/// A color with straight (non-premultiplied) alpha.
struct Rgba
{
    std::uint8_t r{0};
    std::uint8_t g{0};
    std::uint8_t b{0};
    std::uint8_t a{0};

    friend bool operator==(const Rgba&, const Rgba&) = default;
};

/// How the marker looks. Defaults per SPEC 7.4.
struct Style
{
    float radius{60.0F};
    float thickness{10.0F};
    Rgba color{255, 0, 0, 255};
    float opacity{1.0F};

    /// Whether these settings draw anything at all.
    [[nodiscard]] bool visible() const;

    /// The inner edge of the ring, clamped at zero: a thickness at or beyond the radius
    /// gives a filled disc rather than an inverted one.
    [[nodiscard]] float innerRadius() const;
};

/// An RGBA image, row-major, no padding.
class Image
{
 public:
    Image() = default;
    Image(int width, int height);

    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int height() const { return height_; }
    [[nodiscard]] bool empty() const { return pixels_.empty(); }

    [[nodiscard]] Rgba at(int x, int y) const;
    void set(int x, int y, Rgba value);

    [[nodiscard]] std::span<const Rgba> pixels() const { return pixels_; }

 private:
    int width_{0};
    int height_{0};
    std::vector<Rgba> pixels_;
};

/// Render the marker on its own transparent background, in an image just large enough
/// to hold it.
///
/// Rendering once into an image, rather than writing into a frame's color planes,
/// keeps color conversion and subsampling out of this module entirely. Those are where
/// a hand-written overlay goes wrong, and they belong to whatever composites the result.
///
/// Returns an empty image when the style draws nothing.
[[nodiscard]] Image render(const Style& style);

/// Where the marker's top-left corner belongs in a frame, for a gaze position given in
/// coordinates normalized to that frame.
///
/// The result may be negative or beyond the frame: a gaze position outside the frame is
/// legitimate, and clipping is the compositor's business.
struct Placement
{
    int x{0};
    int y{0};
};

[[nodiscard]] Placement placeIn(const Style& style, float normalizedX, float normalizedY, int frameWidth,
                                int frameHeight);

/// The geometry of a marker found in an image.
struct Geometry
{
    float centerX{0.0F};
    float centerY{0.0F};
    float outerRadius{0.0F};
    float thickness{0.0F};
};

/// Recover a marker's geometry from an image containing one.
///
/// This is what lets a rendered result be checked against what was asked for without
/// comparing encoded bytes, which differ by encoder and platform. A pixel counts as
/// part of the marker when its alpha is at least `alphaThreshold`.
///
/// Returns nothing when the image holds no marker.
[[nodiscard]] std::optional<Geometry> recover(const Image& image, std::uint8_t alphaThreshold = 128);

} // namespace ggo::marker
