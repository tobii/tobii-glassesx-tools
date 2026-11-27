#include "pipeline/encoder_mediafoundation.hpp"

#if !defined(_WIN32)

#include <cmath>
#include <memory>
#include <string>

namespace ggo::pipeline
{

bool mediaFoundationUsable()
{
    return false;
}

std::unique_ptr<Encoder> makeMediaFoundationEncoder(const EncoderSettings&)
{
    return nullptr;
}

std::string mediaFoundationAdvice()
{
    return {};
}

} // namespace ggo::pipeline

#else

#include "pipeline/h264.hpp"

#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace ggo::pipeline
{
namespace
{

/// Holds a reference for as long as it is in scope.
template <typename T>
class ComPtr
{
 public:
    ComPtr() = default;
    ~ComPtr() { reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : pointer_{other.pointer_} { other.pointer_ = nullptr; }

    ComPtr& operator=(ComPtr&& other) noexcept
    {
        if (this != &other)
        {
            reset();
            pointer_ = other.pointer_;
            other.pointer_ = nullptr;
        }
        return *this;
    }

    T** put()
    {
        reset();
        return &pointer_;
    }

    [[nodiscard]] T* get() const { return pointer_; }
    T* operator->() const { return pointer_; }
    explicit operator bool() const { return pointer_ != nullptr; }

    void reset()
    {
        if (pointer_ != nullptr)
        {
            pointer_->Release();
            pointer_ = nullptr;
        }
    }

 private:
    T* pointer_{nullptr};
};

/// Starts the media platform once and shuts it down when the program ends.
///
/// Started once rather than per encoder: it installs process-wide state, and starting
/// and stopping it repeatedly is a good way to find out which parts of it do not expect
/// that.
bool platformStarted()
{
    static const bool started{[]
                              {
                                  const HRESULT hr{MFStartup(MF_VERSION, MFSTARTUP_LITE)};
                                  return SUCCEEDED(hr);
                              }()};
    return started;
}

void requireOk(HRESULT hr, const char* what)
{
    if (FAILED(hr))
    {
        throw std::runtime_error{std::string{what} + " failed: 0x" +
                                 [hr]
                                 {
                                     char text[16]{};
                                     std::snprintf(text, sizeof(text), "%08lx", static_cast<unsigned long>(hr));
                                     return std::string{text};
                                 }()};
    }
}

/// Find the operating system's H.264 encoder, if it has one.
ComPtr<IMFTransform> createEncoderTransform()
{
    ComPtr<IMFTransform> transform;

    MFT_REGISTER_TYPE_INFO output{};
    output.guidMajorType = MFMediaType_Video;
    output.guidSubtype = MFVideoFormat_H264;

    IMFActivate** activates{nullptr};
    UINT32 count{0};

    const HRESULT hr{MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,
                               MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER, nullptr,
                               &output, &activates, &count)};

    if (FAILED(hr) || count == 0)
    {
        if (activates != nullptr)
        {
            CoTaskMemFree(activates);
        }
        return transform;
    }

    // The first is the platform's preferred one; the rest are released.
    const HRESULT activated{activates[0]->ActivateObject(IID_PPV_ARGS(transform.put()))};
    for (UINT32 i{0}; i < count; ++i)
    {
        activates[i]->Release();
    }
    CoTaskMemFree(activates);

    if (FAILED(activated))
    {
        transform.reset();
    }
    return transform;
}

/// Encodes using the operating system's own encoder.
class MediaFoundationEncoder final : public Encoder
{
 public:
    explicit MediaFoundationEncoder(const EncoderSettings& settings)
        : width_{settings.width}, height_{settings.height},
          nominalDuration_{static_cast<LONGLONG>(
              std::llround(kHundredNanosecondsPerSecond / (settings.frameRate > 0.0 ? settings.frameRate : 30.0)))}
    {
        if (!platformStarted())
        {
            throw std::runtime_error{"the media platform could not be started"};
        }

        transform_ = createEncoderTransform();
        if (!transform_)
        {
            throw std::runtime_error{"the operating system offers no H.264 encoder"};
        }

        // Frames must come back in the order they went in, because that is what pairs each
        // one with its timestamp. B-frames would come back reordered and every timestamp
        // would land on the wrong picture. Not every encoder offers the choice, and one
        // that does not is left as it is.
        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(transform_->GetAttributes(attributes.put())))
        {
            attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        }

        // Output before input: the encoder cannot describe what it will accept until it
        // knows what it is being asked to produce.
        ComPtr<IMFMediaType> outputType;
        requireOk(MFCreateMediaType(outputType.put()), "creating the output description");
        requireOk(outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "setting the output kind");
        requireOk(outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264), "setting the output format");
        requireOk(outputType->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(settings.bitsPerSecond)),
                  "setting the rate");
        requireOk(MFSetAttributeSize(outputType.get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width_),
                                     static_cast<UINT32>(height_)),
                  "setting the output size");
        requireOk(MFSetAttributeRatio(outputType.get(), MF_MT_FRAME_RATE,
                                      static_cast<UINT32>(settings.frameRate * 1000.0), 1000),
                  "setting the output rate");
        requireOk(outputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "setting the scan order");
        if (settings.keyFrameInterval > 0)
        {
            requireOk(outputType->SetUINT32(MF_MT_MAX_KEYFRAME_SPACING, static_cast<UINT32>(settings.keyFrameInterval)),
                      "setting the key frame spacing");
        }
        requireOk(transform_->SetOutputType(0, outputType.get(), 0), "agreeing the output format");

        // The operating system's encoder takes its chroma interleaved rather than in
        // separate planes, so frames are rearranged on the way in.
        ComPtr<IMFMediaType> inputType;
        requireOk(MFCreateMediaType(inputType.put()), "creating the input description");
        requireOk(inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "setting the input kind");
        requireOk(inputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12), "setting the input format");
        requireOk(MFSetAttributeSize(inputType.get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width_),
                                     static_cast<UINT32>(height_)),
                  "setting the input size");
        requireOk(MFSetAttributeRatio(inputType.get(), MF_MT_FRAME_RATE,
                                      static_cast<UINT32>(settings.frameRate * 1000.0), 1000),
                  "setting the input rate");
        requireOk(inputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive),
                  "setting the input scan order");
        requireOk(transform_->SetInputType(0, inputType.get(), 0), "agreeing the input format");

        requireOk(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), "starting the encoder");
        requireOk(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), "starting the stream");

        // The parameter sets are published on the agreed output format, not with the
        // frames, so they are taken from there.
        UINT32 headerSize{0};
        if (SUCCEEDED(outputType->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &headerSize)) && headerSize > 0)
        {
            std::vector<std::uint8_t> header(headerSize);
            if (SUCCEEDED(outputType->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), headerSize, &headerSize)))
            {
                const h264::Repacked sets{h264::repack(header)};
                configuration_ = h264::configurationRecord(sets.sps, sets.pps);
            }
        }
    }

    ~MediaFoundationEncoder() override
    {
        if (transform_)
        {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
    }

    MediaFoundationEncoder(const MediaFoundationEncoder&) = delete;
    MediaFoundationEncoder& operator=(const MediaFoundationEncoder&) = delete;
    MediaFoundationEncoder(MediaFoundationEncoder&&) = delete;
    MediaFoundationEncoder& operator=(MediaFoundationEncoder&&) = delete;

    [[nodiscard]] std::span<const std::uint8_t> configuration() const override { return configuration_; }

    void encode(const FrameView& frame, std::int64_t timestampUs,
                const std::function<void(const EncodedFrame&)>& onEncoded) override
    {
        if (frame.format != PixelFormat::Yuv420p)
        {
            throw std::runtime_error{"cannot encode this frame: unsupported pixel layout"};
        }

        ComPtr<IMFSample> sample;
        requireOk(MFCreateSample(sample.put()), "making a frame to encode");

        const DWORD lumaBytes{static_cast<DWORD>(width_) * static_cast<DWORD>(height_)};
        const DWORD chromaBytes{lumaBytes / 2};

        ComPtr<IMFMediaBuffer> buffer;
        requireOk(MFCreateMemoryBuffer(lumaBytes + chromaBytes, buffer.put()), "making a frame buffer");

        BYTE* target{nullptr};
        requireOk(buffer->Lock(&target, nullptr, nullptr), "taking a frame buffer");
        interleaveInto(target, frame);
        requireOk(buffer->Unlock(), "releasing a frame buffer");
        requireOk(buffer->SetCurrentLength(lumaBytes + chromaBytes), "sizing a frame buffer");

        requireOk(sample->AddBuffer(buffer.get()), "attaching a frame buffer");
        // A clock that is regular by construction, and not the recording's own. Rate control
        // checks each frame's time against the previous frame's time plus its length, and a
        // recording's timestamps do not land exactly on that grid: a gap of well under a
        // microsecond is enough for the encoder to decide a frame is missing and invent one
        // to fill the space, which puts every later frame's marker on the wrong picture. The
        // real timestamp never reaches the encoder. It waits in the queue and is attached to
        // the output when it comes back.
        requireOk(sample->SetSampleTime(frameIndex_ * nominalDuration_), "timing a frame");
        requireOk(sample->SetSampleDuration(nominalDuration_), "setting a frame's length");
        ++frameIndex_;

        // A refusal means the frame was not taken, and the encoder refuses whenever it is
        // holding output nobody has collected. So collect, then offer the same frame again.
        // Treating a refusal as delivery would drop the frame while leaving its timestamp
        // in the queue, which pairs every later frame with the wrong one.
        for (;;)
        {
            const HRESULT fed{transform_->ProcessInput(0, sample.get(), 0)};
            if (fed != MF_E_NOTACCEPTING)
            {
                requireOk(fed, "handing over a frame");
                break;
            }

            if (!drain(onEncoded))
            {
                throw std::runtime_error{"the encoder will neither accept a frame nor return one"};
            }
        }

        pending_.push_back(timestampUs);
        drain(onEncoded);
    }

    void flush(const std::function<void(const EncodedFrame&)>& onEncoded) override
    {
        transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        drain(onEncoded);
    }

 private:
    /// Copy planar chroma into the interleaved arrangement the encoder wants.
    void interleaveInto(BYTE* target, const FrameView& frame) const
    {
        for (int row{0}; row < height_; ++row)
        {
            std::memcpy(target + (static_cast<std::ptrdiff_t>(row) * width_),
                        frame.luma + (static_cast<std::ptrdiff_t>(row) * frame.lumaStride),
                        static_cast<std::size_t>(width_));
        }

        BYTE* chroma{target + (static_cast<std::ptrdiff_t>(width_) * height_)};
        for (int row{0}; row < height_ / 2; ++row)
        {
            const std::uint8_t* blue{frame.chromaBlue + (static_cast<std::ptrdiff_t>(row) * frame.chromaBlueStride)};
            const std::uint8_t* red{frame.chromaRed + (static_cast<std::ptrdiff_t>(row) * frame.chromaRedStride)};
            BYTE* out{chroma + (static_cast<std::ptrdiff_t>(row) * width_)};
            for (int column{0}; column < width_ / 2; ++column)
            {
                out[column * 2] = blue[column];
                out[(column * 2) + 1] = red[column];
            }
        }
    }

    /// Take whatever the encoder has finished. Says whether any frame came back, which is
    /// what makes an offer-drain-retry loop safe to write: no progress means no retry.
    bool drain(const std::function<void(const EncodedFrame&)>& onEncoded)
    {
        bool delivered{false};

        while (!pending_.empty())
        {
            MFT_OUTPUT_DATA_BUFFER produced{};
            DWORD status{0};

            ComPtr<IMFSample> sample;
            requireOk(MFCreateSample(sample.put()), "making a place for encoded output");

            ComPtr<IMFMediaBuffer> buffer;
            requireOk(MFCreateMemoryBuffer(static_cast<DWORD>(width_) * static_cast<DWORD>(height_) * 2, buffer.put()),
                      "making an output buffer");
            requireOk(sample->AddBuffer(buffer.get()), "attaching an output buffer");

            produced.dwStreamID = 0;
            produced.pSample = sample.get();

            const HRESULT got{transform_->ProcessOutput(0, 1, &produced, &status)};
            if (got == MF_E_TRANSFORM_NEED_MORE_INPUT || got == MF_E_TRANSFORM_STREAM_CHANGE)
            {
                return delivered;
            }
            requireOk(got, "collecting encoded output");

            BYTE* bytes{nullptr};
            DWORD length{0};
            requireOk(buffer->Lock(&bytes, nullptr, &length), "reading encoded output");

            const h264::Repacked repacked{
                h264::repack(std::span<const std::uint8_t>{bytes, static_cast<std::size_t>(length)})};

            buffer->Unlock();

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

            if (repacked.data.empty())
            {
                continue;
            }

            const std::int64_t timestampUs{pending_.front()};
            pending_.erase(pending_.begin());
            onEncoded(EncodedFrame{repacked.data, timestampUs, repacked.keyFrame});
            delivered = true;
        }

        return delivered;
    }

    static constexpr double kHundredNanosecondsPerSecond{10'000'000.0};

    int width_{0};
    int height_{0};
    ComPtr<IMFTransform> transform_;
    LONGLONG nominalDuration_{0};
    std::int64_t frameIndex_{0};
    std::vector<std::int64_t> pending_;
    std::vector<std::uint8_t> sps_;
    std::vector<std::uint8_t> pps_;
    std::vector<std::uint8_t> configuration_;
};

} // namespace

bool mediaFoundationUsable()
{
    static const bool available{[]
                                {
                                    if (!platformStarted())
                                    {
                                        return false;
                                    }
                                    const ComPtr<IMFTransform> transform{createEncoderTransform()};
                                    return static_cast<bool>(transform);
                                }()};
    return available;
}

std::unique_ptr<Encoder> makeMediaFoundationEncoder(const EncoderSettings& settings)
{
    return std::make_unique<MediaFoundationEncoder>(settings);
}

std::string mediaFoundationAdvice()
{
    if (mediaFoundationUsable())
    {
        return {};
    }

    return "The operating system's own H.264 encoder was not found. It is absent from the N and KN\n"
           "editions of Windows, which are sold without media features, and from server installations\n"
           "without the desktop components. Installing the Media Feature Pack, or the desktop\n"
           "experience, provides it.";
}

} // namespace ggo::pipeline

#endif
