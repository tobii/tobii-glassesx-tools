#include "convert/convert.hpp"

#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using ggo::convert::convertRecording;
using ggo::convert::ConvertRequest;
using ggo::convert::Format;
using ggo::test::TempDir;

constexpr std::string_view kSchema = R"proto(
syntax = "proto3";
package com.tobii.glasses.data;

message Point2D {
  float x = 1;
  float y = 2;
}

message Gaze2D {
  int64 timestamp_us = 1;
  Point2D gaze = 2;
  bool valid = 3;
}

message EventCollectingStarted {}

message GlassesEvent {
  int64 timestamp_us = 1;
  oneof event {
    EventCollectingStarted collecting_started = 4;
  }
}

message Magnetometer {
  int64 timestamp_us = 1;
  repeated float field = 2;
}
)proto";

std::vector<std::uint8_t> gazeRecord(std::uint64_t timestamp, float x, float y, bool valid)
{
    std::vector<std::uint8_t> point;
    ggo::test::appendFloatField(point, 1, x);
    ggo::test::appendFloatField(point, 2, y);

    std::vector<std::uint8_t> record;
    ggo::test::appendVarintField(record, 1, timestamp);
    ggo::test::appendBytesField(record, 2, point);
    if (valid)
    {
        ggo::test::appendVarintField(record, 3, 1);
    }
    return record;
}

