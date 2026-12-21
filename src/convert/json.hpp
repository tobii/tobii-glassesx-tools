#pragma once

#include <string>

namespace google::protobuf
{
class Message;
} // namespace google::protobuf

namespace ggo::convert
{

/// One record as a single line of JSON, without the line's ending
/// (SPEC-glasses-data-convert 5.2).
///
/// Written from the message's own descriptor, so every field the recording's schema
/// declares is included, whatever it is called and whenever it was added.
[[nodiscard]] std::string toJsonLine(const google::protobuf::Message& message);

} // namespace ggo::convert
