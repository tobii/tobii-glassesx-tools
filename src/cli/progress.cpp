#include "cli/progress.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace ggo::cli
{
namespace
{

/// How often the line may be rewritten where it replaces itself. Once per frame would
/// be hundreds of times a second, which costs more than the work being reported and
/// reads as a flicker.
constexpr auto kRedrawInterval{std::chrono::milliseconds{100}};

/// How often to say anything where each report is a new line and they all stay. Rarely,
/// because the point is a readable trickle in a log rather than a wall of it.
constexpr auto kLogInterval{std::chrono::seconds{2}};

} // namespace

bool terminalAttached()
{
#if defined(_WIN32)
    return _isatty(_fileno(stderr)) != 0;
#else
    return ::isatty(STDERR_FILENO) == 1;
#endif
}

std::string spokenDuration(double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0.0)
    {
        return "?";
    }

    const auto whole{static_cast<long long>(std::llround(seconds))};
    const long long hours{whole / 3600};
    const long long minutes{(whole % 3600) / 60};
    const long long remainder{whole % 60};

    std::ostringstream text;
    if (hours > 0)
    {
        // Minutes padded, because "1h5m" reads as an hour and fifty minutes at a glance.
        text << hours << "h" << (minutes < 10 ? "0" : "") << minutes << "m";
    }
    else if (minutes > 0)
    {
        text << minutes << "m" << (remainder < 10 ? "0" : "") << remainder << "s";
    }
    else
    {
        text << remainder << "s";
    }
    return text.str();
}

std::string progressLine(std::size_t framesDone, std::size_t framesTotal, std::size_t recordingsDone,
                         std::size_t recordings, double secondsElapsed)
{
    std::ostringstream line;

    // Only worth saying when there is more than one, and then it is the first thing
    // somebody wants to know.
    if (recordings > 1)
    {
        line << recordingsDone << "/" << recordings << " recordings  ";
    }

    if (framesTotal > 0)
    {
        const double fraction{static_cast<double>(framesDone) / static_cast<double>(framesTotal)};
        line << static_cast<int>(std::lround(fraction * 100.0)) << "%  ";
    }

    line << framesDone;
    if (framesTotal > 0)
    {
        line << "/" << framesTotal;
    }
    line << ((framesDone == 1 && framesTotal == 0) ? " frame" : " frames");

    // A rate needs some time to mean anything. Before that it says more about when the
    // first frame happened to land than about how fast the work is going.
    if (secondsElapsed >= 0.5 && framesDone > 0)
    {
        const double rate{static_cast<double>(framesDone) / secondsElapsed};
        line << "  " << static_cast<int>(std::lround(rate)) << " fps";

        if (framesTotal > framesDone && rate > 0.0)
        {
            const double remaining{static_cast<double>(framesTotal - framesDone) / rate};
            line << "  " << spokenDuration(remaining) << " left";
        }
    }

    return line.str();
}

Progress::Progress(std::size_t recordings, std::ostream& out, bool enabled, bool inPlace)
    : out_{out}, enabled_{enabled}, inPlace_{inPlace}, done_(recordings, 0), total_(recordings, 0),
      ended_(recordings, false)
{
}

Progress::~Progress()
{
    clear();
}

void Progress::update(std::size_t recording, std::size_t done, std::size_t total)
{
    if (!enabled_)
    {
        return;
    }

    const std::lock_guard<std::mutex> held{lock_};
    if (recording < done_.size())
    {
        done_[recording] = done;
        total_[recording] = total;
    }
    render(false);
}

void Progress::finished(std::size_t recording)
{
    if (!enabled_)
    {
        return;
    }

    const std::lock_guard<std::mutex> held{lock_};
    if (recording < done_.size() && total_[recording] > 0)
    {
        // So a finished recording counts whole, even if its last frame never reported:
        // an encoder that fails halfway should not leave the total looking short.
        done_[recording] = total_[recording];
    }
    if (recording < ended_.size())
    {
        ended_[recording] = true;
    }
    ++recordingsDone_;
    render(true);
}

void Progress::clear()
{
    const std::lock_guard<std::mutex> held{lock_};
    if (!enabled_ || !inPlace_ || lastWidth_ == 0)
    {
        return;
    }

    out_ << "\r" << std::string(lastWidth_, ' ') << "\r";
    out_.flush();
    lastWidth_ = 0;
}

void Progress::render(bool force)
{
    const auto now{std::chrono::steady_clock::now()};
    const auto interval{inPlace_ ? std::chrono::steady_clock::duration{kRedrawInterval}
                                 : std::chrono::steady_clock::duration{kLogInterval}};
    if (!force && now - lastDrawn_ < interval)
    {
        return;
    }
    lastDrawn_ = now;

    std::size_t framesDone{0};
    std::size_t framesTotal{0};
    bool sizeKnown{true};
    for (std::size_t i{0}; i < done_.size(); ++i)
    {
        framesDone += done_[i];
        framesTotal += total_[i];

        // A recording that has not started yet has not said how long it is.
        if (total_[i] == 0 && !ended_[i])
        {
            sizeKnown = false;
        }
    }

    // A fraction of a total that is still growing is worse than no fraction at all: with
    // more recordings than workers it would read high and then fall as the rest begin,
    // which is a progress bar going backwards. Passing no total says frames and rate and
    // leaves out the share and the estimate until they mean something.
    const double elapsed{std::chrono::duration<double>(now - started_).count()};
    const std::string line{
        progressLine(framesDone, sizeKnown ? framesTotal : 0, recordingsDone_, done_.size(), elapsed)};

    if (!inPlace_)
    {
        out_ << line << "\n";
        out_.flush();
        return;
    }

    // Padded to cover whatever was there before, so a line that grows shorter does not
    // leave the tail of the previous one behind it.
    out_ << "\r" << line;
    if (line.size() < lastWidth_)
    {
        out_ << std::string(lastWidth_ - line.size(), ' ');
    }
    out_.flush();
    lastWidth_ = line.size();
}

} // namespace ggo::cli
