#include "cli/keep_awake.hpp"

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

#include <initializer_list>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace ggo::cli
{

#if defined(__APPLE__)

namespace
{

IOPMAssertionID hold(CFStringRef type)
{
    IOPMAssertionID id{kIOPMNullAssertionID};
    if (IOPMAssertionCreateWithName(type, kIOPMAssertionLevelOn, CFSTR("glasses-gaze-overlay is transcoding"), &id) !=
        kIOReturnSuccess)
    {
        return kIOPMNullAssertionID;
    }
    return id;
}

} // namespace

// Two requests, because each covers what the other does not. Idle sleep is held off on
// battery as well. System sleep is held off only on mains power, but that includes the
// short wakes a sleeping Mac makes for the network, which the idle request does not.
KeepAwake::KeepAwake()
    : idleSleep_{hold(kIOPMAssertionTypePreventUserIdleSystemSleep)}, systemSleep_{
                                                                          hold(kIOPMAssertionTypePreventSystemSleep)}
{
}

KeepAwake::~KeepAwake()
{
    for (const IOPMAssertionID id : {idleSleep_, systemSleep_})
    {
        if (id != kIOPMNullAssertionID)
        {
            IOPMAssertionRelease(id);
        }
    }
}

#elif defined(_WIN32)

// Set for the process and cleared again; nothing to keep.
KeepAwake::KeepAwake()
{
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
}

KeepAwake::~KeepAwake()
{
    SetThreadExecutionState(ES_CONTINUOUS);
}

#else

// Linux has no one way to ask that every system honours, so nothing is asked.
KeepAwake::KeepAwake() = default;
KeepAwake::~KeepAwake() = default;

#endif

} // namespace ggo::cli
