#include "pipeline/decoder_videotoolbox.hpp"

#if !defined(__APPLE__)

#include <memory>
#include <string>

namespace ggo::pipeline
{

bool videoToolboxDecoderUsable()
{
    return false;
}

std::unique_ptr<Decoder> makeVideoToolboxDecoder(const DecoderSettings&)
{
    return nullptr;
}

std::string videoToolboxDecoderAdvice()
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
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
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
    CfPtr(CfPtr&&) = delete;
    CfPtr& operator=(CfPtr&&) = delete;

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

/// More pictures than this held back, waiting for one that comes earlier, means that
/// one is never coming. H.264 itself holds back at most sixteen.
constexpr std::size_t kMostHeldBack{64};

CfPtr<CFNumberRef> number(int value)
{
    return CfPtr<CFNumberRef>{CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value)};
}

/// Decodes using the operating system's own decoder.
///
/// It is given the container's samples as they are stored, with the container's own
/// configuration record, so nothing is rewritten on the way in. It hands pictures back
/// in decoding order, each with the presentation place it was sent with, and they are
/// put in presentation order here.
///
/// Decoding is synchronous: each sample is decoded before decode() returns. That keeps
/// the sample's bytes needed only for the call, and keeps the pictures held here to
/// the few the stream itself holds back.
class VideoToolboxDecoder final : public Decoder
{
 public:
    explicit VideoToolboxDecoder(const DecoderSettings& settings) : width_{settings.width}, height_{settings.height}
    {
        if (width_ <= 0 || height_ <= 0)
        {
            throw std::runtime_error{"cannot decode a video with no picture size"};
        }
        if (settings.configuration.empty())
        {
            throw std::runtime_error{"cannot decode this video: it has no H.264 configuration"};
        }

        chromaWidth_ = (width_ + 1) / 2;
        chromaHeight_ = (height_ + 1) / 2;
        lumaBytes_ = static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_);
        chromaBytes_ = static_cast<std::size_t>(chromaWidth_) * static_cast<std::size_t>(chromaHeight_);

        // The configuration record goes over as the container holds it, which is the
        // form the system reads from a file itself.
        const CfPtr<CFDataRef> record{CFDataCreate(kCFAllocatorDefault, settings.configuration.data(),
                                                   static_cast<CFIndex>(settings.configuration.size()))};
        const void* atomKeys[]{CFSTR("avcC")};
        const void* atomValues[]{record.get()};
        const CfPtr<CFDictionaryRef> atoms{CFDictionaryCreate(kCFAllocatorDefault, atomKeys, atomValues, 1,
                                                              &kCFTypeDictionaryKeyCallBacks,
                                                              &kCFTypeDictionaryValueCallBacks)};
        const void* extensionKeys[]{kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms};
        const void* extensionValues[]{atoms.get()};
        const CfPtr<CFDictionaryRef> extensions{CFDictionaryCreate(kCFAllocatorDefault, extensionKeys, extensionValues,
                                                                   1, &kCFTypeDictionaryKeyCallBacks,
                                                                   &kCFTypeDictionaryValueCallBacks)};

        if (const OSStatus status{CMVideoFormatDescriptionCreate(kCFAllocatorDefault, kCMVideoCodecType_H264, width_,
                                                                 height_, extensions.get(), format_.put())};
            status != noErr)
        {
            throw std::runtime_error{"the system could not read this video's H.264 configuration (" +
                                     std::to_string(status) + ")"};
        }

        // The layouts a decoder produces without converting, so the samples come out
        // exactly as decoded. Planar is accepted too, should the system offer it.
        const CfPtr<CFNumberRef> videoRange{number(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)};
        const CfPtr<CFNumberRef> fullRange{number(kCVPixelFormatType_420YpCbCr8BiPlanarFullRange)};
        const CfPtr<CFNumberRef> planar{number(kCVPixelFormatType_420YpCbCr8Planar)};
        const void* layouts[]{videoRange.get(), fullRange.get(), planar.get()};
        const CfPtr<CFArrayRef> layoutList{CFArrayCreate(kCFAllocatorDefault, layouts, 3, &kCFTypeArrayCallBacks)};
        const void* pictureKeys[]{kCVPixelBufferPixelFormatTypeKey};
        const void* pictureValues[]{layoutList.get()};
        const CfPtr<CFDictionaryRef> pictureAttributes{
            CFDictionaryCreate(kCFAllocatorDefault, pictureKeys, pictureValues, 1, &kCFTypeDictionaryKeyCallBacks,
                               &kCFTypeDictionaryValueCallBacks)};

