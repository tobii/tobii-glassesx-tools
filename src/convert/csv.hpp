#pragma once

#include <string>
#include <vector>

namespace google::protobuf
{
class Descriptor;
class FieldDescriptor;
class Message;
class OneofDescriptor;
} // namespace google::protobuf

namespace ggo::convert
{

/// The columns of one message's CSV form (SPEC-glasses-data-convert 5.3).
///
/// Laid out from the descriptor, never from records, so every file of a message has
/// the same columns however its records happen to be filled.
class CsvLayout
{
 public:
    /// The layout of `message`.
    /// Throws std::runtime_error, naming the field, if the message has a repeated or map
    /// field anywhere within it, or contains itself: a CSV line has a fixed number of
    /// columns, and such a message has no fixed number of values.
    static CsvLayout of(const google::protobuf::Descriptor* message);

    /// The header line, without its ending.
    [[nodiscard]] std::string header() const;

    /// One record as a line, without its ending. `message` must be of the message the
    /// layout was made for.
    [[nodiscard]] std::string row(const google::protobuf::Message& message) const;

 private:
    struct Column
    {
        std::string name;

        /// The message fields leading from the record to the column's value.
        std::vector<const google::protobuf::FieldDescriptor*> path;

        /// The column's own field, or nullptr when the column names a oneof's member.
        const google::protobuf::FieldDescriptor* field{nullptr};
        const google::protobuf::OneofDescriptor* oneof{nullptr};
    };

    std::vector<Column> columns_;

    void add(const google::protobuf::Descriptor* message, const std::string& prefix,
             std::vector<const google::protobuf::FieldDescriptor*>& path,
             std::vector<const google::protobuf::Descriptor*>& within);
};

} // namespace ggo::convert
