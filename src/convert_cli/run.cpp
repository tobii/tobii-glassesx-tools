#include "convert_cli/run.hpp"

#include "convert/convert.hpp"
#include "convert_cli/options.hpp"
#include "version.hpp"

#include <ostream>
#include <string>
#include <vector>

namespace ggo::convert_cli
{
namespace
{

constexpr std::string_view kHelp = "Writes the data files of Tobii Glasses X recordings as JSON Lines or CSV.\n"
                                   "\n"
                                   "usage: glasses-data-convert [options] <recording-directory>...\n"
                                   "\n"
                                   "      --format FORMAT   jsonl (default) or csv\n"
                                   "  -o, --output DIR      write each recording's folder in DIR instead of\n"
                                   "                        beside the recording\n"
                                   "      --force           replace an existing output folder\n"
                                   "      --quiet           warnings and errors only\n"
                                   "      --verbose         report each recording as it finishes\n"
                                   "      --version         version\n"
                                   "  -h, --help            this text\n"
                                   "\n"
                                   "Each recording R is written to a folder R-data, with one file for each\n"
                                   "data file in the recording and a copy of its recording.json.\n";

std::string buildVersionText()
{
    return std::string{"glasses-data-convert "} + kVersion + "\n";
}

} // namespace

std::string_view versionText()
{
    static const std::string text{buildVersionText()};
    return text;
}

std::string_view helpText()
{
    return kHelp;
}

Status run(std::span<char* const> args, std::ostream& out, std::ostream& err)
{
    const auto parsed = parseOptions(args);
    if (std::holds_alternative<std::string>(parsed))
    {
        err << std::get<std::string>(parsed) << "\n\n" << helpText();
        return Status::UsageError;
    }

    const Options options{std::get<Options>(parsed)};

    if (options.wantVersion)
    {
        out << versionText();
        return Status::Ok;
    }

    if (options.wantHelp)
    {
        out << helpText();
        return Status::Ok;
    }

    if (options.recordings.empty())
    {
        err << "no recording directory given\n\n" << helpText();
        return Status::UsageError;
    }

    struct Failure
    {
        std::filesystem::path recording;
        std::string reason;
    };
    std::vector<Failure> failures;

    // One at a time: a conversion is quick next to a video transcode, and running them
    // in turn keeps each recording's warnings together.
    for (const std::filesystem::path& recording : options.recordings)
    {
        convert::ConvertRequest request;
        request.recording = recording;
        request.outputDirectory = options.outputDirectory;
        request.format = options.format;
        request.overwrite = options.overwrite;

        // Warnings are not held back by --quiet: they are about data that was not written
        // as it stands in the recording, which is exactly what a quiet run must not hide.
        request.onWarning = [&err, &recording](const std::string& warning)
        { err << recording.string() << ": warning: " << warning << "\n"; };

        try
        {
            const convert::ConvertResult result{convert::convertRecording(request)};
            if (options.verbosity > 0)
            {
                err << recording.string() << ": " << result.records << " records in " << result.files << " file"
                    << (result.files == 1 ? "" : "s") << " -> " << result.output.string() << "\n";
            }
        }
        catch (const std::exception& error)
        {
            failures.push_back(Failure{recording, error.what()});
        }
    }

    // Each failure named, with its reason: a count alone says something is wrong without
    // saying which recording or why.
    for (const Failure& failure : failures)
    {
        err << failure.recording.string() << ": " << failure.reason << "\n";
    }

    const std::size_t total{options.recordings.size()};
    const std::size_t succeeded{total - failures.size()};
    if (options.verbosity >= 0 || !failures.empty())
    {
        std::ostream& summary{failures.empty() ? out : err};
        summary << succeeded << " of " << total << " recording" << (total == 1 ? "" : "s") << " converted\n";
    }

    return failures.empty() ? Status::Ok : Status::Failed;
}

} // namespace ggo::convert_cli
