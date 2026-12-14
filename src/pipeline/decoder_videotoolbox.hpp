#pragma once

#include "pipeline/decoder.hpp"

#include <memory>
#include <string>

namespace ggo::pipeline
{

/// Whether the operating system's own H.264 decoder is available.
///
/// It is part of macOS, so on that platform this is the decoder that needs nothing
/// installed and nothing shipped.
[[nodiscard]] bool videoToolboxDecoderUsable();

/// Make a decoder backed by the operating system's own.
[[nodiscard]] std::unique_ptr<Decoder> makeVideoToolboxDecoder(const DecoderSettings& settings);

/// What to tell someone when it is not available.
[[nodiscard]] std::string videoToolboxDecoderAdvice();

} // namespace ggo::pipeline
