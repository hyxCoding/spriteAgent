#pragma once

#include <string>
#include <vector>

// 策略判定结果
enum class ShellVerdict
{
    Allow,
    Deny,
    Ask,
};

// 只管"允不允许",和执行完全解耦:规则可配置、实现可替换、能单独测
// 注意:这是粗筛(小写子串匹配),不是沙箱
class ShellPolicy
{
   public:
    ShellPolicy();  // 装默认规则

    ShellVerdict check(const std::string& cmd) const;

    // 交互确认:实现先留着,目前没有调用方(ShellTool 里 Ask 一律按拒绝处理)
    bool confirm_interactive(const std::string& cmd) const;

    // 规则可增可清,方便按场景替换
    void add_deny(std::string pattern);
    void add_ask(std::string pattern);
    void clear();

   private:
    static bool hit(const std::string& cmd, const std::vector<std::string>& patterns);

    std::vector<std::string> m_deny;  // 命中直接拒
    std::vector<std::string> m_ask;   // 命中要确认
};
