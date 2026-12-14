#include "cli/options.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <string_view>
#include <thread>
#include <vector>

namespace ggo::cli
{
namespace
{

/// A path with any trailing separators taken off.
///
/// `filename()` of "recording/" is empty, so the name of the output would come out as
/// "-gaze-overlay.mp4" written inside the recording instead of beside it. A shell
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

std::optional<double> toNumber(std::string_view text)
{
    if (text.empty())
    {
        return std::nullopt;
    }

    try
    {
        std::size_t used{0};
        const double value{std::stod(std::string{text}, &used)};
        if (used != text.size() || !std::isfinite(value))
        {
            return std::nullopt;
        }
        return value;
    }
    catch (const std::exception&)
    {
        return std::nullopt;
    }
}

std::optional<std::uint8_t> hexPair(std::string_view text)
{
    unsigned value{0};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
    {
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(value);
}

} // namespace

unsigned Options::workerCount() const
{
    if (jobs > 0)
    {
        return jobs;
    }

    // Some of the machine, not all of it: a transcode is not the only thing running, and
    // each worker holds whole frames.
    const unsigned available{std::max(1U, std::thread::hardware_concurrency())};
    return std::max(1U, std::min(available / 2, 4U));
}

std::optional<marker::Rgba> parseColor(std::string_view text)
{
    static constexpr std::array<std::pair<std::string_view, marker::Rgba>, 8> kNamed{{
        {"red", {255, 0, 0, 255}},
        {"green", {0, 255, 0, 255}},
        {"blue", {0, 0, 255, 255}},
        {"yellow", {255, 255, 0, 255}},
        {"cyan", {0, 255, 255, 255}},
        {"magenta", {255, 0, 255, 255}},
        {"white", {255, 255, 255, 255}},
        {"black", {0, 0, 0, 255}},
    }};

    for (const auto& [name, color] : kNamed)
    {
        if (text == name)
        {
            return color;
        }
    }

    if (text.size() == 7 && text.front() == '#')
    {
        const auto r = hexPair(text.substr(1, 2));
        const auto g = hexPair(text.substr(3, 2));
        const auto b = hexPair(text.substr(5, 2));
        if (r && g && b)
        {
            return marker::Rgba{*r, *g, *b, 255};
        }
    }

    return std::nullopt;
}

std::optional<int> parseRate(std::string_view text)
{
    if (text.empty())
    {
        return std::nullopt;
    }

    double scale{1.0};
    if (text.back() == 'k' || text.back() == 'K')
    {
        scale = 1000.0;
        text.remove_suffix(1);
    }
    else if (text.back() == 'M' || text.back() == 'm')
    {
        scale = 1000000.0;
        text.remove_suffix(1);
    }

    const auto value = toNumber(text);
    if (!value || *value <= 0.0)
    {
        return std::nullopt;
    }

    return static_cast<int>(*value * scale);
}

std::variant<Options, std::string> parseOptions(std::span<char* const> args)
{
    Options options;

    // Options that name a position inside one recording, so they cannot be meant for
    // several. Collected as they are seen so the complaint can name the one used.
    std::vector<std::string> singleOnly;

    for (std::size_t i{1}; i < args.size(); ++i)
    {
        const std::string_view arg{args[i]};

        const auto valueFor = [&](std::string_view name) -> std::variant<std::string_view, std::string>
        {
            if (i + 1 >= args.size())
            {
                return std::string{std::string{name} + " needs a value"};
            }
            ++i;
            return std::string_view{args[i]};
        };

        const auto asText = [](const std::variant<std::string_view, std::string>& v)
        { return std::get<std::string_view>(v); };

        if (arg == "--help" || arg == "-h")
        {
            options.wantHelp = true;
        }
        else if (arg == "--version")
        {
            options.wantVersion = true;
        }
        else if (arg == "--quiet")
        {
            options.verbosity = -1;
        }
        else if (arg == "--verbose")
        {
            ++options.verbosity;
        }
        else if (arg == "--force")
        {
            options.overwrite = true;
        }
        else if (arg == "--progress")
        {
            options.wantProgress = true;
        }
        else if (arg == "-o" || arg == "--output")
        {
            const auto value = valueFor(arg);
            if (std::holds_alternative<std::string>(value))
                return std::get<std::string>(value);
            options.output = std::filesystem::path{asText(value)};
            singleOnly.emplace_back(arg);
        }
        else if (arg == "--start" || arg == "--stop")
        {
            const auto value = valueFor(arg);
            if (std::holds_alternative<std::string>(value))
                return std::get<std::string>(value);
            const auto seconds = toNumber(asText(value));
            if (!seconds || *seconds < 0.0)
            {
                return std::string{arg} + " expects a time in seconds, not \"" + std::string{asText(value)} + "\"";
            }
            (arg == "--start" ? options.startSeconds : options.stopSeconds) = *seconds;
            singleOnly.emplace_back(arg);
        }
        else if (arg == "--radius" || arg == "--thickness")
        {
            const auto value = valueFor(arg);
            if (std::holds_alternative<std::string>(value))
                return std::get<std::string>(value);
            const auto pixels = toNumber(asText(value));
            if (!pixels || *pixels < 0.0)
            {
                return std::string{arg} + " expects a size in pixels, not \"" + std::string{asText(value)} + "\"";
            }
            (arg == "--radius" ? options.marker.radius : options.marker.thickness) = static_cast<float>(*pixels);
        }
        else if (arg == "--opacity")
        {
            const auto value = valueFor(arg);
            if (std::holds_alternative<std::string>(value))
                return std::get<std::string>(value);
            const auto fraction = toNumber(asText(value));
            if (!fraction || *fraction < 0.0 || *fraction > 1.0)
            {
                return std::string{"--opacity expects a fraction between 0 and 1, not \""} +
                       std::string{asText(value)} + "\"";
            }
            options.marker.opacity = static_cast<float>(*fraction);
        }
        // Both spellings are accepted, because both are what someone might type. Ours,
        // everywhere we write it ourselves, is the American one.
        else if (arg == "--color" || arg == "--colour")
        {
            const auto value = valueFor(arg);
            if (std::holds_alternative<std::string>(value))
                return std::get<std::string>(value);
            const auto color = parseColor(asText(value));
            if (!color)
            {
                return std::string{arg} + " expects #rrggbb or a color name, not \"" + std::string{asText(value)} +
                       "\"";
            }
            options.marker.color = *color;
        }
        else if (arg == "--bitrate")
        {
            const auto value = valueFor(arg);
            if (std::holds_alternative<std::string>(value))
                return std::get<std::string>(value);
            const auto rate = parseRate(asText(value));
            if (!rate)
            {
                return std::string{"--bitrate expects a rate such as 8M or 8000k, not \""} +
                       std::string{asText(value)} + "\"";
            }
            options.bitsPerSecond = *rate;
        }
        else if (arg == "--match-size")
        {
            options.matchSize = true;
        }
        else if (arg == "--keyframe-interval")
        {
            const auto value = valueFor(arg);
            if (std::holds_alternative<std::string>(value))
                return std::get<std::string>(value);
            const auto frames = toNumber(asText(value));
            if (!frames || *frames < 1.0)
            {
                return std::string{arg} + " expects a count of frames of one or more, not \"" +
                       std::string{asText(value)} + "\"";
            }
            options.keyFrameInterval = static_cast<int>(*frames);
        }
        else if (arg == "--encoder")
        {
            const auto value = valueFor(arg);
            if (std::holds_alternative<std::string>(value))
                return std::get<std::string>(value);
            options.encoder = std::string{asText(value)};
        }
        else if (arg == "--jobs" || arg == "-j")
        {
            const auto value = valueFor(arg);
            if (std::holds_alternative<std::string>(value))
                return std::get<std::string>(value);
            const auto count = toNumber(asText(value));
            if (!count || *count < 1.0)
            {
                return std::string{arg} + " expects a count of one or more, not \"" + std::string{asText(value)} + "\"";
            }
            options.jobs = static_cast<unsigned>(*count);
        }
        else if (arg.starts_with("-") && arg != "-")
        {
            return "unknown option \"" + std::string{arg} + "\"";
        }
        else
        {
            if (const auto expanded = expand(arg); !expanded.empty())
            {
                options.recordings.insert(options.recordings.end(), expanded.begin(), expanded.end());
            }
            else
            {
                options.recordings.push_back(withoutTrailingSeparator(arg));
            }
        }
    }

    if (options.matchSize && options.bitsPerSecond.has_value())
    {
        // Both name the rate, and they name different ones. Picking a winner quietly
        // would leave whoever wrote the command believing the other had taken effect.
        return std::string{"--match-size and --bitrate both set the rate, so give only one of them"};
    }

    if (!singleOnly.empty() && options.recordings.size() > 1)
    {
        // Rejected rather than applied to each: these name a position in one particular
        // recording, and quietly meaning something different for every one of several is
        // worse than refusing.
        return singleOnly.front() + " applies to a single recording, but " + std::to_string(options.recordings.size()) +
               " were given";
    }

    if (options.startSeconds && options.stopSeconds && *options.startSeconds >= *options.stopSeconds)
    {
        return std::string{"--start must come before --stop"};
    }

    return options;
}

} // namespace ggo::cli
