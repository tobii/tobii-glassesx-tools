#pragma once

#include "pipeline/encoder.hpp"

#include <memory>
#include <string>

namespace ggo::pipeline
{

/// Whether the operating system's own H.264 encoder is available.
///
/// It is part of macOS, so on that platform this is the encoder that needs nothing
/// installed and nothing shipped.
[[nodiscard]] bool videoToolboxUsable();

/// Make an encoder backed by the operating system's own.
[[nodiscard]] std::unique_ptr<Encoder> makeVideoToolboxEncoder(const EncoderSettings& settings);

/// What to tell someone when it is not available.
[[nodiscard]] std::string videoToolboxAdvice();

} // namespace ggo::pipeline
