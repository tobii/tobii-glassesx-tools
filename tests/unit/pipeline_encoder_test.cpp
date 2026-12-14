#include "pipeline/encoder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <string>

TEST_CASE("a build with no encoder says so, rather than pretending")
{
    // This build ships no encoder of its own: each platform provides one. Whether any
    // is available is a run-time fact, and an empty list is a real answer.
    const auto available = ggo::pipeline::availableEncoders();

    if (available.empty())
    {
        try
        {
            (void)ggo::pipeline::makeEncoder(ggo::pipeline::EncoderSettings{1920, 1080, 8'000'000, 30.0});
            FAIL("expected a refusal when no encoder is available");
        }
        catch (const std::runtime_error& error)
        {
            const std::string what{error.what()};
            REQUIRE(what.find("encoder") != std::string::npos);

            // The message has to leave the reader able to act. Asserted on that rather
            // than on any particular wording, which is what a previous version of this
            // did until the wording improved and the test failed for no good reason.
            const bool saysWhatToDo{what.find("install") != std::string::npos ||
                                    what.find("download") != std::string::npos};
            REQUIRE(saysWhatToDo);
        }
    }
    else
    {
        REQUIRE_NOTHROW(ggo::pipeline::makeEncoder(ggo::pipeline::EncoderSettings{320, 240, 400'000, 30.0}));
    }
}

TEST_CASE("asking for an encoder that is not here names what is")
{
    try
    {
        (void)ggo::pipeline::makeEncoder(ggo::pipeline::EncoderSettings{320, 240, 400'000, 30.0}, "not-a-real-encoder");
        FAIL("expected a refusal");
    }
    catch (const std::runtime_error& error)
    {
        REQUIRE(std::string{error.what()}.find("not-a-real-encoder") != std::string::npos);
    }
}

TEST_CASE("the available list is stable within a run")
{
    REQUIRE(ggo::pipeline::availableEncoders() == ggo::pipeline::availableEncoders());
}
