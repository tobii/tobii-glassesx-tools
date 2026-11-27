#include "cli/options.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

namespace
{

using ggo::cli::Options;

/// Parse a command line written the way it would be typed.
std::variant<Options, std::string> parse(std::initializer_list<const char*> arguments)
{
    static std::vector<std::string> storage;
    storage.assign(arguments.begin(), arguments.end());

    std::vector<char*> argv;
    argv.reserve(storage.size());
    for (std::string& one : storage)
    {
        argv.push_back(one.data());
    }
    return ggo::cli::parseOptions(std::span<char* const>{argv.data(), argv.size()});
}

/// Returned by value: the caller passes a temporary, so a reference into it would
/// dangle as soon as the statement ended.
Options ok(const std::variant<Options, std::string>& parsed)
{
    REQUIRE(std::holds_alternative<Options>(parsed));
    return std::get<Options>(parsed);
}

std::string why(const std::variant<Options, std::string>& parsed)
{
    REQUIRE(std::holds_alternative<std::string>(parsed));
    return std::get<std::string>(parsed);
}

} // namespace

TEST_CASE("recordings are collected and defaults kept")
{
    const auto options = ok(parse({"ggo", "one", "two"}));

    REQUIRE(options.recordings.size() == 2);
    REQUIRE(options.marker.radius == 60.0F);
    REQUIRE(options.marker.thickness == 10.0F);
    REQUIRE(options.marker.opacity == 1.0F);
    REQUIRE_FALSE(options.overwrite);
    REQUIRE(options.verbosity == 0);
}

TEST_CASE("marker settings are read")
{
    const auto& options =
        ok(parse({"ggo", "--radius", "25", "--thickness", "4", "--opacity", "0.5", "--color", "#1020ff", "rec"}));

    REQUIRE(options.marker.radius == 25.0F);
    REQUIRE(options.marker.thickness == 4.0F);
    REQUIRE(options.marker.opacity == 0.5F);
    REQUIRE(options.marker.color == ggo::marker::Rgba{0x10, 0x20, 0xFF, 255});
}

TEST_CASE("colors are read by name and by hex")
{
    REQUIRE(ggo::cli::parseColor("red") == ggo::marker::Rgba{255, 0, 0, 255});
    REQUIRE(ggo::cli::parseColor("#00ff88") == ggo::marker::Rgba{0, 255, 0x88, 255});
    REQUIRE(ggo::cli::parseColor("mauve") == std::nullopt);
    REQUIRE(ggo::cli::parseColor("#12345") == std::nullopt);
    REQUIRE(ggo::cli::parseColor("#gggggg") == std::nullopt);
}

TEST_CASE("rates are read with and without a suffix")
{
    REQUIRE(ggo::cli::parseRate("8000000") == 8000000);
    REQUIRE(ggo::cli::parseRate("8M") == 8000000);
    REQUIRE(ggo::cli::parseRate("8000k") == 8000000);
    REQUIRE(ggo::cli::parseRate("0") == std::nullopt);
    REQUIRE(ggo::cli::parseRate("plenty") == std::nullopt);
}

TEST_CASE("options that name a place in one recording are refused for several")
{
    // Quietly meaning something different for each of several recordings is worse than
    // refusing, so it is refused, and the message names the option actually used.
    REQUIRE(why(parse({"ggo", "--start", "1", "a", "b"})).find("--start") != std::string::npos);
    REQUIRE(why(parse({"ggo", "--stop", "1", "a", "b"})).find("--stop") != std::string::npos);
    REQUIRE(why(parse({"ggo", "-o", "out.mp4", "a", "b"})).find("-o") != std::string::npos);

    // One recording is fine.
    REQUIRE(ok(parse({"ggo", "--start", "1", "a"})).startSeconds == 1.0);
}

TEST_CASE("a clip must start before it stops")
{
    REQUIRE(why(parse({"ggo", "--start", "5", "--stop", "5", "rec"})).find("before") != std::string::npos);
    REQUIRE(why(parse({"ggo", "--start", "9", "--stop", "5", "rec"})).find("before") != std::string::npos);
    REQUIRE(ok(parse({"ggo", "--start", "1", "--stop", "5", "rec"})).stopSeconds == 5.0);
}

TEST_CASE("a bad value names the option and what was given")
{
    const std::string message{why(parse({"ggo", "--radius", "banana", "rec"}))};
    REQUIRE(message.find("--radius") != std::string::npos);
    REQUIRE(message.find("banana") != std::string::npos);
}

