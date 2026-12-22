#include "convert/csv.hpp"

#include "convert_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <string>

namespace
{
using ggo::convert::CsvLayout;
using ggo::test::kKinds;
using ggo::test::Messages;

std::string thrown(const google::protobuf::Descriptor* message)
{
    try
    {
        (void)CsvLayout::of(message);
    }
    catch (const std::runtime_error& error)
    {
        return error.what();
    }
    return {};
}

} // namespace

TEST_CASE("columns come from the schema, nested fields dotted and a oneof named")
{
    const Messages messages{kKinds};
    const auto layout = CsvLayout::of(messages.descriptor("Kinds"));

    // The empty `started` message adds no column; which member is set is in `event`.
    CHECK(layout.header() == "timestamp_us,valid,gaze.x,gaze.y,blink,mode,ratio,count,raw,label,event,notice.message");
}

TEST_CASE("a row writes values, and leaves empty what was never set")
{
    const Messages messages{kKinds};
    const auto layout = CsvLayout::of(messages.descriptor("Kinds"));

    CHECK(layout.row(*messages.make("Kinds")) == "0,false,,,,MODE_UNSET,0,0,,,,");

    const auto set = messages.make("Kinds", "timestamp_us: 9007199254740993 valid: true gaze { x: 0.25 } blink: false "
                                            "started {}");
    CHECK(layout.row(*set) == "9007199254740993,true,0.25,0,false,MODE_UNSET,0,0,,,started,");

    CHECK(layout.row(*messages.make("Kinds", R"(notice { message: "hi" })")) ==
          "0,false,,,,MODE_UNSET,0,0,,,notice,hi");
}

TEST_CASE("non-finite values are spelled as MATLAB and pandas read them")
{
    const Messages messages{kKinds};
    const auto layout = CsvLayout::of(messages.descriptor("Kinds"));
    const auto row = layout.row(*messages.make("Kinds", "gaze { x: nan y: -inf } ratio: inf"));
    CHECK(row.find(",NaN,-Inf,") != std::string::npos);
    CHECK(row.find(",Inf,") != std::string::npos);
}

TEST_CASE("values that would break a line are quoted")
{
    const Messages messages{kKinds};
    const auto layout = CsvLayout::of(messages.descriptor("Kinds"));
    const auto row = layout.row(*messages.make("Kinds", R"(notice { message: "a, \"b\"\nc" })"));
    CHECK(row.ends_with(",notice,\"a, \"\"b\"\"\nc\""));
}

TEST_CASE("a message with no fixed set of values has no CSV form, and the field is named")
{
    const Messages messages{kKinds};
    CHECK(thrown(messages.descriptor("WithRepeated")).find("WithRepeated.values is a repeated field") !=
          std::string::npos);
    CHECK(thrown(messages.descriptor("Node")).find("Node contains itself") != std::string::npos);
}
