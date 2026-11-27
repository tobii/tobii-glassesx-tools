#pragma once

#include <cstdint>

namespace ggo::recording
{

/// One recorded gaze sample, in the recording's own clock.
struct GazeSample
{
    /// Microseconds on the recording's monotonic clock. May precede the origin.
    std::int64_t timestampUs{0};

    /// Position normalized to the frame: (0,0) top-left, (1,1) bottom-right.
    float x{0.0F};
    float y{0.0F};

    /// Whether the recording considers this sample valid.
    ///
    /// Decided by the recording's own schema, per SPEC 4: when the schema declares a
    /// validity field its value is used, and when it does not the concept does not
    /// exist for that recording and every sample is valid.
    bool valid{true};
};

/// The kinds of event this tool distinguishes. Everything else is `Other`, and an
/// event record with no variant set is `None` — neither is an error.
enum class EventKind
{
    None,
    CollectingStarted,
    CollectingStopped,
    FrameDropped,
    Other,
};

/// One recorded event.
struct Event
{
    std::int64_t timestampUs{0};
    EventKind kind{EventKind::None};
};

} // namespace ggo::recording
