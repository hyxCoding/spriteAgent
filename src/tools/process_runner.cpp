#include "tools/process_runner.hpp"

#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

constexpr std::size_t kReadChunk = 4096;

// 追加到输出缓冲,超上限就丢弃剩余部分
// 注意:调用方必须继续把管道读空,否则写满后子进程会卡在写操作上
void append_capped(std::string& out, const char* data, std::size_t n,
                   std::size_t max_output, bool& truncated) {
    if (truncated) return;

    const std::size_t room = (max_output > out.size()) ? (max_output - out.size()) : 0;
    const std::size_t take = std::min(room, n);
    out.append(data, take);
    if (take < n) truncated = true;
}

// 截断可能切在多字节字符中间,往回退到完整字符边界
void trim_utf8_tail(std::string& s) {
    std::size_t i = s.size();
    std::size_t back = 0;
    while (i > 0 && back < 3 && (static_cast<unsigned char>(s[i - 1]) & 0xC0) == 0x80) {
        --i;
        ++back;
    }
    if (i == 0) return;

    const unsigned char lead = static_cast<unsigned char>(s[i - 1]);
    std::size_t need = 0;
    if ((lead & 0x80) == 0x00)      need = 1;
    else if ((lead & 0xE0) == 0xC0) need = 2;
    else if ((lead & 0xF0) == 0xE0) need = 3;
    else if ((lead & 0xF8) == 0xF0) need = 4;

    if (need == 0 || s.size() - (i - 1) < need) {
        s.erase(i - 1);   // 尾部字符不完整或首字节非法,整段丢掉
    }
}

#ifdef _WIN32

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return std::wstring();

    const int wlen = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (wlen <= 0) return std::wstring();

    std::wstring w(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], wlen);
    return w;
}

// 快速判断一段字节是不是合法 UTF-8(合法就不再转码)
bool is_valid_utf8(const std::string& s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t len = 0;
        if (c < 0x80)                len = 1;
        else if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        else return false;

        if (i + len > s.size()) return false;
        for (std::size_t k = 1; k < len; ++k) {
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        }
        i += len;
    }
    return true;
}

