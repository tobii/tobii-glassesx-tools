#include "pipeline/process.hpp"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#if !defined(_WIN32)
#include <mutex>

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace ggo::pipeline
{
namespace
{

#if !defined(_WIN32)

/// Arguments in the form exec wants: the program's own name first, null at the end.
/// A pipe whose ends close themselves when a child runs a program.
///
/// Without that, a child inherits every pipe the process happens to hold, including
/// those belonging to other children spawned alongside it. It keeps their ends open,
/// and a parent waiting on one of them never reaches end of file: the writer it waits
/// for has exited, but a copy of the writing end lives on in an unrelated process.
/// Two recordings at once was enough to hang the batch.
///
/// `dup2` clears the flag on the descriptor it writes to, so the three the child is
/// meant to keep survive.
bool makeClosingPipe(int fds[2])
{
#if defined(__linux__)
    return ::pipe2(fds, O_CLOEXEC) == 0;
#else
    // No atomic form here. The spawn lock covers the gap between creating the pipe and
    // marking it, which is the only moment another thread could fork and inherit it.
    if (::pipe(fds) != 0)
    {
        return false;
    }
    return ::fcntl(fds[0], F_SETFD, FD_CLOEXEC) == 0 && ::fcntl(fds[1], F_SETFD, FD_CLOEXEC) == 0;
#endif
}

/// Held from creating a child's pipes until it has been forked. Descriptors are
/// process-wide, so two threads doing this at once can each end up holding the other's.
std::mutex& spawnLock()
{
    static std::mutex lock;
    return lock;
}

/// Where the program is, resolved here rather than by the child.
///
/// Searching PATH means reading the environment and building candidate paths, which
/// allocates. `execvp` does it inside the child, where allocating can wait forever on a
/// lock held by a thread that the fork did not bring along. `execv` takes a path and
/// searches nothing, so the search happens here, where allocating is ordinary.
std::string resolveProgram(const std::string& program)
{
    if (program.find('/') != std::string::npos)
    {
        return program;
    }

    const char* path{std::getenv("PATH")};
    if (path == nullptr)
    {
        return program;
    }

    std::string_view remaining{path};
    while (!remaining.empty())
    {
        const std::size_t separator{remaining.find(':')};
        const std::string_view directory{remaining.substr(0, separator)};

        if (!directory.empty())
        {
            std::string candidate{directory};
            candidate += '/';
            candidate += program;
            if (::access(candidate.c_str(), X_OK) == 0)
            {
                return candidate;
            }
        }

        if (separator == std::string_view::npos)
        {
            break;
        }
        remaining.remove_prefix(separator + 1);
    }

    // Not found: let the child fail on exec and report it, rather than guessing further.
    return program;
}

std::vector<char*> argumentVector(const std::string& program, const std::vector<std::string>& arguments,
                                  std::vector<std::string>& storage)
{
    storage.clear();
    storage.reserve(arguments.size() + 1);
    storage.push_back(program);
    storage.insert(storage.end(), arguments.begin(), arguments.end());

    std::vector<char*> raw;
    raw.reserve(storage.size() + 1);
    for (std::string& one : storage)
    {
        raw.push_back(one.data());
    }
    raw.push_back(nullptr);
    return raw;
}

#endif

} // namespace

#if defined(_WIN32)

// Running a helper program is not implemented for Windows yet. Windows has its own
// encoder through the operating system, which is the better answer there anyway, so
// this reports itself unavailable rather than pretending.

std::optional<std::string> runAndCapture(const std::string&, const std::vector<std::string>&)
{
    return std::nullopt;
}

Subprocess::Subprocess(const std::string&, const std::vector<std::string>&) {}
Subprocess::~Subprocess() = default;
void Subprocess::write(std::span<const std::uint8_t>)
{
    throw std::runtime_error{"not supported here"};
}
bool Subprocess::readSome(std::vector<std::uint8_t>&)
{
    return false;
}
void Subprocess::closeInput() {}
int Subprocess::wait()
{
    return -1;
}
void Subprocess::stop() {}

#else

std::optional<std::string> runAndCapture(const std::string& program, const std::vector<std::string>& arguments)
{
    // Everything the child needs is prepared here, before the fork.
    //
    // A forked child may only call what is safe to call from a signal handler, and holds a
    // copy of every lock the process held at the moment it forked -- including the
    // allocator's, which some other thread may have been holding. Allocating in the child
    // then waits for a lock whose owner does not exist in that process, and waits forever.
    // Building the argument vector allocates, so it is built while there is still only one
    // thread in it to matter.
    const std::string resolved{resolveProgram(program)};
    std::vector<std::string> storage;
    std::vector<char*> raw{argumentVector(program, arguments, storage)};

    const std::lock_guard<std::mutex> spawning{spawnLock()};

    int pipes[2]{-1, -1};
    if (!makeClosingPipe(pipes))
    {
        return std::nullopt;
    }

    const pid_t pid{::fork()};
    if (pid < 0)
    {
        ::close(pipes[0]);
        ::close(pipes[1]);
        return std::nullopt;
    }

    if (pid == 0)
    {
        ::dup2(pipes[1], STDOUT_FILENO);
        ::dup2(pipes[1], STDERR_FILENO);
        ::close(pipes[0]);
        ::close(pipes[1]);

        ::execv(resolved.c_str(), raw.data());
        ::_exit(127);
    }

    ::close(pipes[1]);

    std::string output;
    std::array<char, 4096> chunk{};
    ssize_t got{0};
    while ((got = ::read(pipes[0], chunk.data(), chunk.size())) > 0)
    {
        output.append(chunk.data(), static_cast<std::size_t>(got));
    }
    ::close(pipes[0]);

    int status{0};
    ::waitpid(pid, &status, 0);

    // 127 is what the child reports when the program could not be run at all.
    if (WIFEXITED(status) && WEXITSTATUS(status) == 127)
    {
        return std::nullopt;
    }

    return output;
}

Subprocess::Subprocess(const std::string& program, const std::vector<std::string>& arguments)
{
    // Everything the child needs is prepared here, before the fork.
    //
    // A forked child may only call what is safe to call from a signal handler, and holds a
    // copy of every lock the process held at the moment it forked -- including the
    // allocator's, which some other thread may have been holding. Allocating in the child
    // then waits for a lock whose owner does not exist in that process, and waits forever.
    // Building the argument vector allocates, so it is built while there is still only one
    // thread in it to matter.
    const std::string resolved{resolveProgram(program)};
    std::vector<std::string> storage;
    std::vector<char*> raw{argumentVector(program, arguments, storage)};

    const std::lock_guard<std::mutex> spawning{spawnLock()};

    int toChild[2]{-1, -1};
    int fromChild[2]{-1, -1};

    if (!makeClosingPipe(toChild))
    {
        return;
    }
    if (!makeClosingPipe(fromChild))
    {
        ::close(toChild[0]);
        ::close(toChild[1]);
        return;
    }

    const pid_t pid{::fork()};
    if (pid < 0)
    {
        ::close(toChild[0]);
        ::close(toChild[1]);
        ::close(fromChild[0]);
        ::close(fromChild[1]);
        return;
    }

    if (pid == 0)
    {
        ::dup2(toChild[0], STDIN_FILENO);
        ::dup2(fromChild[1], STDOUT_FILENO);

        // The program's own diagnostics are not ours to print: it reports progress on
        // its error output, and passing that through would bury our own messages.
        const int quiet{::open("/dev/null", O_WRONLY)};
        if (quiet >= 0)
        {
            ::dup2(quiet, STDERR_FILENO);
            ::close(quiet);
        }

        ::close(toChild[0]);
        ::close(toChild[1]);
        ::close(fromChild[0]);
        ::close(fromChild[1]);

        ::execv(resolved.c_str(), raw.data());
        ::_exit(127);
    }

    ::close(toChild[0]);
    ::close(fromChild[1]);

    input_ = toChild[1];
    output_ = fromChild[0];
    pid_ = pid;
    started_ = true;
}

void Subprocess::stop()
{
    if (started_ && !waited_)
    {
        ::kill(pid_, SIGKILL);
    }
}

Subprocess::~Subprocess()
{
    if (input_ >= 0)
    {
        ::close(input_);
    }
    if (output_ >= 0)
    {
        ::close(output_);
    }
    if (started_ && !waited_)
    {
        ::kill(pid_, SIGKILL);
        int status{0};
        ::waitpid(pid_, &status, 0);
    }
}

void Subprocess::write(std::span<const std::uint8_t> bytes)
{
    std::size_t written{0};
    while (written < bytes.size())
    {
        const ssize_t got{::write(input_, bytes.data() + written, bytes.size() - written)};
        if (got <= 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            throw std::runtime_error{std::string{"the encoder stopped accepting frames: "} + std::strerror(errno)};
        }
        written += static_cast<std::size_t>(got);
    }
}

bool Subprocess::readSome(std::vector<std::uint8_t>& into)
{
    std::array<std::uint8_t, 64 * 1024> chunk{};
    const ssize_t got{::read(output_, chunk.data(), chunk.size())};
    if (got <= 0)
    {
        return false;
    }
    into.insert(into.end(), chunk.begin(), chunk.begin() + got);
    return true;
}

void Subprocess::closeInput()
{
    if (input_ >= 0)
    {
        ::close(input_);
        input_ = -1;
    }
}

int Subprocess::wait()
{
    if (!started_ || waited_)
    {
        return status_;
    }
    ::waitpid(pid_, &status_, 0);
    waited_ = true;
    return status_;
}

#endif

} // namespace ggo::pipeline
