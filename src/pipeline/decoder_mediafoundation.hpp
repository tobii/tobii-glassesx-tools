#pragma once

#include "pipeline/decoder.hpp"

#include <memory>
#include <string>

namespace ggo::pipeline
{

/// Whether the operating system's own H.264 decoder is available.
///
/// It is part of Windows, apart from the editions sold without media features, so on
/// that platform this is the decoder that needs nothing installed and nothing shipped.
[[nodiscard]] bool mediaFoundationDecoderUsable();

/// Make a decoder backed by the operating system's own.
[[nodiscard]] std::unique_ptr<Decoder> makeMediaFoundationDecoder(const DecoderSettings& settings);

/// What to tell someone when it is not available.
[[nodiscard]] std::string mediaFoundationDecoderAdvice();

} // namespace ggo::pipeline