// 控制台输出一般是 OEM 代码页(中文机器上是 936),统一转成 UTF-8 再给模型
std::string oem_to_utf8(const std::string& s) {
    if (s.empty()) return s;

    const int wlen = MultiByteToWideChar(CP_OEMCP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (wlen <= 0) return s;

    std::wstring w(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_OEMCP, 0, s.data(), static_cast<int>(s.size()), &w[0], wlen);

    const int u8len = WideCharToMultiByte(CP_UTF8, 0, w.data(), wlen, nullptr, 0, nullptr, nullptr);
    if (u8len <= 0) return s;

    std::string u8(static_cast<std::size_t>(u8len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), wlen, &u8[0], u8len, nullptr, nullptr);
    return u8;
}

std::string to_utf8(const std::string& raw) {
    return is_valid_utf8(raw) ? raw : oem_to_utf8(raw);
}

// 子进程句柄:只管起进程、等、杀进程树、收输出
class ChildProcess {
public:
    ChildProcess() = default;
    ~ChildProcess() { finish(); }

    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    bool spawn(const std::string& cmd) {
        SECURITY_ATTRIBUTES sa{};
        sa.nLength        = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE read_end  = nullptr;
        HANDLE write_end = nullptr;
        if (!CreatePipe(&read_end, &write_end, &sa, 0)) return false;
        // 读端不能被子进程继承,否则管道永远等不到 EOF
        SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb          = sizeof(si);
        si.dwFlags     = STARTF_USESTDHANDLES;
        si.hStdOutput  = write_end;
        si.hStdError   = write_end;   // stderr 并到同一个管道
        si.hStdInput   = nullptr;     // 不给 stdin,免得命令把聊天输入抢走

        const std::wstring wcmd = L"cmd.exe /c " + utf8_to_wide(cmd);
        std::vector<wchar_t> buf(wcmd.begin(), wcmd.end());
        buf.push_back(L'\0');

        PROCESS_INFORMATION pi{};
        // 先挂起创建,塞进 job 之后再放行,避免子进程抢在入 job 之前又生了孩子
        if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE,
                            CREATE_SUSPENDED | CREATE_NO_WINDOW,
                            nullptr, nullptr, &si, &pi)) {
            CloseHandle(read_end);
            CloseHandle(write_end);
            return false;
        }
        CloseHandle(write_end);   // 父进程留着写端会读不到 EOF

        m_job = CreateJobObjectW(nullptr, nullptr);
        if (m_job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
            info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &info, sizeof(info));
            // 入 job 失败就退化成只杀主进程
            if (!AssignProcessToJobObject(m_job, pi.hProcess)) {
                CloseHandle(m_job);
                m_job = nullptr;
            }
        }

        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);

        m_process = pi.hProcess;
        m_read    = read_end;
        return true;
    }

    void start_reader(std::size_t max_output) {
        m_reader = std::thread([this, max_output] {
            char buf[kReadChunk];
            DWORD got = 0;
            while (ReadFile(m_read, buf, static_cast<DWORD>(sizeof(buf)), &got, nullptr) && got > 0) {
                append_capped(m_out, buf, static_cast<std::size_t>(got), max_output, m_truncated);
            }
            // 读完了再统一转码,避免把多字节字符切在两个 chunk 之间
            m_out = to_utf8(m_out);
            if (m_out.size() > max_output) {
                m_out.resize(max_output);
                m_truncated = true;
            }
        });
    }

    // true = 正常结束;false = 超时
    bool wait_for(int timeout_ms) {
        const DWORD ms = (timeout_ms <= 0) ? INFINITE : static_cast<DWORD>(timeout_ms);
        return WaitForSingleObject(m_process, ms) == WAIT_OBJECT_0;
    }

    int exit_code() const {
        DWORD code = 0;
        if (m_process && GetExitCodeProcess(m_process, &code)) {
            return static_cast<int>(code);
        }
        return -1;
    }

    // job 里的进程一起终止,连带子进程
    void kill_tree() {
        if (m_job)          TerminateJobObject(m_job, 1);
        else if (m_process) TerminateProcess(m_process, 1);
    }

    // 收尾:清掉可能残留的子进程 -> 管道随之关闭 -> 读线程退出
    void finish() {
        kill_tree();
        if (m_reader.joinable()) m_reader.join();
        if (m_read)    { CloseHandle(m_read);    m_read = nullptr; }
        if (m_job)     { CloseHandle(m_job);     m_job = nullptr; }
        if (m_process) { CloseHandle(m_process); m_process = nullptr; }
    }

    std::string take_output() { return std::move(m_out); }
    bool truncated() const { return m_truncated; }

private:
    HANDLE      m_process = nullptr;
    HANDLE      m_job     = nullptr;
    HANDLE      m_read    = nullptr;
    std::thread m_reader;
    std::string m_out;
    bool        m_truncated = false;
};

#else   // ---------- POSIX ----------

