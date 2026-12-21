#pragma once

#include <filesystem>
#include <string_view>
#include <vector>

namespace ggo::batch
{

/// The recording directories one command-line argument names.
///
/// A wildcard in the argument's last part stands for every entry it matches, in name
/// order, and a trailing separator restricts that to directories (SPEC 9). An argument
/// with no wildcard, or one that matches nothing, is kept as it was given, less any
/// trailing separator, so that the failure that follows names what was asked for.
[[nodiscard]] std::vector<std::filesystem::path> recordingDirectories(std::string_view argument);

} // namespace ggo::batch
