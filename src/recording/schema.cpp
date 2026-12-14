#include "recording/schema.hpp"

#include <google/protobuf/compiler/importer.h>
#include <google/protobuf/descriptor.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace ggo::recording
{
namespace
{

/// Collects the parser's complaints so a failure can name what was wrong, rather than
/// letting protobuf write them to stderr where nobody attributes them to a file.
class ErrorCollector : public google::protobuf::compiler::MultiFileErrorCollector
{
 public:
    void RecordError(std::string_view filename, int line, int column, std::string_view message) override
    {
        errors_.emplace_back(std::string{filename} + ":" + std::to_string(line + 1) + ":" + std::to_string(column + 1) +
                             ": " + std::string{message});
    }

    void RecordWarning(std::string_view, int, int, std::string_view) override {}

    [[nodiscard]] bool empty() const { return errors_.empty(); }

    [[nodiscard]] std::string joined() const
    {
        std::string out;
        for (const std::string& error : errors_)
        {
            if (!out.empty())
            {
                out += "; ";
            }
            out += error;
        }
        return out;
    }

 private:
    std::vector<std::string> errors_;
};

} // namespace

struct Schema::State
{
    ErrorCollector errors;
    google::protobuf::compiler::DiskSourceTree sourceTree;
    std::unique_ptr<google::protobuf::compiler::Importer> importer;
    const google::protobuf::FileDescriptor* file{nullptr};
};

Schema::Schema() : state_{std::make_unique<State>()} {}
Schema::Schema(Schema&&) noexcept = default;
Schema& Schema::operator=(Schema&&) noexcept = default;
Schema::~Schema() = default;

Schema Schema::fromFile(const std::filesystem::path& path)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
    {
        throw std::runtime_error{"schema not found: " + path.string()};
    }

    const std::filesystem::path directory{path.parent_path().empty() ? std::filesystem::path{"."} : path.parent_path()};

    Schema schema;
    schema.state_->sourceTree.MapPath("", directory.string());
    schema.state_->importer =
        std::make_unique<google::protobuf::compiler::Importer>(&schema.state_->sourceTree, &schema.state_->errors);

    schema.state_->file = schema.state_->importer->Import(path.filename().string());
    if (schema.state_->file == nullptr)
    {
        const std::string detail{schema.state_->errors.empty() ? "unreadable" : schema.state_->errors.joined()};
        throw std::runtime_error{"cannot parse schema " + path.string() + ": " + detail};
    }

    return schema;
}

const google::protobuf::Descriptor* Schema::message(std::string_view name) const
{
    for (int i{0}; i < state_->file->message_type_count(); ++i)
    {
        const google::protobuf::Descriptor* candidate{state_->file->message_type(i)};
        if (candidate->name() == name)
        {
            return candidate;
        }
    }
    return nullptr;
}

const google::protobuf::FieldDescriptor* Schema::field(const google::protobuf::Descriptor* message,
                                                       std::string_view name)
{
    if (message == nullptr)
    {
        return nullptr;
    }
    return message->FindFieldByName(std::string{name});
}

} // namespace ggo::recording
