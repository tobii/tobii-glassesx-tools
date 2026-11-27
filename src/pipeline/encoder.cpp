#include "pipeline/encoder.hpp"

#include "pipeline/encoder_ffmpeg.hpp"
#include "pipeline/encoder_mediafoundation.hpp"
#include "pipeline/encoder_videotoolbox.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace ggo::pipeline
{
namespace
{

/// Backends are added here as each platform's encoder is written.
///
/// A list rather than a compile-time choice, because a platform's encoder can be
/// missing at run time: what is available has to be discovered, not assumed.
struct Backend
{
    std::string name;
    bool (*usable)();
    std::unique_ptr<Encoder> (*make)(const EncoderSettings&);

    /// What to tell someone when this backend is not available. A message that only
    /// says something is missing leaves the reader to work out what and from where.
    std::string (*advice)();
};

const std::vector<Backend>& backends()
{
    static const std::vector<Backend> registry{
        // The operating system's own first where there is one: it needs nothing
        // installed and nothing shipped, which is the whole reason for preferring a
        // platform encoder.
        Backend{"mediafoundation", &mediaFoundationUsable, &makeMediaFoundationEncoder, &mediaFoundationAdvice},
        Backend{"videotoolbox", &videoToolboxUsable, &makeVideoToolboxEncoder, &videoToolboxAdvice},

        // Then the machine's own ffmpeg program, which is what Linux has. It runs as a
        // separate program, so nothing of it is linked or shipped.
        Backend{"ffmpeg", &ffmpegToolUsable, &makeFfmpegToolEncoder, &ffmpegToolAdvice},
    };
    return registry;
}

} // namespace

std::vector<std::string> availableEncoders()
{
    std::vector<std::string> names;
    for (const Backend& backend : backends())
    {
        if (backend.usable())
        {
            names.push_back(backend.name);
        }
    }
    return names;
}

std::unique_ptr<Encoder> makeEncoder(const EncoderSettings& settings, std::string_view name)
{
    const std::vector<std::string> available{availableEncoders()};

    const auto listAvailable = [&available]
    {
        if (available.empty())
        {
            return std::string{"none are available here"};
        }

        std::string list{"available: "};
        for (std::size_t i{0}; i < available.size(); ++i)
        {
            list += (i > 0 ? ", " : "") + available[i];
        }
        return list;
    };

    // A named request is answered first, even when nothing is available at all. Someone
    // who asked for a particular encoder needs to see the name they asked for: they may
    // have mistyped it, and a message about encoders in general would not tell them.
    if (!name.empty())
    {
        const auto wanted = std::find_if(backends().begin(), backends().end(),
                                         [name](const Backend& backend) { return backend.name == name; });

        if (wanted == backends().end() || !wanted->usable())
        {
            throw std::runtime_error{"encoder \"" + std::string{name} + "\" is not available here; " + listAvailable()};
        }

        return wanted->make(settings);
    }

    for (const Backend& backend : backends())
    {
        if (backend.usable())
        {
            return backend.make(settings);
        }
    }

    std::string message{"no H.264 encoder is available. This program ships no encoder of its own, so one has to be "
                        "present on this machine.\n"};

    for (const Backend& backend : backends())
    {
        if (backend.advice == nullptr)
        {
            continue;
        }

        // A backend with nothing to say has nothing to do with this platform.
        const std::string advice{backend.advice()};
        if (!advice.empty())
        {
            message += "\n" + advice + "\n";
        }
    }

    throw std::runtime_error{message};
}

} // namespace ggo::pipeline
