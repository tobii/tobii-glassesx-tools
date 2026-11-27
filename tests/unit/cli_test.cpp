#include "cli/run.hpp"

#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{

struct Invocation
{
    ggo::cli::Status status;
    std::string out;
    std::string err;
};

Invocation invoke(std::initializer_list<const char*> arguments)
{
    std::vector<char*> argv;
    argv.reserve(arguments.size());
    for (const char* argument : arguments)
    {
        argv.push_back(const_cast<char*>(argument));
    }

    std::ostringstream out;
    std::ostringstream err;
    const auto status = ggo::cli::run(std::span<char* const>{argv.data(), argv.size()}, out, err);
    return {status, out.str(), err.str()};
}

} // namespace

TEST_CASE("version text names the program and its encoders")
{
    const std::string_view text{ggo::cli::versionText()};
    REQUIRE(text.starts_with("glasses-gaze-overlay "));
    REQUIRE(text.find("encoders:") != std::string_view::npos);
}

TEST_CASE("--version writes the version to stdout and succeeds")
{
    const auto result = invoke({"glasses-gaze-overlay", "--version"});
    REQUIRE(result.status == ggo::cli::Status::Ok);
    REQUIRE(result.out == ggo::cli::versionText());
    REQUIRE(result.err.empty());
}

TEST_CASE("--help writes usage to stdout and succeeds")
{
    const auto result = invoke({"glasses-gaze-overlay", "--help"});
    REQUIRE(result.status == ggo::cli::Status::Ok);
    REQUIRE(result.out.find("usage: glasses-gaze-overlay") != std::string::npos);
    REQUIRE(result.err.empty());
}

TEST_CASE("no arguments is a usage error, reported on stderr")
{
    const auto result = invoke({"glasses-gaze-overlay"});
    REQUIRE(result.status == ggo::cli::Status::UsageError);
    REQUIRE(result.out.empty());
    REQUIRE(result.err.find("usage: glasses-gaze-overlay") != std::string::npos);
}
