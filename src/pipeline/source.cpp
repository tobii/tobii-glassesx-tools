#include "pipeline/source.hpp"

#include "pipeline/aac.hpp"
#include "pipeline/decoder.hpp"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace ggo::pipeline
{
namespace
{

/// Turns an FFmpeg error code into something a person can act on.
std::string describe(int error)
{
    char text[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(error, text, sizeof(text));
    return std::string{text};
}

struct FormatContextDeleter
{
    void operator()(AVFormatContext* context) const { avformat_close_input(&context); }
};

struct PacketDeleter
{
    void operator()(AVPacket* packet) const { av_packet_free(&packet); }
};

constexpr AVRational kMicroseconds{1, 1000000};

} // namespace

struct VideoSource::State
{
    std::unique_ptr<AVFormatContext, FormatContextDeleter> format;
    int videoStream{-1};
    int audioStream{-1};
    VideoInfo info;
    std::vector<std::int64_t> positionsUs;
    std::vector<AudioPacket> audio;
    std::int64_t firstTimestamp{AV_NOPTS_VALUE};

    /// The video's H.264 configuration record, for the decoder.
    std::vector<std::uint8_t> videoConfiguration;
};

VideoSource::VideoSource() : state_{std::make_unique<State>()} {}
VideoSource::VideoSource(VideoSource&&) noexcept = default;
VideoSource& VideoSource::operator=(VideoSource&&) noexcept = default;
VideoSource::~VideoSource() = default;

VideoSource VideoSource::open(const std::filesystem::path& path)
{
    VideoSource source;

    AVFormatContext* format{nullptr};
    if (const int status{avformat_open_input(&format, path.string().c_str(), nullptr, nullptr)}; status < 0)
    {
        throw std::runtime_error{"cannot open video " + path.string() + ": " + describe(status)};
    }
    source.state_->format.reset(format);

    // This build of FFmpeg carries no decoder, so probing reads only what the container
    // declares. That is everything used here except the audio frame length, which is
    // read from the audio configuration below.
    if (const int status{avformat_find_stream_info(format, nullptr)}; status < 0)
    {
        throw std::runtime_error{"cannot read streams from " + path.string() + ": " + describe(status)};
    }

    for (unsigned i{0}; i < format->nb_streams; ++i)
    {
        const AVCodecParameters& codec{*format->streams[i]->codecpar};
        if (codec.codec_type == AVMEDIA_TYPE_VIDEO && source.state_->videoStream < 0)
        {
            if (codec.codec_id != AV_CODEC_ID_H264)
            {
                throw std::runtime_error{"the video in " + path.string() + " is not H.264, which is all this reads"};
            }
            source.state_->videoStream = static_cast<int>(i);
            source.state_->info.width = codec.width;
            source.state_->info.height = codec.height;
            if (codec.extradata_size > 0)
            {
                source.state_->videoConfiguration.assign(codec.extradata, codec.extradata + codec.extradata_size);
            }
        }
        else if (codec.codec_type == AVMEDIA_TYPE_AUDIO && source.state_->audioStream < 0)
        {
            source.state_->audioStream = static_cast<int>(i);
            source.state_->info.hasAudio = true;
            source.state_->info.audioSampleRate = codec.sample_rate;
            source.state_->info.audioChannels = codec.ch_layout.nb_channels;
            if (codec.extradata_size > 0)
            {
                source.state_->info.audioExtradata.assign(codec.extradata, codec.extradata + codec.extradata_size);
            }

            // FFmpeg learns the frame length by opening a decoder, and this build has
            // none, so it is read from the track's configuration instead. The
            // container's declared value is kept when there is one and the
            // configuration says nothing.
            source.state_->info.audioFrameSize = codec.frame_size;
            if (codec.codec_id == AV_CODEC_ID_AAC)
            {
                if (const auto size = aac::frameSize(source.state_->info.audioExtradata, codec.sample_rate))
                {
                    source.state_->info.audioFrameSize = *size;
                }
            }
        }
    }

    if (source.state_->videoStream < 0)
    {
        throw std::runtime_error{"no video stream in " + path.string()};
    }

    // Read the container's timeline without decoding, and take the audio while we are
    // here. Positions come from the file rather than from an assumed frame rate, because
    // the recorded interval is not the nominal one and that difference is real data.
    const AVStream& stream{*format->streams[source.state_->videoStream]};

    std::unique_ptr<AVPacket, PacketDeleter> packet{av_packet_alloc()};
    if (packet == nullptr)
    {
        throw std::runtime_error{"out of memory reading " + path.string()};
    }

    std::vector<AudioPacket> audio;

    // What the source's own encode was, taken while its packets are going past: the
    // default settings aim at it, and reading the file a second time to ask would be
    // reading it a second time for something already in hand.
    std::int64_t videoBytes{0};
    std::size_t keyFrames{0};
    std::size_t firstKeyFrame{0};
    std::size_t lastKeyFrame{0};

    while (av_read_frame(format, packet.get()) >= 0)
    {
        // An empty sample holds no picture, and decode() sends the decoder none for it,
        // so it takes no place on the timeline either. The two must count the same
        // samples: the decoder is told each one's place among these positions.
        if (packet->stream_index == source.state_->videoStream && packet->size > 0)
        {
            videoBytes += packet->size;
            if ((packet->flags & AV_PKT_FLAG_KEY) != 0)
            {
                const std::size_t index{source.state_->positionsUs.size()};
                if (keyFrames == 0)
                {
                    firstKeyFrame = index;
                }
                lastKeyFrame = index;
                ++keyFrames;
            }

            const std::int64_t timestamp{packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts};
            if (timestamp == AV_NOPTS_VALUE)
            {
                throw std::runtime_error{"a frame of the scene video in " + path.string() +
                                         " has no time, so it cannot be placed"};
            }
            if (source.state_->firstTimestamp == AV_NOPTS_VALUE)
            {
                source.state_->firstTimestamp = timestamp;
            }
            source.state_->positionsUs.push_back(
                av_rescale_q(timestamp - source.state_->firstTimestamp, stream.time_base, kMicroseconds));
        }
        else if (packet->stream_index == source.state_->audioStream && packet->pts != AV_NOPTS_VALUE)
        {
            audio.push_back(AudioPacket{
                std::vector<std::uint8_t>{packet->data, packet->data + packet->size},
                av_rescale_q(packet->pts, format->streams[source.state_->audioStream]->time_base, kMicroseconds)});
        }
        av_packet_unref(packet.get());
    }

    // Samples are stored in decoding order, which is not the order they are shown in
    // when a frame is predicted from one that follows it. Pictures come out of a
    // decoder in presentation order, so that is the order positions are kept in.
    std::sort(source.state_->positionsUs.begin(), source.state_->positionsUs.end());

    // Bytes over the span the frames cover. The span between first and last frame is
    // one interval short of the whole track, since the last frame is not followed by
    // anything, so it is scaled up by the one interval it is missing.
    const std::size_t frames{source.state_->positionsUs.size()};
    if (frames > 1)
    {
        const std::int64_t spanUs{source.state_->positionsUs.back() - source.state_->positionsUs.front()};
        if (spanUs > 0)
        {
            const double seconds{static_cast<double>(spanUs) / 1000000.0 * static_cast<double>(frames) /
                                 static_cast<double>(frames - 1)};
            source.state_->info.videoBitsPerSecond = static_cast<int>(static_cast<double>(videoBytes) * 8.0 / seconds);
        }
    }

    // Gaps between key frames, not frames per key frame: twenty-nine key frames in a
    // file of eight hundred and fifty frames sit twenty-eight gaps apart, and dividing
    // by the count instead would report a spacing the file does not have.
    if (keyFrames > 1 && lastKeyFrame > firstKeyFrame)
    {
        source.state_->info.keyFrameInterval = static_cast<int>(
            std::llround(static_cast<double>(lastKeyFrame - firstKeyFrame) / static_cast<double>(keyFrames - 1)));
    }

    // The video's first timestamp is only known once a video packet has been seen, so
    // audio is placed against it afterwards rather than guessed at as it arrives. Both
    // tracks then share one origin and stay in step when either is trimmed.
    if (source.state_->firstTimestamp != AV_NOPTS_VALUE)
    {
        const std::int64_t videoStartUs{av_rescale_q(source.state_->firstTimestamp, stream.time_base, kMicroseconds)};
        for (AudioPacket& one : audio)
        {
            one.positionUs -= videoStartUs;
        }
    }
    source.state_->audio = std::move(audio);

    if (const int status{av_seek_frame(format, source.state_->videoStream, 0, AVSEEK_FLAG_BACKWARD)}; status < 0)
    {
        throw std::runtime_error{"cannot rewind " + path.string() + ": " + describe(status)};
    }

    return source;
}

const VideoInfo& VideoSource::info() const
{
    return state_->info;
}

std::span<const std::int64_t> VideoSource::samplePositionsUs() const
{
    return state_->positionsUs;
}

std::span<const AudioPacket> VideoSource::audioPackets() const
{
    return state_->audio;
}

std::size_t VideoSource::decode(const std::function<bool(const FrameView&)>& onFrame)
{
    AVFormatContext* format{state_->format.get()};

    // The platform decodes. This program carries no decoder of its own: see decoder.hpp.
    const std::unique_ptr<Decoder> decoder{
        makeDecoder(DecoderSettings{state_->info.width, state_->info.height, state_->videoConfiguration})};

    std::unique_ptr<AVPacket, PacketDeleter> packet{av_packet_alloc()};
    if (packet == nullptr)
    {
        throw std::runtime_error{"out of memory decoding"};
    }

    std::size_t samples{0};
    std::size_t delivered{0};
    bool wantMore{true};

    // Pictures are paired with the container's timeline by counting, since a decoder
    // hands back pictures, not timestamps.
    const auto take = [&](FrameView& view)
    {
        if (!wantMore)
        {
            return false;
        }

        view.index = delivered;
        view.positionUs = delivered < state_->positionsUs.size() ? state_->positionsUs[delivered] : 0;
        ++delivered;
        wantMore = onFrame(view);
        return wantMore;
    };

    // Each sample's place in presentation order, found the way open() found its
    // position, among the same samples open() counted: those that are not empty, each
    // of which open() made sure has a time. Two samples at one position, which a
    // well-formed file does not have, take consecutive places rather than the same one.
    const AVRational timeBase{format->streams[state_->videoStream]->time_base};
    std::map<std::int64_t, std::size_t> seenAt;
    const auto presentationIndex = [&](const AVPacket& one) -> std::size_t
    {
        const std::int64_t timestamp{one.pts != AV_NOPTS_VALUE ? one.pts : one.dts};
        if (timestamp == AV_NOPTS_VALUE || state_->firstTimestamp == AV_NOPTS_VALUE)
        {
            return samples;
        }
        const std::int64_t positionUs{av_rescale_q(timestamp - state_->firstTimestamp, timeBase, kMicroseconds)};
        const auto first = std::lower_bound(state_->positionsUs.begin(), state_->positionsUs.end(), positionUs);
        return static_cast<std::size_t>(first - state_->positionsUs.begin()) + seenAt[positionUs]++;
    };

    while (wantMore && av_read_frame(format, packet.get()) >= 0)
    {
        if (packet->stream_index == state_->videoStream && packet->size > 0)
        {
            const std::size_t place{presentationIndex(*packet)};
            ++samples;
            try
            {
                decoder->decode(
                    CompressedFrame{std::span<const std::uint8_t>{packet->data, static_cast<std::size_t>(packet->size)},
                                    (packet->flags & AV_PKT_FLAG_KEY) != 0, place},
                    take);
            }
            catch (...)
            {
                av_packet_unref(packet.get());
                throw;
            }
        }
        av_packet_unref(packet.get());
    }

    if (wantMore)
    {
        decoder->flush(take);

        // A picture lost or repeated would put every later one at the wrong time, which
        // nobody looking at the result could attribute to the decoder. Refused instead.
        // Only a decode that ran to the end can be counted: a clip that stopped while
        // the last pictures were coming out has fewer, and rightly.
        if (wantMore && delivered != samples)
        {
            throw std::runtime_error{"the decoder returned " + std::to_string(delivered) + " pictures for " +
                                     std::to_string(samples) + " samples, so they cannot be matched to their times"};
        }
    }

    return delivered;
}

} // namespace ggo::pipeline
