#include "recording/stream.hpp"

#include <zlib.h>

#include <fstream>
#include <iterator>
#include <stdexcept>

namespace ggo::recording
{
namespace
{

constexpr int kGzipWindowBits{15 + 16}; // 15-bit window, gzip wrapper
constexpr std::size_t kChunk{64 * 1024};

std::vector<std::uint8_t> readFile(const std::filesystem::path& path)
{
    std::ifstream file{path, std::ios::binary};
    if (!file)
    {
        throw std::runtime_error{"cannot open " + path.string()};
    }

    return std::vector<std::uint8_t>{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

} // namespace

bool readVarint(std::span<const std::uint8_t> bytes, std::size_t& offset, std::uint64_t& value)
{
    std::uint64_t result{0};
    unsigned shift{0};

    while (offset < bytes.size())
    {
        const std::uint8_t byte{bytes[offset]};
        ++offset;

        if (shift > 63)
        {
            return false;
        }

        result |= static_cast<std::uint64_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0)
        {
            value = result;
            return true;
        }
        shift += 7;
    }

    return false;
}

std::vector<std::uint8_t> gunzip(std::span<const std::uint8_t> compressed)
{
    z_stream stream{};
    if (inflateInit2(&stream, kGzipWindowBits) != Z_OK)
    {
        throw std::runtime_error{"cannot initialize decompression"};
    }

    stream.next_in = const_cast<Bytef*>(compressed.data());
    stream.avail_in = static_cast<uInt>(compressed.size());

    std::vector<std::uint8_t> out;
    std::vector<std::uint8_t> chunk(kChunk);
    int status{Z_OK};

    do
    {
        stream.next_out = chunk.data();
        stream.avail_out = static_cast<uInt>(chunk.size());

        status = inflate(&stream, Z_NO_FLUSH);
        if (status != Z_OK && status != Z_STREAM_END && status != Z_BUF_ERROR)
        {
            inflateEnd(&stream);
            throw std::runtime_error{"not a valid gzip stream"};
        }

        out.insert(out.end(), chunk.begin(), chunk.begin() + (chunk.size() - stream.avail_out));
    } while (status != Z_STREAM_END && stream.avail_in > 0);

    inflateEnd(&stream);
    return out;
}

RecordStream RecordStream::fromFile(const std::filesystem::path& path)
{
    return fromCompressedBytes(readFile(path));
}

RecordStream RecordStream::fromCompressedBytes(std::span<const std::uint8_t> compressed)
{
    RecordStream stream;
    stream.bytes_ = gunzip(compressed);
    stream.frame();
    return stream;
}

void RecordStream::frame()
{
    const std::span<const std::uint8_t> bytes{bytes_};
    std::size_t offset{0};

    while (offset < bytes.size())
    {
        std::uint64_t length{0};
        const std::size_t lengthStart{offset};
        if (!readVarint(bytes, offset, length))
        {
            offset = lengthStart;
            truncated_ = true;
            break;
        }

        if (length > bytes.size() - offset)
        {
            truncated_ = true;
            break;
        }

        records_.emplace_back(bytes.data() + offset, static_cast<std::size_t>(length));
        offset += static_cast<std::size_t>(length);
    }
}

} // namespace ggo::recording
