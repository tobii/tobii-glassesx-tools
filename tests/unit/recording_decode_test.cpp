#include "recording/decode.hpp"

#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using ggo::test::appendBytesField;
using ggo::test::appendFloatField;
using ggo::test::appendVarintField;

constexpr std::string_view kWithValidity = R"proto(
syntax = "proto3";
message Point2D { float x = 1; float y = 2; }
message Gaze2D { int64 timestamp_us = 1; Point2D gaze = 2; bool valid = 3; }
message GlassesEvent {
  int64 timestamp_us = 1;
  oneof event {
    EventCollectingStarted collecting_started = 4;
    EventCollectingStopped collecting_stopped = 5;
    EventHardwareStatus hardware_status = 6;
    EventFrameDropped frame_dropped = 8;
  }
}
message EventCollectingStarted {}
message EventCollectingStopped {}
message EventHardwareStatus { double temperature = 1; }
message EventFrameDropped { int32 last_frame_number = 1; }
)proto";

/// The same shape from an earlier generation: no validity field at all.
constexpr std::string_view kWithoutValidity = R"proto(
syntax = "proto3";
message Point2D { float x = 1; float y = 2; }
message Gaze2D { int64 timestamp_us = 1; Point2D gaze = 2; }
message GlassesEvent {
  int64 timestamp_us = 1;
  oneof event { EventCollectingStarted collecting_started = 4; }
}
message EventCollectingStarted {}
)proto";

enum class Validity
{
    Omitted, ///< as a false boolean is encoded: not at all
    WrittenTrue,
};

std::vector<std::uint8_t> gazeRecord(std::int64_t timestampUs, float x, float y, Validity validity,
                                     bool includePosition = true)
{
    std::vector<std::uint8_t> record;
    appendVarintField(record, 1, static_cast<std::uint64_t>(timestampUs));

    if (includePosition)
    {
        std::vector<std::uint8_t> point;
        appendFloatField(point, 1, x);
        appendFloatField(point, 2, y);
        appendBytesField(record, 2, point);
    }

    if (validity == Validity::WrittenTrue)
    {
        appendVarintField(record, 3, 1);
    }
    return record;
}

std::vector<std::uint8_t> eventRecord(std::int64_t timestampUs, int variantField)
{
    std::vector<std::uint8_t> record;
    appendVarintField(record, 1, static_cast<std::uint64_t>(timestampUs));
    if (variantField > 0)
    {
        appendBytesField(record, variantField, std::vector<std::uint8_t>{});
    }
    return record;
}

ggo::recording::RecordStream streamOf(const std::vector<std::vector<std::uint8_t>>& records)
{
    return ggo::recording::RecordStream::fromCompressedBytes(ggo::test::gzipped(ggo::test::framed(records)));
}

} // namespace

TEST_CASE("identical bytes mean opposite things under the two schema generations")
{
    const ggo::test::TempDir dir;
    const auto newer = ggo::recording::Schema::fromFile(dir.write("newer.proto", kWithValidity));
    const auto older = ggo::recording::Schema::fromFile(dir.write("older.proto", kWithoutValidity));

    // A sample with no validity field in its bytes. Protobuf never encodes a false
    // boolean, so this is what an invalid sample looks like on the wire.
    const auto stream = streamOf({gazeRecord(1000, 0.25F, 0.75F, Validity::Omitted)});

    const auto underNewer = ggo::recording::decodeGazeSamples(newer, stream);
    const auto underOlder = ggo::recording::decodeGazeSamples(older, stream);

    REQUIRE(underNewer.samples.size() == 1);
    REQUIRE(underOlder.samples.size() == 1);

    // Declared: absence reads as false, so the sample is invalid.
    REQUIRE_FALSE(underNewer.samples.front().valid);

    // Not declared: the recording has no notion of invalid gaze, so it is valid.
    REQUIRE(underOlder.samples.front().valid);
}

TEST_CASE("timestamp and position survive the round trip")
{
    const ggo::test::TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(dir.write("s.proto", kWithValidity));
    const auto stream = streamOf({gazeRecord(50893423785LL, 0.487367F, 0.814336F, Validity::WrittenTrue)});

    const auto decoded = ggo::recording::decodeGazeSamples(schema, stream);

    REQUIRE(decoded.samples.size() == 1);
    REQUIRE(decoded.samples.front().timestampUs == 50893423785LL);
    REQUIRE(decoded.samples.front().x == 0.487367F);
    REQUIRE(decoded.samples.front().y == 0.814336F);
    REQUIRE(decoded.samples.front().valid);
}

