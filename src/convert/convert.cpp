#include "convert/convert.hpp"

#include "convert/csv.hpp"
#include "convert/json.hpp"
#include "convert/sidecars.hpp"
#include "recording/schema.hpp"
#include "recording/stream.hpp"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/dynamic_message.h>
#include <google/protobuf/message.h>
#include <google/protobuf/unknown_field_set.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace ggo::convert
{
namespace
{

namespace fs = std::filesystem;
using google::protobuf::Descriptor;
using google::protobuf::FieldDescriptor;
using google::protobuf::Message;

constexpr std::string_view kSchemaFile{"glassesdata.proto"};
constexpr std::string_view kMetadataFile{"recording.json"};

/// A data file present in the recording, with what reading it needs.
struct Present
{
    const Sidecar* sidecar{nullptr};
    const Descriptor* message{nullptr};
    std::optional<CsvLayout> layout;
};

/// Whether a record, or any message set within it, holds fields the schema does not
/// declare.
bool hasUndeclaredFields(const Message& message)
{
    const auto* r = message.GetReflection();
    if (!r->GetUnknownFields(message).empty())
    {
        return true;
    }

    std::vector<const FieldDescriptor*> set;
    r->ListFields(message, &set);
    for (const FieldDescriptor* field : set)
    {
        if (field->cpp_type() != FieldDescriptor::CPPTYPE_MESSAGE)
        {
            continue;
        }
        if (field->is_repeated())
        {
            for (int i{0}; i < r->FieldSize(message, field); ++i)
            {
                if (hasUndeclaredFields(r->GetRepeatedMessage(message, field, i)))
                {
                    return true;
                }
            }
        }
        else if (hasUndeclaredFields(r->GetMessage(message, field)))
        {
            return true;
        }
    }
    return false;
}

/// A folder that is removed again unless it is kept, so a failure part way through
/// leaves nothing behind.
class Scratch
{
 public:
    explicit Scratch(fs::path path) : path_{std::move(path)} {}
    ~Scratch()
    {
        if (!kept_)
        {
            std::error_code ec;
            fs::remove_all(path_, ec);
        }
    }

    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;

    [[nodiscard]] const fs::path& path() const { return path_; }
    void keep() { kept_ = true; }

 private:
    fs::path path_;
    bool kept_{false};
};

/// A name beside `final` that no other run is using.
fs::path scratchBeside(const fs::path& final)
{
    std::random_device random;
    for (int attempt{0}; attempt < 16; ++attempt)
    {
        const fs::path candidate{final.string() + ".partial-" + std::to_string(random())};
        std::error_code ec;
        if (fs::create_directory(candidate, ec))
        {
            return candidate;
        }
    }
    throw std::runtime_error{"cannot create a temporary folder beside " + final.string()};
}

std::size_t writeSidecar(const fs::path& recording, const Present& present, Format format, const fs::path& into,
                         const std::function<void(const std::string&)>& warn)
{
    const std::string file{present.sidecar->file};

    recording::RecordStream stream;
    try
    {
        stream = recording::RecordStream::fromFile(recording / file);
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error{file + ": " + error.what()};
    }

    const std::string extension{format == Format::Csv ? ".csv" : ".jsonl"};
    const fs::path target{into / (std::string{outputStem(*present.sidecar)} + extension)};
    std::ofstream out{target, std::ios::binary};
    if (!out)
    {
        throw std::runtime_error{"cannot write " + target.string()};
    }

    google::protobuf::DynamicMessageFactory factory;
    const std::unique_ptr<Message> record{factory.GetPrototype(present.message)->New()};

    if (present.layout)
    {
        out << present.layout->header() << '\n';
    }

    std::size_t undeclared{0};
    std::size_t index{0};
    for (const auto bytes : stream.records())
    {
        ++index;
        record->Clear();
        if (!record->ParseFromArray(bytes.data(), static_cast<int>(bytes.size())))
        {
            throw std::runtime_error{file + ": record " + std::to_string(index) + " cannot be read as " +
                                     std::string{present.sidecar->message}};
        }

        if (hasUndeclaredFields(*record))
        {
            ++undeclared;
        }

        out << (present.layout ? present.layout->row(*record) : toJsonLine(*record)) << '\n';
    }

    out.close();
    if (!out)
    {
        throw std::runtime_error{"cannot write " + target.string()};
    }

    if (stream.truncated())
    {
        warn(file + ": the file ends part way through a record; the " + std::to_string(index) +
             (index == 1 ? " record before it was written" : " records before it were written"));
    }
    if (undeclared > 0)
    {
        warn(file + ": " + std::to_string(undeclared) + (undeclared == 1 ? " record holds" : " records hold") +
             " fields the schema does not declare; those fields were not written");
    }

    return index;
}

} // namespace

fs::path outputFolder(const ConvertRequest& request)
{
    const fs::path name{request.recording.filename().string() + "-data"};
    const fs::path directory{request.outputDirectory.empty() ? request.recording.parent_path()
                                                             : request.outputDirectory};
    return directory / name;
}

ConvertResult convertRecording(const ConvertRequest& request)
{
    const auto warn = [&request](const std::string& message)
    {
        if (request.onWarning)
        {
            request.onWarning(message);
        }
    };

    std::error_code ec;
    if (!fs::is_directory(request.recording, ec))
    {
        throw std::runtime_error{"not a recording directory: " + request.recording.string()};
    }

    ConvertResult result;
    result.output = outputFolder(request);

    // Before anything is read: finding this out after converting would waste the work.
    if (fs::exists(result.output, ec) && !request.overwrite)
    {
        throw std::runtime_error{result.output.string() + " already exists; use --force to replace it"};
    }

    // What is there, in the order outputs are written. Unknown data files are reported
    // rather than passed over: the tool cannot know their message, and saying nothing
    // would leave the reader believing everything was converted.
    std::vector<Present> present;
    for (const Sidecar& sidecar : knownSidecars())
    {
        if (fs::is_regular_file(request.recording / sidecar.file, ec))
        {
            present.push_back(Present{&sidecar, nullptr, std::nullopt});
        }
    }

    std::vector<std::string> unknown;
    for (const auto& entry : fs::directory_iterator{request.recording, ec})
    {
        const std::string name{entry.path().filename().string()};
        if (name.ends_with(".pb.gz") && sidecarNamed(name) == nullptr)
        {
            unknown.push_back(name);
        }
    }
    std::sort(unknown.begin(), unknown.end());
    for (const std::string& name : unknown)
    {
        warn(name + ": not a data file this program knows, so it was not converted");
    }

    if (present.empty())
    {
        throw std::runtime_error{"no data files (.pb.gz) found"};
    }

    const recording::Schema schema{recording::Schema::fromFile(request.recording / kSchemaFile)};

    // Every message is found, and every CSV layout made, before anything is written:
    // a recording that cannot be converted whole fails without the cost of the parts
    // that could.
    for (Present& one : present)
    {
        one.message = schema.message(one.sidecar->message);
        if (one.message == nullptr)
        {
            throw std::runtime_error{std::string{one.sidecar->file} + ": the schema declares no message " +
                                     std::string{one.sidecar->message}};
        }
        if (request.format == Format::Csv)
        {
            try
            {
                one.layout = CsvLayout::of(one.message);
            }
            catch (const std::exception& error)
            {
                throw std::runtime_error{std::string{one.sidecar->file} + ": " + error.what()};
            }
        }
    }

    if (const fs::path parent{result.output.parent_path()}; !parent.empty())
    {
        fs::create_directories(parent, ec);
        if (ec)
        {
            throw std::runtime_error{"cannot create " + parent.string() + ": " + ec.message()};
        }
    }

    Scratch scratch{scratchBeside(result.output)};

    for (const Present& one : present)
    {
        result.records += writeSidecar(request.recording, one, request.format, scratch.path(), warn);
        ++result.files;
    }

    if (const fs::path metadata{request.recording / kMetadataFile}; fs::is_regular_file(metadata, ec))
    {
        fs::copy_file(metadata, scratch.path() / kMetadataFile, ec);
        if (ec)
        {
            throw std::runtime_error{"cannot copy " + metadata.string() + ": " + ec.message()};
        }
    }

    if (fs::exists(result.output, ec))
    {
        fs::remove_all(result.output, ec);
        if (ec)
        {
            throw std::runtime_error{"cannot replace " + result.output.string() + ": " + ec.message()};
        }
    }

    fs::rename(scratch.path(), result.output, ec);
    if (ec)
    {
        throw std::runtime_error{"cannot create " + result.output.string() + ": " + ec.message()};
    }
    scratch.keep();

    return result;
}

} // namespace ggo::convert
