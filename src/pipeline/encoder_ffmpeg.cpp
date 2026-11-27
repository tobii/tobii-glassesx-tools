#include "pipeline/encoder_ffmpeg.hpp"

#include "pipeline/h264.hpp"
#include "pipeline/process.hpp"

#include <array>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace ggo::pipeline
{
namespace
{

/// The encoders worth asking for, best first.
///
/// Software before hardware: a hardware encoder is quicker, but its output varies with
/// the machine's graphics driver, and nothing here is waiting on speed.
/// libopenh264 is here because distributions that leave out x264 on patent grounds
/// provide H.264 encoding through it instead, and without it this backend would report
/// nothing usable on a machine whose ffmpeg can encode perfectly well.
constexpr std::array<const char*, 5> kPreferred{"libx264", "libopenh264", "h264_vaapi", "h264_qsv", "h264_nvenc"};

/// The encoder this machine's FFmpeg can offer, or empty if it can offer none.
const std::string& chosenEncoder()
{
    static const std::string chosen{[]() -> std::string
                                    {
                                        const auto listed = runAndCapture("ffmpeg", {"-hide_banner", "-encoders"});
                                        if (!listed.has_value())
                                        {
                                            return {};
                                        }

                                        for (const char* candidate : kPreferred)
                                        {
                                            if (listed->find(std::string{" "} + candidate + " ") != std::string::npos)
                                            {
                                                return candidate;
                                            }
                                        }
                                        return {};
                                    }()};
    return chosen;
}

/// Encodes by running the machine's own FFmpeg as a separate program.
///
/// A separate program rather than a loaded library: this one already carries its own
/// copy of those libraries, and a second copy in the same process would be two sets of
/// the same names with no way to say which is meant.
class FfmpegToolEncoder final : public Encoder
{
 public:
    explicit FfmpegToolEncoder(const EncoderSettings& settings) : width_{settings.width}, height_{settings.height}
    {
        const std::string size{std::to_string(settings.width) + "x" + std::to_string(settings.height)};
        const std::string rate{std::to_string(settings.bitsPerSecond)};
        const std::string fps{std::to_string(settings.frameRate)};

        std::vector<std::string> arguments{"-hide_banner", "-nostdin", "-loglevel", "error", "-f", "rawvideo",
                                           "-pix_fmt", "yuv420p", "-s", size, "-r", fps, "-i", "-", "-an", "-c:v",
                                           chosenEncoder(),
                                           // One frame in, one frame out, in the order given: without
                                           // this the program may reorder, and the frame a timestamp
                                           // belongs to would stop being obvious.
                                           "-bf", "0", "-b:v", rate};

        // Only the spacing, and only through -g: that one is understood by every
        // encoder this backend might have picked. The finer key frame controls are
        // private to x264, and naming one would fail outright on a machine whose
        // ffmpeg offered a hardware encoder instead.
        if (settings.keyFrameInterval > 0)
        {
            arguments.emplace_back("-g");
            arguments.emplace_back(std::to_string(settings.keyFrameInterval));
        }

        arguments.emplace_back("-f");
        arguments.emplace_back("h264");
        arguments.emplace_back("-");

        process_ = std::make_unique<Subprocess>("ffmpeg", arguments);

        if (!process_->started())
        {
            throw std::runtime_error{"cannot run ffmpeg"};
        }

        // Output has to be taken while frames are being written. A frame is several
        // megabytes and a pipe holds far less, so a program left unread stops reading,
        // and both sides would then wait on each other forever.
        reader_ = std::thread(
            [this]
            {
                std::vector<std::uint8_t> chunk;
                while (true)
                {
                    chunk.clear();
                    if (!process_->readSome(chunk))
                    {
                        break;
                    }
                    const std::lock_guard<std::mutex> lock{mutex_};
                    stream_.insert(stream_.end(), chunk.begin(), chunk.end());
                }
            });
    }

    ~FfmpegToolEncoder() override
    {
        if (process_ != nullptr)
        {
            process_->closeInput();
        }
        if (reader_.joinable())
        {
            reader_.join();
        }
        if (process_ != nullptr)
        {
            process_->wait();
        }
    }

    FfmpegToolEncoder(const FfmpegToolEncoder&) = delete;
    FfmpegToolEncoder& operator=(const FfmpegToolEncoder&) = delete;
    FfmpegToolEncoder(FfmpegToolEncoder&&) = delete;
    FfmpegToolEncoder& operator=(FfmpegToolEncoder&&) = delete;

    [[nodiscard]] std::span<const std::uint8_t> configuration() const override { return configuration_; }

    void encode(const FrameView& frame, std::int64_t timestampUs,
                const std::function<void(const EncodedFrame&)>& onEncoded) override
    {
        if (frame.format != PixelFormat::Yuv420p)
        {
            throw std::runtime_error{"cannot encode this frame: unsupported pixel layout"};
        }

        // Written row by row: the frame's rows are padded to a stride, and a raw stream
        // has no padding.
        writePlane(frame.luma, frame.lumaStride, width_, height_);
        writePlane(frame.chromaBlue, frame.chromaBlueStride, width_ / 2, height_ / 2);
        writePlane(frame.chromaRed, frame.chromaRedStride, width_ / 2, height_ / 2);

        pending_.push_back(timestampUs);
        deliver(false, onEncoded);
    }

    void flush(const std::function<void(const EncodedFrame&)>& onEncoded) override
    {
        process_->closeInput();
        if (reader_.joinable())
        {
            reader_.join();
        }
        deliver(true, onEncoded);
    }

 private:
    void writePlane(const std::uint8_t* plane, int stride, int width, int height)
    {
        for (int row{0}; row < height; ++row)
        {
            process_->write(std::span<const std::uint8_t>{plane + (static_cast<std::ptrdiff_t>(row) * stride),
                                                          static_cast<std::size_t>(width)});
        }
    }

    /// Hand over whatever complete frames have come back.
    ///
    /// One frame in gives one frame out and in order, so each is paired with the
    /// timestamp of the frame that produced it.
    void deliver(bool everything, const std::function<void(const EncodedFrame&)>& onEncoded)
    {
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            carry_.insert(carry_.end(), stream_.begin(), stream_.end());
            stream_.clear();
        }

        while (!pending_.empty())
        {
            const std::optional<std::size_t> end{frameEnd(everything)};
            if (!end.has_value())
            {
                break;
            }

            const h264::Repacked repacked{h264::repack(std::span<const std::uint8_t>{carry_.data(), *end})};
            carry_.erase(carry_.begin(), carry_.begin() + static_cast<std::ptrdiff_t>(*end));

            if (!repacked.sps.empty())
            {
                sps_ = repacked.sps;
            }
            if (!repacked.pps.empty())
            {
                pps_ = repacked.pps;
            }
            if (configuration_.empty())
            {
                configuration_ = h264::configurationRecord(sps_, pps_);
            }

            // A stretch carrying only parameter sets is not a frame, and must not
            // consume the timestamp of the frame that follows it.
            if (repacked.data.empty())
            {
                continue;
            }

            const std::int64_t timestampUs{pending_.front()};
            pending_.erase(pending_.begin());
            onEncoded(EncodedFrame{repacked.data, timestampUs, repacked.keyFrame});
        }
    }

    /// Where the first complete frame in the buffer ends.
    ///
    /// A frame is finished when the next one starts, which is at the first parameter set
    /// or slice after a slice has been seen.
    [[nodiscard]] std::optional<std::size_t> frameEnd(bool everything) const
    {
        bool sawSlice{false};
        std::size_t i{0};

        while (i + 4 < carry_.size())
        {
            const std::size_t prefix{h264::startCodeLength(carry_.data() + i, carry_.size() - i)};
            if (prefix == 0)
            {
                ++i;
                continue;
            }

            const std::uint8_t type{static_cast<std::uint8_t>(carry_[i + prefix] & h264::kTypeMask)};

            if (sawSlice &&
                (type == h264::kSps || type == h264::kPps || type == h264::kSlice || type == h264::kIdrSlice))
            {
                return i;
            }

            if (type == h264::kSlice || type == h264::kIdrSlice)
            {
                sawSlice = true;
            }

            // Past the whole start code, not one byte into it: a four-byte code also
            // reads as a three-byte one from its second byte, and examining the same
            // unit twice would end a frame inside its own start code.
            i += prefix;
        }

        if (everything && sawSlice)
        {
            return carry_.size();
        }
        return std::nullopt;
    }

    int width_{0};
    int height_{0};
    std::unique_ptr<Subprocess> process_;
    std::thread reader_;
    std::mutex mutex_;
    std::vector<std::uint8_t> stream_;  ///< Filled by the reader, taken under the lock.
    std::vector<std::uint8_t> carry_;   ///< What has been taken but not yet split up.
    std::vector<std::int64_t> pending_; ///< Timestamps of frames not yet handed back.
    std::vector<std::uint8_t> sps_;
    std::vector<std::uint8_t> pps_;
    std::vector<std::uint8_t> configuration_;
};

} // namespace

bool ffmpegToolUsable()
{
    return !chosenEncoder().empty();
}

std::unique_ptr<Encoder> makeFfmpegToolEncoder(const EncoderSettings& settings)
{
    return std::make_unique<FfmpegToolEncoder>(settings);
}

std::string ffmpegToolAdvice()
{
    if (ffmpegToolUsable())
    {
        return {};
    }

#if defined(_WIN32)
    // Said plainly rather than reporting a search that never happened: running a helper
    // program is not implemented here, so nothing was looked for.
    return "Running the machine's own ffmpeg is not implemented on Windows. The operating system's\n"
           "own encoder is the intended answer there.";
#else
    if (!runAndCapture("ffmpeg", {"-hide_banner", "-version"}).has_value())
    {
        return "No ffmpeg program was found on the executable search path. To encode on this machine,\n"
               "install one that carries an H.264 encoder, for example from the distribution's packages.";
    }

    return "An ffmpeg program was found, but it offers no H.264 encoder. Some builds are made without\n"
           "one; install a build that carries libx264, or one with hardware encoding.";
#endif
}

} // namespace ggo::pipeline
