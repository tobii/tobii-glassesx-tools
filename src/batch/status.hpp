#pragma once

namespace ggo::batch
{

/// Exit status of one invocation of any program here. Values are the process exit codes.
enum class Status
{
    Ok = 0,

    /// At least one recording failed. Distinct from a usage error: the request was
    /// understood, and the work is what failed.
    Failed = 1,

    UsageError = 2,
};

} // namespace ggo::batch
