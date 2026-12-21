#include "convert_cli/run.hpp"

#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace
{
using ggo::convert_cli::Status;

struct Invocation
{
    Status status;
    std::string out;
    std::string err;
};

Invocation invoke(std::initializer_list<std::string> arguments)
{
    std::vector<std::string> storage{arguments};
    std::vector<char*> argv;
    for (std::string& argument : storage)
    {
        argv.push_back(argument.data());
    }

    std::ostringstream out;
    std::ostringstream err;
    const auto status = ggo::convert_cli::run(std::span<char* const>{argv.data(), argv.size()}, out, err);
    return {status, out.str(), err.str()};
}

} // namespace

TEST_CASE("--version names the program")
{
    const auto result = invoke({"glasses-data-convert", "--version"});
    REQUIRE(result.status == Status::Ok);
    CHECK(result.out.starts_with("glasses-data-convert "));
    CHECK(result.err.empty());
}

TEST_CASE("--help writes usage to stdout")
{
    const auto result = invoke({"glasses-data-convert", "--help"});
    REQUIRE(result.status == Status::Ok);
    CHECK(result.out.find("usage: glasses-data-convert") != std::string::npos);
}

TEST_CASE("usage errors name what was wrong")
{
    CHECK(invoke({"glasses-data-convert"}).status == Status::UsageError);

    const auto format = invoke({"glasses-data-convert", "--format", "xml", "r"});
    CHECK(format.status == Status::UsageError);
    CHECK(format.err.starts_with("--format expects jsonl or csv, not \"xml\""));

    CHECK(invoke({"glasses-data-convert", "--output"}).err.starts_with("--output needs a value"));
    CHECK(invoke({"glasses-data-convert", "--bogus", "r"}).err.starts_with("unknown option \"--bogus\""));
}

TEST_CASE("a failing recording is named, the others still converted, and the run fails")
{
    const ggo::test::TempDir dir;
    const auto good = dir.path() / "good";
    std::filesystem::create_directory(good);
    std::ofstream{good / "glassesdata.proto"} << "syntax = \"proto3\";\nmessage Gaze2D { int64 timestamp_us = 1; }\n";
    {
        const auto bytes = ggo::test::gzipped(ggo::test::framed({}));
        std::ofstream out{good / "gaze2d.pb.gz", std::ios::binary};
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    const auto missing = dir.path() / "missing";
    const auto result = invoke({"glasses-data-convert", missing.string(), good.string()});

    CHECK(result.status == Status::Failed);
    CHECK(std::filesystem::is_regular_file(dir.path() / "good-data" / "gaze2d.jsonl"));
    CHECK(result.err.find(missing.string() + ": not a recording directory") != std::string::npos);
    CHECK(result.err.find("1 of 2 recordings converted") != std::string::npos);
}
