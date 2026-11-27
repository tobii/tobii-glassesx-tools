#include "pipeline/encoder_videotoolbox.hpp"

#if !defined(__APPLE__)

#include <memory>
#include <string>

namespace ggo::pipeline
{

bool videoToolboxUsable()
{
    return false;
}

std::unique_ptr<Encoder> makeVideoToolboxEncoder(const EncoderSettings&)
{
    return nullptr;
}

std::string videoToolboxAdvice()
{
    return {};
}

} // namespace ggo::pipeline

#else

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>

#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace ggo::pipeline
{
namespace
{

/// Releases a Core Foundation object when it goes out of scope.
template <typename T>
class CfPtr
{
 public:
    CfPtr() = default;
    explicit CfPtr(T value) : value_{value} {}
    ~CfPtr() { reset(); }

    CfPtr(const CfPtr&) = delete;
    CfPtr& operator=(const CfPtr&) = delete;
    CfPtr(CfPtr&& other) noexcept : value_{other.value_} { other.value_ = nullptr; }

    CfPtr& operator=(CfPtr&& other) noexcept
    {
        if (this != &other)
        {
            reset();
            value_ = other.value_;
            other.value_ = nullptr;
        }
        return *this;
    }

    [[nodiscard]] T get() const { return value_; }
    T* put() { return &value_; }
    explicit operator bool() const { return value_ != nullptr; }

    void reset()
    {
        if (value_ != nullptr)
        {
            CFRelease(value_);
            value_ = nullptr;
        }
    }

 private:
    T value_{nullptr};
};

void requireOk(OSStatus status, const char* what)
{
    if (status != noErr)
    {
        throw std::runtime_error{std::string{what} + " failed: " + std::to_string(status)};
    }
}

void setNumber(VTCompressionSessionRef session, CFStringRef key, int value)
{
    const CfPtr<CFNumberRef> number{CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value)};
    VTSessionSetProperty(session, key, number.get());
}

/// One frame as the encoder produced it, taken from the callback.
struct Produced
{
    std::vector<std::uint8_t> data;
    bool keyFrame{false};
};

/// Encodes using the operating system's own encoder.
///
/// Its output is already the length-prefixed form a container stores, and it publishes
/// the configuration record directly, so neither has to be rebuilt here.
class VideoToolboxEncoder final : public Encoder
{
 public:
    explicit VideoToolboxEncoder(const EncoderSettings& settings) : width_{settings.width}, height_{settings.height}
    {
        requireOk(VTCompressionSessionCreate(kCFAllocatorDefault, width_, height_, kCMVideoCodecType_H264, nullptr,
                                             nullptr, nullptr, &onEncoded, this, session_.put()),
                  "creating the encoder");

        setNumber(session_.get(), kVTCompressionPropertyKey_AverageBitRate, settings.bitsPerSecond);
        setNumber(session_.get(), kVTCompressionPropertyKey_ExpectedFrameRate, static_cast<int>(settings.frameRate));
        if (settings.keyFrameInterval > 0)
        {
            setNumber(session_.get(), kVTCompressionPropertyKey_MaxKeyFrameInterval, settings.keyFrameInterval);
        }

        // Frames come out in the order they went in, which is what makes pairing each
        // one with its own timestamp sound.
        VTSessionSetProperty(session_.get(), kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
        VTSessionSetProperty(session_.get(), kVTCompressionPropertyKey_RealTime, kCFBooleanFalse);
        VTSessionSetProperty(session_.get(), kVTCompressionPropertyKey_ProfileLevel,
                             kVTProfileLevel_H264_High_AutoLevel);

        requireOk(VTCompressionSessionPrepareToEncodeFrames(session_.get()), "preparing the encoder");
    }

    ~VideoToolboxEncoder() override
    {
        if (session_)
        {
            VTCompressionSessionInvalidate(session_.get());
        }
    }

    VideoToolboxEncoder(const VideoToolboxEncoder&) = delete;
    VideoToolboxEncoder& operator=(const VideoToolboxEncoder&) = delete;
    VideoToolboxEncoder(VideoToolboxEncoder&&) = delete;
    VideoToolboxEncoder& operator=(VideoToolboxEncoder&&) = delete;

    [[nodiscard]] std::span<const std::uint8_t> configuration() const override { return configuration_; }

    void encode(const FrameView& frame, std::int64_t timestampUs,
                const std::function<void(const EncodedFrame&)>& onFrame) override
    {
        if (frame.format != PixelFormat::Yuv420p)
        {
            throw std::runtime_error{"cannot encode this frame: unsupported pixel layout"};
        }

        CfPtr<CVPixelBufferRef> picture;
        requireOk(CVPixelBufferCreate(kCFAllocatorDefault, static_cast<std::size_t>(width_),
                                      static_cast<std::size_t>(height_), kCVPixelFormatType_420YpCbCr8Planar, nullptr,
                                      picture.put()),
                  "making a frame to encode");

        requireOk(CVPixelBufferLockBaseAddress(picture.get(), 0), "taking a frame");
        copyPlanes(picture.get(), frame);
        requireOk(CVPixelBufferUnlockBaseAddress(picture.get(), 0), "releasing a frame");

        pending_.push_back(timestampUs);

        requireOk(VTCompressionSessionEncodeFrame(session_.get(), picture.get(), CMTimeMake(timestampUs, 1000000),
                                                  CMTimeMake(1, static_cast<int32_t>(30)), nullptr, nullptr, nullptr),
                  "handing over a frame");

        deliver(onFrame);
    }

    void flush(const std::function<void(const EncodedFrame&)>& onFrame) override
    {
        VTCompressionSessionCompleteFrames(session_.get(), kCMTimeInvalid);
        deliver(onFrame);
    }

 private:
    /// Copy each plane in, row by row: the frame's rows are padded to a stride and the
    /// encoder's buffer has a stride of its own.
    void copyPlanes(CVPixelBufferRef picture, const FrameView& frame) const
    {
        const std::uint8_t* sources[3]{frame.luma, frame.chromaBlue, frame.chromaRed};
        const int strides[3]{frame.lumaStride, frame.chromaBlueStride, frame.chromaRedStride};

        for (std::size_t plane{0}; plane < 3; ++plane)
        {
            auto* target = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(picture, plane));
            const std::size_t targetStride{CVPixelBufferGetBytesPerRowOfPlane(picture, plane)};
            const std::size_t rows{CVPixelBufferGetHeightOfPlane(picture, plane)};
            const std::size_t columns{CVPixelBufferGetWidthOfPlane(picture, plane)};

            for (std::size_t row{0}; row < rows; ++row)
            {
                std::memcpy(target + (row * targetStride),
                            sources[plane] + (row * static_cast<std::size_t>(strides[plane])), columns);
            }
        }
    }

    /// Hand over whatever the encoder has finished, in order.
    void deliver(const std::function<void(const EncodedFrame&)>& onFrame)
    {
        std::vector<Produced> ready;
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            ready.swap(produced_);
        }

        for (const Produced& one : ready)
        {
            if (pending_.empty())
            {
                continue;
            }
            const std::int64_t timestampUs{pending_.front()};
            pending_.erase(pending_.begin());
            onFrame(EncodedFrame{one.data, timestampUs, one.keyFrame});
        }
    }

    /// Called by the encoder, possibly on another thread, so the result is only put
    /// somewhere safe and handed on from the calling thread.
    static void onEncoded(void* context, void*, OSStatus status, VTEncodeInfoFlags, CMSampleBufferRef sample)
    {
        auto* self = static_cast<VideoToolboxEncoder*>(context);
        if (status != noErr || sample == nullptr || !CMSampleBufferDataIsReady(sample))
        {
            return;
        }

        self->takeConfiguration(sample);

        CMBlockBufferRef block{CMSampleBufferGetDataBuffer(sample)};
        if (block == nullptr)
        {
            return;
        }

        const std::size_t length{CMBlockBufferGetDataLength(block)};
        Produced one;
        one.data.resize(length);
        if (CMBlockBufferCopyDataBytes(block, 0, length, one.data.data()) != kCMBlockBufferNoErr)
        {
            return;
        }
        one.keyFrame = isKeyFrame(sample);

        const std::lock_guard<std::mutex> lock{self->mutex_};
        self->produced_.push_back(std::move(one));
    }

    /// The configuration record the container needs, published by the encoder rather
    /// than carried with the frames.
    void takeConfiguration(CMSampleBufferRef sample)
    {
        if (!configuration_.empty())
        {
            return;
        }

        CMFormatDescriptionRef format{CMSampleBufferGetFormatDescription(sample)};
        if (format == nullptr)
        {
            return;
        }

        auto atoms = static_cast<CFDictionaryRef>(
            CMFormatDescriptionGetExtension(format, kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms));
        if (atoms == nullptr)
        {
            return;
        }

        auto record = static_cast<CFDataRef>(CFDictionaryGetValue(atoms, CFSTR("avcC")));
        if (record == nullptr)
        {
            return;
        }

        const CFIndex length{CFDataGetLength(record)};
        configuration_.resize(static_cast<std::size_t>(length));
        CFDataGetBytes(record, CFRangeMake(0, length), configuration_.data());
    }

    static bool isKeyFrame(CMSampleBufferRef sample)
    {
        CFArrayRef attachments{CMSampleBufferGetSampleAttachmentsArray(sample, false)};
        if (attachments == nullptr || CFArrayGetCount(attachments) == 0)
        {
            return true;
        }

        auto first = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
        auto notSync = static_cast<CFBooleanRef>(CFDictionaryGetValue(first, kCMSampleAttachmentKey_NotSync));
        return notSync == nullptr || !CFBooleanGetValue(notSync);
    }

    int width_{0};
    int height_{0};
    CfPtr<VTCompressionSessionRef> session_;
    std::mutex mutex_;
    std::vector<Produced> produced_;
    std::vector<std::int64_t> pending_;
    std::vector<std::uint8_t> configuration_;
};

} // namespace

bool videoToolboxUsable()
{
    static const bool available{[]
                                {
                                    CfPtr<VTCompressionSessionRef> session;
                                    const OSStatus status{VTCompressionSessionCreate(
                                        kCFAllocatorDefault, 320, 240, kCMVideoCodecType_H264, nullptr, nullptr,
                                        nullptr, nullptr, nullptr, session.put())};
                                    if (status != noErr)
                                    {
                                        return false;
                                    }
                                    VTCompressionSessionInvalidate(session.get());
                                    return true;
                                }()};
    return available;
}

std::unique_ptr<Encoder> makeVideoToolboxEncoder(const EncoderSettings& settings)
{
    return std::make_unique<VideoToolboxEncoder>(settings);
}

std::string videoToolboxAdvice()
{
    if (videoToolboxUsable())
    {
        return {};
    }

    return "The operating system's own H.264 encoder could not be started. That is unexpected on macOS,\n"
           "where it is part of the system.";
}

} // namespace ggo::pipeline

#endif
