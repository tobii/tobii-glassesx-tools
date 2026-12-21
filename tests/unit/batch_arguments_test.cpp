#include "batch/arguments.hpp"

#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <vector>

namespace
{
using ggo::batch::recordingDirectories;
using ggo::test::TempDir;
} // namespace

TEST_CASE("a name with no wildcard is kept as given, less a trailing separator")
{
    CHECK(recordingDirectories("recordings/session/") ==
          std::vector<std::filesystem::path>{std::filesystem::path{"recordings/session"}});
    CHECK(recordingDirectories("no-such-recording") ==
          std::vector<std::filesystem::path>{std::filesystem::path{"no-such-recording"}});
    CHECK(recordingDirectories("/") == std::vector<std::filesystem::path>{std::filesystem::path{"/"}});
}

TEST_CASE("a wildcard stands for what it matches, in name order")
{
    const TempDir dir;
    std::filesystem::create_directory(dir.path() / "b");
    std::filesystem::create_directory(dir.path() / "a");
    dir.write("c", "a file, not a directory");

    const std::string pattern{(dir.path() / "*").string()};

    SECTION("every entry without a trailing separator")
    {
        const auto found = recordingDirectories(pattern);
        REQUIRE(found.size() == 3);
        CHECK(found.at(0).filename() == "a");
        CHECK(found.at(1).filename() == "b");
        CHECK(found.at(2).filename() == "c");
    }

    SECTION("directories only with one")
    {
        const auto found = recordingDirectories(pattern + "/");
        REQUIRE(found.size() == 2);
        CHECK(found.at(0).filename() == "a");
        CHECK(found.at(1).filename() == "b");
    }

    SECTION("a pattern matching nothing is kept, so the failure names it")
    {
        const auto found = recordingDirectories((dir.path() / "z*").string());
        REQUIRE(found.size() == 1);
        CHECK(found.at(0).filename() == "z*");
    }
}
