#include "pipeline/writer.hpp"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/mathematics.h>
}

#include <stdexcept>
#include <string>
#include <vector>

namespace ggo::pipeline
{
namespace
{

std::string describe(int error)
{
    char text[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(error, text, sizeof(text));
    return std::string{text};
}

struct PacketDeleter
{
    void operator()(AVPacket* packet) const { av_packet_free(&packet); }
};

constexpr AVRational kMicroseconds{1, 1000000};

/// Microsecond timing at the resolution the container keeps. Fine enough that the
/// rounding of SPEC 8.2 stays far inside the matching window, and a round number so
/// stored values remain legible when something has to be inspected by hand.
constexpr int kTimeScale{90000};

void setExtradata(AVCodecParameters& params, std::span<const std::uint8_t> extradata)
{
    if (extradata.empty())
    {
        return;
    }

    params.extradata = static_cast<std::uint8_t*>(av_mallocz(extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    if (params.extradata == nullptr)
    {
        throw std::runtime_error{"out of memory storing codec configuration"};
    }

    std::copy(extradata.begin(), extradata.end(), params.extradata);
    params.extradata_size = static_cast<int>(extradata.size());
}

} // namespace

struct Writer::State
{
    AVFormatContext* format{nullptr};
    AVStream* video{nullptr};
    AVStream* audio{nullptr};
    std::filesystem::path finalPath;
    std::filesystem::path temporaryPath;
    bool finished{false};
    std::int64_t previousVideoPts{-1};

    ~State()
    {
        if (format != nullptr)
        {
            if (format->pb != nullptr)
            {
                avio_closep(&format->pb);
            }
            avformat_free_context(format);
        }

        // An unfinished file is not a shorter result, it is a wrong one. Leave nothing
        // behind that could be taken for output.
        if (!finished && !temporaryPath.empty())
        {
            std::error_code ec;
            std::filesystem::remove(temporaryPath, ec);
        }
    }
};

Writer::Writer() : state_{std::make_unique<State>()} {}
Writer::Writer(Writer&&) noexcept = default;
Writer& Writer::operator=(Writer&&) noexcept = default;
Writer::~Writer() = default;

Writer Writer::create(const std::filesystem::path& path, const VideoStreamInfo& video,
                      const std::optional<AudioStreamInfo>& audio)
{
    Writer writer;
    writer.state_->finalPath = path;
    // A sibling of the real file, so it lands on the same filesystem and the move into
    // place is atomic. Named after it rather than by replacing its extension, which for
    // a path with no file name produced a hidden file.
    writer.state_->temporaryPath = path.parent_path() / (path.filename().string() + ".partial");

    AVFormatContext* format{nullptr};
    const int status{
        avformat_alloc_output_context2(&format, nullptr, "mp4", writer.state_->temporaryPath.string().c_str())};
    if (status < 0 || format == nullptr)
    {
        throw std::runtime_error{"cannot write MP4 to " + path.string() + ": " + describe(status)};
    }
    writer.state_->format = format;

    writer.state_->video = avformat_new_stream(format, nullptr);
    if (writer.state_->video == nullptr)
    {
        throw std::runtime_error{"cannot add a video stream to " + path.string()};
    }

    AVCodecParameters& videoParams{*writer.state_->video->codecpar};
    videoParams.codec_type = AVMEDIA_TYPE_VIDEO;
    videoParams.codec_id = AV_CODEC_ID_H264;
    videoParams.width = video.width;
    videoParams.height = video.height;
    setExtradata(videoParams, video.extradata);
    writer.state_->video->time_base = AVRational{1, kTimeScale};

    if (audio.has_value())
    {
        writer.state_->audio = avformat_new_stream(format, nullptr);
        if (writer.state_->audio == nullptr)
        {
            throw std::runtime_error{"cannot add an audio stream to " + path.string()};
        }

        AVCodecParameters& audioParams{*writer.state_->audio->codecpar};
        audioParams.codec_type = AVMEDIA_TYPE_AUDIO;
        audioParams.codec_id = AV_CODEC_ID_AAC;
        audioParams.sample_rate = audio->sampleRate;
        audioParams.frame_size = audio->frameSize;
        av_channel_layout_default(&audioParams.ch_layout, audio->channels);
        setExtradata(audioParams, audio->extradata);
        writer.state_->audio->time_base = AVRational{1, audio->sampleRate};
    }

    if (const int opened{avio_open(&format->pb, writer.state_->temporaryPath.string().c_str(), AVIO_FLAG_WRITE)};
        opened < 0)
    {
        // Named as the caller asked for it: the temporary is ours, and telling someone
        // their output failed by naming a file they never mentioned explains nothing.
        throw std::runtime_error{"cannot write " + path.string() + ": " + describe(opened)};
    }

    // The container's own clock, which edit lists are measured in. A track that does not
    // start at zero, as copied audio cut at a frame boundary does not, is placed by an edit
    // list, and at the muxer's default of a thousand ticks a second its start would be
    // rounded to a whole millisecond: 6.667 ms written as 6. The tracks' own resolution
    // keeps it within the tick SPEC 8.2 allows.
    AVDictionary* options{nullptr};
    av_dict_set_int(&options, "movie_timescale", kTimeScale, 0);
    const int wrote{avformat_write_header(format, &options)};
    av_dict_free(&options);
    if (wrote < 0)
    {
        throw std::runtime_error{"cannot start " + path.string() + ": " + describe(wrote)};
    }

    return writer;
}

void Writer::writeVideo(std::span<const std::uint8_t> data, std::int64_t timestampUs, bool keyFrame)
{
    std::unique_ptr<AVPacket, PacketDeleter> packet{av_packet_alloc()};
    if (packet == nullptr || av_new_packet(packet.get(), static_cast<int>(data.size())) < 0)
    {
        throw std::runtime_error{"out of memory writing a video frame"};
    }
    std::copy(data.begin(), data.end(), packet->data);

    // Converted from the absolute timestamp, not by adding up intervals: independent
    // conversion keeps the error at half a tick indefinitely, where accumulating
    // rounded intervals lets it grow along the file. Rounding to nearest keeps it from
    // leaning one way.
    packet->pts = av_rescale_q_rnd(timestampUs, kMicroseconds, state_->video->time_base,
                                   static_cast<AVRounding>(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX));
    packet->dts = packet->pts;
    packet->stream_index = state_->video->index;
    packet->flags = keyFrame ? AV_PKT_FLAG_KEY : 0;

    // How long the frame lasts. The muxer recovers this for every frame but the last from
    // the gap to the frame after it, and the last frame has no frame after it: left unset
    // it is stored as lasting no time at all, falls outside the track's duration, and
    // players discard it. The gap to the previous frame is the best estimate available at
    // the point the last frame is written, and is exact whenever the rate is steady.
    if (state_->previousVideoPts >= 0)
    {
        packet->duration = packet->pts - state_->previousVideoPts;
    }
    state_->previousVideoPts = packet->pts;

    if (const int status{av_interleaved_write_frame(state_->format, packet.get())}; status < 0)
    {
        throw std::runtime_error{"cannot write a video frame: " + describe(status)};
    }
}

void Writer::writeAudio(std::span<const std::uint8_t> data, std::int64_t timestampUs)
{
    if (state_->audio == nullptr)
    {
        return;
    }

    std::unique_ptr<AVPacket, PacketDeleter> packet{av_packet_alloc()};
    if (packet == nullptr || av_new_packet(packet.get(), static_cast<int>(data.size())) < 0)
    {
        throw std::runtime_error{"out of memory writing an audio frame"};
    }
    std::copy(data.begin(), data.end(), packet->data);

    packet->pts = av_rescale_q_rnd(timestampUs, kMicroseconds, state_->audio->time_base,
                                   static_cast<AVRounding>(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX));
    packet->dts = packet->pts;
    packet->stream_index = state_->audio->index;
    packet->flags = AV_PKT_FLAG_KEY;

    if (const int status{av_interleaved_write_frame(state_->format, packet.get())}; status < 0)
    {
        throw std::runtime_error{"cannot write an audio frame: " + describe(status)};
    }
}

void Writer::finish()
{
    if (state_->finished)
    {
        return;
    }

    if (const int status{av_write_trailer(state_->format)}; status < 0)
    {
        throw std::runtime_error{"cannot complete " + state_->finalPath.string() + ": " + describe(status)};
    }

    avio_closep(&state_->format->pb);

    std::error_code ec;
    std::filesystem::rename(state_->temporaryPath, state_->finalPath, ec);
    if (ec)
    {
        throw std::runtime_error{"cannot move the finished file into place at " + state_->finalPath.string() + ": " +
                                 ec.message()};
    }

    state_->finished = true;
}

} // namespace ggo::pipeline
