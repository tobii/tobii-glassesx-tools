#pragma once

#include <chrono>
#include <cstddef>
#include <mutex>
#include <ostream>
#include <string>
#include <vector>

namespace ggo::cli
{

/// Whether the error stream is a terminal, and so whether a line can be rewritten in
/// place. Somewhere else it cannot, and progress has to be said differently.
[[nodiscard]] bool terminalAttached();

/// One line of progress, as text.
///
/// A free function, and pure, so what it says can be tested without a terminal to write
/// it to or a transcode to produce it. `secondsElapsed` is how long the work has been
/// running, from which the rate and the time remaining follow.
[[nodiscard]] std::string progressLine(std::size_t framesDone, std::size_t framesTotal, std::size_t recordingsDone,
                                       std::size_t recordings, double secondsElapsed);

/// A duration as somebody would say it: "9s", "1m20s", "1h05m".
[[nodiscard]] std::string spokenDuration(double seconds);

/// Reports how far along the work is.
///
/// On a terminal it is one line, rewritten in place. Anywhere else that would be
/// hundreds of overwrites nobody can read, so it becomes an occasional line of its own
/// -- asked for progress, it reports progress, wherever the output happens to go.
///
/// Safe to report to from several threads, because a batch runs several recordings at
/// once and each of them counts its own frames. What is shown is their sum, so the line
/// describes the whole job rather than whichever recording reported last.
class Progress
{
 public:
    Progress(std::size_t recordings, std::ostream& out, bool enabled, bool inPlace);

    Progress(const Progress&) = delete;
    Progress& operator=(const Progress&) = delete;
    Progress(Progress&&) = delete;
    Progress& operator=(Progress&&) = delete;

    ~Progress();

    /// How far one recording has got. Called once per frame, from its own thread.
    void update(std::size_t recording, std::size_t done, std::size_t total);

    /// One recording is finished, however it ended.
    void finished(std::size_t recording);

    /// Take the line away, so whatever is printed next starts on a clean one.
    void clear();

 private:
    void render(bool force);

    std::ostream& out_;
    bool enabled_;
    bool inPlace_;
    std::mutex lock_;
    std::vector<std::size_t> done_;
    std::vector<std::size_t> total_;

    /// Which recordings have ended, so one that failed before reporting a total does not
    /// leave the job looking as though its size is still unknown.
    std::vector<bool> ended_;
    std::size_t recordingsDone_{0};
    std::size_t lastWidth_{0};
    std::chrono::steady_clock::time_point started_{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point lastDrawn_{};
};

} // namespace ggo::cli
