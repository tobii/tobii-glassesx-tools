#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>

namespace ggo::convert
{

enum class Format
{
    JsonLines,
    Csv,
};

/// What to convert, and where.
struct ConvertRequest
{
    std::filesystem::path recording;

    /// The folder to write the output folder in. Empty means beside the recording.
    std::filesystem::path outputDirectory;

    Format format{Format::JsonLines};

    /// Replace an existing output folder.
    bool overwrite{false};

    /// Called with each warning as it arises: something the caller should hear about
    /// that does not stop the conversion.
    std::function<void(const std::string&)> onWarning;
};

struct ConvertResult
{
    std::filesystem::path output;
    std::size_t files{0};
    std::size_t records{0};
};

/// The output folder a request writes to (SPEC-glasses-data-convert 5).
[[nodiscard]] std::filesystem::path outputFolder(const ConvertRequest& request);

/// Convert one recording's data files.
/// Throws std::runtime_error, naming the cause, for any failure in
/// SPEC-glasses-data-convert 7. The output folder appears only once it is complete.
ConvertResult convertRecording(const ConvertRequest& request);

} // namespace ggo::convert
