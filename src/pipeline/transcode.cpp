#include "pipeline/transcode.hpp"

#include "gaze/selector.hpp"
#include "pipeline/composite.hpp"
#include "pipeline/encoder.hpp"
#include "pipeline/source.hpp"
#include "pipeline/writer.hpp"
#include "recording/recording.hpp"
#include "timeline/timeline.hpp"

extern "C"
{
#include <libavutil/log.h>
}

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace ggo::pipeline
{
namespace
{

constexpr double kMicrosecondsPerSecond{1000000.0};

/// A clip's bounds carry into its file name, so several clips of one recording do not
/// collide. Trailing zeroes are trimmed so ordinary values stay readable.
std::string formatSeconds(double seconds)
{
    std::ostringstream text;
    text.setf(std::ios::fixed);
    text.precision(3);
    text << seconds;

    std::string result{text.str()};
    while (result.size() > 1 && result.back() == '0')
    {
        result.pop_back();
    }
    if (!result.empty() && result.back() == '.')
    {
        result.pop_back();
    }

    std::replace(result.begin(), result.end(), '.', 'p');
    return result;
}

/// The rate to encode at when the caller has not chosen one.
///
/// The recording's average rate, for the encoders' rate control. Measured across the
/// whole file rather than from one interval, since the intervals vary. Frame timing
/// still comes from the timestamps themselves; this only tells an encoder roughly how
/// much video a second holds.
double nominalRate(const timeline::FrameTimes& times)
{
    constexpr double kFallback{30.0};

    if (times.frameCount() < 2)
    {
        return kFallback;
    }

    const std::int64_t spanUs{times.relativeUs(times.frameCount() - 1) - times.relativeUs(0)};
    if (spanUs <= 0)
    {
        return kFallback;
    }

    // Intervals, not frames: ten frames span nine intervals, and dividing by ten would
    // understate the rate.
    return static_cast<double>(times.frameCount() - 1) * kMicrosecondsPerSecond / static_cast<double>(spanUs);
}

/// Aimed above the source's own rate rather than at it: the recording has already been
/// through one encoder, and a second one has to spend bits describing the first one's
/// artifacts as well as the picture. Encoding at the source's own rate therefore loses
/// quality rather than holding it.
///
/// The margin is 1.5. Measured across two recordings, one at 4.8 Mbit/s and one at
/// 11.7 Mbit/s, that lands the re-encode at 0.976 and 0.985 SSIM against its own
/// source, where 1.0 would be an identical picture. A third more bits again gains under
/// 0.01 and double the bits under 0.015, so the margin is where the returns flatten
/// rather than a round number.
int rateForSource(const VideoInfo& info, bool matchSize)
{
    constexpr double kHeadroom{1.5};
    constexpr int kFloor{2'000'000};

    if (info.videoBitsPerSecond <= 0)
    {
        // Nothing was measured, so there is nothing to aim at and nothing to match.
        return kFloor;
    }

    if (matchSize)
    {
        // The margin given up on purpose. No floor either: a floor here would raise the
        // rate above the recording's own on a recording that sits below it, which is the
        // one thing this was asked not to do.
        return info.videoBitsPerSecond;
    }

    return std::max(kFloor, static_cast<int>(static_cast<double>(info.videoBitsPerSecond) * kHeadroom));
}

} // namespace

namespace
{

/// The file name this recording's output is given.
std::string outputFileName(const TranscodeRequest& request)
{
    std::string name{std::filesystem::path{request.recording}.filename().string()};
    name += "-gaze-overlay";

    if (request.startSeconds.has_value() || request.stopSeconds.has_value())
    {
        name += "-" + formatSeconds(request.startSeconds.value_or(0.0));
        name += "-" + (request.stopSeconds.has_value() ? formatSeconds(*request.stopSeconds) : std::string{"end"});
    }

    name += ".mp4";
    return name;
}

/// Whether a path means a directory to write into rather than a file to write.
///
/// It is one if it already is, if it was written with a trailing separator, or if it
/// carries no extension and does not yet exist. That last case is what someone means by
/// naming a place to put things -- taken as a file name it silently produces a file with
/// no extension, which is never what was wanted.
bool namesADirectory(const std::filesystem::path& path)
{
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec))
    {
        return true;
    }

    if (!path.has_filename())
    {
        return true;
    }

    return path.extension().empty() && !std::filesystem::exists(path, ec);
}

} // namespace

