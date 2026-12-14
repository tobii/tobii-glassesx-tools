#include "pipeline/decoder_ffmpeg.hpp"

#include "pipeline/h264.hpp"
#include "pipeline/process.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <pthread.h>
#include <signal.h>
#endif

namespace ggo::pipeline
{
namespace
{

/// What this machine's ffmpeg program can do, asked once.
struct ToolAbilities
{
    bool decodesH264{false};

    /// Whether it knows -fps_mode. Newer versions renamed -vsync to it; older ones, still
    /// what some long-term distributions ship, know only -vsync.
    bool knowsFpsMode{false};
};

const ToolAbilities& abilities()
{
    static const ToolAbilities found{[]
                                     {
                                         ToolAbilities result;
                                         const auto decoders = runAndCapture("ffmpeg", {"-hide_banner", "-decoders"});
                                         if (!decoders.has_value())
                                         {
                                             return result;
                                         }
                                         result.decodesH264 = decoders->find(" h264 ") != std::string::npos;

                                         const auto help = runAndCapture("ffmpeg", {"-hide_banner", "-h", "full"});
                                         result.knowsFpsMode =
                                             help.has_value() && help->find("-fps_mode") != std::string::npos;
                                         return result;
                                     }()};
    return found;
}

/// Decodes by running the machine's own FFmpeg as a separate program.
///
/// A separate program rather than a loaded library, for the reason given in
/// encoder_ffmpeg.cpp. Samples go in as a raw H.264 stream and pictures come back as raw
/// planar frames, both through pipes.
///
/// Two threads keep the pipes moving. A writer feeds samples from a queue, so that
/// handing over a sample never waits on the program; a reader collects pictures, and
/// stops collecting once a few are waiting. Without that limit the program decodes far
/// ahead of compositing and encoding, which are slower, and the pictures nobody has
/// asked for yet pile up by the gigabyte. With the limit, the program waits for the
/// reader, the writer waits for the program, and a few compressed samples queue up
/// behind it. The sample queue is limited too, or the caller would read a whole
/// recording into it while the first pictures were still on their way.
class FfmpegToolDecoder final : public Decoder
{
 public:
    explicit FfmpegToolDecoder(const DecoderSettings& settings) : width_{settings.width}, height_{settings.height}
    {
        const std::optional<h264::Configuration> configuration{h264::parseConfigurationRecord(settings.configuration)};
        if (!configuration.has_value())
        {
            throw std::runtime_error{"cannot decode this video: its H.264 configuration cannot be read"};
        }
        configuration_ = *configuration;

        if (width_ <= 0 || height_ <= 0)
        {
            throw std::runtime_error{"cannot decode this video: its picture size is not known"};
        }

        chromaWidth_ = (width_ + 1) / 2;
        chromaHeight_ = (height_ + 1) / 2;
        lumaBytes_ = static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_);
        chromaBytes_ = static_cast<std::size_t>(chromaWidth_) * static_cast<std::size_t>(chromaHeight_);
        frameBytes_ = lumaBytes_ + (2 * chromaBytes_);

        // Every picture decoded is written out once, in presentation order, with nothing
        // dropped and nothing repeated. A raw stream carries no timestamps, so the
        // program would otherwise invent a frame rate and could duplicate or drop
        // pictures to hold it, and the count the caller relies on would be wrong.
        const char* const passthrough{abilities().knowsFpsMode ? "-fps_mode" : "-vsync"};

        // A raw stream also leaves behind what the container said about how far pictures
        // are reordered. When the stream's own parameter sets do not say it either, the
        // decoder would otherwise guess low, find out partway through, and drop or
        // misorder the pictures it had already let out. Strict compliance makes it
        // allow for the most the stream's level permits from the first picture.
        std::vector<std::string> arguments{"-hide_banner", "-nostdin", "-loglevel", "error"};
        arguments.insert(arguments.end(), {"-strict", "strict", "-f", "h264", "-i", "-", "-map", "0:v:0"});
        arguments.insert(arguments.end(), {passthrough, "passthrough", "-f", "rawvideo", "-pix_fmt", "yuv420p", "-"});

        process_ = std::make_unique<Subprocess>("ffmpeg", arguments);

        if (!process_->started())
        {
            throw std::runtime_error{"cannot run ffmpeg"};
        }

        writer_ = std::thread([this] { writeSamples(); });
        reader_ = std::thread([this] { readPictures(); });
    }

    ~FfmpegToolDecoder() override
    {
        // Stopped early, a clip has no use for the pictures still to come, and the
        // program would otherwise go on decoding everything already given to it.
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            discard_ = true;
            samples_.clear();
            inputClosed_ = true;
        }
        changed_.notify_all();
        if (!finished_)
        {
            process_->stop();
        }
        finish();
    }

    FfmpegToolDecoder(const FfmpegToolDecoder&) = delete;
    FfmpegToolDecoder& operator=(const FfmpegToolDecoder&) = delete;
    FfmpegToolDecoder(FfmpegToolDecoder&&) = delete;
    FfmpegToolDecoder& operator=(FfmpegToolDecoder&&) = delete;

