#include "convert/fields.hpp"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>

#include <array>
#include <charconv>
#include <cstddef>
#include <stdexcept>

namespace ggo::convert
{
namespace
{

template <typename Number>
std::string shortestOf(Number value)
{
    std::array<char, 64> text{};
    const auto result = std::to_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{})
    {
        throw std::runtime_error{"cannot format a number"};
    }
    return std::string{text.data(), result.ptr};
}

} // namespace

bool isWritten(const google::protobuf::Message& message, const google::protobuf::FieldDescriptor* field)
{
    if (field->is_repeated() || !field->has_presence())
    {
        return true;
    }
    return message.GetReflection()->HasField(message, field);
}

std::string shortest(double value)
{
    return shortestOf(value);
}

std::string shortest(float value)
{
    return shortestOf(value);
}

std::string base64(std::string_view bytes)
{
    static constexpr std::string_view kAlphabet{"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"};

    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);

    std::size_t i{0};
    for (; i + 3 <= bytes.size(); i += 3)
    {
        const auto a = static_cast<unsigned char>(bytes[i]);
        const auto b = static_cast<unsigned char>(bytes[i + 1]);
        const auto c = static_cast<unsigned char>(bytes[i + 2]);
        out += kAlphabet[a >> 2];
        out += kAlphabet[((a & 0x03) << 4) | (b >> 4)];
        out += kAlphabet[((b & 0x0F) << 2) | (c >> 6)];
        out += kAlphabet[c & 0x3F];
    }

    if (const std::size_t left{bytes.size() - i}; left > 0)
    {
        const auto a = static_cast<unsigned char>(bytes[i]);
        const auto b = left > 1 ? static_cast<unsigned char>(bytes[i + 1]) : 0;
        out += kAlphabet[a >> 2];
        out += kAlphabet[((a & 0x03) << 4) | (b >> 4)];
        out += left > 1 ? kAlphabet[(b & 0x0F) << 2] : '=';
        out += '=';
    }

    return out;
}

std::string enumText(const google::protobuf::FieldDescriptor* field, int number)
{
    if (const auto* value = field->enum_type()->FindValueByNumber(number); value != nullptr)
    {
        return std::string{value->name()};
    }
    return std::to_string(number);
}

} // namespace ggo::convert