std::filesystem::path defaultOutputPath(const TranscodeRequest& request)
{
    // Beside the recording, never inside it: a recording is input and must not
    // accumulate output.
    if (request.output.empty())
    {
        return std::filesystem::path{request.recording}.parent_path() / outputFileName(request);
    }

    // A directory is a reasonable thing to ask for and means "put it in here". Taken
    // verbatim it would name a hidden file inside a directory nobody meant to create.
    if (namesADirectory(request.output))
    {
        return request.output / outputFileName(request);
    }

    return request.output;
}

void quietLibraryLogging()
{
    av_log_set_level(AV_LOG_ERROR);
}

TranscodeResult transcode(const TranscodeRequest& request)
{
    if (request.startSeconds.has_value() && request.stopSeconds.has_value() &&
        *request.startSeconds >= *request.stopSeconds)
    {
        throw std::runtime_error{"the clip start is not before its stop"};
    }

    const recording::Recording recording{recording::Recording::open(request.recording)};
    VideoSource source{VideoSource::open(recording.video())};

    const std::int64_t origin{timeline::originOf(recording.events())};
    const timeline::FrameTimes times{timeline::FrameTimes::from(origin, source.samplePositionsUs(),
                                                                timeline::reportsDroppedFrames(recording.events()))};

    if (times.frameCount() == 0)
    {
        throw std::runtime_error{"the recording's video has no frames"};
    }

    const gaze::Selector selector{recording.gaze()};

    // Clip bounds are positions in this recording, held in microseconds. The interval is
    // half-open so that abutting clips neither repeat nor drop a frame.
    const std::int64_t startUs{request.startSeconds.has_value()
                                   ? static_cast<std::int64_t>(*request.startSeconds * kMicrosecondsPerSecond)
                                   : std::numeric_limits<std::int64_t>::min()};
    const std::int64_t stopUs{request.stopSeconds.has_value()
                                  ? static_cast<std::int64_t>(*request.stopSeconds * kMicrosecondsPerSecond)
                                  : std::numeric_limits<std::int64_t>::max()};

    const std::int64_t lastPositionUs{times.relativeUs(times.frameCount() - 1)};
    if (request.startSeconds.has_value() && startUs > lastPositionUs)
    {
        throw std::runtime_error{"the clip starts after the recording ends"};
    }

    // What progress is measured against: the frames this request will cover, which is not
    // the whole recording when a clip was asked for. Counted here so the figure is right
    // from the first frame rather than settling as the work goes on.
    std::size_t framesHandled{0};
    std::size_t framesExpected{0};
    for (std::size_t index{0}; index < times.frameCount(); ++index)
    {
        const std::int64_t positionUs{times.relativeUs(index)};
        if (positionUs >= startUs && positionUs < stopUs)
        {
            ++framesExpected;
        }
    }

    const std::filesystem::path output{defaultOutputPath(request)};

    std::error_code ec;
    if (!request.overwrite && std::filesystem::exists(output, ec))
    {
        throw std::runtime_error{"output already exists: " + output.string()};
    }

    // Created rather than merely required. A path given as the output is a statement of
    // where the result should go, and refusing because the directory is not there yet
    // asks the reader to do something they have already said they want.
    const std::filesystem::path destination{output.parent_path()};
    if (!destination.empty())
    {
        std::error_code created;
        std::filesystem::create_directories(destination, created);

        // Checked before anything is decoded: discovering it after encoding part of a
        // recording wastes that work and reports the failure later than it is known.
        if (!std::filesystem::is_directory(destination, ec))
        {
            throw std::runtime_error{"cannot write " + output.string() + ": " + destination.string() +
                                     " is not a directory and could not be made one"};
        }
    }

    const VideoInfo& info{source.info()};
    const int rate{request.bitsPerSecond.value_or(rateForSource(info, request.matchSize))};
    const int keyFrameInterval{request.keyFrameInterval.value_or(info.keyFrameInterval)};

    std::unique_ptr<Encoder> encoder{makeEncoder(
        EncoderSettings{info.width, info.height, rate, nominalRate(times), keyFrameInterval}, request.encoder)};

    const marker::Image image{marker::render(request.marker)};

    struct Encoded
    {
        std::vector<std::uint8_t> data;
        std::int64_t timestampUs{0};
        bool keyFrame{false};
    };

    std::vector<Encoded> pending;
    std::optional<Writer> writer;
    std::optional<std::int64_t> clipOriginUs;
    TranscodeResult result;
    result.output = output;

    const auto emit = [&](const Encoded& one)
    {
        if (!writer.has_value())
        {
            // The codec's configuration only exists once something has been encoded, and
            // the container needs it before anything can be written.
            std::optional<AudioStreamInfo> audio;
            if (source.info().hasAudio)
            {
                audio = AudioStreamInfo{source.info().audioSampleRate, source.info().audioChannels,
                                        source.info().audioFrameSize, source.info().audioExtradata};
            }

            writer = Writer::create(
                output, VideoStreamInfo{source.info().width, source.info().height, encoder->configuration()}, audio);
        }

        writer->writeVideo(one.data, one.timestampUs - clipOriginUs.value_or(0), one.keyFrame);
        ++result.framesWritten;
    };

    source.decode(
        [&](const FrameView& frame)
        {
            const std::int64_t positionUs{times.relativeUs(frame.index)};
            if (positionUs < startUs)
            {
                return true;
            }
            if (positionUs >= stopUs)
            {
                return false; // Nothing later can be wanted either.
            }

            if (!clipOriginUs.has_value())
            {
                clipOriginUs = positionUs;
            }

            // Matched on the frame's time in the original recording, never on its place
            // in a trimmed output: taking it from the trimmed timeline would move every
            // marker by the clip's start offset.
            if (const auto at = selector.at(times.captureTimeUs(frame.index)))
            {
                composite(frame, image, marker::placeIn(request.marker, at->x, at->y, frame.width, frame.height));
                ++result.framesWithMarker;
            }

            encoder->encode(frame, positionUs,
                            [&](const EncodedFrame& encoded)
                            {
                                pending.push_back(
                                    Encoded{std::vector<std::uint8_t>{encoded.data.begin(), encoded.data.end()},
                                            encoded.timestampUs, encoded.keyFrame});
                            });

            for (const Encoded& one : pending)
            {
                emit(one);
            }
            pending.clear();

            // Frames handled rather than frames written: an encoder holds a few back, so
            // counting what has come out of it would report nothing for the first moments
            // and then race to catch up at the end.
            ++framesHandled;
            if (request.onProgress)
            {
                request.onProgress(framesHandled, framesExpected);
            }

            return true;
        });

    encoder->flush(
        [&](const EncodedFrame& encoded)
        {
            emit(Encoded{std::vector<std::uint8_t>{encoded.data.begin(), encoded.data.end()}, encoded.timestampUs,
                         encoded.keyFrame});
        });

    if (!writer.has_value())
    {
        throw std::runtime_error{"nothing was encoded from " + request.recording.string()};
    }

    // A frame the encoder lost leaves a jump in the picture, and an encoder that pairs
    // its output with times by counting would also put every later frame at the wrong
    // time. Neither could be told from the result, so the run is refused.
    if (result.framesWritten != framesHandled)
    {
        throw std::runtime_error{"the encoder returned " + std::to_string(result.framesWritten) + " frames for " +
                                 std::to_string(framesHandled) + " pictures"};
    }

    // Audio is copied, and cut at a frame boundary because it is not re-encoded. Taking
    // the frame at or after the clip origin keeps both tracks non-negative and in step,
    // at the cost of under one frame from the head.
    const std::int64_t clipOrigin{clipOriginUs.value_or(0)};
    for (const AudioPacket& audio : source.audioPackets())
    {
        if (audio.positionUs < clipOrigin || (request.stopSeconds.has_value() && audio.positionUs >= stopUs))
        {
            continue;
        }
        writer->writeAudio(audio.data, audio.positionUs - clipOrigin);
        ++result.audioFramesCopied;
    }

    writer->finish();
    return result;
}

} // namespace ggo::pipeline
