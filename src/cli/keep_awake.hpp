#pragma once

namespace ggo::cli
{

/// Keeps the computer from going to sleep while it exists.
///
/// A computer that sleeps part way through a recording stops the system's own encoder
/// with it, and the frames it was working on are lost, so the run fails after the time
/// asleep. Holding this for the run asks the system not to sleep. The display may still
/// turn off, and a lid closed or a sleep asked for by hand still wins.
///
/// Where the system offers no way to ask, or refuses, this does nothing: the run is
/// then exactly as it would be without it.
class KeepAwake
{
 public:
    KeepAwake();
    ~KeepAwake();

    KeepAwake(const KeepAwake&) = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;
    KeepAwake(KeepAwake&&) = delete;
    KeepAwake& operator=(KeepAwake&&) = delete;

 private:
    // The system's handles for the two requests on macOS; unused elsewhere.
    unsigned int idleSleep_{0};
    unsigned int systemSleep_{0};
};

} // namespace ggo::cli