    void decode(const CompressedFrame& frame, const std::function<bool(FrameView&)>& onFrame) override
    {
        std::vector<std::uint8_t> input;

        // The parameter sets live in the container's configuration rather than in the
        // samples, and a raw stream has nowhere else to carry them. They go in front of
        // the first sample and in front of every key frame, which is where a decoder
        // reading a raw stream would look for them.
        if ((!wroteParameterSets_ || frame.keyFrame) &&
            !h264::carriesParameterSets(frame.data, configuration_.lengthSize))
        {
            h264::appendParameterSets(input, configuration_);
        }
        wroteParameterSets_ = true;

        if (!h264::appendAnnexB(input, frame.data, configuration_.lengthSize))
        {
            throw std::runtime_error{"cannot decode this video: a sample is cut short"};
        }

        // Room in the queue first. Pictures are handed over while waiting for it: the
        // program may be waiting for one to be taken before it reads any further.
        while (!stopped_)
        {
            {
                std::unique_lock<std::mutex> lock{mutex_};
                changed_.wait(lock,
                              [this] {
                                  return samples_.size() < kWaitingSamples || !pictures_.empty() ||
                                         !writeFailure_.empty() || outputEnded_;
                              });
                if (!writeFailure_.empty())
                {
                    throw std::runtime_error{writeFailure_};
                }
                if (samples_.size() < kWaitingSamples)
                {
                    samples_.push_back(std::move(input));
                    break;
                }
                if (pictures_.empty() && outputEnded_)
                {
                    // Its output ended while it still had samples to read, so it has
                    // stopped part way: no more pictures are coming.
                    throw std::runtime_error{"ffmpeg stopped decoding this video part way through"};
                }
            }
            deliverOne(onFrame, false);
        }
        changed_.notify_all();

        // Whatever else is ready, without waiting for more: the next sample may be what
        // the program needs before it can finish another picture.
        while (!stopped_ && deliverOne(onFrame, false))
        {
        }
    }

    void flush(const std::function<bool(FrameView&)>& onFrame) override
    {
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            inputClosed_ = true;
        }
        changed_.notify_all();

        while (!stopped_ && deliverOne(onFrame, true))
        {
        }

        if (stopped_)
        {
            // The caller has all it wants; the rest is not worth waiting for. The
            // destructor ends the program.
            return;
        }

        finish();