TEST_CASE("an option with no value is refused rather than silently ignored")
{
    REQUIRE(why(parse({"ggo", "--radius"})).find("--radius") != std::string::npos);
    REQUIRE(why(parse({"ggo", "--output"})).find("--output") != std::string::npos);
}

TEST_CASE("an unknown option is refused")
{
    REQUIRE(why(parse({"ggo", "--collour", "red", "rec"})).find("--collour") != std::string::npos);
}

TEST_CASE("opacity is bounded")
{
    REQUIRE(std::holds_alternative<std::string>(parse({"ggo", "--opacity", "1.5", "rec"})));
    REQUIRE(std::holds_alternative<std::string>(parse({"ggo", "--opacity", "-0.1", "rec"})));
    REQUIRE(ok(parse({"ggo", "--opacity", "0", "rec"})).marker.opacity == 0.0F);
}

TEST_CASE("verbosity and quiet are distinct")
{
    REQUIRE(ok(parse({"ggo", "--quiet", "rec"})).verbosity < 0);
    REQUIRE(ok(parse({"ggo", "--verbose", "rec"})).verbosity > 0);
    REQUIRE(ok(parse({"ggo", "--verbose", "--verbose", "rec"})).verbosity == 2);
}

TEST_CASE("the worker count is at least one and bounded")
{
    REQUIRE(ok(parse({"ggo", "rec"})).workerCount() >= 1);
    REQUIRE(ok(parse({"ggo", "-j", "3", "rec"})).workerCount() == 3);
    REQUIRE(std::holds_alternative<std::string>(parse({"ggo", "-j", "0", "rec"})));
}

TEST_CASE("progress is asked for, not assumed")
{
    // Silence is the default, so the program can be put in a script without its output
    // becoming a surprise.
    CHECK_FALSE(ok(parse({"prog", "recording"})).wantProgress);
    CHECK(ok(parse({"prog", "--progress", "recording"})).wantProgress);
}

TEST_CASE("encoding settings follow the source unless they are given")
{
    // Both empty means the source decides: its measured rate and its own key frame
    // spacing. That is the whole default, so it is worth stating that nothing else
    // fills them in.
    const Options bare{ok(parse({"prog", "recording"}))};
    CHECK_FALSE(bare.bitsPerSecond.has_value());
    CHECK_FALSE(bare.keyFrameInterval.has_value());

    CHECK(ok(parse({"prog", "--bitrate", "8M", "recording"})).bitsPerSecond == 8000000);
    CHECK(ok(parse({"prog", "--keyframe-interval", "30", "recording"})).keyFrameInterval == 30);
}

TEST_CASE("a key frame interval must be a count of frames")
{
    CHECK(why(parse({"prog", "--keyframe-interval", "0", "recording"})).find("one or more") != std::string::npos);
    CHECK(why(parse({"prog", "--keyframe-interval", "half", "recording"})).find("--keyframe-interval") !=
          std::string::npos);
}

TEST_CASE("a recording keeps its name when it is written with a trailing separator")
{
    // A shell expanding `*/` hands over exactly this form. Left on, filename() is empty
    // and the output is named "-gaze-overlay.mp4" inside the recording rather than
    // beside it.
    CHECK(ok(parse({"prog", "recordings/session/"})).recordings.at(0) == std::filesystem::path{"recordings/session"});
    CHECK(ok(parse({"prog", "recordings/session"})).recordings.at(0) == std::filesystem::path{"recordings/session"});

    // The root is a separator and has nothing to strip.
    CHECK(ok(parse({"prog", "/"})).recordings.at(0) == std::filesystem::path{"/"});
}

TEST_CASE("a name with no wildcard is taken as it is")
{
    // Expansion must not reach for the filesystem over an ordinary name, or a recording
    // that is simply absent would be reported as matching nothing.
    const Options options{ok(parse({"prog", "no-such-recording"}))};
    REQUIRE(options.recordings.size() == 1);
    CHECK(options.recordings.at(0) == std::filesystem::path{"no-such-recording"});
}

TEST_CASE("matching the source's size is asked for, and excludes naming a rate")
{
    CHECK_FALSE(ok(parse({"prog", "recording"})).matchSize);
    CHECK(ok(parse({"prog", "--match-size", "recording"})).matchSize);

    // Both name the rate, and they name different ones, so honouring one quietly would
    // leave whoever wrote the command believing the other had taken effect.
    const std::string refused{why(parse({"prog", "--match-size", "--bitrate", "8M", "recording"}))};
    CHECK(refused.find("--match-size") != std::string::npos);
    CHECK(refused.find("--bitrate") != std::string::npos);
}
