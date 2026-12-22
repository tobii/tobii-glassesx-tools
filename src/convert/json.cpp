#include "convert/json.hpp"

#include "convert/fields.hpp"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace ggo::convert
{
namespace
{

using google::protobuf::FieldDescriptor;
using google::protobuf::Message;
using google::protobuf::Reflection;

void appendString(std::string& out, std::string_view text)
{
    out += '"';
    for (const char c : text)
    {
        switch (c)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20)
            {
                std::array<char, 8> escaped{};
                std::snprintf(escaped.data(), escaped.size(), "\\u%04x", static_cast<unsigned>(c));
                out += escaped.data();
            }
            else
            {
                out += c;
            }
        }
    }
    out += '"';
}

/// JSON has no number for these, so the proto3 JSON mapping spells them as strings.
template <typename Number>
void appendFloating(std::string& out, Number value)
{
    if (std::isnan(value))
    {
        out += "\"NaN\"";
    }
    else if (std::isinf(value))
    {
        out += value > 0 ? "\"Infinity\"" : "\"-Infinity\"";
    }
    else
    {
        out += shortest(value);
    }
}

void appendMessage(std::string& out, const Message& message);

/// One value of `field`: the field's own when `index` is negative, otherwise that
/// element of a repeated field.
void appendValue(std::string& out, const Message& message, const FieldDescriptor* field, int index)
{
    const Reflection* r{message.GetReflection()};
    const bool repeated{index >= 0};

    switch (field->cpp_type())
    {
    case FieldDescriptor::CPPTYPE_INT32:
        out += std::to_string(repeated ? r->GetRepeatedInt32(message, field, index) : r->GetInt32(message, field));
        break;
    case FieldDescriptor::CPPTYPE_UINT32:
        out += std::to_string(repeated ? r->GetRepeatedUInt32(message, field, index) : r->GetUInt32(message, field));
        break;
    // As strings: most JSON readers hold a number in a double, which keeps integers
    // exactly only up to 2^53.
    case FieldDescriptor::CPPTYPE_INT64:
        out += '"';
        out += std::to_string(repeated ? r->GetRepeatedInt64(message, field, index) : r->GetInt64(message, field));
        out += '"';
        break;
    case FieldDescriptor::CPPTYPE_UINT64:
        out += '"';
        out += std::to_string(repeated ? r->GetRepeatedUInt64(message, field, index) : r->GetUInt64(message, field));
        out += '"';
        break;
    case FieldDescriptor::CPPTYPE_FLOAT:
        appendFloating(out, repeated ? r->GetRepeatedFloat(message, field, index) : r->GetFloat(message, field));
        break;
    case FieldDescriptor::CPPTYPE_DOUBLE:
        appendFloating(out, repeated ? r->GetRepeatedDouble(message, field, index) : r->GetDouble(message, field));
        break;
    case FieldDescriptor::CPPTYPE_BOOL:
        out += (repeated ? r->GetRepeatedBool(message, field, index) : r->GetBool(message, field)) ? "true" : "false";
        break;
    case FieldDescriptor::CPPTYPE_ENUM:
    {
        const int number{repeated ? r->GetRepeatedEnumValue(message, field, index) : r->GetEnumValue(message, field)};
        if (field->enum_type()->FindValueByNumber(number) != nullptr)
        {
            appendString(out, enumText(field, number));
        }
        else
        {
            out += std::to_string(number);
        }
        break;
    }
    case FieldDescriptor::CPPTYPE_STRING:
    {
        std::string scratch;
        const std::string& text{repeated ? r->GetRepeatedStringReference(message, field, index, &scratch)
                                         : r->GetStringReference(message, field, &scratch)};
        appendString(out, field->type() == FieldDescriptor::TYPE_BYTES ? base64(text) : text);
        break;
    }
    case FieldDescriptor::CPPTYPE_MESSAGE:
        appendMessage(out, repeated ? r->GetRepeatedMessage(message, field, index) : r->GetMessage(message, field));
        break;
    }
}

/// A map's key, which JSON requires to be a string.
std::string mapKey(const Message& entry)
{
    const FieldDescriptor* key{entry.GetDescriptor()->map_key()};
    std::string text;
    appendValue(text, entry, key, -1);
    if (text.starts_with('"'))
    {
        return text;
    }
    return "\"" + text + "\"";
}

void appendField(std::string& out, const Message& message, const FieldDescriptor* field)
{
    const Reflection* r{message.GetReflection()};

    if (field->is_map())
    {
        out += '{';
        for (int i{0}; i < r->FieldSize(message, field); ++i)
        {
            const Message& entry{r->GetRepeatedMessage(message, field, i)};
            out += i > 0 ? "," : "";
            out += mapKey(entry);
            out += ':';
            appendValue(out, entry, entry.GetDescriptor()->map_value(), -1);
        }
        out += '}';
    }
    else if (field->is_repeated())
    {
        out += '[';
        for (int i{0}; i < r->FieldSize(message, field); ++i)
        {
            out += i > 0 ? "," : "";
            appendValue(out, message, field, i);
        }
        out += ']';
    }
    else
    {
        appendValue(out, message, field, -1);
    }
}

void appendMessage(std::string& out, const Message& message)
{
    const auto* descriptor = message.GetDescriptor();

    out += '{';
    bool first{true};
    for (int i{0}; i < descriptor->field_count(); ++i)
    {
        const FieldDescriptor* field{descriptor->field(i)};
        if (!isWritten(message, field))
        {
            continue;
        }

        out += first ? "" : ",";
        first = false;
        appendString(out, field->name());
        out += ':';
        appendField(out, message, field);
    }
    out += '}';
}

} // namespace

std::string toJsonLine(const google::protobuf::Message& message)
{
    std::string out;
    appendMessage(out, message);
    return out;
}

} // namespace ggo::convert
