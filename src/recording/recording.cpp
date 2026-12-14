#include "recording/recording.hpp"

#include "recording/decode.hpp"
#include "recording/schema.hpp"
#include "recording/stream.hpp"

#include <stdexcept>
#include <string>
#include <utility>

namespace ggo::recording
{
namespace
{

std::filesystem::path require(const std::filesystem::path& directory, const char* name)
{
    const std::filesystem::path path{directory / name};

    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
    {
        throw std::runtime_error{"not a recording directory: " + directory.string() + " has no " + name};
    }

    return path;
}

} // namespace

Recording Recording::open(const std::filesystem::path& directory)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec))
    {
        const std::string named{directory.string()};

        // A wildcard reaching this far matched nothing. Saying only that it is not a
        // directory invites the reader to go looking for one by that name.
        if (named.find_first_of("*?") != std::string::npos)
        {
            throw std::runtime_error{"nothing matches " + named};
        }
        throw std::runtime_error{"not a directory: " + named};
    }

    Recording recording;
    recording.directory_ = directory;
    recording.video_ = require(directory, RequiredFiles::kVideo);

    const std::filesystem::path gazePath{require(directory, RequiredFiles::kGaze)};
    const std::filesystem::path eventsPath{require(directory, RequiredFiles::kEvents)};
    const std::filesystem::path schemaPath{require(directory, RequiredFiles::kSchema)};

    // The recording's own schema, and only it. Nothing here falls back to a schema
    // compiled into this program. Schema generations differ in which fields they
    // declare, and protobuf does not encode a false boolean, so a gaze sample without a
    // validity field means "invalid" under a schema that declares the field and "no such
    // concept" under one that does not. Only the recording's own schema tells them apart.
    const Schema schema{Schema::fromFile(schemaPath)};

    const RecordStream gazeStream{RecordStream::fromFile(gazePath)};
    const RecordStream eventStream{RecordStream::fromFile(eventsPath)};

    GazeSamples gaze{decodeGazeSamples(schema, gazeStream)};
    recording.gaze_ = std::move(gaze.samples);
    recording.withoutPosition_ = gaze.withoutPosition;
    recording.events_ = decodeEvents(schema, eventStream);
    recording.truncated_ = gazeStream.truncated() || eventStream.truncated();

    return recording;
}

} // namespace ggo::recording