        const VTDecompressionOutputCallbackRecord callback{&onDecoded, this};
        if (const OSStatus status{VTDecompressionSessionCreate(kCFAllocatorDefault, format_.get(), nullptr,
                                                               pictureAttributes.get(), &callback, session_.put())};
            status != noErr)
        {
            throw std::runtime_error{"the system's H.264 decoder could not be started for this video (" +
                                     std::to_string(status) + ")"};
        }
    }

    ~VideoToolboxDecoder() override
    {
        if (session_)
        {
            VTDecompressionSessionWaitForAsynchronousFrames(session_.get());
            VTDecompressionSessionInvalidate(session_.get());
        }
    }

    VideoToolboxDecoder(const VideoToolboxDecoder&) = delete;
    VideoToolboxDecoder& operator=(const VideoToolboxDecoder&) = delete;
    VideoToolboxDecoder(VideoToolboxDecoder&&) = delete;
    VideoToolboxDecoder& operator=(VideoToolboxDecoder&&) = delete;

    void decode(const CompressedFrame& frame, const std::function<bool(FrameView&)>& onFrame) override
    {
        if (stopped_)
        {
            return;
        }

        // The sample's own bytes, not a copy: decoding finishes before this returns.
        CfPtr<CMBlockBufferRef> block;
        if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault,
                                               const_cast<std::uint8_t*>(frame.data.data()), // NOLINT
                                               frame.data.size(), kCFAllocatorNull, nullptr, 0, frame.data.size(), 0,
                                               block.put()) != kCMBlockBufferNoErr)
        {
            throw std::runtime_error{"out of memory decoding"};
        }

        // The presentation place travels as the timestamp and comes back with the
        // picture.
        CMSampleTimingInfo timing{kCMTimeInvalid, CMTimeMake(static_cast<std::int64_t>(frame.presentationIndex), 1),
                                  kCMTimeInvalid};
        const std::size_t size{frame.data.size()};
        CfPtr<CMSampleBufferRef> sample;
        if (const OSStatus status{CMSampleBufferCreateReady(kCFAllocatorDefault, block.get(), format_.get(), 1, 1,
                                                            &timing, 1, &size, sample.put())};
            status != noErr)
        {
            throw std::runtime_error{"out of memory decoding (" + std::to_string(status) + ")"};
        }

        VTDecodeInfoFlags info{0};
        const OSStatus status{VTDecompressionSessionDecodeFrame(session_.get(), sample.get(), 0, nullptr, &info)};
        if (status != noErr)
        {
            throw std::runtime_error{"the system's H.264 decoder could not decode this video (" +
                                     std::to_string(status) + ")"};
        }

        deliver(onFrame);
    }

    void flush(const std::function<bool(FrameView&)>& onFrame) override
    {
        if (stopped_)
        {
            return;
        }

        VTDecompressionSessionFinishDelayedFrames(session_.get());
        VTDecompressionSessionWaitForAsynchronousFrames(session_.get());
        deliver(onFrame);

        if (!stopped_ && !held_.empty())
        {
            throw std::runtime_error{"the system's H.264 decoder returned no picture for one of the samples"};
        }
    }

 private:
    /// One decoded picture, in this project's planar layout.
    using Picture = std::vector<std::uint8_t>;

    /// Hand over every picture whose turn it is, in presentation order.
    void deliver(const std::function<bool(FrameView&)>& onFrame)
    {
        for (;;)
        {
            Picture picture;
            {
                const std::lock_guard<std::mutex> lock{mutex_};
                if (!failure_.empty())
                {
                    throw std::runtime_error{failure_};
                }
                if (held_.size() > kMostHeldBack)
                {
                    throw std::runtime_error{"the system's H.264 decoder returned no picture for one of the samples"};
                }

                const auto next = held_.find(next_);
                if (next == held_.end())
                {
                    return;
                }
                picture = std::move(next->second);
                held_.erase(next);
            }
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

            {
                const std::lock_guard<std::mutex> lock{mutex_};
                spare_.push_back(std::move(picture));
            }

            if (!wantMore)
            {
                stopped_ = true;
                return;
            }
        }
    }

    /// Called by the decoder for each picture. Decoding is synchronous, so this runs
    /// before the decode call returns, but the system makes no promise about which
    /// thread, so what it touches is guarded.
    static void onDecoded(void* context, void*, OSStatus status, VTDecodeInfoFlags info, CVImageBufferRef image,
                          CMTime presentation, CMTime)
    {
        auto* self = static_cast<VideoToolboxDecoder*>(context);
        const std::lock_guard<std::mutex> lock{self->mutex_};
        if (!self->failure_.empty())
        {
            return;
        }

        if (status != noErr)
        {
            self->failure_ = "the system's H.264 decoder could not decode this video (" + std::to_string(status) + ")";
            return;
        }
        if (image == nullptr || (info & kVTDecodeInfo_FrameDropped) != 0 || !CMTIME_IS_NUMERIC(presentation))
        {
            self->failure_ = "the system's H.264 decoder returned no picture for one of the samples";
            return;
        }

        Picture picture;
        if (!self->spare_.empty())
        {
            picture = std::move(self->spare_.back());
            self->spare_.pop_back();
        }
        picture.resize(self->lumaBytes_ + (2 * self->chromaBytes_));

        if (const std::string problem{self->copy(image, picture)}; !problem.empty())
        {
            self->failure_ = problem;
            return;
        }

        self->held_[static_cast<std::size_t>(presentation.value)] = std::move(picture);
    }

    /// Copy a picture into the planar layout, row by row: the system pads rows to a
    /// stride of its own. Returns what went wrong, or nothing.
    std::string copy(CVImageBufferRef image, Picture& picture) const
    {
        const OSType layout{CVPixelBufferGetPixelFormatType(image)};
        const bool biPlanar{layout == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
                            layout == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange};
        if (!biPlanar && layout != kCVPixelFormatType_420YpCbCr8Planar)
        {
            return "the system's H.264 decoder returned pictures in a layout this program does not read";
        }

        if (CVPixelBufferGetWidth(image) < static_cast<std::size_t>(width_) ||
            CVPixelBufferGetHeight(image) < static_cast<std::size_t>(height_))
        {
            return "the system's H.264 decoder returned pictures of " + std::to_string(CVPixelBufferGetWidth(image)) +
                   "x" + std::to_string(CVPixelBufferGetHeight(image)) + " for a video of " + std::to_string(width_) +
                   "x" + std::to_string(height_);
        }

        if (CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess)
        {
            return "could not read a picture the system's H.264 decoder returned";
        }

        std::uint8_t* luma{picture.data()};
        std::uint8_t* blue{luma + lumaBytes_};
        std::uint8_t* red{blue + chromaBytes_};
        const auto columns = static_cast<std::size_t>(width_);
        const auto chromaColumns = static_cast<std::size_t>(chromaWidth_);

        const auto* lumaFrom = static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(image, 0));
        const std::size_t lumaStride{CVPixelBufferGetBytesPerRowOfPlane(image, 0)};
        for (std::size_t row{0}; row < static_cast<std::size_t>(height_); ++row)
        {
            std::memcpy(luma + (row * columns), lumaFrom + (row * lumaStride), columns);
        }

        if (biPlanar)
        {
            // Blue and red interleaved in one plane, blue first.
            const auto* from = static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(image, 1));
            const std::size_t stride{CVPixelBufferGetBytesPerRowOfPlane(image, 1)};
            for (std::size_t row{0}; row < static_cast<std::size_t>(chromaHeight_); ++row)
            {
                const std::uint8_t* in{from + (row * stride)};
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
            std::uint8_t* targets[2]{blue, red};
            for (std::size_t plane{1}; plane < 3; ++plane)
            {
                const auto* from = static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(image, plane));
                const std::size_t stride{CVPixelBufferGetBytesPerRowOfPlane(image, plane)};
                for (std::size_t row{0}; row < static_cast<std::size_t>(chromaHeight_); ++row)
                {
                    std::memcpy(targets[plane - 1] + (row * chromaColumns), from + (row * stride), chromaColumns);
                }
            }
        }

        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        return {};
    }

    int width_{0};
    int height_{0};
    int chromaWidth_{0};
    int chromaHeight_{0};
    std::size_t lumaBytes_{0};
    std::size_t chromaBytes_{0};

    CfPtr<CMVideoFormatDescriptionRef> format_;
    CfPtr<VTDecompressionSessionRef> session_;

    /// The next presentation place to hand over.
    std::size_t next_{0};
    bool stopped_{false};

    std::mutex mutex_;
    std::map<std::size_t, Picture> held_;
    std::vector<Picture> spare_;
    std::string failure_;
};

} // namespace

bool videoToolboxDecoderUsable()
{
    // Part of every macOS this program runs on. Whether it can decode a given video is
    // only known once that video's configuration is given to it, so a failure is
    // reported then, naming the video, rather than guessed at here.
    return true;
}

std::unique_ptr<Decoder> makeVideoToolboxDecoder(const DecoderSettings& settings)
{
    return std::make_unique<VideoToolboxDecoder>(settings);
}

std::string videoToolboxDecoderAdvice()
{
    return {};
}

} // namespace ggo::pipeline

#endif
