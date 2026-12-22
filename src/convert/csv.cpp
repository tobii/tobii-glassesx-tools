#include "convert/csv.hpp"

#include "convert/fields.hpp"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ggo::convert
{
namespace
{

using google::protobuf::Descriptor;
using google::protobuf::FieldDescriptor;
using google::protobuf::Message;
using google::protobuf::OneofDescriptor;

/// Quoted only when it has to be (RFC 4180), so ordinary values read as they are.
void appendCell(std::string& out, std::string_view value)
{
    if (value.find_first_of(",\"\r\n") == std::string_view::npos)
    {
        out += value;
        return;
    }

    out += '"';
    for (const char c : value)
    {
        out += c;
        if (c == '"')
        {
            out += '"';
        }
    }
    out += '"';
}

template <typename Number>
std::string floatingText(Number value)
{
    if (std::isnan(value))
    {
        return "NaN";
    }
    if (std::isinf(value))
    {
        return value > 0 ? "Inf" : "-Inf";
    }
    return shortest(value);
}

std::string valueText(const Message& message, const FieldDescriptor* field)
{
    const auto* r = message.GetReflection();

    switch (field->cpp_type())
    {
    case FieldDescriptor::CPPTYPE_INT32:
        return std::to_string(r->GetInt32(message, field));
    case FieldDescriptor::CPPTYPE_UINT32:
        return std::to_string(r->GetUInt32(message, field));
    case FieldDescriptor::CPPTYPE_INT64:
        return std::to_string(r->GetInt64(message, field));
    case FieldDescriptor::CPPTYPE_UINT64:
        return std::to_string(r->GetUInt64(message, field));
    case FieldDescriptor::CPPTYPE_FLOAT:
        return floatingText(r->GetFloat(message, field));
    case FieldDescriptor::CPPTYPE_DOUBLE:
        return floatingText(r->GetDouble(message, field));
    case FieldDescriptor::CPPTYPE_BOOL:
        return r->GetBool(message, field) ? "true" : "false";
    case FieldDescriptor::CPPTYPE_ENUM:
        return enumText(field, r->GetEnumValue(message, field));
    case FieldDescriptor::CPPTYPE_STRING:
    {
        std::string text{r->GetString(message, field)};
        return field->type() == FieldDescriptor::TYPE_BYTES ? base64(text) : text;
    }
    case FieldDescriptor::CPPTYPE_MESSAGE:
        break;
    }
    throw std::logic_error{"a message field has no single value"};
}

std::string qualified(const Descriptor* message, const FieldDescriptor* field)
{
    return std::string{message->name()} + "." + std::string{field->name()};
}

} // namespace

CsvLayout CsvLayout::of(const Descriptor* message)
{
    CsvLayout layout;
    std::vector<const FieldDescriptor*> path;
    std::vector<const Descriptor*> within;
    layout.add(message, "", path, within);
    return layout;
}

void CsvLayout::add(const Descriptor* message, const std::string& prefix, std::vector<const FieldDescriptor*>& path,
                    std::vector<const Descriptor*>& within)
{
    if (std::find(within.begin(), within.end(), message) != within.end())
    {
        throw std::runtime_error{std::string{message->name()} +
                                 " contains itself, so it has no CSV form; use JSON Lines instead"};
    }
    within.push_back(message);

    std::vector<const OneofDescriptor*> placed;

    for (int i{0}; i < message->field_count(); ++i)
    {
        const FieldDescriptor* field{message->field(i)};

        if (field->is_repeated())
        {
            throw std::runtime_error{qualified(message, field) + " is " + (field->is_map() ? "a map" : "a repeated") +
                                     " field, which has no CSV form; use JSON Lines instead"};
        }

        // The oneof's own column comes just before its first member's, where a reader
        // looking along the header would expect to be told which member is set.
        if (const OneofDescriptor * oneof{field->real_containing_oneof()};
            oneof != nullptr && std::find(placed.begin(), placed.end(), oneof) == placed.end())
        {
            placed.push_back(oneof);
            columns_.push_back(Column{prefix + std::string{oneof->name()}, path, nullptr, oneof});
        }

        const std::string name{prefix + std::string{field->name()}};
        if (field->cpp_type() == FieldDescriptor::CPPTYPE_MESSAGE)
        {
            path.push_back(field);
            add(field->message_type(), name + ".", path, within);
            path.pop_back();
        }
        else
        {
            columns_.push_back(Column{name, path, field, nullptr});
        }
    }

    within.pop_back();
}

std::string CsvLayout::header() const
{
    std::string out;
    for (std::size_t i{0}; i < columns_.size(); ++i)
    {
        out += i > 0 ? "," : "";
        appendCell(out, columns_[i].name);
    }
    return out;
}

std::string CsvLayout::row(const Message& record) const
{
    std::string out;
    for (std::size_t i{0}; i < columns_.size(); ++i)
    {
        out += i > 0 ? "," : "";

        // Down to the message holding the value. A message field that is not set holds
        // nothing, and its columns stay empty rather than showing defaults it never had.
        const Message* message{&record};
        bool reached{true};
        for (const FieldDescriptor* step : columns_[i].path)
        {
            if (!isWritten(*message, step))
            {
                reached = false;
                break;
            }
            message = &message->GetReflection()->GetMessage(*message, step);
        }
        if (!reached)
        {
            continue;
        }

        const Column& column{columns_[i]};
        if (column.oneof != nullptr)
        {
            if (const FieldDescriptor * set{message->GetReflection()->GetOneofFieldDescriptor(*message, column.oneof)};
                set != nullptr)
            {
                appendCell(out, set->name());
            }
        }
        else if (isWritten(*message, column.field))
        {
            appendCell(out, valueText(*message, column.field));
        }
    }
    return out;
}

} // namespace ggo::convert
