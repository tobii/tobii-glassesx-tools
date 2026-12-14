#include "timeline/timeline.hpp"

#include <stdexcept>

namespace ggo::timeline
{

std::int64_t originOf(std::span<const recording::Event> events)
{
    for (const recording::Event& event : events)
    {
        if (event.kind == recording::EventKind::CollectingStarted)
        {
            return event.timestampUs;
        }
    }

    throw std::runtime_error{"recording has no collecting-started event, so it has no origin"};
}

bool reportsDroppedFrames(std::span<const recording::Event> events)
{
    for (const recording::Event& event : events)
    {
        if (event.kind == recording::EventKind::FrameDropped)
        {
            return true;
        }
    }
    return false;
}

FrameTimes FrameTimes::from(std::int64_t originUs, std::span<const std::int64_t> positionsUs, bool applyLagCorrection)
{
    FrameTimes times;
    times.originUs_ = originUs;
    times.lagCorrected_ = applyLagCorrection && positionsUs.size() > 1;
    times.captureTimes_.reserve(positionsUs.size());

    if (positionsUs.empty())
    {
        return times;
    }

    if (!times.lagCorrected_)
    {
        for (std::int64_t position : positionsUs)
        {
            times.captureTimes_.push_back(originUs + position);
        }
        return times;
    }

    // true(N) = stored(N + 1) - D0, where D0 is the synthetic duration given to the
    // first sample. D0 is the first stored position's successor gap made explicit:
    // stored(1) - stored(0) is exactly D0, because stored(0) is zero.
    const std::int64_t syntheticFirstDuration{positionsUs[1] - positionsUs[0]};

    for (std::size_t i{0}; i + 1 < positionsUs.size(); ++i)
    {
        times.captureTimes_.push_back(originUs + positionsUs[i + 1] - syntheticFirstDuration);
    }

    // The final sample has no successor to borrow from. Use the interval before it,
    // which is the best evidence available and is stated in the specification rather
    // than left for the reader to infer.
    const std::size_t last{positionsUs.size() - 1};
    const std::int64_t precedingInterval{times.captureTimes_[last - 1] -
                                         (last >= 2 ? times.captureTimes_[last - 2] : originUs)};
    times.captureTimes_.push_back(times.captureTimes_[last - 1] + precedingInterval);

    return times;
}

} // namespace ggo::timeline
