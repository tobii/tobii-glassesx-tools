#include "convert_cli/options.hpp"

#include "batch/arguments.hpp"

#include <string_view>

namespace ggo::convert_cli
{

std::variant<Options, std::string> parseOptions(std::span<char* const> args)
{
    Options options;

    for (std::size_t i{1}; i < args.size(); ++i)
    {
        const std::string_view arg{args[i]};

        const auto needsValue = [&]() -> bool { return i + 1 < args.size(); };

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
        else if (arg == "--format")
        {
            if (!needsValue())
            {
                return std::string{"--format needs a value"};
            }
            const std::string_view value{args[++i]};
            if (value == "jsonl")
            {
                options.format = convert::Format::JsonLines;
            }
            else if (value == "csv")
            {
                options.format = convert::Format::Csv;
            }
            else
            {
                return "--format expects jsonl or csv, not \"" + std::string{value} + "\"";
            }
        }
        else if (arg == "-o" || arg == "--output")
        {
            if (!needsValue())
            {
                return std::string{arg} + " needs a value";
            }
            options.outputDirectory = std::filesystem::path{std::string_view{args[++i]}};
        }
        else if (arg.starts_with("-") && arg != "-")
        {
            return "unknown option \"" + std::string{arg} + "\"";
        }
        else
        {
            const auto named = batch::recordingDirectories(arg);
            options.recordings.insert(options.recordings.end(), named.begin(), named.end());
        }
    }

    return options;
}

} // namespace ggo::convert_cli
