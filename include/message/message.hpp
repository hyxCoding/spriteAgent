#pragma once

#include <json_fwd.hpp>
#include <string>
#include <vector>
#include <optional>
#include "msg_base.hpp"

using nlohmann::json;

namespace msg{

using Conversation = std::vector<Message>;

std::optional<Message> json_to_message(const json& j);

std::optional<json> message_to_json(const Message& m);

}