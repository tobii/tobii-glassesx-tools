#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

namespace ggo::pipeline
{

/// What a written video stream needs to describe itself.
struct VideoStreamInfo
{
    int width{0};
    int height{0};

    /// The codec's own configuration, copied from the source or produced by an encoder.
    /// Without it a player cannot start decoding.
    std::span<const std::uint8_t> extradata;
};

/// What a copied audio stream needs to describe itself.
struct AudioStreamInfo
{
    int sampleRate{0};
    int channels{0};

    /// Samples per encoded frame. The muxer warns without it, because it cannot
    /// otherwise describe the track's timing to a player that asks.
    int frameSize{0};

    std::span<const std::uint8_t> extradata;
};

/// Writes an MP4.
///
/// Timestamps are given in microseconds and converted once, on the way in. Each is
/// converted from its own absolute value rather than by accumulating intervals, so the
/// error stays bounded instead of growing along the file, and rounding is to nearest so
/// it does not lean one way (SPEC 8.2).
///
/// The file is written to a temporary name and moved into place by `finish`. A run that
/// fails or is interrupted leaves no file at the final path, so a partial result can
/// never be mistaken for a complete one.
class Writer
{
 public:
    Writer(Writer&&) noexcept;
    Writer& operator=(Writer&&) noexcept;
    ~Writer();

    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    /// Begin writing to `path`.
    /// Throws std::runtime_error naming the file if it cannot be created.
    static Writer create(const std::filesystem::path& path, const VideoStreamInfo& video,
                         const std::optional<AudioStreamInfo>& audio);

    /// Append an encoded video frame.
    void writeVideo(std::span<const std::uint8_t> data, std::int64_t timestampUs, bool keyFrame);

    /// Append an audio frame, copied rather than re-encoded.
    /// Does nothing if the file was created without an audio stream.
    void writeAudio(std::span<const std::uint8_t> data, std::int64_t timestampUs);

    /// Finish the file and move it into place.
    /// Throws std::runtime_error if it cannot be completed.
    void finish();

 private:
    Writer();

    struct State;
    std::unique_ptr<State> state_;
};

} // namespace ggo::pipeline
