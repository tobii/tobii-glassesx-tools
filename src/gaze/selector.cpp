#include "gaze/selector.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

namespace ggo::gaze
{
namespace
{

bool usable(const recording::GazeSample& sample)
{
    return sample.valid && std::isfinite(sample.x) && std::isfinite(sample.y);
}

} // namespace

Selector::Selector(std::span<const recording::GazeSample> samples)
{
    samples_.reserve(samples.size());
    std::copy_if(samples.begin(), samples.end(), std::back_inserter(samples_), usable);

    // Stable, so samples sharing a timestamp keep the order the recording gave them.
    std::stable_sort(samples_.begin(), samples_.end(),
                     [](const recording::GazeSample& a, const recording::GazeSample& b)
                     { return a.timestampUs < b.timestampUs; });
}

std::optional<Position> Selector::at(std::int64_t timeUs) const
{
    if (samples_.empty())
    {
        return std::nullopt;
    }

    const auto notEarlier = std::lower_bound(samples_.begin(), samples_.end(), timeUs,
                                             [](const recording::GazeSample& sample, std::int64_t value)
                                             { return sample.timestampUs < value; });

    const recording::GazeSample* best{nullptr};

    if (notEarlier == samples_.begin())
    {
        best = &*notEarlier;
    }
    else if (notEarlier == samples_.end())
    {
        best = &*std::prev(notEarlier);
    }
    else
    {
        const recording::GazeSample& earlier{*std::prev(notEarlier)};
        const recording::GazeSample& later{*notEarlier};

        // Equidistant chooses the earlier sample, so the outcome does not depend on
        // which side a tie is approached from.
        best = (timeUs - earlier.timestampUs <= later.timestampUs - timeUs) ? &earlier : &later;
    }

    if (std::abs(best->timestampUs - timeUs) >= kMatchWindowUs)
    {
        return std::nullopt;
    }

    return Position{best->x, best->y};
}

} // namespace ggo::gaze