// 子进程句柄:只管起进程、等、杀进程树、收输出
class ChildProcess {
public:
    ChildProcess() = default;
    ~ChildProcess() { finish(); }

    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    bool spawn(const std::string& cmd) {
        int fds[2];
        if (pipe(fds) != 0) return false;

        const pid_t pid = fork();
        if (pid < 0) {
            close(fds[0]);
            close(fds[1]);
            return false;
        }

        if (pid == 0) {
            // 子进程:自成进程组,超时时整组一起杀
            setsid();
            dup2(fds[1], STDOUT_FILENO);
            dup2(fds[1], STDERR_FILENO);   // stderr 并到同一个管道
            close(fds[0]);
            close(fds[1]);
            execl("/bin/sh", "sh", "-c", cmd.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }

        close(fds[1]);   // 父进程留着写端会读不到 EOF
        m_pid = pid;
        m_fd  = fds[0];
        return true;
    }

    void start_reader(std::size_t max_output) {
        m_reader = std::thread([this, max_output] {
            char buf[kReadChunk];
            for (;;) {
                const ssize_t n = read(m_fd, buf, sizeof(buf));
                if (n > 0) {
                    append_capped(m_out, buf, static_cast<std::size_t>(n), max_output, m_truncated);
                    continue;
                }
                if (n < 0 && errno == EINTR) continue;
                break;   // 0 = EOF,<0 = 出错
            }
        });
    }

    // true = 正常结束;false = 超时
    bool wait_for(int timeout_ms) {
        if (timeout_ms <= 0) {
            int status = 0;
            while (waitpid(m_pid, &status, 0) < 0 && errno == EINTR) {}
            m_status = status;
            m_reaped = true;
            return true;
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        for (;;) {
            int status = 0;
            const pid_t r = waitpid(m_pid, &status, WNOHANG);
            if (r == m_pid) {
                m_status = status;
                m_reaped = true;
                return true;
            }
            if (r < 0 && errno != EINTR) return true;   // 等出错就别再等了
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    int exit_code() const {
        if (!m_reaped) return -1;
        if (WIFEXITED(m_status))   return WEXITSTATUS(m_status);
        if (WIFSIGNALED(m_status)) return 128 + WTERMSIG(m_status);
        return -1;
    }

    // 负 pid 表示整个进程组(setsid 之后子进程是组长)
    void kill_tree() {
        if (m_pid > 0) kill(-m_pid, SIGKILL);
    }

    // 收尾:先杀组,再回收,管道关闭后读线程自然退出
    void finish() {
        kill_tree();
        if (!m_reaped && m_pid > 0) {
            int status = 0;
            while (waitpid(m_pid, &status, 0) < 0 && errno == EINTR) {}
            m_status = status;
            m_reaped = true;
        }
        if (m_reader.joinable()) m_reader.join();
        if (m_fd >= 0) {
            close(m_fd);
            m_fd = -1;
        }
        m_pid = -1;   // 已经回收过,别让析构再杀一次(pid 可能被复用)
    }

    std::string take_output() { return std::move(m_out); }
    bool truncated() const { return m_truncated; }

private:
    pid_t       m_pid    = -1;
    int         m_fd     = -1;
    int         m_status = 0;
    bool        m_reaped = false;
    std::thread m_reader;
    std::string m_out;
    bool        m_truncated = false;
};

#endif

} // namespace

ProcessRunner::ProcessRunner(int max_concurrent, std::size_t max_output)
    : m_max_concurrent(max_concurrent > 0 ? max_concurrent : 1)
    , m_max_output(max_output > 0 ? max_output : 1) {}

bool ProcessRunner::acquire(int timeout_ms) {
    std::unique_lock<std::mutex> lock(m_mutex);
    if (timeout_ms <= 0) {
        m_cv.wait(lock, [this] { return m_running < m_max_concurrent; });
    } else if (!m_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                              [this] { return m_running < m_max_concurrent; })) {
        return false;
    }
    ++m_running;
    return true;
}

void ProcessRunner::release() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        --m_running;
    }
    m_cv.notify_one();
}

CmdResult ProcessRunner::run(const std::string& cmd, int timeout_ms) {
    CmdResult result;

    if (cmd.empty()) {
        result.out = "命令为空";
        return result;
    }

    // 1) 拿并发名额,最多等 timeout_ms
    if (!acquire(timeout_ms)) {
        result.out = "并发已满(" + std::to_string(m_max_concurrent) +
                     "),等待 " + std::to_string(timeout_ms) + " ms 仍未拿到执行名额";
        return result;
    }
    // 名额用 RAII 还,后面任何分支都不会漏
    struct SlotGuard {
        ProcessRunner* self;
        ~SlotGuard() { self->release(); }
    } guard{this};

    // 2) 起进程,开读线程
    ChildProcess child;
    if (!child.spawn(cmd)) {
        result.out = "启动进程失败";
        return result;
    }
    child.start_reader(m_max_output);

    // 3) 等结束,超时就杀整棵进程树
    if (!child.wait_for(timeout_ms)) {
        result.timed_out = true;
        child.kill_tree();
        child.wait_for(5000);   // 给被杀进程一点时间真正退出
    }
    result.exit_code = child.exit_code();

    // 4) 收尾:清掉残留子进程,顺带让读线程从管道里退出来
    child.finish();

    result.out = child.take_output();
    if (child.truncated()) {
        trim_utf8_tail(result.out);
        result.out += "\n...[输出已截断,仅保留前 " + std::to_string(m_max_output) + " 字节]";
    }
    return result;
}
