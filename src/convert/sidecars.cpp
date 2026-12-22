#include "convert/sidecars.hpp"

#include <array>

namespace ggo::convert
{
namespace
{

constexpr std::string_view kSuffix{".pb.gz"};

// From the Glasses X recording format guide's table of recording contents.
constexpr std::array<Sidecar, 9> kSidecars{{
    {"gaze2d.pb.gz", "Gaze2D"},
    {"gaze3d.pb.gz", "Gaze3D"},
    {"accelerometergyro.pb.gz", "AccelerometerGyro"},
    {"magnetometer.pb.gz", "Magnetometer"},
    {"scenecameradata.pb.gz", "SceneCameraData"},
    {"glassesevents.pb.gz", "GlassesEvent"},
    {"userevents.pb.gz", "UserEvent"},
    {"utcmapping.pb.gz", "UtcTimeMapping"},
    {"geographiccoordinates.pb.gz", "GeographicalCoordinates"},
}};

} // namespace

std::span<const Sidecar> knownSidecars()
{
    return kSidecars;
}

const Sidecar* sidecarNamed(std::string_view fileName)
{
    for (const Sidecar& sidecar : kSidecars)
    {
        if (sidecar.file == fileName)
        {
            return &sidecar;
        }
    }
    return nullptr;
}

std::string_view outputStem(const Sidecar& sidecar)
{
    std::string_view stem{sidecar.file};
    stem.remove_suffix(kSuffix.size());
    return stem;
}

} // namespace ggo::convert
