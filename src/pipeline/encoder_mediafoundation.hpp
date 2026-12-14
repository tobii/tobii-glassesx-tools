#pragma once

#include "pipeline/encoder.hpp"

#include <memory>
#include <string>

namespace ggo::pipeline
{

/// Whether the operating system's own H.264 encoder is available.
///
/// It is part of Windows, so on that platform this is the encoder that needs nothing
/// installed and nothing shipped. It is absent from a few editions: the N and KN
/// editions sold without media features, and server installations without the desktop
/// components.
[[nodiscard]] bool mediaFoundationUsable();

/// Make an encoder backed by the operating system's own.
[[nodiscard]] std::unique_ptr<Encoder> makeMediaFoundationEncoder(const EncoderSettings& settings);

/// What to tell someone when it is not available.
[[nodiscard]] std::string mediaFoundationAdvice();

} // namespace ggo::pipeline
