#include "pipeline/decoder_mediafoundation.hpp"

#if !defined(_WIN32)

#include <memory>
#include <string>

namespace ggo::pipeline
{

bool mediaFoundationDecoderUsable()
{
    return false;
}

std::unique_ptr<Decoder> makeMediaFoundationDecoder(const DecoderSettings&)
{
    return nullptr;
}

std::string mediaFoundationDecoderAdvice()
{
    return {};
}

} // namespace ggo::pipeline

#else

#include "pipeline/h264.hpp"
#include "pipeline/mediafoundation.hpp"

#include <mfapi.h>
#include <mferror.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <windows.h>

#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ggo::pipeline
{
namespace
{

using mf::ComPtr;
using mf::platformStarted;
using mf::requireOk;

/// More pictures than this held back, waiting for one that comes earlier, means that
/// one is never coming. H.264 itself holds back at most sixteen.
constexpr std::size_t kMostHeldBack{64};

/// The step between the sample times given to the decoder. Each sample's time is its
/// presentation place times this, so the place comes back with the picture. Any whole
/// step works; this one is a millisecond, which keeps the times plausible to the
/// decoder.
constexpr LONGLONG kStep{10'000};

/// Find the operating system's H.264 decoder, if it has one.
///
/// Only synchronous, software decoders are asked for. A graphics card's decoder works
/// asynchronously, through a different calling convention, and the software decoder
/// is what every Windows with media features has.
ComPtr<IMFTransform> createDecoderTransform()
{
    ComPtr<IMFTransform> transform;

    MFT_REGISTER_TYPE_INFO input{};
    input.guidMajorType = MFMediaType_Video;
    input.guidSubtype = MFVideoFormat_H264;

    IMFActivate** activates{nullptr};
    UINT32 count{0};

    const HRESULT hr{MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER,
                               MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER, &input,
                               nullptr, &activates, &count)};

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

/// Decodes using the operating system's own decoder.
///
/// It reads a raw byte stream, so each sample is rewritten from the container's
/// length-prefixed form, with the parameter sets in front of the first sample and every
/// key frame, as the decoder that reads through the machine's ffmpeg does. It hands
/// pictures back in presentation order, each carrying the time its sample was given,
/// and that time is what places it: a picture it dropped is then noticed rather than
/// silently filled by the next.
class MediaFoundationDecoder final : public Decoder
{
 public:
    explicit MediaFoundationDecoder(const DecoderSettings& settings) : width_{settings.width}, height_{settings.height}
    {
        if (width_ <= 0 || height_ <= 0)
        {
            throw std::runtime_error{"cannot decode a video with no picture size"};
        }

        const std::optional<h264::Configuration> configuration{h264::parseConfigurationRecord(settings.configuration)};
        if (!configuration.has_value())
        {
            throw std::runtime_error{"cannot decode this video: its H.264 configuration cannot be read"};
        }
        configuration_ = *configuration;

        chromaWidth_ = (width_ + 1) / 2;
        chromaHeight_ = (height_ + 1) / 2;
        lumaBytes_ = static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_);
        chromaBytes_ = static_cast<std::size_t>(chromaWidth_) * static_cast<std::size_t>(chromaHeight_);

        if (!platformStarted())
        {
            throw std::runtime_error{"the media platform could not be started"};
        }

        transform_ = createDecoderTransform();
        if (!transform_)
        {
            throw std::runtime_error{"the operating system offers no H.264 decoder"};
        }

        ComPtr<IMFMediaType> inputType;
        requireOk(MFCreateMediaType(inputType.put()), "creating the input description");
        requireOk(inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "setting the input kind");
        requireOk(inputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264), "setting the input format");
        requireOk(MFSetAttributeSize(inputType.get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width_),
                                     static_cast<UINT32>(height_)),
                  "setting the input size");
        requireOk(inputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive),
                  "setting the input scan order");
        requireOk(transform_->SetInputType(0, inputType.get(), 0), "agreeing the input format");

        chooseOutputType();

        requireOk(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), "starting the decoder");
        requireOk(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), "starting the stream");
    }

    ~MediaFoundationDecoder() override
    {
        if (transform_)
        {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
    }

    MediaFoundationDecoder(const MediaFoundationDecoder&) = delete;
    MediaFoundationDecoder& operator=(const MediaFoundationDecoder&) = delete;
    MediaFoundationDecoder(MediaFoundationDecoder&&) = delete;
    MediaFoundationDecoder& operator=(MediaFoundationDecoder&&) = delete;

    void decode(const CompressedFrame& frame, const std::function<bool(FrameView&)>& onFrame) override
    {
        if (stopped_)
        {
            return;
        }

        std::vector<std::uint8_t> input;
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

        ComPtr<IMFSample> sample;
        requireOk(MFCreateSample(sample.put()), "making a sample to decode");

        ComPtr<IMFMediaBuffer> buffer;
        requireOk(MFCreateMemoryBuffer(static_cast<DWORD>(input.size()), buffer.put()), "making a sample buffer");
        BYTE* target{nullptr};
        requireOk(buffer->Lock(&target, nullptr, nullptr), "taking a sample buffer");
        std::memcpy(target, input.data(), input.size());
        requireOk(buffer->Unlock(), "releasing a sample buffer");
        requireOk(buffer->SetCurrentLength(static_cast<DWORD>(input.size())), "sizing a sample buffer");
        requireOk(sample->AddBuffer(buffer.get()), "attaching a sample buffer");

        requireOk(sample->SetSampleTime(static_cast<LONGLONG>(frame.presentationIndex) * kStep), "timing a sample");
        requireOk(sample->SetSampleDuration(kStep), "setting a sample's length");
        if (frame.keyFrame)
        {
            sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        }

        // A refusal means the sample was not taken, which the decoder does while it holds
        // pictures nobody has collected. So collect, then offer the same sample again.
        for (;;)
        {
            const HRESULT fed{transform_->ProcessInput(0, sample.get(), 0)};
            if (fed != MF_E_NOTACCEPTING)
            {
                if (FAILED(fed))
                {
                    throw std::runtime_error{"the system's H.264 decoder could not decode this video (" +
                                             mf::describe(fed) + ")"};
                }
                break;
            }

            if (!collect())
            {
                throw std::runtime_error{"the system's H.264 decoder will neither take a sample nor return a picture"};
            }
        }

        collect();
        deliver(onFrame);
    }

    void flush(const std::function<bool(FrameView&)>& onFrame) override
    {
        if (stopped_)
        {
            return;
        }

        requireOk(transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0), "asking for the last pictures");
        collect();
        deliver(onFrame);

        if (!stopped_ && !held_.empty())
        {
            throw std::runtime_error{"the system's H.264 decoder returned no picture for one of the samples"};
        }
    }

 private:
    /// One decoded picture, in this project's planar layout.
    using Picture = std::vector<std::uint8_t>;

    /// The decoder's own layouts that carry the picture without converting it, planar
    /// first because that is the layout pictures are kept in here.
    void chooseOutputType()
    {
        const GUID wanted[]{MFVideoFormat_I420, MFVideoFormat_IYUV, MFVideoFormat_NV12};

        ComPtr<IMFMediaType> chosen;
        for (const GUID& layout : wanted)
        {
            for (DWORD i{0};; ++i)
            {
                ComPtr<IMFMediaType> offered;
                if (FAILED(transform_->GetOutputAvailableType(0, i, offered.put())))
                {
                    break;
                }
                GUID subtype{};
                if (SUCCEEDED(offered->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == layout)
                {
                    chosen = std::move(offered);
                    break;
                }
            }
            if (chosen)
            {
                break;
            }
        }

        if (!chosen)
        {
            throw std::runtime_error{"the system's H.264 decoder offers no picture layout this program reads"};
        }
        requireOk(transform_->SetOutputType(0, chosen.get(), 0), "agreeing the picture layout");

        GUID subtype{};
        requireOk(chosen->GetGUID(MF_MT_SUBTYPE, &subtype), "reading the picture layout");
        interleaved_ = subtype == MFVideoFormat_NV12;

        // The decoder's pictures are the coded size, rounded up to whole macroblocks, and
        // the picture itself is the top left of that.
        UINT32 codedWidth{0};
        UINT32 codedHeight{0};
        requireOk(MFGetAttributeSize(chosen.get(), MF_MT_FRAME_SIZE, &codedWidth, &codedHeight),
                  "reading the picture size");
        if (codedWidth < static_cast<UINT32>(width_) || codedHeight < static_cast<UINT32>(height_))
        {
            throw std::runtime_error{"the system's H.264 decoder makes pictures of " + std::to_string(codedWidth) +
                                     "x" + std::to_string(codedHeight) + " for a video of " + std::to_string(width_) +
                                     "x" + std::to_string(height_)};
        }
        codedHeight_ = static_cast<std::size_t>(codedHeight);

        UINT32 stride{0};
        defaultStride_ = SUCCEEDED(chosen->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) && static_cast<INT32>(stride) > 0
                             ? static_cast<std::size_t>(stride)
                             : static_cast<std::size_t>(codedWidth);

        MFT_OUTPUT_STREAM_INFO info{};
        requireOk(transform_->GetOutputStreamInfo(0, &info), "reading how pictures are returned");
        providesSamples_ =
            (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
        outputBytes_ = info.cbSize;
    }

    /// Take every picture the decoder has ready and hold it under its presentation
    /// place. Says whether any came back.
    bool collect()
    {
        bool collected{false};

        for (;;)
        {
            ComPtr<IMFSample> ours;
            ComPtr<IMFMediaBuffer> oursBuffer;
            if (!providesSamples_)
            {
                requireOk(MFCreateSample(ours.put()), "making a place for a picture");
                requireOk(MFCreateMemoryBuffer(outputBytes_, oursBuffer.put()), "making a picture buffer");
                requireOk(ours->AddBuffer(oursBuffer.get()), "attaching a picture buffer");
            }

            MFT_OUTPUT_DATA_BUFFER produced{};
            produced.dwStreamID = 0;
            produced.pSample = ours.get();
            DWORD status{0};

            const HRESULT got{transform_->ProcessOutput(0, 1, &produced, &status)};

            // What the decoder made is ours to release, whether or not it worked.
            ComPtr<IMFSample> theirs;
            if (providesSamples_ && produced.pSample != nullptr)
            {
                *theirs.put() = produced.pSample;
            }
            if (produced.pEvents != nullptr)
            {
                produced.pEvents->Release();
            }

            if (got == MF_E_TRANSFORM_NEED_MORE_INPUT)
            {
                return collected;
            }
            if (got == MF_E_TRANSFORM_STREAM_CHANGE)
            {
                // The decoder has read the parameter sets and now knows the real size.
                chooseOutputType();
                continue;
            }
            if (FAILED(got))
            {
                throw std::runtime_error{"the system's H.264 decoder could not decode this video (" +
                                         mf::describe(got) + ")"};
            }

            IMFSample* sample{providesSamples_ ? theirs.get() : ours.get()};
            if (sample == nullptr)
            {
                throw std::runtime_error{"the system's H.264 decoder returned no picture for one of the samples"};
            }

            LONGLONG time{0};
            requireOk(sample->GetSampleTime(&time), "reading a picture's time");
            const auto place = static_cast<std::size_t>((time + (kStep / 2)) / kStep);

            Picture picture;
            if (!spare_.empty())
            {
                picture = std::move(spare_.back());
                spare_.pop_back();
            }
            picture.resize(lumaBytes_ + (2 * chromaBytes_));
            copy(sample, picture);

            held_[place] = std::move(picture);
            collected = true;

            if (held_.size() > kMostHeldBack)
            {
                throw std::runtime_error{"the system's H.264 decoder returned no picture for one of the samples"};
            }
        }
    }

    /// Copy a picture into the planar layout, row by row: the decoder's rows are padded
    /// to a stride, and its picture is taller than the video by the rounding to whole
    /// macroblocks.
    void copy(IMFSample* sample, Picture& picture) const
    {
        ComPtr<IMFMediaBuffer> buffer;
        requireOk(sample->ConvertToContiguousBuffer(buffer.put()), "reading a picture");

        // The two-dimensional form says what the stride really is; the plain form leaves
        // it to the description agreed earlier.
        ComPtr<IMF2DBuffer> planes;
        BYTE* base{nullptr};
        LONG pitch{0};
        DWORD length{0};
        bool twoDimensional{SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(planes.put()))) &&
                            SUCCEEDED(planes->Lock2D(&base, &pitch))};
        if (twoDimensional && pitch <= 0)
        {
            // Rows stored bottom-up, which a YUV picture should never be. The lock is
            // given back before the buffer is read the plain way, top-down at the
            // agreed stride, rather than held while a second one is taken.
            planes->Unlock2D();
            twoDimensional = false;
        }
        if (!twoDimensional)
        {
            planes.reset();
            requireOk(buffer->Lock(&base, nullptr, &length), "reading a picture");
            pitch = static_cast<LONG>(defaultStride_);
        }

        const auto stride = static_cast<std::size_t>(pitch);
        const auto columns = static_cast<std::size_t>(width_);
        const auto chromaColumns = static_cast<std::size_t>(chromaWidth_);

        std::uint8_t* luma{picture.data()};
        std::uint8_t* blue{luma + lumaBytes_};
        std::uint8_t* red{blue + chromaBytes_};

        for (std::size_t row{0}; row < static_cast<std::size_t>(height_); ++row)
        {
            std::memcpy(luma + (row * columns), base + (row * stride), columns);
        }

        const BYTE* chroma{base + (stride * codedHeight_)};
        if (interleaved_)
        {
            // Blue and red interleaved in one plane at the luma's stride, blue first.
            for (std::size_t row{0}; row < static_cast<std::size_t>(chromaHeight_); ++row)
            {
                const BYTE* in{chroma + (row * stride)};
                std::uint8_t* blueRow{blue + (row * chromaColumns)};
                std::uint8_t* redRow{red + (row * chromaColumns)};
                for (std::size_t column{0}; column < chromaColumns; ++column)
                {
                    blueRow[column] = in[2 * column];
                    redRow[column] = in[(2 * column) + 1];
                }
            }
        }
        else
        {
            // Blue then red, each at half the luma's stride and height.
            const std::size_t chromaStride{stride / 2};
            const BYTE* redFrom{chroma + (chromaStride * (codedHeight_ / 2))};
            for (std::size_t row{0}; row < static_cast<std::size_t>(chromaHeight_); ++row)
            {
                std::memcpy(blue + (row * chromaColumns), chroma + (row * chromaStride), chromaColumns);
                std::memcpy(red + (row * chromaColumns), redFrom + (row * chromaStride), chromaColumns);
            }
        }

        if (planes)
        {
            planes->Unlock2D();
        }
        else
        {
            buffer->Unlock();
        }
    }

    /// Hand over every picture whose turn it is, in presentation order.
    void deliver(const std::function<bool(FrameView&)>& onFrame)
    {
        for (;;)
        {
            const auto next = held_.find(next_);
            if (next == held_.end())
            {
                return;
            }
            Picture picture{std::move(next->second)};
            held_.erase(next);
            ++next_;

            FrameView view;
            view.width = width_;
            view.height = height_;
            view.format = PixelFormat::Yuv420p;
            view.luma = picture.data();
            view.chromaBlue = picture.data() + lumaBytes_;
            view.chromaRed = picture.data() + lumaBytes_ + chromaBytes_;
            view.lumaStride = width_;
            view.chromaBlueStride = chromaWidth_;
            view.chromaRedStride = chromaWidth_;

            const bool wantMore{onFrame(view)};
            spare_.push_back(std::move(picture));

            if (!wantMore)
            {
                stopped_ = true;
                return;
            }
        }
    }

    int width_{0};
    int height_{0};
    int chromaWidth_{0};
    int chromaHeight_{0};
    std::size_t lumaBytes_{0};
    std::size_t chromaBytes_{0};

    h264::Configuration configuration_;
    bool wroteParameterSets_{false};

    ComPtr<IMFTransform> transform_;
    bool interleaved_{false};
    bool providesSamples_{false};
    DWORD outputBytes_{0};
    std::size_t codedHeight_{0};
    std::size_t defaultStride_{0};

    /// The next presentation place to hand over.
    std::size_t next_{0};
    bool stopped_{false};

    std::map<std::size_t, Picture> held_;
    std::vector<Picture> spare_;
};

} // namespace

bool mediaFoundationDecoderUsable()
{
    static const bool available{[]
                                {
                                    if (!platformStarted())
                                    {
                                        return false;
                                    }
                                    const ComPtr<IMFTransform> transform{createDecoderTransform()};
                                    return static_cast<bool>(transform);
                                }()};
    return available;
}

std::unique_ptr<Decoder> makeMediaFoundationDecoder(const DecoderSettings& settings)
{
    return std::make_unique<MediaFoundationDecoder>(settings);
}

std::string mediaFoundationDecoderAdvice()
{
    if (mediaFoundationDecoderUsable())
    {
        return {};
    }

    return "The operating system's own H.264 decoder was not found. It is absent from the N and KN\n"
           "editions of Windows, which are sold without media features, and from server installations\n"
           "without the desktop components. Installing the Media Feature Pack, or the desktop\n"
           "experience, provides it.";
}

} // namespace ggo::pipeline

#endif
