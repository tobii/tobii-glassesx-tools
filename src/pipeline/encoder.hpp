#pragma once

#include "pipeline/frame.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ggo::pipeline
{

/// One frame as the encoder produced it.
struct EncodedFrame
{
    /// Valid only until the next call into the encoder.
    std::span<const std::uint8_t> data;
    std::int64_t timestampUs{0};
    bool keyFrame{false};
};

/// What an encoder needs to be told before it starts.
struct EncoderSettings
{
    int width{0};
    int height{0};

    /// Target rate. The default aims at the quality of the source rather than a fixed
    /// setting, so the caller measures the source and passes the result.
    int bitsPerSecond{0};

    /// Nominal rate, for the encoder's own rate control only. Frame timing comes from
    /// the timestamps, which are not regular and must not be reconstructed from this.
    double frameRate{30.0};

    /// At most this many frames from one key frame to the next. A limit rather than a
    /// spacing: every backend takes it as a maximum and is free to place more where the
    /// picture changes. The default follows the source, so that a player can seek the
    /// output as closely as it could seek the input. Zero leaves the encoder's own
    /// choice alone.
    int keyFrameInterval{0};
};

/// Encodes frames to H.264.
///
/// This project ships no encoder. Each platform provides one, and this is the seam they
/// sit behind: it is the only part of the pipeline that differs between platforms, and
/// keeping it narrow is what stops that difference spreading.
class Encoder
{
 public:
    Encoder() = default;
    virtual ~Encoder() = default;

    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;
    Encoder(Encoder&&) = delete;
    Encoder& operator=(Encoder&&) = delete;

    /// The codec configuration a container needs in order to describe the stream.
    /// Available once the first frame has been encoded.
    [[nodiscard]] virtual std::span<const std::uint8_t> configuration() const = 0;

    /// Encode one frame, handing whatever it produces to `onEncoded`.
    /// An encoder may produce nothing for a frame, or more than one thing.
    virtual void encode(const FrameView& frame, std::int64_t timestampUs,
                        const std::function<void(const EncodedFrame&)>& onEncoded) = 0;

    /// Ask for anything still held back, at the end of the stream.
    virtual void flush(const std::function<void(const EncodedFrame&)>& onEncoded) = 0;
};

/// The encoder backends this build can offer, in the order they would be chosen.
///
/// Empty means this build cannot encode. That is a real state rather than an
/// impossible one: an encoder can be absent because the platform's own is missing, so
/// it has to be reported rather than assumed.
[[nodiscard]] std::vector<std::string> availableEncoders();

/// Make an encoder, preferring `name` when it is given and available.
///
/// Throws std::runtime_error naming what is missing when none can be made. Nothing here
/// silently substitutes a different encoder: which one ran is the first question asked
/// when output differs between machines, so it is never left to chance.
[[nodiscard]] std::unique_ptr<Encoder> makeEncoder(const EncoderSettings& settings, std::string_view name = {});

} // namespace ggo::pipeline
