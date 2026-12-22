#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace google::protobuf
{
class FieldDescriptor;
class Message;
} // namespace google::protobuf

namespace ggo::convert
{

/// Whether a field of `message` is written (SPEC-glasses-data-convert 5.1).
///
/// A field protobuf can tell apart from its default is written only when set. One it
/// cannot tell apart is always written: its default is a value like any other, and a
/// `false` validity flag left out would read as no flag at all.
[[nodiscard]] bool isWritten(const google::protobuf::Message& message, const google::protobuf::FieldDescriptor* field);

/// The shortest decimal text that reads back as `value`. Finite values only.
[[nodiscard]] std::string shortest(double value);
[[nodiscard]] std::string shortest(float value);

/// Standard base64, with padding.
[[nodiscard]] std::string base64(std::string_view bytes);

/// An enum value by its name in the schema, or as the number when the schema has no
/// name for it.
[[nodiscard]] std::string enumText(const google::protobuf::FieldDescriptor* field, int number);

} // namespace ggo::convert
