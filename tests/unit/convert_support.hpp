#pragma once

#include "recording/schema.hpp"
#include "support.hpp"

#include <google/protobuf/dynamic_message.h>
#include <google/protobuf/message.h>
#include <google/protobuf/text_format.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

/// Records built from a schema written in the test, the way the converter meets them:
/// through a schema parsed at run time, never through generated classes.
namespace ggo::test
{

class Messages
{
 public:
    explicit Messages(std::string_view schemaText)
        : schema_{recording::Schema::fromFile(dir_.write("glassesdata.proto", schemaText))}
    {
    }

    /// A record of `name`, filled from protobuf text format.
    [[nodiscard]] std::unique_ptr<google::protobuf::Message> make(std::string_view name,
                                                                  std::string_view text = "") const
    {
        const auto* descriptor = schema_.message(name);
        if (descriptor == nullptr)
        {
            throw std::runtime_error{"no message " + std::string{name}};
        }
        std::unique_ptr<google::protobuf::Message> message{factory_.GetPrototype(descriptor)->New()};
        if (!google::protobuf::TextFormat::ParseFromString(std::string{text}, message.get()))
        {
            throw std::runtime_error{"bad text for " + std::string{name}};
        }
        return message;
    }

    [[nodiscard]] const google::protobuf::Descriptor* descriptor(std::string_view name) const
    {
        return schema_.message(name);
    }

 private:
    TempDir dir_;
    recording::Schema schema_;
    mutable google::protobuf::DynamicMessageFactory factory_;
};

/// A schema with a field of most kinds, named for what each shows.
inline constexpr std::string_view kKinds = R"proto(
syntax = "proto3";
package com.tobii.glasses.data;

enum Mode {
  MODE_UNSET = 0;
  MODE_ON = 1;
}

message Point2D {
  float x = 1;
  float y = 2;
}

message Empty {}

message Notice {
  string message = 1;
}

message Kinds {
  int64 timestamp_us = 1;
  bool valid = 2;
  Point2D gaze = 3;
  optional bool blink = 4;
  Mode mode = 5;
  double ratio = 6;
  uint32 count = 7;
  bytes raw = 8;
  string label = 9;
  oneof event {
    Empty started = 10;
    Notice notice = 11;
  }
}

message WithRepeated {
  int64 timestamp_us = 1;
  repeated float values = 2;
  map<string, int32> counts = 3;
}

message Node {
  int32 value = 1;
  Node next = 2;
}
)proto";

} // namespace ggo::test
