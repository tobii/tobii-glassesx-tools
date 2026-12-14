#pragma once

#include "pipeline/frame.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace ggo::pipeline
{

/// What a recording's scene video contains.
struct VideoInfo
{
    int width{0};
    int height{0};

    /// The video stream's own average rate, measured from its packet sizes. A file's
    /// size would stand in for this only if video were all a file held: it also carries
    /// the audio track and the container's own bookkeeping, neither of which is video.
    int videoBitsPerSecond{0};

    /// Frames from one key frame to the next in the source, averaged. Zero when the
    /// file holds too few key frames to tell. Following it leaves seeking in the output
    /// at least as fine-grained as it was in the input.
    int keyFrameInterval{0};

    /// Whether the file carries an audio track to be copied through.
    bool hasAudio{false};

    int audioSampleRate{0};
    int audioChannels{0};
    int audioFrameSize{0};

    /// The audio codec's own configuration, needed to describe the copied track.
    std::vector<std::uint8_t> audioExtradata;
};

/// One encoded audio frame, copied rather than re-encoded.
struct AudioPacket
{
    std::vector<std::uint8_t> data;

    /// Position in microseconds relative to the first video sample, so that audio and
    /// video are on one timeline and stay in step when either is trimmed.
    std::int64_t positionUs{0};
};

/// A recording's scene video, opened for reading.
///
/// This reports the container's own timeline without decoding anything: the sample
/// positions are what the file says, and turning them into capture times is the
/// timeline module's business, not this one's.
class VideoSource
{
 public:
    VideoSource(VideoSource&&) noexcept;
    VideoSource& operator=(VideoSource&&) noexcept;
    ~VideoSource();

    VideoSource(const VideoSource&) = delete;
    VideoSource& operator=(const VideoSource&) = delete;

    /// Open the video file at `path`.
    /// Throws std::runtime_error, naming the file, if it cannot be opened or holds no
    /// video stream.
    static VideoSource open(const std::filesystem::path& path);

    [[nodiscard]] const VideoInfo& info() const;

    /// Sample positions in microseconds, relative to the first sample, in presentation
    /// order. Pass these to the timeline module.
    [[nodiscard]] std::span<const std::int64_t> samplePositionsUs() const;

    /// The audio frames, in order.
    ///
    /// Read once when the file is opened rather than streamed: a recording's audio is a
    /// few hundred kilobytes, and holding it lets the writer interleave it with video
    /// that is produced later.
    [[nodiscard]] std::span<const AudioPacket> audioPackets() const;

    /// Decode every frame in order, handing each to `onFrame`.
    ///
    /// The view is valid only for the duration of the call: the next frame reuses the
    /// same buffers. Returning false from `onFrame` stops decoding, which is how a
    /// clip stops early rather than decoding a whole recording to discard most of it.
    ///
    /// Returns the number of frames handed over.
    std::size_t decode(const std::function<bool(const FrameView&)>& onFrame);

 private:
    VideoSource();

    struct State;
    std::unique_ptr<State> state_;
};

} // namespace ggo::pipeline