void writeBytes(const fs::path& path, const std::vector<std::uint8_t>& bytes)
{
    std::ofstream out{path, std::ios::binary};
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void writeSidecar(const fs::path& path, const std::vector<std::vector<std::uint8_t>>& records)
{
    writeBytes(path, ggo::test::gzipped(ggo::test::framed(records)));
}

std::string read(const fs::path& path)
{
    std::ifstream in{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// A recording directory with gaze and events, under a temporary directory.
struct Fixture
{
    TempDir dir;
    fs::path recording{dir.path() / "20260825T080951Z"};
    std::vector<std::string> warnings;

    Fixture()
    {
        fs::create_directory(recording);
        std::ofstream{recording / "glassesdata.proto"} << kSchema;
        writeSidecar(recording / "gaze2d.pb.gz", {gazeRecord(1000, 0.5F, 0.25F, true), gazeRecord(2000, 0, 0, false)});

        std::vector<std::uint8_t> started;
        ggo::test::appendVarintField(started, 1, 900);
        ggo::test::appendBytesField(started, 4, std::vector<std::uint8_t>{});
        writeSidecar(recording / "glassesevents.pb.gz", {started});
    }

    ConvertRequest request(Format format = Format::JsonLines)
    {
        ConvertRequest request;
        request.recording = recording;
        request.format = format;
        request.onWarning = [this](const std::string& warning) { warnings.push_back(warning); };
        return request;
    }

    std::string failure(const ConvertRequest& request)
    {
        try
        {
            (void)convertRecording(request);
        }
        catch (const std::runtime_error& error)
        {
            return error.what();
        }
        return {};
    }
};

} // namespace

TEST_CASE("each data file becomes a JSON Lines file in a folder beside the recording")
{
    Fixture f;
    std::ofstream{f.recording / "recording.json"} << R"({"name":"x"})";

    const auto result = convertRecording(f.request());

    CHECK(result.output == f.dir.path() / "20260825T080951Z-data");
    CHECK(result.files == 2);
    CHECK(result.records == 3);
    CHECK(read(result.output / "gaze2d.jsonl") ==
          "{\"timestamp_us\":\"1000\",\"gaze\":{\"x\":0.5,\"y\":0.25},\"valid\":true}\n"
          "{\"timestamp_us\":\"2000\",\"gaze\":{\"x\":0,\"y\":0},\"valid\":false}\n");
    CHECK(read(result.output / "glassesevents.jsonl") == "{\"timestamp_us\":\"900\",\"collecting_started\":{}}\n");
    CHECK(read(result.output / "recording.json") == R"({"name":"x"})");
    CHECK(f.warnings.empty());

    // Nothing is left behind beside it, and nothing is written into the recording.
    CHECK(std::distance(fs::directory_iterator{f.dir.path()}, fs::directory_iterator{}) == 2);
    CHECK(!fs::exists(f.recording / "gaze2d.jsonl"));
}

TEST_CASE("CSV has a header from the schema and a line per record")
{
    Fixture f;
    const auto result = convertRecording(f.request(Format::Csv));

    CHECK(read(result.output / "gaze2d.csv") == "timestamp_us,gaze.x,gaze.y,valid\n"
                                                "1000,0.5,0.25,true\n"
                                                "2000,0,0,false\n");
    CHECK(read(result.output / "glassesevents.csv") == "timestamp_us,event\n"
                                                       "900,collecting_started\n");
}

TEST_CASE("an output directory is created, and serves several recordings")
{
    Fixture f;
    auto request = f.request();
    request.outputDirectory = f.dir.path() / "out" / "nested";

    const auto result = convertRecording(request);
    CHECK(result.output == f.dir.path() / "out" / "nested" / "20260825T080951Z-data");
    CHECK(fs::is_regular_file(result.output / "gaze2d.jsonl"));
}

TEST_CASE("an existing output is replaced only when asked")
{
    Fixture f;
    (void)convertRecording(f.request());

    CHECK(f.failure(f.request()).find("already exists") != std::string::npos);

    auto request = f.request(Format::Csv);
    request.overwrite = true;
    const auto result = convertRecording(request);
    CHECK(fs::is_regular_file(result.output / "gaze2d.csv"));
    CHECK(!fs::exists(result.output / "gaze2d.jsonl"));
}

TEST_CASE("a truncated data file keeps its records and is reported")
{
    Fixture f;
    auto bytes = ggo::test::framed({gazeRecord(1000, 0.5F, 0.25F, true), gazeRecord(2000, 0, 0, false)});
    bytes.resize(bytes.size() - 3);
    writeBytes(f.recording / "gaze2d.pb.gz", ggo::test::gzipped(bytes));

    const auto result = convertRecording(f.request());
    CHECK(read(result.output / "gaze2d.jsonl").find("\"1000\"") != std::string::npos);
    REQUIRE(f.warnings.size() == 1);
    CHECK(f.warnings.at(0).find("gaze2d.pb.gz") != std::string::npos);
}

TEST_CASE("a data file with no records gives an output with no records")
{
    Fixture f;
    writeSidecar(f.recording / "gaze2d.pb.gz", {});

    CHECK(read(convertRecording(f.request()).output / "gaze2d.jsonl").empty());

    auto request = f.request(Format::Csv);
    request.overwrite = true;
    CHECK(read(convertRecording(request).output / "gaze2d.csv") == "timestamp_us,gaze.x,gaze.y,valid\n");
}

TEST_CASE("data files the program cannot place are reported, not converted")
{
    Fixture f;
    writeSidecar(f.recording / "newsensor.pb.gz", {});

    const auto result = convertRecording(f.request());
    CHECK(!fs::exists(result.output / "newsensor.jsonl"));
    REQUIRE(f.warnings.size() == 1);
    CHECK(f.warnings.at(0).find("newsensor.pb.gz") != std::string::npos);
}

TEST_CASE("fields the schema does not declare are reported")
{
    Fixture f;
    auto record = gazeRecord(1000, 0.5F, 0.25F, true);
    ggo::test::appendVarintField(record, 99, 1);
    writeSidecar(f.recording / "gaze2d.pb.gz", {record});

    (void)convertRecording(f.request());
    REQUIRE(f.warnings.size() == 1);
    CHECK(f.warnings.at(0).find("1 record holds fields") != std::string::npos);
}

TEST_CASE("a recording that cannot be converted whole fails, naming why, and leaves nothing")
{
    Fixture f;

    SECTION("a record that is not its message")
    {
        writeSidecar(f.recording / "gaze2d.pb.gz", {gazeRecord(1, 0, 0, true), {0xFF, 0xFF, 0xFF}});
        CHECK(f.failure(f.request()) == "gaze2d.pb.gz: record 2 cannot be read as Gaze2D");
    }

    SECTION("a message the schema does not declare")
    {
        writeSidecar(f.recording / "magnetometer.pb.gz", {});
        std::ofstream{f.recording / "glassesdata.proto"} << "syntax = \"proto3\";\nmessage Gaze2D {}\n";
        CHECK(f.failure(f.request()).find("schema declares no message") != std::string::npos);
    }

    SECTION("a message with no CSV form")
    {
        writeSidecar(f.recording / "magnetometer.pb.gz", {});
        CHECK(f.failure(f.request(Format::Csv)).find("Magnetometer.field is a repeated field") != std::string::npos);
    }

    SECTION("no schema")
    {
        fs::remove(f.recording / "glassesdata.proto");
        CHECK(f.failure(f.request()).find("schema not found") != std::string::npos);
    }

    SECTION("no data files")
    {
        fs::remove(f.recording / "gaze2d.pb.gz");
        fs::remove(f.recording / "glassesevents.pb.gz");
        CHECK(f.failure(f.request()).find("no data files") != std::string::npos);
    }

    SECTION("not gzip")
    {
        std::ofstream{f.recording / "gaze2d.pb.gz"} << "plain";
        CHECK(f.failure(f.request()).starts_with("gaze2d.pb.gz: "));
    }

    SECTION("not a directory")
    {
        auto request = f.request();
        request.recording = f.dir.path() / "missing";
        CHECK(f.failure(request).find("not a recording directory") != std::string::npos);
    }

    CHECK(std::distance(fs::directory_iterator{f.dir.path()}, fs::directory_iterator{}) == 1);
}
