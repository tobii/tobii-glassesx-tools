#pragma once
#include <cstring>

#include <zlib.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

/// Helpers for building the byte-level inputs the recording module reads.
///
/// Fixtures are built here rather than committed as opaque blobs so that a test says
/// what it is testing. Committed binary fixtures belong in the conformance corpus,
/// where whole recordings are the unit.
namespace ggo::test
{

inline void appendVarint(std::vector<std::uint8_t>& out, std::uint64_t value)
{
    do
    {
        std::uint8_t byte{static_cast<std::uint8_t>(value & 0x7F)};
        value >>= 7;
        if (value != 0)
        {
            byte |= 0x80;
        }
        out.push_back(byte);
    } while (value != 0);
}

/// A protobuf key: field number and wire type.
inline void appendTag(std::vector<std::uint8_t>& out, int field, int wireType)
{
    appendVarint(out, (static_cast<std::uint64_t>(field) << 3) | static_cast<std::uint64_t>(wireType));
}

inline void appendVarintField(std::vector<std::uint8_t>& out, int field, std::uint64_t value)
{
    appendTag(out, field, 0);
    appendVarint(out, value);
}

inline void appendFloatField(std::vector<std::uint8_t>& out, int field, float value)
{
    appendTag(out, field, 5);
    std::uint32_t bits{0};
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i{0}; i < 4; ++i)
    {
        out.push_back(static_cast<std::uint8_t>((bits >> (8 * i)) & 0xFF));
    }
}

inline void appendBytesField(std::vector<std::uint8_t>& out, int field, std::span<const std::uint8_t> payload)
{
    appendTag(out, field, 2);
    appendVarint(out, payload.size());
    out.insert(out.end(), payload.begin(), payload.end());
}

/// Frame payloads as a length-delimited record stream.
inline std::vector<std::uint8_t> framed(const std::vector<std::vector<std::uint8_t>>& payloads)
{
    std::vector<std::uint8_t> out;
    for (const std::vector<std::uint8_t>& payload : payloads)
    {
        appendVarint(out, payload.size());
        out.insert(out.end(), payload.begin(), payload.end());
    }
    return out;
}

inline std::vector<std::uint8_t> gzipped(std::span<const std::uint8_t> plain)
{
    z_stream stream{};
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
    {
        throw std::runtime_error{"cannot initialize compression"};
    }

    std::vector<std::uint8_t> out(deflateBound(&stream, static_cast<uLong>(plain.size())) + 32);
    stream.next_in = const_cast<Bytef*>(plain.data());
    stream.avail_in = static_cast<uInt>(plain.size());
    stream.next_out = out.data();
    stream.avail_out = static_cast<uInt>(out.size());

    if (deflate(&stream, Z_FINISH) != Z_STREAM_END)
    {
        deflateEnd(&stream);
        throw std::runtime_error{"cannot compress"};
    }

    out.resize(stream.total_out);
    deflateEnd(&stream);
    return out;
}

/// A directory of schema files, removed when the test finishes.
class TempDir
{
 public:
    TempDir()
        : path_{std::filesystem::temp_directory_path() /
                ("ggo-test-" + std::to_string(reinterpret_cast<std::uintptr_t>(this)))}
    {
        std::filesystem::create_directories(path_);
    }

    ~TempDir() { std::filesystem::remove_all(path_); }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    std::filesystem::path write(std::string_view name, std::string_view contents) const
    {
        const std::filesystem::path file{path_ / name};
        std::ofstream{file} << contents;
        return file;
    }

    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
    std::filesystem::path path_;
};

} // namespace ggo::test
