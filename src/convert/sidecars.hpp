#pragma once

#include <span>
#include <string_view>

namespace ggo::convert
{

/// A data file of a recording, and the message each of its records holds.
///
/// A protobuf record does not say which message it is, so this pairing is what tells
/// the converter how to read a file. It is the one thing about the data that is
/// compiled in; the messages themselves come from the recording's own schema.
struct Sidecar
{
    std::string_view file;
    std::string_view message;
};

/// Every data file the converter knows, in the order their outputs are written.
[[nodiscard]] std::span<const Sidecar> knownSidecars();

/// The data file with this name, or nullptr if it is not one the converter knows.
[[nodiscard]] const Sidecar* sidecarNamed(std::string_view fileName);

/// The file's name without its ".pb.gz" ending, which names its output.
[[nodiscard]] std::string_view outputStem(const Sidecar& sidecar);

} // namespace ggo::convert
