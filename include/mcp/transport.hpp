#pragma once

#include <json.hpp>
#include <string>

#include "adapter/types.hpp"

// 一条传输。上层(McpClient)只认下面四个动作,不知道对面是 HTTP 还是子进程。
//
// request 的入参是**已经带 id 的完整 JSON-RPC 报文**,返回的也是完整响应报文
// (可能带 error)。为什么不在这里直接把 result 掏出来:JSON-RPC 的 error 是
// "协议层成功、业务层失败",和网络超时不是一类东西,混进同一个 Result 就分不清
// 该重试还是该报错
namespace mcp
{

class ITransport
{
   public:
    virtual ~ITransport() = default;

    // 建连接。HTTP 只校验配置,stdio 在这里起进程
    virtual bool start(std::string& err) = 0;

    // 发一条并等到 id 匹配的响应。超时 / 断连返回 Err::Transport
    virtual adapter::Result<nlohmann::json> request(const nlohmann::json& msg, int timeout_ms) = 0;

    // 发通知,不等回复
    virtual bool notify(const nlohmann::json& msg, std::string& err) = 0;

    virtual void close() = 0;

    // 还能不能用。HTTP 看是否已关闭,stdio 看进程是否还活着
    virtual bool alive() const = 0;
};

}  // namespace mcp
