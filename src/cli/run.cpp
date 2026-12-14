#include "cli/run.hpp"

#include "cli/keep_awake.hpp"
#include "cli/options.hpp"
#include "cli/progress.hpp"
#include "pipeline/decoder.hpp"
#include "pipeline/encoder.hpp"
#include "pipeline/transcode.hpp"
#include "version.hpp"

#include <atomic>
#include <mutex>
#include <ostream>
#include <string>
#include <thread>
#include <vector>

namespace ggo::cli
{
namespace
{

constexpr std::string_view kHelp = "Burns a gaze marker into scene video recorded with Tobii Glasses X.\n"
                                   "\n"
                                   "usage: glasses-gaze-overlay [options] <recording-directory>...\n"
                                   "\n"
                                   "  -o, --output PATH     write here instead of beside the recording\n"
                                   "      --start SECONDS   begin the output at this point in the recording\n"
                                   "      --stop SECONDS    end it at this point\n"
                                   "      --radius PIXELS   marker radius (default 60)\n"
                                   "      --thickness PX    marker thickness (default 10)\n"
                                   "      --color COLOR     #rrggbb or a color name (default red)\n"
                                   "      --opacity FRAC    0 to 1 (default 1)\n"
                                   "      --bitrate RATE    encoder rate, such as 8M (default: aim at the source)\n"
                                   "      --match-size      aim at the recording's own rate, for an output of\n"
                                   "                        about its size, at some cost in picture\n"
                                   "      --keyframe-interval N\n"
                                   "                        at most this many frames between key frames\n"
                                   "                        (default: as often as the source)\n"
                                   "      --encoder NAME    force an encoder backend\n"
                                   "  -j, --jobs N          recordings to process at once\n"
                                   "      --force           overwrite an existing output\n"
                                   "      --progress        report how far along, how fast, and how much is left\n"
                                   "      --quiet           errors and the summary only\n"
                                   "      --verbose         report each recording as it finishes\n"
                                   "      --version         version and available decoder and encoder backends\n"
                                   "  -h, --help            this text\n"

                                   "\n"
                                   "--output, --start and --stop name a position in one recording, so they are\n"
                                   "refused when several are given.\n";

/// A list of backend names, or "none" said plainly rather than left blank: which
/// backend ran is the first question asked when output differs between machines, so
/// having none is worth stating.
std::string listBackends(const std::vector<std::string>& names)
{
    if (names.empty())
    {
        return "none";
    }

    std::string text;
    for (std::size_t i{0}; i < names.size(); ++i)
    {
        text += (i > 0 ? ", " : "") + names[i];
    }
    return text;
}

std::string buildVersionText()
{
    std::string text{"glasses-gaze-overlay "};
    text += kVersion;
    text += "\ndecoders: " + listBackends(pipeline::availableDecoders());
    text += "\nencoders: " + listBackends(pipeline::availableEncoders());
    text += "\n";
    return text;
}

/// What became of one recording.
struct Outcome
{
    std::filesystem::path recording;
    std::string failure; ///< Empty when it succeeded.
    pipeline::TranscodeResult result;
};

pipeline::TranscodeRequest requestFor(const Options& options, const std::filesystem::path& recording)
{
    pipeline::TranscodeRequest request;
    request.recording = recording;
    request.output = options.output;
    request.marker = options.marker;
    request.startSeconds = options.startSeconds;
    request.stopSeconds = options.stopSeconds;
    request.bitsPerSecond = options.bitsPerSecond;
    request.matchSize = options.matchSize;
    request.keyFrameInterval = options.keyFrameInterval;
    request.encoder = options.encoder;
    request.overwrite = options.overwrite;
    return request;
}

/// Run the recordings, at most `workers` at a time.
///
/// Each is independent, so one failing must not stop the others: a batch that abandons
/// its remaining work because of one bad recording wastes everything after it.
std::vector<Outcome> runAll(const Options& options, std::ostream& err)
{
    std::vector<Outcome> outcomes(options.recordings.size());
    std::atomic<std::size_t> next{0};

    // For the whole batch: a computer that sleeps part way through loses frames.
    const KeepAwake awake;
    std::mutex reporting;

    // Only when asked for, and never when asked for quiet as well. Where it goes decides
    // how it is written, not whether it is.
    Progress progress{options.recordings.size(), err, options.wantProgress && options.verbosity >= 0,
                      terminalAttached()};

    const auto worker = [&]()
    {
        for (std::size_t i{next++}; i < options.recordings.size(); i = next++)
        {
            const std::filesystem::path& recording{options.recordings[i]};
            outcomes[i].recording = recording;

            try
            {
                pipeline::TranscodeRequest request{requestFor(options, recording)};
                request.onProgress = [&progress, i](std::size_t done, std::size_t total)
                { progress.update(i, done, total); };

                outcomes[i].result = pipeline::transcode(request);
                if (options.verbosity > 0)
                {
                    const std::lock_guard<std::mutex> lock{reporting};

                    // Out of the way first: a line rewritten in place and a line meant to
                    // stay would otherwise be written over each other.
                    progress.clear();
                    err << recording.string() << ": " << outcomes[i].result.framesWritten << " frames, "
                        << outcomes[i].result.framesWithMarker << " marked -> " << outcomes[i].result.output.string()
                        << "\n";
                }
            }
            catch (const std::exception& error)
            {
                outcomes[i].failure = error.what();
            }

            progress.finished(i);
        }
    };

    const unsigned count{
        std::min<unsigned>(options.workerCount(), static_cast<unsigned>(std::max<std::size_t>(1, outcomes.size())))};

    std::vector<std::thread> threads;
    threads.reserve(count);
    for (unsigned i{0}; i < count; ++i)
    {
        threads.emplace_back(worker);
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }

    progress.clear();
    return outcomes;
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
    pipeline::quietLibraryLogging();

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

    const std::vector<Outcome> outcomes{runAll(options, err)};

    std::size_t succeeded{0};
    for (const Outcome& outcome : outcomes)
    {
        if (outcome.failure.empty())
        {
            ++succeeded;
        }
    }

    // Failures are named individually. A count alone tells someone that something is
    // wrong without telling them which recording or why.
    for (const Outcome& outcome : outcomes)
    {
        if (!outcome.failure.empty())
        {
            err << outcome.recording.string() << ": " << outcome.failure << "\n";
        }
    }

    if (options.verbosity >= 0)
    {
        std::ostream& summary{succeeded == outcomes.size() ? out : err};
        summary << succeeded << " of " << outcomes.size() << " recording" << (outcomes.size() == 1 ? "" : "s")
                << " transcoded\n";
    }

    return succeeded == outcomes.size() ? Status::Ok : Status::Failed;
}

} // namespace ggo::cli
