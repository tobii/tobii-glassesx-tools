#pragma once

#include "recording/schema.hpp"
#include "recording/stream.hpp"
#include "recording/types.hpp"

#include <cstddef>
#include <vector>

namespace ggo::recording
{

/// Gaze samples decoded from one sidecar stream.
struct GazeSamples
{
    /// In file order. Callers that need chronological order must sort; the file is not
    /// guaranteed to be ordered and must not be assumed to be.
    std::vector<GazeSample> samples;

    /// Records carrying a timestamp but no gaze position. Such a record is not a gaze
    /// sample and is not returned, but it is counted rather than silently discarded.
    std::size_t withoutPosition{0};
};

/// Decode gaze samples, interpreting them through the recording's own schema.
///
/// Throws std::runtime_error naming what is missing if the schema does not declare the
/// message or the fields required to read a sample.
GazeSamples decodeGazeSamples(const Schema& schema, const RecordStream& stream);

/// Decode events, interpreting them through the recording's own schema.
///
/// A record whose event variant is unset yields `EventKind::None` rather than an
/// error: such records occur in real recordings.
///
/// Throws std::runtime_error naming what is missing if the schema does not declare the
/// message or its timestamp field.
std::vector<Event> decodeEvents(const Schema& schema, const RecordStream& stream);

} // namespace ggo::recording