TEST_CASE("a valid sample does not leak its validity into the next record")
{
    // Parsing merges into its destination. Without clearing between records, a sample
    // that omits the boolean would inherit the previous sample's true.
    const ggo::test::TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(dir.write("s.proto", kWithValidity));

    const auto stream = streamOf({
        gazeRecord(1, 0.1F, 0.1F, Validity::WrittenTrue),
        gazeRecord(2, 0.2F, 0.2F, Validity::Omitted),
        gazeRecord(3, 0.3F, 0.3F, Validity::WrittenTrue),
    });

    const auto decoded = ggo::recording::decodeGazeSamples(schema, stream);

    REQUIRE(decoded.samples.size() == 3);
    REQUIRE(decoded.samples[0].valid);
    REQUIRE_FALSE(decoded.samples[1].valid);
    REQUIRE(decoded.samples[2].valid);
}

TEST_CASE("a record with no position is counted rather than reported as a sample")
{
    const ggo::test::TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(dir.write("s.proto", kWithValidity));

    const auto stream = streamOf({
        gazeRecord(1, 0.1F, 0.1F, Validity::WrittenTrue),
        gazeRecord(2, 0.0F, 0.0F, Validity::WrittenTrue, /*includePosition=*/false),
    });

    const auto decoded = ggo::recording::decodeGazeSamples(schema, stream);

    REQUIRE(decoded.samples.size() == 1);
    REQUIRE(decoded.samples.front().timestampUs == 1);
    REQUIRE(decoded.withoutPosition == 1);
}

TEST_CASE("samples are returned in file order, not sorted")
{
    const ggo::test::TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(dir.write("s.proto", kWithValidity));

    const auto stream = streamOf({
        gazeRecord(300, 0.1F, 0.1F, Validity::WrittenTrue),
        gazeRecord(100, 0.2F, 0.2F, Validity::WrittenTrue),
        gazeRecord(200, 0.3F, 0.3F, Validity::WrittenTrue),
    });

    const auto decoded = ggo::recording::decodeGazeSamples(schema, stream);

    REQUIRE(decoded.samples.size() == 3);
    REQUIRE(decoded.samples[0].timestampUs == 300);
    REQUIRE(decoded.samples[1].timestampUs == 100);
    REQUIRE(decoded.samples[2].timestampUs == 200);
}

TEST_CASE("event variants are recognized, and an unset variant is not an error")
{
    const ggo::test::TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(dir.write("s.proto", kWithValidity));

    const auto events = ggo::recording::decodeEvents(schema, streamOf({
                                                                 eventRecord(10, 4),  // collecting_started
                                                                 eventRecord(20, 6),  // hardware_status
                                                                 eventRecord(30, 8),  // frame_dropped
                                                                 eventRecord(40, 5),  // collecting_stopped
                                                                 eventRecord(50, -1), // no variant set
                                                             }));

    REQUIRE(events.size() == 5);
    REQUIRE(events[0].kind == ggo::recording::EventKind::CollectingStarted);
    REQUIRE(events[1].kind == ggo::recording::EventKind::Other);
    REQUIRE(events[2].kind == ggo::recording::EventKind::FrameDropped);
    REQUIRE(events[3].kind == ggo::recording::EventKind::CollectingStopped);
    REQUIRE(events[4].kind == ggo::recording::EventKind::None);
    REQUIRE(events[4].timestampUs == 50);
}

TEST_CASE("a schema missing a required message names it")
{
    const ggo::test::TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(
        dir.write("s.proto", "syntax = \"proto3\";\nmessage Unrelated { int64 a = 1; }\n"));

    try
    {
        (void)ggo::recording::decodeGazeSamples(schema, streamOf({}));
        FAIL("expected a failure");
    }
    catch (const std::runtime_error& error)
    {
        REQUIRE(std::string{error.what()}.find("Gaze2D") != std::string::npos);
    }
}

TEST_CASE("a schema missing a required field names the message and the field")
{
    const ggo::test::TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(
        dir.write("s.proto", "syntax = \"proto3\";\nmessage Gaze2D { int64 timestamp_us = 1; }\n"));

    try
    {
        (void)ggo::recording::decodeGazeSamples(schema, streamOf({}));
        FAIL("expected a failure");
    }
    catch (const std::runtime_error& error)
    {
        const std::string what{error.what()};
        REQUIRE(what.find("Gaze2D") != std::string::npos);
        REQUIRE(what.find("gaze") != std::string::npos);
    }
}
