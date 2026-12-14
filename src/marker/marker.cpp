#include "marker/marker.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ggo::marker
{
namespace
{

/// Distance from a pixel's center to the marker's center, squared.
float distanceSquared(int x, int y, float center)
{
    const float dx{static_cast<float>(x) - center};
    const float dy{static_cast<float>(y) - center};
    return (dx * dx) + (dy * dy);
}

std::uint8_t scaleAlpha(std::uint8_t alpha, float opacity)
{
    return static_cast<std::uint8_t>(std::lround(static_cast<float>(alpha) * opacity));
}

} // namespace

bool Style::visible() const
{
    return radius > 0.0F && thickness > 0.0F && opacity > 0.0F && color.a > 0 && std::isfinite(radius) &&
           std::isfinite(thickness) && std::isfinite(opacity);
}

float Style::innerRadius() const
{
    return std::max(radius - thickness, 0.0F);
}

Image::Image(int width, int height)
    : width_{std::max(width, 0)}, height_{std::max(height, 0)},
      pixels_(static_cast<std::size_t>(std::max(width, 0)) * static_cast<std::size_t>(std::max(height, 0)))
{
}

Rgba Image::at(int x, int y) const
{
    if (x < 0 || y < 0 || x >= width_ || y >= height_)
    {
        return Rgba{};
    }
    return pixels_[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)];
}

void Image::set(int x, int y, Rgba value)
{
    if (x < 0 || y < 0 || x >= width_ || y >= height_)
    {
        return;
    }
    pixels_[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)] = value;
}

Image render(const Style& style)
{
    if (!style.visible())
    {
        return Image{};
    }

    // Square, odd-sized, so the center falls on a pixel rather than between four.
    const int radius{static_cast<int>(std::ceil(style.radius))};
    const int size{(2 * radius) + 1};
    const float center{static_cast<float>(radius)};

    const float outerSquared{style.radius * style.radius};
    const float innerSquared{style.innerRadius() * style.innerRadius()};

    const Rgba ink{style.color.r, style.color.g, style.color.b, scaleAlpha(style.color.a, style.opacity)};
    if (ink.a == 0)
    {
        return Image{};
    }

    Image image{size, size};
    for (int y{0}; y < size; ++y)
    {
        for (int x{0}; x < size; ++x)
        {
            const float d{distanceSquared(x, y, center)};
            if (d <= outerSquared && d >= innerSquared)
            {
                image.set(x, y, ink);
            }
        }
    }

    return image;
}

Placement placeIn(const Style& style, float normalizedX, float normalizedY, int frameWidth, int frameHeight)
{
    const int radius{static_cast<int>(std::ceil(style.radius))};
    const float centerX{normalizedX * static_cast<float>(frameWidth)};
    const float centerY{normalizedY * static_cast<float>(frameHeight)};

    return Placement{static_cast<int>(std::lround(centerX)) - radius, static_cast<int>(std::lround(centerY)) - radius};
}

std::optional<Geometry> recover(const Image& image, std::uint8_t alphaThreshold)
{
    if (image.empty())
    {
        return std::nullopt;
    }

    double sumX{0.0};
    double sumY{0.0};
    std::size_t count{0};

    for (int y{0}; y < image.height(); ++y)
    {
        for (int x{0}; x < image.width(); ++x)
        {
            if (image.at(x, y).a >= alphaThreshold)
            {
                sumX += x;
                sumY += y;
                ++count;
            }
        }
    }

    if (count == 0)
    {
        return std::nullopt;
    }

    Geometry geometry;
    geometry.centerX = static_cast<float>(sumX / static_cast<double>(count));
    geometry.centerY = static_cast<float>(sumY / static_cast<double>(count));

    // The ring's edges are the extreme distances of its own pixels from that center.
    // Measuring both rather than assuming one gives the thickness for free, and catches
    // a filled disc as an inner radius of zero.
    float nearest{std::numeric_limits<float>::max()};
    float furthest{0.0F};

    for (int y{0}; y < image.height(); ++y)
    {
        for (int x{0}; x < image.width(); ++x)
        {
            if (image.at(x, y).a < alphaThreshold)
            {
                continue;
            }

            const float dx{static_cast<float>(x) - geometry.centerX};
            const float dy{static_cast<float>(y) - geometry.centerY};
            const float distance{std::sqrt((dx * dx) + (dy * dy))};

            nearest = std::min(nearest, distance);
            furthest = std::max(furthest, distance);
        }
    }

    geometry.outerRadius = furthest;
    geometry.thickness = furthest - nearest;

    return geometry;
}

} // namespace ggo::marker
