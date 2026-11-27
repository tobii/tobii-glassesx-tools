#pragma once

#include <iosfwd>
#include <span>
#include <string_view>

namespace ggo::cli
{

/// Exit status of one invocation. Values are the process exit codes.
enum class Status
{
    Ok = 0,

    /// At least one recording could not be transcoded. Distinct from a usage error:
    /// the request was understood, and the work is what failed.
    Failed = 1,

    UsageError = 2,
};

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
