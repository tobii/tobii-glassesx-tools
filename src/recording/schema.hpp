#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace google::protobuf
{
class Descriptor;
class FieldDescriptor;
} // namespace google::protobuf

namespace ggo::recording
{

/// The protobuf schema bundled with one recording.
///
/// A recording and its schema are delivered together, and schemas differ between
/// recordings in ways that change what identical bytes mean. So this is parsed from
/// the recording's own directory at run time, and nothing about it is compiled in.
///
/// Messages and fields are looked up by name. A field this schema does not declare is
/// reported as absent rather than as an error: whether that is a problem depends on
/// the field, and only the caller knows.
class Schema
{
 public:
    Schema(Schema&&) noexcept;
    Schema& operator=(Schema&&) noexcept;
    ~Schema();

    Schema(const Schema&) = delete;
    Schema& operator=(const Schema&) = delete;

    /// Parse the schema file at `path`.
    /// Throws std::runtime_error, naming the file and the parser's complaint, if it
    /// cannot be read or does not parse.
    static Schema fromFile(const std::filesystem::path& path);

    /// The message declared with this unqualified name, or nullptr if the schema does
    /// not declare it. The package qualifier is not required and is not assumed.
    [[nodiscard]] const google::protobuf::Descriptor* message(std::string_view name) const;

    /// The named field of `message`, or nullptr if the schema does not declare it.
    [[nodiscard]] static const google::protobuf::FieldDescriptor* field(const google::protobuf::Descriptor* message,
                                                                        std::string_view name);

 private:
    Schema();

    struct State;
    std::unique_ptr<State> state_;
};

} // namespace ggo::recording
