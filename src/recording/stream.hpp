#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace ggo::recording
{

/// A sidecar file: gzip-compressed bytes holding a sequence of records, each a varint
/// byte count followed by that many bytes of payload.
///
/// A final record whose declared length exceeds the bytes remaining is a truncated
/// stream. Recordings do end abruptly, so the records read before it are kept and the
/// truncation is reported rather than thrown away.
class RecordStream
{
 public:
    RecordStream() = default;

    /// Decompress and frame the file at `path`.
    /// Throws std::runtime_error if the file cannot be read or is not valid gzip.
    static RecordStream fromFile(const std::filesystem::path& path);

    /// Decompress and frame bytes already in memory. Used by tests and by callers that
    /// have the compressed bytes for other reasons.
    static RecordStream fromCompressedBytes(std::span<const std::uint8_t> compressed);

    /// The framed records, in file order.
    [[nodiscard]] std::span<const std::span<const std::uint8_t>> records() const { return records_; }

    /// True when the final record was cut short and discarded.
    [[nodiscard]] bool truncated() const { return truncated_; }

 private:
    std::vector<std::uint8_t> bytes_;
    std::vector<std::span<const std::uint8_t>> records_;
    bool truncated_{false};

    void frame();
};

/// Decode a base-128 varint starting at `offset`.
/// Returns false if the bytes run out or the encoding exceeds 64 bits.
bool readVarint(std::span<const std::uint8_t> bytes, std::size_t& offset, std::uint64_t& value);

/// Decompress a complete gzip stream.
/// Throws std::runtime_error if the data is not valid gzip.
std::vector<std::uint8_t> gunzip(std::span<const std::uint8_t> compressed);

} // namespace ggo::recording
