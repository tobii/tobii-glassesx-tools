#include "convert/fields.hpp"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ggo::convert
{
namespace
{

/// A value read back from decimal text, as the type it was written from.
double readBack(const char* text, double)
{
    return std::strtod(text, nullptr);
}

float readBack(const char* text, float)
{
    return std::strtof(text, nullptr);
}

/// Whether `digits` times ten to the power `exponent` (with the decimal point after the
/// first digit) reads back as exactly `value`.
template <typename Number>
bool readsBackAs(Number value, bool negative, const std::string& digits, int exponent)
{
    std::string text{negative ? "-" : ""};
    text += digits.front();
    if (digits.size() > 1)
    {
        text += '.';
        text.append(digits, 1);
    }
    text += 'e';
    text += std::to_string(exponent);
    return readBack(text.c_str(), value) == value;
}

/// The same digits in plain notation, or with an exponent when that is shorter, the way
/// C++'s shortest std::to_chars writes them: plain on a tie.
std::string laidOut(double magnitude, bool negative, const std::string& digits, int exponent)
{
    std::string plain;
    if (exponent < 0)
    {
        plain = "0." + std::string(static_cast<std::size_t>(-exponent - 1), '0') + digits;
    }
    else if (static_cast<int>(digits.size()) <= exponent + 1)
    {
        // A whole number with more places than digits. Padding the digits with zeros
        // reads back too, but the exact value is the same length and nearer, and that is
        // what std::to_chars writes: 2^61 is 2305843009213693952, not ...694000.
        std::array<char, 400> exact{};
        std::snprintf(exact.data(), exact.size(), "%.0f", magnitude);
        plain = exact.data();
    }
    else
    {
        plain = digits.substr(0, static_cast<std::size_t>(exponent + 1)) + "." +
                digits.substr(static_cast<std::size_t>(exponent + 1));
    }

    std::string scientific{digits.substr(0, 1)};
    if (digits.size() > 1)
    {
        scientific += "." + digits.substr(1);
    }
    const int places{exponent < 0 ? -exponent : exponent};
    scientific += exponent < 0 ? "e-" : "e+";
    scientific += places < 10 ? "0" + std::to_string(places) : std::to_string(places);

    return (negative ? "-" : "") + (plain.size() <= scientific.size() ? plain : scientific);
}

/// Not std::to_chars, whose floating-point form is missing from the C++ library of
/// macOS before 13.3: a program using it does not start there at all. Each count of
/// significant digits is tried in turn, and the first that reads back as the value wins.
template <typename Number>
std::string shortestOf(Number value)
{
    if (value == 0)
    {
        return std::signbit(value) ? "-0" : "0";
    }

    const bool negative{std::signbit(value)};
    const double magnitude{std::fabs(static_cast<double>(value))};

    for (int count{1}; count <= std::numeric_limits<Number>::max_digits10; ++count)
    {
        // The nearest decimal with this many digits, rounded correctly by the C library.
        std::array<char, 64> text{};
        std::snprintf(text.data(), text.size(), "%.*e", count - 1, magnitude);
        const std::string_view written{text.data()};
        const std::size_t e{written.find('e')};

        std::string digits;
        for (const char c : written.substr(0, e))
        {
            if (c != '.')
            {
                digits += c;
            }
        }
        const int exponent{std::atoi(written.substr(e + 1).data())};

        if (readsBackAs(value, negative, digits, exponent))
        {
            return laidOut(magnitude, negative, digits, exponent);
        }

        // Just above a power of two the values below are packed twice as densely as those
        // above, so the nearest decimal can fall outside what reads back while its
        // neighbour on the far side is inside. Only one neighbour can be.
        const std::uint64_t middle{std::stoull(digits)};
        for (const std::uint64_t candidate : {middle - 1, middle + 1})
        {
            std::string other{std::to_string(candidate)};
            int otherExponent{exponent};
            if (other.size() > digits.size())
            {
                other.pop_back(); // 99 + 1 = 100: one digit more, and one place up
                ++otherExponent;
            }
            else if (other.size() < digits.size())
            {
                other.assign(digits.size(), '9'); // 10 - 1 = 9.9 one place down
                --otherExponent;
            }
            if (readsBackAs(value, negative, other, otherExponent))
            {
                return laidOut(magnitude, negative, other, otherExponent);
            }
        }
    }
    throw std::runtime_error{"cannot format a number"};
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
