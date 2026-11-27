#include "recording/decode.hpp"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/dynamic_message.h>
#include <google/protobuf/message.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>

namespace ggo::recording
{
namespace
{

// The names looked up in the recording's schema. They are names, not field numbers:
// numbers have been retired across schema generations while names have not, and a
// missing name is a condition we can report where a wrong number is one we cannot
// detect.
constexpr const char* kGazeMessage{"Gaze2D"};
constexpr const char* kEventMessage{"GlassesEvent"};
constexpr const char* kTimestampField{"timestamp_us"};
constexpr const char* kGazeField{"gaze"};
constexpr const char* kValidField{"valid"};
constexpr const char* kPointX{"x"};
constexpr const char* kPointY{"y"};

const google::protobuf::Descriptor* requireMessage(const Schema& schema, const char* name)
{
    const google::protobuf::Descriptor* descriptor{schema.message(name)};
    if (descriptor == nullptr)
    {
        throw std::runtime_error{std::string{"schema does not declare message "} + name};
    }
    return descriptor;
}

const google::protobuf::FieldDescriptor* requireField(const google::protobuf::Descriptor* message, const char* name)
{
    const google::protobuf::FieldDescriptor* field{Schema::field(message, name)};
    if (field == nullptr)
    {
        throw std::runtime_error{"schema does not declare " + message->name() + "." + name};
    }
    return field;
}

/// Owns a factory and a prototype so records can be parsed one at a time into the same
/// message, which is reused rather than reallocated per record.
class Decoder
{
 public:
    explicit Decoder(const google::protobuf::Descriptor* descriptor)
        : descriptor_{descriptor}, message_{factory_.GetPrototype(descriptor)->New()}
    {
    }

    /// Parse one record. Returns nullptr if the bytes do not parse as this message.
    ///
    /// The message is cleared first: parsing merges into its destination, so a field
    /// omitted from a record would otherwise keep the previous record's value. For a
    /// boolean this matters especially, since a false value is never encoded at all.
    const google::protobuf::Message* parse(std::span<const std::uint8_t> record)
    {
        message_->Clear();
        if (!message_->ParseFromArray(record.data(), static_cast<int>(record.size())))
        {
            return nullptr;
        }
        return message_.get();
    }

    [[nodiscard]] const google::protobuf::Descriptor* descriptor() const { return descriptor_; }

 private:
    google::protobuf::DynamicMessageFactory factory_;
    const google::protobuf::Descriptor* descriptor_;
    std::unique_ptr<google::protobuf::Message> message_;
};

} // namespace

GazeSamples decodeGazeSamples(const Schema& schema, const RecordStream& stream)
{
    const google::protobuf::Descriptor* gazeMessage{requireMessage(schema, kGazeMessage)};
    const google::protobuf::FieldDescriptor* timestamp{requireField(gazeMessage, kTimestampField)};
    const google::protobuf::FieldDescriptor* position{requireField(gazeMessage, kGazeField)};

    // Absent from an older generation's schema, and that absence is meaningful: a
    // recording with no validity field has no notion of invalid gaze, so every sample
    // in it is valid. Where the field is declared, its value decides — and because a
    // false boolean is never encoded, "not present in the bytes" reads as false, which
    // is exactly right.
    const google::protobuf::FieldDescriptor* validity{Schema::field(gazeMessage, kValidField)};

    const google::protobuf::Descriptor* pointMessage{position->message_type()};
    const google::protobuf::FieldDescriptor* pointX{requireField(pointMessage, kPointX)};
    const google::protobuf::FieldDescriptor* pointY{requireField(pointMessage, kPointY)};

    Decoder decoder{gazeMessage};
    GazeSamples result;
    result.samples.reserve(stream.records().size());

    for (std::span<const std::uint8_t> record : stream.records())
    {
        const google::protobuf::Message* message{decoder.parse(record)};
        if (message == nullptr)
        {
            ++result.withoutPosition;
            continue;
        }

        const google::protobuf::Reflection* reflection{message->GetReflection()};
        if (!reflection->HasField(*message, position))
        {
            ++result.withoutPosition;
            continue;
        }

        const google::protobuf::Message& point{reflection->GetMessage(*message, position)};
        const google::protobuf::Reflection* pointReflection{point.GetReflection()};

        result.samples.push_back(GazeSample{
            reflection->GetInt64(*message, timestamp),
            pointReflection->GetFloat(point, pointX),
            pointReflection->GetFloat(point, pointY),
            validity == nullptr ? true : reflection->GetBool(*message, validity),
        });
    }

    return result;
}

std::vector<Event> decodeEvents(const Schema& schema, const RecordStream& stream)
{
    const google::protobuf::Descriptor* eventMessage{requireMessage(schema, kEventMessage)};
    const google::protobuf::FieldDescriptor* timestamp{requireField(eventMessage, kTimestampField)};

    Decoder decoder{eventMessage};
    std::vector<Event> events;
    events.reserve(stream.records().size());

    for (std::span<const std::uint8_t> record : stream.records())
    {
        const google::protobuf::Message* message{decoder.parse(record)};
        if (message == nullptr)
        {
            continue;
        }

        const google::protobuf::Reflection* reflection{message->GetReflection()};

        EventKind kind{EventKind::None};
        for (int i{0}; i < eventMessage->real_oneof_decl_count(); ++i)
        {
            const google::protobuf::FieldDescriptor* set{
                reflection->GetOneofFieldDescriptor(*message, eventMessage->oneof_decl(i))};
            if (set == nullptr)
            {
                continue;
            }

            if (set->name() == "collecting_started")
            {
                kind = EventKind::CollectingStarted;
            }
            else if (set->name() == "collecting_stopped")
            {
                kind = EventKind::CollectingStopped;
            }
            else if (set->name() == "frame_dropped")
            {
                kind = EventKind::FrameDropped;
            }
            else
            {
                kind = EventKind::Other;
            }
            break;
        }

        events.push_back(Event{reflection->GetInt64(*message, timestamp), kind});
    }

    return events;
}

} // namespace ggo::recording
