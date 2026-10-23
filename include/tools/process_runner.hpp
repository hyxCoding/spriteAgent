#pragma once

#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <string>

// 一次命令执行的结果
struct CmdResult {
    std::string out;                 // stdout + stderr 合并,超过上限已截断
    int         exit_code = -1;      // 退出码;启动失败为 -1,被信号杀死为 128+信号
    bool        timed_out = false;
    bool        denied    = false;   // 只表示被 ShellPolicy 拒绝
};

// 只管"怎么执行":起进程、收输出、超时杀进程树、截断、并发计数
// 允不允许是 ShellPolicy 的事,这里不做任何安全判断
class ProcessRunner {
public:
    // max_concurrent: 同时跑的命令数上限,满了排队
    // max_output:     单次输出保留的最大字节数
    explicit ProcessRunner(int max_concurrent = 4, std::size_t max_output = 32 * 1024);

    ProcessRunner(const ProcessRunner&) = delete;
    ProcessRunner& operator=(const ProcessRunner&) = delete;

    // timeout_ms: 命令执行超时;<=0 表示不限时
    // 并发名额同样最多等 timeout_ms,等不到就返回(不算 denied)
    CmdResult run(const std::string& cmd, int timeout_ms);

private:
    // 拿/还并发名额
    bool acquire(int timeout_ms);
    void release();

    int         m_max_concurrent;
    std::size_t m_max_output;

    std::mutex              m_mutex;
    std::condition_variable m_cv;
    int                     m_running = 0;   // 正在跑的命令数
};
