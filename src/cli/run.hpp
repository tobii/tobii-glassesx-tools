#pragma once

#include "batch/status.hpp"

#include <iosfwd>
#include <span>
#include <string_view>

namespace ggo::cli
{

using Status = batch::Status;

/// Text printed by --version: the program, its version, and the encoders available.
std::string_view versionText();

/// Text printed by --help.
std::string_view helpText();

/// Run one invocation. `args` includes the program name at index 0.
///
/// Output goes to the given streams rather than to the process streams, so a caller —
/// including a test — decides where it lands.
Status run(std::span<char* const> args, std::ostream& out, std::ostream& err);

} // namespace ggo::cli
