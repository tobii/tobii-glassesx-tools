#include "pipeline/transcode.hpp"

#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

namespace
{

ggo::pipeline::TranscodeRequest requestFor(const std::filesystem::path& recording, const std::filesystem::path& output)
{
    ggo::pipeline::TranscodeRequest request;
    request.recording = recording;
    request.output = output;
    return request;
}

} // namespace

TEST_CASE("with no output given, the file goes beside the recording")
{
    // Beside it, never inside: a recording is input and must not accumulate output.
    const auto path = ggo::pipeline::defaultOutputPath(requestFor("/data/rec-01", ""));

    REQUIRE(path.parent_path() == std::filesystem::path{"/data"});
    REQUIRE(path.filename() == "rec-01-gaze-overlay.mp4");
}

TEST_CASE("a clip's bounds are in its name, so several do not collide")
{
    ggo::pipeline::TranscodeRequest request{requestFor("/data/rec-01", "")};
    request.startSeconds = 3.0;
    request.stopSeconds = 6.5;

    const auto first = ggo::pipeline::defaultOutputPath(request);

    request.startSeconds = 10.0;
    const auto second = ggo::pipeline::defaultOutputPath(request);

    REQUIRE(first != second);
    REQUIRE(first.filename().string().find("3") != std::string::npos);
    REQUIRE(second.filename().string().find("10") != std::string::npos);
}

TEST_CASE("an open-ended clip says so rather than naming a time it does not have")
{
    ggo::pipeline::TranscodeRequest request{requestFor("/data/rec-01", "")};
    request.startSeconds = 2.0;

    REQUIRE(ggo::pipeline::defaultOutputPath(request).filename().string().find("end") != std::string::npos);
}

TEST_CASE("a name with an extension is the file to write")
{
    const auto path = ggo::pipeline::defaultOutputPath(requestFor("/data/rec-01", "/tmp/wanted.mp4"));
    REQUIRE(path == std::filesystem::path{"/tmp/wanted.mp4"});
}

TEST_CASE("a directory that exists is a place to put it")
{
    const ggo::test::TempDir dir;
    const auto path = ggo::pipeline::defaultOutputPath(requestFor("/data/rec-01", dir.path()));

    REQUIRE(path.parent_path() == dir.path());
    REQUIRE(path.filename() == "rec-01-gaze-overlay.mp4");
}

TEST_CASE("a trailing separator says a directory even when it does not exist")
{
    const auto path = ggo::pipeline::defaultOutputPath(requestFor("/data/rec-01", "/tmp/nowhere/"));

    REQUIRE(path.parent_path() == std::filesystem::path{"/tmp/nowhere"});
    REQUIRE(path.filename() == "rec-01-gaze-overlay.mp4");
}

TEST_CASE("a bare name that does not exist is a place, not an extensionless file")
{
    // Taken as a file name this produced a file called "out" with no extension, and
    // reported success. Nobody means that.
    const auto path = ggo::pipeline::defaultOutputPath(requestFor("/data/rec-01", "/tmp/does-not-exist-out"));

    REQUIRE(path.parent_path() == std::filesystem::path{"/tmp/does-not-exist-out"});
    REQUIRE(path.extension() == ".mp4");
}

TEST_CASE("an existing file is still the file to write, extension or not")
{
    const ggo::test::TempDir dir;
    const auto existing = dir.write("already-here", "contents");

    REQUIRE(ggo::pipeline::defaultOutputPath(requestFor("/data/rec-01", existing)) == existing);
}
