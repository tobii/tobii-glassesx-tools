#include "recording/schema.hpp"

#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <google/protobuf/descriptor.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
using ggo::test::TempDir;

constexpr std::string_view kWithValidity = R"proto(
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
)proto";

/// The same shape from an earlier generation, with no validity field at all.
constexpr std::string_view kWithoutValidity = R"proto(
syntax = "proto3";
package com.tobii.glasses.data;

message Point2D {
  float x = 1;
  float y = 2;
}

message Gaze2D {
  int64 timestamp_us = 1;
  Point2D gaze = 2;
}
)proto";

} // namespace

TEST_CASE("a schema is parsed from the recording's own directory")
{
    const TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(dir.write("glassesdata.proto", kWithValidity));

    REQUIRE(schema.message("Gaze2D") != nullptr);
    REQUIRE(schema.message("Point2D") != nullptr);
}

TEST_CASE("messages are found by unqualified name, without knowing the package")
{
    const TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(dir.write("glassesdata.proto", kWithValidity));

    REQUIRE(schema.message("Gaze2D") != nullptr);
    REQUIRE(schema.message("com.tobii.glasses.data.Gaze2D") == nullptr);
}

TEST_CASE("a message the schema does not declare is absent, not an error")
{
    const TempDir dir;
    const auto schema = ggo::recording::Schema::fromFile(dir.write("glassesdata.proto", kWithValidity));

    REQUIRE(schema.message("NoSuchMessage") == nullptr);
}

TEST_CASE("the two schema generations disagree about the validity field")
{
    const TempDir dir;

    const auto newer = ggo::recording::Schema::fromFile(dir.write("newer.proto", kWithValidity));
    const auto older = ggo::recording::Schema::fromFile(dir.write("older.proto", kWithoutValidity));

    // Identical encoded bytes mean opposite things in these two recordings, and only
    // the schema distinguishes them. This is the whole reason the schema is read from
    // the recording rather than compiled in.
    REQUIRE(ggo::recording::Schema::field(newer.message("Gaze2D"), "valid") != nullptr);
    REQUIRE(ggo::recording::Schema::field(older.message("Gaze2D"), "valid") == nullptr);

    // Everything else about them agrees.
    REQUIRE(ggo::recording::Schema::field(newer.message("Gaze2D"), "timestamp_us") != nullptr);
    REQUIRE(ggo::recording::Schema::field(older.message("Gaze2D"), "timestamp_us") != nullptr);
}

TEST_CASE("field lookup on an absent message is absent, not a crash")
{
    REQUIRE(ggo::recording::Schema::field(nullptr, "anything") == nullptr);
}

TEST_CASE("a schema that does not parse names the file and the complaint")
{
    const TempDir dir;
    const auto path = dir.write("broken.proto", "syntax = \"proto3\";\nmessage Oops {\n  int64 missing_number =\n}\n");

    try
    {
        (void)ggo::recording::Schema::fromFile(path);
        FAIL("expected a parse failure");
    }
    catch (const std::runtime_error& error)
    {
        const std::string what{error.what()};
        REQUIRE(what.find("broken.proto") != std::string::npos);
        REQUIRE(what.find("cannot parse schema") != std::string::npos);
    }
}

TEST_CASE("a missing schema is reported by name")
{
    try
    {
        (void)ggo::recording::Schema::fromFile("no/such/glassesdata.proto");
        FAIL("expected a failure");
    }
    catch (const std::runtime_error& error)
    {
        REQUIRE(std::string{error.what()}.find("glassesdata.proto") != std::string::npos);
    }
}
