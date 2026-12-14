#include "recording/recording.hpp"

#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using ggo::recording::RequiredFiles;
using ggo::test::appendBytesField;
using ggo::test::appendFloatField;
using ggo::test::appendVarintField;

constexpr std::string_view kSchema = R"proto(
syntax = "proto3";
message Point2D { float x = 1; float y = 2; }
message Gaze2D { int64 timestamp_us = 1; Point2D gaze = 2; bool valid = 3; }
message GlassesEvent {
  int64 timestamp_us = 1;
  oneof event { EventCollectingStarted collecting_started = 4; }
}
message EventCollectingStarted {}
)proto";

std::vector<std::uint8_t> gazeRecord(std::int64_t ts, float x, float y)
{
    std::vector<std::uint8_t> record;
    appendVarintField(record, 1, static_cast<std::uint64_t>(ts));
    std::vector<std::uint8_t> point;
    appendFloatField(point, 1, x);
    appendFloatField(point, 2, y);
    appendBytesField(record, 2, point);
    appendVarintField(record, 3, 1);
    return record;
}

std::vector<std::uint8_t> startedEvent(std::int64_t ts)
{
    std::vector<std::uint8_t> record;
    appendVarintField(record, 1, static_cast<std::uint64_t>(ts));
    appendBytesField(record, 4, std::vector<std::uint8_t>{});
    return record;
}

void writeBinary(const std::filesystem::path& path, std::span<const std::uint8_t> bytes)
{
    std::ofstream file{path, std::ios::binary};
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// A complete recording directory. Individual files can be omitted to test rejection.
class FakeRecording
{
 public:
    explicit FakeRecording(std::string_view omit = "")
    {
        if (omit != RequiredFiles::kSchema)
        {
            dir_.write(RequiredFiles::kSchema, kSchema);
        }
        if (omit != RequiredFiles::kVideo)
        {
            dir_.write(RequiredFiles::kVideo, "not really a video, and not opened here");
        }
        if (omit != RequiredFiles::kGaze)
        {
            writeBinary(dir_.path() / RequiredFiles::kGaze,
                        ggo::test::gzipped(
                            ggo::test::framed({gazeRecord(1000, 0.25F, 0.75F), gazeRecord(2000, 0.30F, 0.70F)})));
        }
        if (omit != RequiredFiles::kEvents)
        {
            writeBinary(dir_.path() / RequiredFiles::kEvents,
                        ggo::test::gzipped(ggo::test::framed({startedEvent(500)})));
        }
    }

    [[nodiscard]] const std::filesystem::path& path() const { return dir_.path(); }

 private:
    ggo::test::TempDir dir_;
};

} // namespace

TEST_CASE("a complete recording directory opens and decodes")
{
    const FakeRecording fake;
    const auto recording = ggo::recording::Recording::open(fake.path());

    REQUIRE(recording.gaze().size() == 2);
    REQUIRE(recording.gaze().front().timestampUs == 1000);
    REQUIRE(recording.events().size() == 1);
    REQUIRE(recording.events().front().kind == ggo::recording::EventKind::CollectingStarted);
    REQUIRE(recording.video().filename() == RequiredFiles::kVideo);
    REQUIRE_FALSE(recording.truncated());
    REQUIRE(recording.gazeRecordsWithoutPosition() == 0);
}

TEST_CASE("each missing required file is named in the rejection")
{
    for (const char* missing :
         {RequiredFiles::kVideo, RequiredFiles::kGaze, RequiredFiles::kEvents, RequiredFiles::kSchema})
    {
        const FakeRecording fake{missing};
        try
        {
            (void)ggo::recording::Recording::open(fake.path());
            FAIL("expected a rejection when " << missing << " is absent");
        }
        catch (const std::runtime_error& error)
        {
            REQUIRE(std::string{error.what()}.find(missing) != std::string::npos);
        }
    }
}

TEST_CASE("files beyond the required four are ignored")
{
    const FakeRecording fake;
    std::ofstream{fake.path() / "gaze3d.pb.gz"} << "ignored";
    std::ofstream{fake.path() / "notes.txt"} << "ignored";

    REQUIRE_NOTHROW(ggo::recording::Recording::open(fake.path()));
}

TEST_CASE("a path that is not a directory is rejected as such")
{
    const ggo::test::TempDir dir;
    const auto file = dir.write("a-file", "contents");

    try
    {
        (void)ggo::recording::Recording::open(file);
        FAIL("expected a rejection");
    }
    catch (const std::runtime_error& error)
    {
        REQUIRE(std::string{error.what()}.find("not a directory") != std::string::npos);
    }
}
