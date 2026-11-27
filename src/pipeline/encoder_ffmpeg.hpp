#pragma once

#include "pipeline/encoder.hpp"

#include <memory>
#include <string>

namespace ggo::pipeline
{

/// Whether an FFmpeg program with an H.264 encoder is on this machine.
[[nodiscard]] bool ffmpegToolUsable();

/// Make an encoder that runs the machine's own FFmpeg as a separate program.
[[nodiscard]] std::unique_ptr<Encoder> makeFfmpegToolEncoder(const EncoderSettings& settings);

/// What to tell someone when this backend is not available.
[[nodiscard]] std::string ffmpegToolAdvice();

} // namespace ggo::pipeline
