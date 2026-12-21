#include "batch/arguments.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace ggo::batch
{
namespace
{

/// A path with any trailing separators taken off.
///
/// `filename()` of "recording/" is empty, so the name of the output would come out as
/// "-gaze-overlay.mp4", or the output folder as "-data", written inside the recording instead of beside it. A shell
/// expanding `*/` hands over exactly that form, so the documented way of naming several
/// recordings produced exactly that.
std::filesystem::path withoutTrailingSeparator(std::string_view argument)
{
    // A lone separator is the root, and a drive letter keeps its own, since "C:" and
    // "C:\\" do not mean the same place.
    while (argument.size() > 1 && (argument.back() == '/' || argument.back() == '\\') &&
           argument[argument.size() - 2] != ':')
    {
        argument.remove_suffix(1);
    }
    return std::filesystem::path{argument};
}

/// Whether `name` matches a pattern of literal characters, `*` and `?`.
bool matches(std::string_view name, std::string_view pattern)
{
    // One star at a time, and the walk never goes backwards: on a mismatch it returns to
    // the last star and advances the name by one. That is enough for these patterns and
    // avoids the exponential backtracking a recursive version invites.
    std::size_t n{0};
    std::size_t p{0};
    std::size_t starAt{std::string_view::npos};
    std::size_t retryAt{0};

    while (n < name.size())
    {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == name[n]))
        {
            ++n;
            ++p;
        }
        else if (p < pattern.size() && pattern[p] == '*')
        {
            starAt = p++;
            retryAt = n;
        }
        else if (starAt != std::string_view::npos)
        {
            p = starAt + 1;
            n = ++retryAt;
        }
        else
        {
            return false;
        }
    }

    while (p < pattern.size() && pattern[p] == '*')
    {
        ++p;
    }
    return p == pattern.size();
}

/// The paths a wildcard argument stands for, in name order.
///
/// A POSIX shell does this before the program starts, so there a wildcard never reaches
/// here. Windows shells do not, and neither does the C runtime there, so the batch
/// command as the README writes it would otherwise arrive whole and be read as the name
/// of a directory that cannot exist.
///
/// Only the last part of the path is matched, and only when it holds a wildcard. A
/// trailing separator means directories alone, as it does in a shell. Nothing matching
/// gives nothing back, and the caller keeps the argument so the failure still names what
/// was asked for.
std::vector<std::filesystem::path> expand(std::string_view argument)
{
    const bool directoriesOnly{argument.ends_with('/') || argument.ends_with('\\')};
    while (!argument.empty() && (argument.back() == '/' || argument.back() == '\\'))
    {
        argument.remove_suffix(1);
    }

    const std::filesystem::path pattern{argument};
    const std::string last{pattern.filename().string()};
    if (last.find_first_of("*?") == std::string::npos)
    {
        return {};
    }

    std::filesystem::path parent{pattern.parent_path()};
    if (parent.empty())
    {
        parent = ".";
    }

    std::error_code ec;
    std::vector<std::filesystem::path> found;
    for (const auto& entry : std::filesystem::directory_iterator{parent, ec})
    {
        if (directoriesOnly && !entry.is_directory(ec))
        {
            continue;
        }
        if (matches(entry.path().filename().string(), last))
        {
            found.push_back(entry.path());
        }
    }

    std::sort(found.begin(), found.end());
    return found;
}

} // namespace

std::vector<std::filesystem::path> recordingDirectories(std::string_view argument)
{
    if (auto expanded = expand(argument); !expanded.empty())
    {
        return expanded;
    }
    return {withoutTrailingSeparator(argument)};
}

} // namespace ggo::batch
