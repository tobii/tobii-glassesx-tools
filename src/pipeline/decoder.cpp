#include "pipeline/decoder.hpp"

#include "pipeline/decoder_ffmpeg.hpp"
#include "pipeline/decoder_mediafoundation.hpp"
#include "pipeline/decoder_videotoolbox.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace ggo::pipeline
{
namespace
{

/// Backends are added here as each platform's decoder is written, in the same order
/// as the encoders and for the same reasons: see encoder.cpp.
struct Backend
{
    std::string name;
    bool (*usable)();
    std::unique_ptr<Decoder> (*make)(const DecoderSettings&);

    /// What to tell someone when this backend is not available.
    std::string (*advice)();
};

const std::vector<Backend>& backends()
{
    static const std::vector<Backend> registry{
        // Part of Windows.
        Backend{"mediafoundation", &mediaFoundationDecoderUsable, &makeMediaFoundationDecoder,
                &mediaFoundationDecoderAdvice},
        // Part of macOS.
        Backend{"videotoolbox", &videoToolboxDecoderUsable, &makeVideoToolboxDecoder, &videoToolboxDecoderAdvice},
        // The machine's own ffmpeg program, which is what Linux has. It runs as a
        // separate program, so nothing of it is linked or shipped.
        Backend{"ffmpeg", &ffmpegToolDecoderUsable, &makeFfmpegToolDecoder, &ffmpegToolDecoderAdvice},
    };
    return registry;
}

} // namespace

std::vector<std::string> availableDecoders()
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

std::unique_ptr<Decoder> makeDecoder(const DecoderSettings& settings, std::string_view name)
{
    const std::vector<std::string> available{availableDecoders()};

    if (!name.empty())
    {
        const auto wanted = std::find_if(backends().begin(), backends().end(),
                                         [name](const Backend& backend) { return backend.name == name; });

        if (wanted == backends().end() || !wanted->usable())
        {
            std::string list{available.empty() ? "none are available here" : "available: "};
            for (std::size_t i{0}; i < available.size(); ++i)
            {
                list += (i > 0 ? ", " : "") + available[i];
            }
            throw std::runtime_error{"decoder \"" + std::string{name} + "\" is not available here; " + list};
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

    std::string message{"no H.264 decoder is available. This program ships no decoder of its own, so one has to be "
                        "present on this machine.\n"};

    for (const Backend& backend : backends())
    {
        const std::string advice{backend.advice()};
        if (!advice.empty())
        {
            message += "\n" + advice + "\n";
        }
    }

    throw std::runtime_error{message};
}

} // namespace ggo::pipeline
