#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ggo::pipeline
{

/// Run a program to completion and return what it wrote, or nothing if it could not be
/// run at all.
///
/// Used to ask a program what it can do before deciding to rely on it.
[[nodiscard]] std::optional<std::string> runAndCapture(const std::string& program,
                                                       const std::vector<std::string>& arguments);

/// A running program with its input and output connected to us.
///
/// Running a separate program, rather than loading a library into this one, is what
/// makes it safe to use the machine's own media tools: this program already carries its
/// own copy of those libraries, and a second copy in the same process would be two sets
/// of the same names with no way to say which is meant.
class Subprocess
{
 public:
    Subprocess(const std::string& program, const std::vector<std::string>& arguments);
    ~Subprocess();

    Subprocess(const Subprocess&) = delete;
    Subprocess& operator=(const Subprocess&) = delete;
    Subprocess(Subprocess&&) = delete;
    Subprocess& operator=(Subprocess&&) = delete;

    /// Whether the program started.
    [[nodiscard]] bool started() const { return started_; }

    /// Write to the program's input. Throws if it can no longer be written to.
    void write(std::span<const std::uint8_t> bytes);

    /// Read whatever output is ready, appending it. Returns false at end of output.
    bool readSome(std::vector<std::uint8_t>& into);

    /// Tell the program there is no more input.
    void closeInput();

    /// Wait for it to finish, returning its exit status.
    int wait();

    /// End the program now, without waiting for it to finish what it was given. Its
    /// output ends and writing to it fails; wait() still has to be called.
    void stop();

 private:
    bool started_{false};
    int input_{-1};
    int output_{-1};
    int pid_{-1};
    bool waited_{false};
    int status_{0};
};

} // namespace ggo::pipeline