        if (!writeFailure_.empty())
        {
            throw std::runtime_error{writeFailure_};
        }
        if (exitStatus_ != 0)
        {
            throw std::runtime_error{"ffmpeg could not decode this video"};
        }
    }

 private:
    /// How many decoded pictures may wait to be handed over. Enough to keep the program
    /// busy while one is being composited and encoded, and no more.
    static constexpr std::size_t kWaitingPictures{4};

    /// How many samples may wait to be written. The program reads ahead of its own
    /// accord, by several megabytes while it works out what the stream is, so this
    /// only has to cover the moments it is busy.
    static constexpr std::size_t kWaitingSamples{8};

    void writeSamples()
    {
#if !defined(_WIN32)
        // Writing to a program that has ended raises a signal that ends this one too,
        // and the program is ended on purpose when a clip stops early. Held back for
        // this thread only, where it turns into the write failing instead, which is
        // handled below. The signal goes to the thread that wrote, so no other thread
        // is affected.
        sigset_t pipeSignal;
        sigemptyset(&pipeSignal);
        sigaddset(&pipeSignal, SIGPIPE);
        pthread_sigmask(SIG_BLOCK, &pipeSignal, nullptr);
#endif

        while (true)
        {
            std::vector<std::uint8_t> sample;
            {
                std::unique_lock<std::mutex> lock{mutex_};
                changed_.wait(lock, [this] { return !samples_.empty() || inputClosed_; });
                if (samples_.empty())
                {
                    break;
                }
                sample = std::move(samples_.front());
                samples_.pop_front();
            }

            // There is room in the queue now, which decode() may be waiting for.
            changed_.notify_all();

            try
            {
                process_->write(sample);
            }
            catch (const std::exception& error)
            {
                {
                    const std::lock_guard<std::mutex> lock{mutex_};
                    writeFailure_ = std::string{"ffmpeg stopped accepting the video: "} + error.what();
                }
                // decode() may be waiting for room that will now never come.
                changed_.notify_all();
                break;
            }
        }
        process_->closeInput();
    }

    void readPictures()
    {
        std::vector<std::uint8_t> chunk;
        std::vector<std::uint8_t> partial;

        while (true)
        {
            chunk.clear();
            if (!process_->readSome(chunk))
            {
                break;
            }

            std::size_t used{0};
            while (used < chunk.size())
            {
                // Read straight into a picture's own buffer, so a picture is copied once
                // on its way in and not again.
                if (partial.empty())
                {
                    std::unique_lock<std::mutex> lock{mutex_};
                    if (!spare_.empty())
                    {
                        partial = std::move(spare_.back());
                        spare_.pop_back();
                    }
                }
                const std::size_t filled{partialFilled_};
                partial.resize(frameBytes_);
                const std::size_t take{std::min(frameBytes_ - filled, chunk.size() - used)};
                std::memcpy(partial.data() + filled, chunk.data() + used, take);
                partialFilled_ += take;
                used += take;

                if (partialFilled_ < frameBytes_)
                {
                    continue;
                }
                partialFilled_ = 0;

                std::unique_lock<std::mutex> lock{mutex_};
                changed_.wait(lock, [this] { return pictures_.size() < kWaitingPictures || discard_; });
                if (discard_)
                {
                    spare_.push_back(std::move(partial));
                }
                else
                {
                    pictures_.push_back(std::move(partial));
                }
                partial.clear();
                lock.unlock();
                changed_.notify_all();
            }
        }

        {
            const std::lock_guard<std::mutex> lock{mutex_};
            outputEnded_ = true;
        }
        changed_.notify_all();
    }

    /// Hand over one picture. Waits for it when `wait` is set, until the output ends.
    /// False when there was none to hand over.
    bool deliverOne(const std::function<bool(FrameView&)>& onFrame, bool wait)
    {
        {
            std::unique_lock<std::mutex> lock{mutex_};
            if (wait)
            {
                changed_.wait(lock, [this] { return !pictures_.empty() || outputEnded_; });
            }
            if (pictures_.empty())
            {
                return false;
            }
            if (!current_.empty())
            {
                spare_.push_back(std::move(current_));
            }
            current_ = std::move(pictures_.front());
            pictures_.pop_front();
        }
        changed_.notify_all();

        FrameView view;
        view.width = width_;
        view.height = height_;
        view.format = PixelFormat::Yuv420p;
        view.luma = current_.data();
        view.chromaBlue = current_.data() + lumaBytes_;
        view.chromaRed = current_.data() + lumaBytes_ + chromaBytes_;
        view.lumaStride = width_;
        view.chromaBlueStride = chromaWidth_;
        view.chromaRedStride = chromaWidth_;
        if (!onFrame(view))
        {
            stopped_ = true;
        }
        return true;
    }

    /// Wait for both threads and for the program.
    void finish()
    {
        if (finished_)
        {
            return;
        }
        finished_ = true;
        if (writer_.joinable())
        {
            writer_.join();
        }
        if (reader_.joinable())
        {
            reader_.join();
        }
        exitStatus_ = process_->wait();
    }

    int width_{0};
    int height_{0};
    int chromaWidth_{0};
    int chromaHeight_{0};
    std::size_t lumaBytes_{0};
    std::size_t chromaBytes_{0};
    std::size_t frameBytes_{0};
    h264::Configuration configuration_;
    bool wroteParameterSets_{false};
    bool stopped_{false}; ///< The caller wants no more pictures.
    bool finished_{false};
    int exitStatus_{0};

    std::unique_ptr<Subprocess> process_;
    std::thread writer_;
    std::thread reader_;

    std::mutex mutex_;
    std::condition_variable changed_;
    // Everything below is shared and taken under the lock, except where noted.
    std::deque<std::vector<std::uint8_t>> samples_;  ///< Raw-stream samples not yet written.
    std::deque<std::vector<std::uint8_t>> pictures_; ///< Decoded pictures not yet handed over.
    std::vector<std::vector<std::uint8_t>> spare_;   ///< Picture buffers to reuse.
    bool inputClosed_{false};
    bool outputEnded_{false};
    bool discard_{false};
    std::string writeFailure_;

    std::size_t partialFilled_{0};      ///< The reader's own.
    std::vector<std::uint8_t> current_; ///< The picture being handed over; the caller's own.
};

} // namespace

bool ffmpegToolDecoderUsable()
{
#if defined(_WIN32)
    // Running a helper program is not implemented on Windows.
    return false;
#else
    return abilities().decodesH264;
#endif
}

std::unique_ptr<Decoder> makeFfmpegToolDecoder(const DecoderSettings& settings)
{
    return std::make_unique<FfmpegToolDecoder>(settings);
}

std::string ffmpegToolDecoderAdvice()
{
    if (ffmpegToolDecoderUsable())
    {
        return {};
    }

#if defined(_WIN32)
    return "Running the machine's own ffmpeg is not implemented on Windows. The operating system's\n"
           "own decoder is the intended answer there.";
#else
    if (!runAndCapture("ffmpeg", {"-hide_banner", "-version"}).has_value())
    {
        return "No ffmpeg program was found on the executable search path. To decode on this machine,\n"
               "install one that carries an H.264 decoder, for example from the distribution's packages.";
    }

    return "An ffmpeg program was found, but it offers no H.264 decoder. Install a build that\n"
           "carries one, for example from the distribution's packages.";
#endif
}

} // namespace ggo::pipeline
