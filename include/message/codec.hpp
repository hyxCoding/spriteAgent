#pragma once

#include <json.hpp>
#include <optional>
#include <vector>

#include "msg_base.hpp"

// Message 与 JSON 的互转。只描述历史本身,不含任何协议字段。
// 数据库落盘用这一套,格式定义只有一处
namespace msg
{

nlohmann::json message_to_json(const Message& m);

// 解析失败返回 nullopt。不做字段修补,不猜
std::optional<Message> message_from_json(const nlohmann::json& j);

// 整段序列化。skip_system 用于落盘:system 以当前代码里的为准,不存旧版本
nlohmann::json messages_to_json(const std::vector<Message>& msgs, bool skip_system);

// 整段反序列化。任何一条失败就整体失败 —— 上下文里少一条 tool 消息,
// 整段消息序列就不合法了,宁可拒绝恢复也不带着残缺上下文继续
std::optional<std::vector<Message>> messages_from_json(const nlohmann::json& arr);

}  // namespace msg
