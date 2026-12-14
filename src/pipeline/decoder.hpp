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

/// What a decoder needs to be told before it starts.
struct DecoderSettings
{
    int width{0};
    int height{0};

    /// The container's H.264 configuration record: the parameter sets, and how long the
    /// length in front of each unit is.
    std::span<const std::uint8_t> configuration;
};

/// One stored H.264 sample, as the container holds it: units behind lengths, not start
/// codes.
struct CompressedFrame
{
    std::span<const std::uint8_t> data;
    bool keyFrame{false};

    /// Where this sample comes in presentation order, counting from zero. Samples are
    /// stored in decoding order, and a decoder that hands pictures back in that order
    /// uses this to put them right; one that reorders by itself can ignore it.
    std::size_t presentationIndex{0};
};

/// Decodes H.264 to planar pictures.
///
/// This project ships no decoder, just as it ships no encoder. Each platform provides
/// one, and this is the seam they sit behind, mirroring Encoder.
///
/// Pictures come out in presentation order, one for each sample put in, but not
/// necessarily one per call: a decoder holds pictures back to reorder them. Each comes
/// with no timestamp. The caller knows the container's timeline and pairs pictures with
/// it by counting, so a decoder that dropped or repeated a picture would put every later
/// one at the wrong time. The caller checks the count at the end for that reason.
class Decoder
{
 public:
    Decoder() = default;
    virtual ~Decoder() = default;

    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    Decoder(Decoder&&) = delete;
    Decoder& operator=(Decoder&&) = delete;

    /// Decode one sample, handing whatever pictures are ready to `onFrame`.
    ///
    /// The picture's planes may be written to: compositing draws into them. They are
    /// valid only for the duration of the call. Its position and index are left for the
    /// caller to fill in.
    ///
    /// Returning false from `onFrame` says no more pictures are wanted: none is handed
    /// over after that, and the decoder may stop working on the rest. A decoder that
    /// runs ahead of the caller may wait here for the caller to catch up, handing over
    /// pictures while it does.
    virtual void decode(const CompressedFrame& frame, const std::function<bool(FrameView&)>& onFrame) = 0;

    /// Ask for the pictures still held back, at the end of the stream.
    virtual void flush(const std::function<bool(FrameView&)>& onFrame) = 0;
};

/// The decoder backends this build can offer, in the order they would be chosen.
///
/// Empty means this build cannot decode, which is a real state: the platform's own
/// decoder can be missing, so it is reported rather than assumed.
[[nodiscard]] std::vector<std::string> availableDecoders();

/// Make a decoder, preferring `name` when it is given and available.
///
/// Throws std::runtime_error naming what is missing when none can be made, and never
/// substitutes a different decoder for the one named.
[[nodiscard]] std::unique_ptr<Decoder> makeDecoder(const DecoderSettings& settings, std::string_view name = {});

} // namespace ggo::pipeline
