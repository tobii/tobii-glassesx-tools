#include "recording/stream.hpp"

#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{

using ggo::test::appendVarint;
using ggo::test::gzipped;

/// Frame string payloads as length-delimited records.
std::vector<std::uint8_t> framed(const std::vector<std::string>& payloads)
{
    std::vector<std::vector<std::uint8_t>> raw;
    raw.reserve(payloads.size());
    for (const std::string& payload : payloads)
    {
        raw.emplace_back(payload.begin(), payload.end());
    }
    return ggo::test::framed(raw);
}

std::string text(std::span<const std::uint8_t> record)
{
    return std::string{reinterpret_cast<const char*>(record.data()), record.size()};
}

} // namespace

TEST_CASE("varints decode across byte-count boundaries")
{
    const std::vector<std::uint64_t> values{0, 1, 127, 128, 300, 16383, 16384, 50893640136ULL};
    for (std::uint64_t expected : values)
    {
        std::vector<std::uint8_t> encoded;
        appendVarint(encoded, expected);

        std::size_t offset{0};
        std::uint64_t decoded{0};
        REQUIRE(ggo::recording::readVarint(encoded, offset, decoded));
        REQUIRE(decoded == expected);
        REQUIRE(offset == encoded.size());
    }
}

TEST_CASE("a varint with no terminating byte is rejected rather than guessed")
{
    const std::vector<std::uint8_t> unterminated{0x80, 0x80, 0x80};
    std::size_t offset{0};
    std::uint64_t value{0};
    REQUIRE_FALSE(ggo::recording::readVarint(unterminated, offset, value));
}

TEST_CASE("records are framed in file order")
{
    const std::vector<std::string> payloads{"first", "", "third record", std::string(300, 'x')};
    const auto stream = ggo::recording::RecordStream::fromCompressedBytes(gzipped(framed(payloads)));

    REQUIRE_FALSE(stream.truncated());
    REQUIRE(stream.records().size() == payloads.size());
    for (std::size_t i{0}; i < payloads.size(); ++i)
    {
        REQUIRE(text(stream.records()[i]) == payloads[i]);
    }
}

TEST_CASE("an empty stream yields no records")
{
    const auto stream = ggo::recording::RecordStream::fromCompressedBytes(gzipped(std::vector<std::uint8_t>{}));
    REQUIRE(stream.records().empty());
    REQUIRE_FALSE(stream.truncated());
}

TEST_CASE("a record cut short keeps what came before it and reports the truncation")
{
    std::vector<std::uint8_t> bytes{framed({"first", "second"})};
    appendVarint(bytes, 99);           // declares 99 bytes
    bytes.insert(bytes.end(), {1, 2}); // supplies 2

    const auto stream = ggo::recording::RecordStream::fromCompressedBytes(gzipped(bytes));

    REQUIRE(stream.truncated());
    REQUIRE(stream.records().size() == 2);
    REQUIRE(text(stream.records()[0]) == "first");
    REQUIRE(text(stream.records()[1]) == "second");
}

TEST_CASE("a length prefix cut short is a truncation, not a parse failure")
{
    std::vector<std::uint8_t> bytes{framed({"only"})};
    bytes.push_back(0x80); // a varint that never terminates

    const auto stream = ggo::recording::RecordStream::fromCompressedBytes(gzipped(bytes));

    REQUIRE(stream.truncated());
    REQUIRE(stream.records().size() == 1);
    REQUIRE(text(stream.records()[0]) == "only");
}

TEST_CASE("bytes that are not gzip are rejected")
{
    const std::vector<std::uint8_t> garbage{'n', 'o', 't', ' ', 'g', 'z', 'i', 'p'};
    REQUIRE_THROWS_AS(ggo::recording::RecordStream::fromCompressedBytes(garbage), std::runtime_error);
}

TEST_CASE("a missing file is reported by name")
{
    REQUIRE_THROWS_AS(ggo::recording::RecordStream::fromFile("does/not/exist.pb.gz"), std::runtime_error);
}
