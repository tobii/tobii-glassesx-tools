#include "pipeline/source.hpp"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

#include <cmath>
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

struct CodecContextDeleter
{
    void operator()(AVCodecContext* context) const { avcodec_free_context(&context); }
};

struct FrameDeleter
{
    void operator()(AVFrame* frame) const { av_frame_free(&frame); }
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

    if (const int status{avformat_find_stream_info(format, nullptr)}; status < 0)
    {
        throw std::runtime_error{"cannot read streams from " + path.string() + ": " + describe(status)};
    }

    for (unsigned i{0}; i < format->nb_streams; ++i)
    {
        const AVCodecParameters& codec{*format->streams[i]->codecpar};
        if (codec.codec_type == AVMEDIA_TYPE_VIDEO && source.state_->videoStream < 0)
        {
            source.state_->videoStream = static_cast<int>(i);
            source.state_->info.width = codec.width;
            source.state_->info.height = codec.height;
        }
        else if (codec.codec_type == AVMEDIA_TYPE_AUDIO && source.state_->audioStream < 0)
        {
            source.state_->audioStream = static_cast<int>(i);
            source.state_->info.hasAudio = true;
            source.state_->info.audioSampleRate = codec.sample_rate;
            source.state_->info.audioChannels = codec.ch_layout.nb_channels;
            source.state_->info.audioFrameSize = codec.frame_size;
            if (codec.extradata_size > 0)
            {
                source.state_->info.audioExtradata.assign(codec.extradata, codec.extradata + codec.extradata_size);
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
        if (packet->stream_index == source.state_->videoStream)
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
            if (timestamp != AV_NOPTS_VALUE)
            {
                if (source.state_->firstTimestamp == AV_NOPTS_VALUE)
                {
                    source.state_->firstTimestamp = timestamp;
                }
                source.state_->positionsUs.push_back(
                    av_rescale_q(timestamp - source.state_->firstTimestamp, stream.time_base, kMicroseconds));
            }
        }
        else if (packet->stream_index == source.state_->audioStream && packet->pts != AV_NOPTS_VALUE)
        {
            audio.push_back(AudioPacket{
                std::vector<std::uint8_t>{packet->data, packet->data + packet->size},
                av_rescale_q(packet->pts, format->streams[source.state_->audioStream]->time_base, kMicroseconds)});
        }
        av_packet_unref(packet.get());
    }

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
    AVStream& stream{*format->streams[state_->videoStream]};

    const AVCodec* codec{avcodec_find_decoder(stream.codecpar->codec_id)};
    if (codec == nullptr)
    {
        throw std::runtime_error{"no decoder for this video: the FFmpeg build lacks a component"};
    }

    std::unique_ptr<AVCodecContext, CodecContextDeleter> context{avcodec_alloc_context3(codec)};
    if (context == nullptr)
    {
        throw std::runtime_error{"out of memory preparing the decoder"};
    }

    if (const int status{avcodec_parameters_to_context(context.get(), stream.codecpar)}; status < 0)
    {
        throw std::runtime_error{"cannot configure the decoder: " + describe(status)};
    }

    if (const int status{avcodec_open2(context.get(), codec, nullptr)}; status < 0)
    {
        throw std::runtime_error{"cannot open the decoder: " + describe(status)};
    }

    std::unique_ptr<AVPacket, PacketDeleter> packet{av_packet_alloc()};
    std::unique_ptr<AVFrame, FrameDeleter> frame{av_frame_alloc()};
    if (packet == nullptr || frame == nullptr)
    {
        throw std::runtime_error{"out of memory decoding"};
    }

    std::size_t delivered{0};
    bool wantMore{true};

    // A decoder holds frames back in order to reorder them, so frames emerge in
    // presentation order but not one per packet. Take whatever is ready each time.
    const auto drain = [&]()
    {
        while (wantMore)
        {
            const int status{avcodec_receive_frame(context.get(), frame.get())};
            if (status == AVERROR(EAGAIN) || status == AVERROR_EOF)
            {
                return;
            }
            if (status < 0)
            {
                throw std::runtime_error{"cannot decode a frame: " + describe(status)};
            }

            // The decoder keeps this picture as a reference for the frames that follow,
            // so the buffer it hands over is shared with its own state. Writing into it,
            // which compositing does, would edit a reference picture and every later
            // frame predicted from it would inherit a ghost of the marker. Take a copy
            // first when the buffer is shared.
            if (const int writable{av_frame_make_writable(frame.get())}; writable < 0)
            {
                throw std::runtime_error{"cannot take a writable frame: " + describe(writable)};
            }

            const std::int64_t timestamp{frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp
                                                                                        : frame->pts};

            FrameView view;
            view.width = frame->width;
            view.height = frame->height;
            view.format = frame->format == AV_PIX_FMT_YUV420P ? PixelFormat::Yuv420p : PixelFormat::Unsupported;
            view.luma = frame->data[0];
            view.chromaBlue = frame->data[1];
            view.chromaRed = frame->data[2];
            view.lumaStride = frame->linesize[0];
            view.chromaBlueStride = frame->linesize[1];
            view.chromaRedStride = frame->linesize[2];
            view.positionUs = timestamp == AV_NOPTS_VALUE
                                  ? 0
                                  : av_rescale_q(timestamp - state_->firstTimestamp, stream.time_base, kMicroseconds);
            view.index = delivered;

            ++delivered;
            wantMore = onFrame(view);
            av_frame_unref(frame.get());
        }
    };

    while (wantMore && av_read_frame(format, packet.get()) >= 0)
    {
        if (packet->stream_index == state_->videoStream)
        {
            const int status{avcodec_send_packet(context.get(), packet.get())};
            if (status < 0)
            {
                av_packet_unref(packet.get());
                throw std::runtime_error{"decoder rejected a packet: " + describe(status)};
            }
            drain();
        }
        av_packet_unref(packet.get());
    }

    if (wantMore)
    {
        // Ask for the frames the decoder is still holding.
        avcodec_send_packet(context.get(), nullptr);
        drain();
    }

    return delivered;
}

} // namespace ggo::pipeline
