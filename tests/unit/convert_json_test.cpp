#include "convert/fields.hpp"
#include "convert/json.hpp"

#include "convert_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <string>

namespace
{
using ggo::convert::toJsonLine;
using ggo::test::kKinds;
using ggo::test::Messages;
} // namespace

TEST_CASE("fields without presence are written even at their default")
{
    const Messages messages{kKinds};

    // A false validity flag is the one value that must never go missing: left out, it
    // would read as a sample with no flag at all.
    const auto line = toJsonLine(*messages.make("Kinds"));
    CHECK(line == R"({"timestamp_us":"0","valid":false,"mode":"MODE_UNSET","ratio":0,"count":0,"raw":"","label":""})");
}

TEST_CASE("fields with presence are written only when set")
{
    const Messages messages{kKinds};
    const auto line = toJsonLine(*messages.make("Kinds", "gaze { x: 0.5 } blink: false notice { message: \"hi\" }"));

    CHECK(line.find(R"("gaze":{"x":0.5,"y":0})") != std::string::npos);
    CHECK(line.find(R"("blink":false)") != std::string::npos);
    CHECK(line.find(R"("notice":{"message":"hi"})") != std::string::npos);
    CHECK(line.find("started") == std::string::npos);
}

TEST_CASE("fields are written in the order the schema declares them, under their own names")
{
    const Messages messages{kKinds};
    const auto line = toJsonLine(*messages.make("Kinds", "label: \"z\" timestamp_us: 5"));
    CHECK(line.find("\"timestamp_us\"") < line.find("\"label\""));
}

TEST_CASE("64-bit integers are strings, so no reader loses their digits")
{
    const Messages messages{kKinds};
    const auto line = toJsonLine(*messages.make("Kinds", "timestamp_us: 9007199254740993 count: 7"));
    CHECK(line.find(R"("timestamp_us":"9007199254740993")") != std::string::npos);
    CHECK(line.find(R"("count":7)") != std::string::npos);
}

TEST_CASE("floating values are as short as reading them back allows, and non-finite ones are strings")
{
    const Messages messages{kKinds};

    auto record = messages.make("Kinds", "gaze { x: 0.1 y: -2.5 } ratio: 0.1");
    auto line = toJsonLine(*record);
    CHECK(line.find(R"("gaze":{"x":0.1,"y":-2.5})") != std::string::npos);
    CHECK(line.find(R"("ratio":0.1)") != std::string::npos);

    record = messages.make("Kinds", "gaze { x: nan y: inf } ratio: -inf");
    line = toJsonLine(*record);
    CHECK(line.find(R"("gaze":{"x":"NaN","y":"Infinity"})") != std::string::npos);
    CHECK(line.find(R"("ratio":"-Infinity")") != std::string::npos);
}

TEST_CASE("the fewest digits, laid out the way std::to_chars lays them out")
{
    using ggo::convert::shortest;

    // What std::to_chars writes for each, which this replaces: its floating-point form
    // is missing from older macOS, so the program would not start there.
    CHECK(shortest(0.1) == "0.1");
    CHECK(shortest(0.1F) == "0.1");
    CHECK(shortest(0.025775000000000003) == "0.025775000000000003");
    CHECK(shortest(1024.0) == "1024");
    CHECK(shortest(-0.0) == "-0");
    CHECK(shortest(0.0F) == "0");
    CHECK(shortest(123456789.0) == "123456789");
    CHECK(shortest(1e15) == "1e+15");
    CHECK(shortest(1e23) == "1e+23");
    CHECK(shortest(0.0001) == "1e-04");
    CHECK(shortest(9.999999e-5F) == "9.999999e-05");
    CHECK(shortest(std::ldexp(1.0, 61)) == "2305843009213693952");
    CHECK(shortest(std::ldexp(1.0F, 30)) == "1073741824");
    CHECK(shortest(std::numeric_limits<double>::denorm_min()) == "5e-324");
    CHECK(shortest(std::numeric_limits<double>::max()) == "1.7976931348623157e+308");
    CHECK(shortest(std::numeric_limits<float>::denorm_min()) == "1e-45");
    CHECK(shortest(std::numeric_limits<float>::max()) == "3.4028235e+38");
    CHECK(shortest(std::ldexp(1.0F, -126)) == "1.1754944e-38");
}

TEST_CASE("enums are written by name, or by number when the schema has no name for it")
{
    const Messages messages{kKinds};
    CHECK(toJsonLine(*messages.make("Kinds", "mode: MODE_ON")).find(R"("mode":"MODE_ON")") != std::string::npos);
    CHECK(toJsonLine(*messages.make("Kinds", "mode: 7")).find(R"("mode":7)") != std::string::npos);
}

TEST_CASE("strings are escaped and bytes are base64")
{
    const Messages messages{kKinds};
    const auto line = toJsonLine(*messages.make("Kinds", R"(label: "a\"b\\c\nd\001" raw: "abcd")"));
    // In two pieces: some compilers read a \u inside any string literal, raw ones too,
    // as a universal character name, and one naming a control character is an error.
    const std::string escaped{std::string{R"("label":"a\"b\\c\nd\)"} + "u0001\""};
    CHECK(line.find(escaped) != std::string::npos);
    CHECK(line.find(R"("raw":"YWJjZA==")") != std::string::npos);
}

TEST_CASE("repeated fields are arrays and maps are objects")
{
    const Messages messages{kKinds};
    const auto line =
        toJsonLine(*messages.make("WithRepeated", R"(values: 1 values: 2.5 counts { key: "a" value: 3 })"));
    CHECK(line == R"({"timestamp_us":"0","values":[1,2.5],"counts":{"a":3}})");

    CHECK(toJsonLine(*messages.make("WithRepeated")) == R"({"timestamp_us":"0","values":[],"counts":{}})");
}
