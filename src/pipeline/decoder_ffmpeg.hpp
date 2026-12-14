#pragma once

#include "pipeline/decoder.hpp"

#include <memory>
#include <string>

namespace ggo::pipeline
{

/// Whether an FFmpeg program with an H.264 decoder is on this machine.
[[nodiscard]] bool ffmpegToolDecoderUsable();

/// Make a decoder that runs the machine's own FFmpeg as a separate program.
[[nodiscard]] std::unique_ptr<Decoder> makeFfmpegToolDecoder(const DecoderSettings& settings);

/// What to tell someone when this backend is not available.
[[nodiscard]] std::string ffmpegToolDecoderAdvice();

} // namespace ggo::pipeline
