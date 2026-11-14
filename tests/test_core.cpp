// ============================================================================
// 后端模块测试(googletest)
//
// 覆盖范围:纯逻辑 + 本地文件 I/O + 图像像素运算。
// 不覆盖:网络(llm_client)、模型推理(removeBackground)、Agent::run、
//         控制台输入(read_line)、main.cpp 的显示逻辑。
//
// 链接要求(测试目标需要和主程序看到同样的东西):
//   * 源文件:encoding.cpp message.cpp shell_policy.cpp io_tools.cpp
//             image.cpp image_stitcher.cpp image_tool.cpp tools.cpp
//             calculator.cpp agent.cpp http_client.cpp llm_client.cpp
//     (tools.cpp 不再依赖 agent,但 image_tool.cpp 通过 ToolContext 用到 llm_client,
//      所以这几个必须一起链)
//   * include:third_party/stb、nlohmann_json、onnxruntime、curl、openssl
//   * 链接库:onnxruntime、libcurl、libssl、libcrypto、ws2_32、crypt32
//
// 关于 <stb_image.h>:这里只取声明,不定义 STB_IMAGE_IMPLEMENTATION ——
// 实现已经在 src/image/image.cpp 里,重复定义会撞符号。
// 测试里用它读回像素,因为 Image 没有对外的像素访问器。
//
// 所有文件都落在各自的临时目录里,测试结束时整个删掉,不污染工作目录。
// ============================================================================

#include <gtest/gtest.h>
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <json.hpp>
#include <memory>
#include <string>
#include <vector>

#include "encoding.hpp"
#include "image/image.hpp"
#include "image/image_stitcher.hpp"
#include "message/message.hpp"
#include "tools/image_tool.hpp"
#include "tools/io_tools.hpp"
#include "tools/shell_policy.hpp"
#include "tools/tools.hpp"

using nlohmann::json;

namespace
{

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

// 每个测试一个独立临时目录,析构时递归删除
class TempDir
{
   public:
    TempDir()
    {
        std::error_code ec;
        std::filesystem::path base = std::filesystem::temp_directory_path(ec);
        if (ec)
            base = std::filesystem::current_path(ec);

        static unsigned long long seq = 0;
        ++seq;
        const auto stamp = static_cast<unsigned long long>(
            std::chrono::steady_clock::now().time_since_epoch().count());

        m_path = base / ("spriteagent_test_" + std::to_string(seq) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(m_path, ec);
    }

    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);  // 删不掉也不影响测试结论
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    // 统一走 to_path:临时目录本身可能带中文用户名,文件名也可能是中文。
    // 直接用 path / std::string 会在 Windows 上按 ANSI 解释,中文会乱
    std::string file(const std::string& name) const
    {
        return encoding::path_to_utf8(m_path / encoding::to_path(name));
    }

   private:
    std::filesystem::path m_path;
};

bool starts_with(const std::string& s, const char* prefix)
{
    return s.rfind(prefix, 0) == 0;
}

// 把 ToolResult 折成一句话:成功取 value,失败取 detail。
// detail 里不再带 "错误:" 前缀(那个前缀由 Agent 写回上下文时统一加),
// 所以判断"失败"要用 EXPECT_FALSE(r),不能再找前缀
std::string text_of(const ToolResult& r)
{
    return r ? r.value : r.detail;
}

// 结果里有没有这段文字。成功看 value,失败看 detail
bool has_text(const ToolResult& r, const char* needle)
{
    return text_of(r).find(needle) != std::string::npos;
}

// 一份"只有内置工具"的表。Tools 不再是单例,测试各自造自己的实例 ——
// 这也是去单例最直接的好处:测试之间没有共享状态,顺序随便排
Tools make_builtin_tools()
{
    Tools t;
    for (const auto& e : builtin_templates())
        t.add(e);
    return t;
}

// 造一张纯色图并落盘(编码格式由扩展名决定)
bool make_solid(const std::string& path,
                int w,
                int h,
                int ch,
                unsigned char r,
                unsigned char g,
                unsigned char b,
                unsigned char a)
{
    const std::size_t total =
        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * static_cast<std::size_t>(ch);
    std::vector<unsigned char> px(total, 0);
    for (std::size_t i = 0; i < total; i += static_cast<std::size_t>(ch))
    {
        px[i] = r;
        if (ch >= 3)
        {
            px[i + 1] = g;
            px[i + 2] = b;
        }
        if (ch == 4)
        {
            px[i + 3] = a;
        }
    }
    return Image::save(w, h, ch, px.data(), path);
}

// 读回像素。走内存加载,避开 stbi_load 的窄字符串路径问题
struct Pixels
{
    int w = 0;
    int h = 0;
    int c = 0;
    unsigned char* data = nullptr;

    Pixels() = default;
    Pixels(const Pixels&) = delete;
    Pixels& operator=(const Pixels&) = delete;
    ~Pixels()
    {
        if (data)
            stbi_image_free(data);
    }
};

bool load_pixels(const std::string& path, Pixels& out)
{
    std::ifstream f(encoding::to_path(path), std::ios::binary);
    if (!f)
        return false;

    const std::vector<unsigned char> buf((std::istreambuf_iterator<char>(f)),
                                         std::istreambuf_iterator<char>());
    if (buf.empty())
        return false;

    out.data =
        stbi_load_from_memory(buf.data(), static_cast<int>(buf.size()), &out.w, &out.h, &out.c, 0);
    return out.data != nullptr;
}

// 越界返回 -1,断言失败时能直接看出是越界而不是取到了 0
int px(const Pixels& p, int x, int y, int channel)
{
    if (!p.data || x < 0 || y < 0 || x >= p.w || y >= p.h || channel >= p.c)
        return -1;
    const std::size_t idx =
        (static_cast<std::size_t>(y) * static_cast<std::size_t>(p.w) + static_cast<std::size_t>(x))
            * static_cast<std::size_t>(p.c)
        + static_cast<std::size_t>(channel);
    return p.data[idx];
}

}  // namespace

// ===========================================================================
// 1. message:纯文本历史与落盘格式
//
// 这里只测 msg 模块自己那一层:构造、存盘、读回、system 提示词。
// 内部类型 <-> 某个协议线格式的编解码在 adapter 里(src 下,测试 include 不到),
// 所以这里断言的是"盘上写了什么",而不是"请求体长什么样"。
// ===========================================================================

namespace
{

// 读回整个文件的原始字节,用来断言盘上到底写了什么
std::string read_file_raw(const std::string& path)
{
    std::ifstream f(encoding::to_path(path), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// 直接写一份原始文本,用来造各种坏文件
bool write_file_raw(const std::string& path, const std::string& text)
{
    std::ofstream f(encoding::to_path(path), std::ios::binary | std::ios::trunc);
    if (!f)
        return false;
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(f);
}

}  // namespace

TEST(MessageTest, MakeTextMessage)
{
    const msg::Message m = msg::make_text_message(Role::User, "你好");

    EXPECT_EQ(m.role, Role::User);
    EXPECT_EQ(m.text, "你好");
    EXPECT_TRUE(m.tool_calls.empty());
    EXPECT_TRUE(m.tool_call_id.empty());
}

// 一整轮真实对话的往返:user -> assistant(带 tool_calls) -> tool -> assistant。
// 四个字段全都要原样回来,尤其是 arguments —— 它是模型给的原始 JSON 文本,
// 落盘再读回必须一字不差,不能被解析后重新序列化
TEST(MessageTest, SaveLoadRoundTrip)
{
    TempDir dir;
    const std::string p = dir.file("context.json");

    std::vector<msg::Message> in;
    in.push_back(msg::make_text_message(Role::User, "把 hero.png 转成 RGBA"));

    msg::Message a{};
    a.role = Role::Assistant;
    a.text = "先补 alpha。";
    a.tool_calls.push_back(msg::ToolCall{"call_1", "image_convert_rgba", R"({"path":"hero.png"})"});
    in.push_back(a);

    msg::Message t = msg::make_text_message(Role::Tool, "已补 alpha");
    t.tool_call_id = "call_1";
    in.push_back(t);

    in.push_back(msg::make_text_message(Role::Assistant, "完成。"));

    ASSERT_TRUE(msg::save_conversation_history(in, p));

    const auto out = msg::load_conversation_history(p);
    ASSERT_TRUE(out.has_value());
    ASSERT_EQ(out->size(), in.size());

    EXPECT_EQ((*out)[0].role, Role::User);
    EXPECT_EQ((*out)[0].text, "把 hero.png 转成 RGBA");
    EXPECT_TRUE((*out)[0].tool_calls.empty());
    EXPECT_TRUE((*out)[0].tool_call_id.empty());

    EXPECT_EQ((*out)[1].role, Role::Assistant);
    EXPECT_EQ((*out)[1].text, "先补 alpha。");
    ASSERT_EQ((*out)[1].tool_calls.size(), 1u);
    EXPECT_EQ((*out)[1].tool_calls[0].id, "call_1");
    EXPECT_EQ((*out)[1].tool_calls[0].name, "image_convert_rgba");
    EXPECT_EQ((*out)[1].tool_calls[0].arguments, R"({"path":"hero.png"})");

    EXPECT_EQ((*out)[2].role, Role::Tool);
    EXPECT_EQ((*out)[2].text, "已补 alpha");
    EXPECT_EQ((*out)[2].tool_call_id, "call_1");

    EXPECT_EQ((*out)[3].role, Role::Assistant);
    EXPECT_EQ((*out)[3].text, "完成。");
}

// system 提示词不落盘:读回时各 agent 用自己那份重新插到最前面。
// 这样换 agent 角色、改提示词,旧历史照样能用
TEST(MessageTest, SystemMessageIsNotPersisted)
{
    TempDir dir;
    const std::string p = dir.file("context.json");

    std::vector<msg::Message> in;
    in.push_back(msg::make_text_message(Role::System, "你是精灵图助手"));
    in.push_back(msg::make_text_message(Role::User, "你好"));

    ASSERT_TRUE(msg::save_conversation_history(in, p));

    EXPECT_EQ(read_file_raw(p).find("精灵图助手"), std::string::npos) << "system 被写进文件了";

    const auto out = msg::load_conversation_history(p);
    ASSERT_TRUE(out.has_value());
    ASSERT_EQ(out->size(), 1u);
    EXPECT_EQ((*out)[0].role, Role::User);
    EXPECT_EQ((*out)[0].text, "你好");
}

// 落盘格式必须与协议无关。这条是回归闸门:哪天有人图省事把请求体直接 dump 下来,
// content / parts / image_url 这些线格式的说法就会漏进文件里
TEST(MessageTest, OnDiskShapeHasNoWireFormatFields)
{
    TempDir dir;
    const std::string p = dir.file("context.json");

    std::vector<msg::Message> in;
    in.push_back(msg::make_text_message(Role::User, "看图"));
    ASSERT_TRUE(msg::save_conversation_history(in, p));

    const std::string raw = read_file_raw(p);
    const json arr = json::parse(raw, nullptr, false);
    ASSERT_FALSE(arr.is_discarded()) << raw;
    ASSERT_TRUE(arr.is_array());
    ASSERT_EQ(arr.size(), 1u);

    EXPECT_TRUE(arr[0].contains("role"));
    EXPECT_TRUE(arr[0].contains("text"));
    EXPECT_FALSE(arr[0].contains("content"));
    EXPECT_FALSE(arr[0].contains("parts"));
    EXPECT_FALSE(arr[0].contains("image_url"));
}

// 只说工具不说话时 text 为空,整个字段省略。
// 注意不能写成 null —— 那是 OpenAI 线格式的写法,落盘层不该有协议痕迹
TEST(MessageTest, EmptyTextOmitsField)
{
    TempDir dir;
    const std::string p = dir.file("context.json");

    msg::Message a{};
    a.role = Role::Assistant;
    a.tool_calls.push_back(msg::ToolCall{"call_1", "image_info", R"({"path":"a.png"})"});

    std::vector<msg::Message> in{a};
    ASSERT_TRUE(msg::save_conversation_history(in, p));

    const json arr = json::parse(read_file_raw(p), nullptr, false);
    ASSERT_TRUE(arr.is_array());
    ASSERT_EQ(arr.size(), 1u);
    EXPECT_FALSE(arr[0].contains("text"));
    EXPECT_TRUE(arr[0].contains("tool_calls"));

    const auto out = msg::load_conversation_history(p);
    ASSERT_TRUE(out.has_value());
    ASSERT_EQ(out->size(), 1u);
    EXPECT_TRUE((*out)[0].text.empty());
    ASSERT_EQ((*out)[0].tool_calls.size(), 1u);
    EXPECT_EQ((*out)[0].tool_calls[0].name, "image_info");
}

// 单条坏数据只丢这一条,不能让整份历史报废 —— 否则一次崩溃写坏的条目
// 会把用户之前所有对话一起带走
TEST(MessageTest, DirtyEntriesAreSkipped)
{
    TempDir dir;
    const std::string p = dir.file("context.json");

    ASSERT_TRUE(write_file_raw(p, R"([
        {"role":"user","text":"正常"},
        {"role":"nope","text":"未知角色"},
        {"text":"缺 role"},
        {"role":"tool","text":"缺 tool_call_id"},
        {"role":"user","tool_calls":[{"id":"c","name":"f"}]},
        {"role":"assistant"}
    ])"));

    const auto out = msg::load_conversation_history(p);
    ASSERT_TRUE(out.has_value());
    ASSERT_EQ(out->size(), 1u) << "坏条目应该被逐条跳过";
    EXPECT_EQ((*out)[0].role, Role::User);
    EXPECT_EQ((*out)[0].text, "正常");
}

// 文件级的四种失败路径。注意"空文件"和"文件不存在"语义不同:
// 空文件是"这次会话还没存过",不是错误
TEST(MessageTest, LoadFailures)
{
    TempDir dir;

    EXPECT_FALSE(msg::load_conversation_history(dir.file("nope.json")).has_value());

    const std::string empty = dir.file("empty.json");
    ASSERT_TRUE(write_file_raw(empty, ""));
    const auto e = msg::load_conversation_history(empty);
    ASSERT_TRUE(e.has_value());
    EXPECT_TRUE(e->empty());

    const std::string broken = dir.file("broken.json");
    ASSERT_TRUE(write_file_raw(broken, "{not json"));
    EXPECT_FALSE(msg::load_conversation_history(broken).has_value());

    // 顶层必须是数组,单个对象不行
    const std::string obj = dir.file("obj.json");
    ASSERT_TRUE(write_file_raw(obj, R"({"role":"user","text":"x"})"));
    EXPECT_FALSE(msg::load_conversation_history(obj).has_value());

    // 数组里一条都读不出来,等同于整份文件坏了
    const std::string all_bad = dir.file("all_bad.json");
    ASSERT_TRUE(write_file_raw(all_bad, R"([{"role":"nope"},{"text":"x"}])"));
    EXPECT_FALSE(msg::load_conversation_history(all_bad).has_value());
}

TEST(MessageTest, SystemPromptFile)
{
    TempDir dir;

    const std::string good = dir.file("system_prompt.json");
    ASSERT_TRUE(write_file_raw(good, R"({"system_prompt":"你是精灵图助手"})"));

    const auto m = msg::get_system_prompt(good);
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->role, Role::System);
    EXPECT_EQ(m->text, "你是精灵图助手");

    // 文件不存在 / 不是对象 / 缺字段 / 空串,一律 nullopt
    EXPECT_FALSE(msg::get_system_prompt(dir.file("nope.json")).has_value());

    const std::string arr = dir.file("arr.json");
    ASSERT_TRUE(write_file_raw(arr, "[]"));
    EXPECT_FALSE(msg::get_system_prompt(arr).has_value());

    const std::string missing = dir.file("missing.json");
    ASSERT_TRUE(write_file_raw(missing, R"({"other":"x"})"));
    EXPECT_FALSE(msg::get_system_prompt(missing).has_value());

    const std::string blank = dir.file("blank.json");
    ASSERT_TRUE(write_file_raw(blank, R"({"system_prompt":""})"));
    EXPECT_FALSE(msg::get_system_prompt(blank).has_value());
}

// ===========================================================================
// 2. encoding:UTF-8 校验、截断、路径
// ===========================================================================

TEST(EncodingTest, IsValidUtf8TruthTable)
{
    EXPECT_TRUE(encoding::is_valid_utf8(""));
    EXPECT_TRUE(encoding::is_valid_utf8("abc"));
    EXPECT_TRUE(encoding::is_valid_utf8("中文"));              // E4B8AD / E69687
    EXPECT_TRUE(encoding::is_valid_utf8("\xF0\x9F\x98\x80"));  // U+1F600,4 字节

    EXPECT_FALSE(encoding::is_valid_utf8("\x80"));      // 孤立续字节
    EXPECT_FALSE(encoding::is_valid_utf8("\xC0"));      // 首字节后面没内容
    EXPECT_FALSE(encoding::is_valid_utf8("\xE4\xB8"));  // "中" 少最后一字节
    EXPECT_FALSE(encoding::is_valid_utf8("abc\xE4"));   // 尾部截断
    EXPECT_FALSE(encoding::is_valid_utf8("\xFF"));      // 非法首字节
    EXPECT_FALSE(encoding::is_valid_utf8("\xF8\x88\x80\x80\x80"));

    // 已知行为:只做结构校验,不查 overlong / 代理区。
    // GBK 的 C0 A1("馈") 在结构上就是合法 UTF-8 —— 这就是 GB2312 里有 14.7%
    // 的汉字会被判成 UTF-8 的原因。改判定逻辑之前先看这条。
    EXPECT_TRUE(encoding::is_valid_utf8("\xC0\xA1"));
}

TEST(EncodingTest, ClipUtf8KeepsCharBoundary)
{
    EXPECT_EQ(encoding::clip_utf8("abcdef", 3), "abc");
    EXPECT_EQ(encoding::clip_utf8("abcdef", 6), "abcdef");
    EXPECT_EQ(encoding::clip_utf8("abcdef", 100), "abcdef");
    EXPECT_EQ(encoding::clip_utf8("", 0), "");

    // "中" 是 3 字节:截到 1 或 2 字节都不能留下半个字符
    EXPECT_EQ(encoding::clip_utf8("中", 1), "");
    EXPECT_EQ(encoding::clip_utf8("中", 2), "");
    EXPECT_EQ(encoding::clip_utf8("中", 3), "中");

    // "中文" 6 字节:截到 4/5 字节都只能留下完整的 "中"
    EXPECT_EQ(encoding::clip_utf8("中文", 4), "中");
    EXPECT_EQ(encoding::clip_utf8("中文", 5), "中");
}

TEST(EncodingTest, TrimUtf8Tail)
{
    auto trim = [](std::string s)
    {
        encoding::trim_utf8_tail(s);
        return s;
    };

    EXPECT_EQ(trim(""), "");
    EXPECT_EQ(trim("abc"), "abc");
    EXPECT_EQ(trim("中"), "中");                            // 完整字符不动
    EXPECT_EQ(trim(std::string("中") + "\xE6\x96"), "中");  // 尾部半个 "文"
    EXPECT_EQ(trim(std::string("a") + "\xE4"), "a");        // 尾部孤立首字节
    EXPECT_EQ(trim("\x80\x80"), "\x80\x80");                // 全续字节:原样返回
}

TEST(EncodingTest, PathRoundTrip)
{
    const std::string cn = "中文目录/测试图.png";
    EXPECT_EQ(encoding::path_to_utf8(encoding::to_path(cn)), cn);

    const std::string ascii = "a/b/c.txt";
    EXPECT_EQ(encoding::path_to_utf8(encoding::to_path(ascii)), ascii);
}

TEST(EncodingTest, ToUtf8Contract)
{
    // 契约一:合法 UTF-8 一个字节都不动
    EXPECT_EQ(encoding::to_utf8(""), "");
    EXPECT_EQ(encoding::to_utf8("abc"), "abc");
    EXPECT_EQ(encoding::to_utf8("中文"), "中文");

    // 契约二:非法字节尽力转,绝不抛
    EXPECT_NO_THROW({
        const std::string r = encoding::to_utf8("\xFF\xFE");
        EXPECT_FALSE(r.empty());
    });

    // 契约三:from_utf8 对空串和 ASCII 是恒等(ASCII 在任何代码页下都是单字节)
    EXPECT_EQ(encoding::from_utf8(""), "");
    EXPECT_EQ(encoding::from_utf8("abc"), "abc");
}

// ===========================================================================
// 3. ShellPolicy:命令黑白名单
// ===========================================================================

TEST(ShellPolicyTest, DefaultVerdicts)
{
    const ShellPolicy p;

    EXPECT_EQ(p.check(""), ShellVerdict::Allow);
    EXPECT_EQ(p.check("ls -la"), ShellVerdict::Allow);
    EXPECT_EQ(p.check("python main.py"), ShellVerdict::Allow);

    EXPECT_EQ(p.check("mkfs.ext4 /dev/sda1"), ShellVerdict::Deny);
    EXPECT_EQ(p.check("MKFS.EXT4 /dev/sda1"), ShellVerdict::Deny);  // 大小写不敏感
    EXPECT_EQ(p.check("format c:"), ShellVerdict::Deny);
    EXPECT_EQ(p.check("shutdown /s /t 0"), ShellVerdict::Deny);

    EXPECT_EQ(p.check("rm -rf /tmp/x"), ShellVerdict::Ask);
    EXPECT_EQ(p.check("rm a.txt"), ShellVerdict::Ask);
    EXPECT_EQ(p.check("sudo apt update"), ShellVerdict::Ask);
    EXPECT_EQ(p.check("curl https://example.com"), ShellVerdict::Ask);
}

TEST(ShellPolicyTest, RequiresWordBoundary)
{
    const ShellPolicy p;

    // "model " 里含 "del ",但左边是 'o',不算词边界,不能误伤
    EXPECT_EQ(p.check("echo model "), ShellVerdict::Allow);
    EXPECT_EQ(p.check("xdel a"), ShellVerdict::Allow);

    // 行首、空格/分号之后才算词边界
    EXPECT_EQ(p.check("del b"), ShellVerdict::Ask);
    EXPECT_EQ(p.check("echo a; del b"), ShellVerdict::Ask);
}

TEST(ShellPolicyTest, CustomRules)
{
    ShellPolicy p;

    p.add_deny("echo");
    EXPECT_EQ(p.check("echo hi"), ShellVerdict::Deny);

    p.add_ask("grep");
    EXPECT_EQ(p.check("grep x"), ShellVerdict::Ask);

    // clear 之后默认规则也没了
    p.clear();
    EXPECT_EQ(p.check("mkfs"), ShellVerdict::Allow);
    EXPECT_EQ(p.check("echo hi"), ShellVerdict::Allow);

    // clear 之后还能继续加
    p.add_deny("Never");
    EXPECT_EQ(p.check("NEVER run this"), ShellVerdict::Deny);
}

// ===========================================================================
// 4. Tools 注册表:交给适配层的中性工具声明
// ===========================================================================

TEST(ToolsSchemaTest, EveryRegisteredToolInfoIsValid)
{
    const ToolInfos tools = make_builtin_tools().get_tools();
    // 不断言数量:加一个工具不该要求改测试。真正要守的是"声明本身合法"
    ASSERT_FALSE(tools.empty());

    std::vector<std::string> names;
    for (const auto& t : tools)
    {
        const std::string& name = t.name;
        EXPECT_FALSE(name.empty());
        // 协议层只认 [A-Za-z0-9_-],OpenAI 那边还限制 64 字符
        EXPECT_LE(name.size(), std::size_t{64}) << name << " 超过 64 字符";
        EXPECT_TRUE(std::all_of(name.begin(),
                                name.end(),
                                [](char c)
                                {
                                    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                                           || (c >= '0' && c <= '9') || c == '_' || c == '-';
                                }))
            << name << " 含协议不允许的字符";
        names.push_back(name);

        EXPECT_FALSE(t.description.empty()) << name << " 没有 description";

        // parameters 在注册时已经 parse 并补全过,这里只校验形状
        const json& p = t.parameters;
        ASSERT_TRUE(p.is_object()) << name;

        ASSERT_TRUE(p.contains("type")) << name;
        ASSERT_TRUE(p["type"].is_string()) << name;
        EXPECT_EQ(p["type"].get<std::string>(), "object") << name;

        ASSERT_TRUE(p.contains("properties")) << name;
        ASSERT_TRUE(p["properties"].is_object()) << name;

        // required 里出现的每个字段都必须在 properties 里有定义
        if (p.contains("required"))
        {
            ASSERT_TRUE(p["required"].is_array()) << name;
            for (const auto& r : p["required"])
            {
                ASSERT_TRUE(r.is_string()) << name;
                const std::string key = r.get<std::string>();
                EXPECT_TRUE(p["properties"].contains(key))
                    << name << " 的 required 字段 " << key << " 没有在 properties 里定义";
            }
        }
    }

    std::sort(names.begin(), names.end());
    EXPECT_TRUE(std::adjacent_find(names.begin(), names.end()) == names.end()) << "工具名重复";
}

// 内置模板里不含 spawn_subagent —— 它由 Agent 构造时按受众单独注册。
// 这条替代了"数量必须等于 16"和"子代理清单是主清单子集"的断言:
// 加工具不用改测试,约束照样守住
TEST(ToolsSchemaTest, BuiltinTemplatesHaveNoSpawn)
{
    const Tools t = make_builtin_tools();

    EXPECT_FALSE(t.contains("spawn_subagent")) << "内置模板里不该有 spawn_subagent";

    // 子代理的表就是这份模板(不加 spawn),所以执行期自然拒绝 ——
    // 不需要"运行时按受众过滤"那层判断
    ToolContext ctx;
    const ToolResult r = t.execute("spawn_subagent", R"({"task":"x"})", ctx);
    EXPECT_FALSE(r);
    EXPECT_EQ(r.err, adapter::Err::ToolFailed);
    EXPECT_NE(r.detail.find("找不到工具"), std::string::npos) << r.detail;
}

TEST(ToolsSchemaTest, UnknownToolReturnsError)
{
    ToolContext ctx;
    const ToolResult r = make_builtin_tools().execute("no_such_tool", "{}", ctx);

    // 失败不再是"返回值里带某个前缀",而是 err 非 Ok —— 这才是可判定的
    EXPECT_FALSE(r);
    EXPECT_EQ(r.err, adapter::Err::ToolFailed);
    EXPECT_NE(r.detail.find("no_such_tool"), std::string::npos) << r.detail;
}

// 重名不覆盖:先注册的那份留着。这条保证"MCP 工具不会悄悄顶掉内置工具"
TEST(ToolsSchemaTest, DuplicateNameKeepsFirst)
{
    Tools t;

    auto first = std::make_shared<ToolEntry>();
    first->name = "dup_tool";
    first->description = "先注册的";
    first->parameters = make_schema(R"({"type":"object","properties":{}})");
    first->fn = [](const std::string&, ToolContext&) { return tool_ok("first"); };

    auto second = std::make_shared<ToolEntry>();
    second->name = "dup_tool";
    second->description = "后注册的";
    second->parameters = first->parameters;
    second->fn = [](const std::string&, ToolContext&) { return tool_ok("second"); };

    t.add(first);
    t.add(second);

    ToolContext ctx;
    const ToolResult r = t.execute("dup_tool", "{}", ctx);
    ASSERT_TRUE(r) << r.detail;
    EXPECT_EQ(r.value, "first");

    // 表里也只有一条
    EXPECT_EQ(t.get_tools().size(), std::size_t{1});
}

// 取消标志一旦置位,任何工具都不该再执行 —— 这项检查只在 execute 入口做一次,
// 所以"新加的工具忘了判取消"不会成为漏洞
TEST(ToolsSchemaTest, CancelledContextBlocksEveryTool)
{
    std::atomic<bool> flag{true};

    ToolContext ctx;
    ctx.cancelled = &flag;

    const ToolResult r = make_builtin_tools().execute("calculator_add", R"({"a":1,"b":2})", ctx);
    EXPECT_FALSE(r);
    EXPECT_NE(r.detail.find("已取消"), std::string::npos) << r.detail;
}

// ===========================================================================
// 5. io_tools:文本文件全生命周期
//
// 所有文件操作串在这一个测试里:建 -> 读 -> 改 -> 追加 -> 换行风格 -> 删。
// 避免每个用例各开一次文件、互相抢句柄。
// ===========================================================================

TEST(IoTest, TextFileLifecycle)
{
    TempDir dir;
    const std::string p = dir.file("note.txt");

    // ---- 1) 文件不存在 ----
    EXPECT_FALSE(IO::read_text(p, 1, 0));

    // ---- 2) 写入三行 ----
    EXPECT_TRUE(starts_with(text_of(IO::write_text(p, "alpha\nbeta\ngamma\n", false)), "已写入"));

    // ---- 3) 读全文:头部信息 + 行号前缀 ----
    std::string r = text_of(IO::read_text(p, 1, 0));
    EXPECT_NE(r.find("总行数: 3"), std::string::npos) << r;
    EXPECT_NE(r.find("1| alpha"), std::string::npos) << r;
    EXPECT_NE(r.find("2| beta"), std::string::npos) << r;
    EXPECT_NE(r.find("3| gamma"), std::string::npos) << r;
    EXPECT_NE(r.find("行号从 1 开始"), std::string::npos) << r;

    // ---- 4) offset / limit ----
    r = text_of(IO::read_text(p, 2, 1));
    EXPECT_NE(r.find("2| beta"), std::string::npos) << r;
    EXPECT_EQ(r.find("alpha"), std::string::npos) << "limit 没生效:" << r;
    EXPECT_NE(r.find("后面还有 1 行"), std::string::npos) << r;

    // ---- 5) offset 越界 ----
    EXPECT_TRUE(has_text(IO::read_text(p, 99, 0), "超出范围"));

    // ---- 6) 唯一替换 ----
    r = text_of(IO::replace_text(p, "beta", "BETA", false));
    EXPECT_TRUE(starts_with(r, "已修改")) << r;
    EXPECT_NE(text_of(IO::read_text(p, 1, 0)).find("BETA"), std::string::npos);

    // ---- 7) 找不到 old_text ----
    EXPECT_TRUE(has_text(IO::replace_text(p, "nope", "x", false), "没有找到 old_text"));

    // ---- 8) 多处匹配但没开 replace_all ----
    EXPECT_TRUE(starts_with(text_of(IO::write_text(p, "aa\naa\n", false)), "已写入"));
    r = text_of(IO::replace_text(p, "aa", "b", false));
    EXPECT_NE(r.find("匹配到 2 处"), std::string::npos) << r;

    // ---- 9) replace_all ----
    r = text_of(IO::replace_text(p, "aa", "b", true));
    EXPECT_TRUE(starts_with(r, "已修改")) << r;
    EXPECT_NE(r.find("替换 2 处"), std::string::npos) << r;
    EXPECT_EQ(text_of(IO::read_text(p, 1, 0)).find("aa"), std::string::npos);

    // ---- 10) 追加 ----
    EXPECT_TRUE(starts_with(text_of(IO::write_text(p, "tail\n", true)), "已追加"));
    EXPECT_NE(text_of(IO::read_text(p, 1, 0)).find("tail"), std::string::npos);

    // ---- 11) 父目录自动创建 ----
    const std::string nested = dir.file("sub/dir/deep.txt");
    EXPECT_TRUE(starts_with(text_of(IO::write_text(nested, "x", false)), "已写入"));
    EXPECT_TRUE(std::filesystem::exists(encoding::to_path(nested)));

    // ---- 12) CRLF 文件:写回时跟随原换行风格 ----
    {
        std::ofstream f(encoding::to_path(p), std::ios::binary | std::ios::trunc);
        f << "one\r\ntwo\r\n";
    }
    EXPECT_TRUE(starts_with(text_of(IO::write_text(p, "three\nfour\n", false)), "已写入"));
    {
        std::ifstream f(encoding::to_path(p), std::ios::binary);
        const std::string data((std::istreambuf_iterator<char>(f)),
                               std::istreambuf_iterator<char>());
        EXPECT_NE(data.find("three\r\n"), std::string::npos) << "CRLF 文件被写成了 LF";
        EXPECT_EQ(data.find("three\nfour"), std::string::npos);
    }
    // 读出来不能带行尾 \r
    EXPECT_EQ(text_of(IO::read_text(p, 1, 0)).find('\r'), std::string::npos);

    // ---- 13) 空参数:现在是失败状态,不再靠前缀判断 ----
    EXPECT_FALSE(IO::write_text("", "x", false));
    EXPECT_FALSE(IO::replace_text(p, "", "x", false));

    // ---- 14) 中文路径 ----
    const std::string cn = dir.file("中文文件.txt");
    EXPECT_TRUE(starts_with(text_of(IO::write_text(cn, "内容\n", false)), "已写入"));
    EXPECT_NE(text_of(IO::read_text(cn, 1, 0)).find("内容"), std::string::npos);

    // ---- 15) 工具入口的参数校验 ----
    EXPECT_FALSE(IO::tool_read_file("not json"));
    EXPECT_TRUE(has_text(IO::tool_read_file(R"({"path":123})"), "缺少字符串字段 path"));
    EXPECT_TRUE(
        has_text(IO::tool_read_file(R"({"path":"x","offset":-1})"), "offset 必须是非负整数"));
    EXPECT_TRUE(has_text(IO::tool_write_file(R"({"path":"x"})"), "缺少字符串字段 content"));
    EXPECT_TRUE(
        has_text(IO::tool_edit_file(R"({"path":"x","old_text":"a"})"), "缺少字符串字段 new_text"));
}

// ===========================================================================
// 6. Image:像素运算全生命周期
//
// 造图 -> 读回 -> 裁剪 -> 缩放 -> 裁边 -> 换格式 -> 中文路径 -> 删,
// 全部串在一个测试里,共用同一份临时文件。
// ===========================================================================

TEST(ImageTest, PixelOperationsLifecycle)
{
    TempDir dir;

    // ---- 1) 造图:8x8 全透明,中间 (2,2)-(5,5) 一块红色 ----
    const std::string src = dir.file("src.png");
    {
        const int w = 8, h = 8, ch = 4;
        std::vector<unsigned char> data(static_cast<std::size_t>(w) * h * ch, 0);
        for (int y = 2; y < 6; ++y)
        {
            for (int x = 2; x < 6; ++x)
            {
                const std::size_t i = (static_cast<std::size_t>(y) * w + x) * ch;
                data[i + 0] = 255;
                data[i + 1] = 0;
                data[i + 2] = 0;
                data[i + 3] = 255;
            }
        }
        ASSERT_TRUE(Image::save(w, h, ch, data.data(), src));
    }

    // ---- 2) 读回 ----
    Image img(src);
    ASSERT_FALSE(img.empty()) << "刚写的 PNG 读不回来";
    EXPECT_EQ(img.width(), 8);
    EXPECT_EQ(img.height(), 8);
    EXPECT_EQ(img.channels(), 4);
    EXPECT_TRUE(img.hasAlpha());

    // ---- 3) 裁剪:非法参数一律 false ----
    EXPECT_FALSE(img.crop(-1, 0, 2, 2));
    EXPECT_FALSE(img.crop(0, 0, 0, 2));
    EXPECT_FALSE(img.crop(6, 6, 4, 4));     // 6+4 > 8
    EXPECT_FALSE(img.crop(0, 0, 9000, 4));  // 超单图上限

    // ---- 4) 裁正确区域,像素必须是红的 ----
    {
        Image c = img.crop_new(2, 2, 4, 4);
        ASSERT_FALSE(c.empty());
        EXPECT_EQ(c.width(), 4);
        EXPECT_EQ(c.height(), 4);

        const std::string crop_path = dir.file("crop.png");
        ASSERT_TRUE(c.save(crop_path));

        Pixels p;
        ASSERT_TRUE(load_pixels(crop_path, p)) << "读不回刚写的裁剪结果";
        EXPECT_EQ(p.w, 4);
        EXPECT_EQ(p.h, 4);
        EXPECT_EQ(p.c, 4);
        EXPECT_EQ(px(p, 0, 0, 0), 255);  // R
        EXPECT_EQ(px(p, 0, 0, 3), 255);  // A
        EXPECT_EQ(px(p, 3, 3, 0), 255);  // 右下角也在内容区
    }

    // ---- 5) trim 按 alpha 裁到包围盒 ----
    {
        Image t = img.trim_new();
        ASSERT_FALSE(t.empty());
        EXPECT_EQ(t.width(), 4) << "trim 应该裁到 (2,2)-(5,5)";
        EXPECT_EQ(t.height(), 4);
    }

    // ---- 6) 全透明图 trim 失败 ----
    const std::string clear_path = dir.file("clear.png");
    ASSERT_TRUE(make_solid(clear_path, 4, 4, 4, 0, 0, 0, 0));
    {
        Image c(clear_path);
        ASSERT_FALSE(c.empty());
        EXPECT_FALSE(c.trim());
    }

    // ---- 7) 3 通道图不能 trim,但能补 alpha ----
    const std::string rgb_path = dir.file("rgb.png");
    ASSERT_TRUE(make_solid(rgb_path, 4, 4, 3, 10, 20, 30, 255));
    {
        Image c(rgb_path);
        ASSERT_FALSE(c.empty());
        EXPECT_EQ(c.channels(), 3);
        EXPECT_FALSE(c.trim());

        ASSERT_TRUE(c.convertToRGBA());
        EXPECT_EQ(c.channels(), 4);
        // 全不透明:没有空白可裁,返回 true 且尺寸不变
        EXPECT_TRUE(c.trim());
        EXPECT_EQ(c.width(), 4);
        EXPECT_EQ(c.height(), 4);
    }

    // ---- 8) resize / scale ----
    {
        Image c(src);
        ASSERT_TRUE(c.resize(16, 16));
        EXPECT_EQ(c.width(), 16);
        EXPECT_EQ(c.height(), 16);
        EXPECT_FALSE(c.resize(0, 16));
        EXPECT_FALSE(c.resize(9000, 16));
        EXPECT_TRUE(c.resize(16, 16));  // 尺寸不变直接成功

        Image s(src);
        ASSERT_TRUE(s.scale(2.0f, 0.5f));
        EXPECT_EQ(s.width(), 16);
        EXPECT_EQ(s.height(), 4);
        EXPECT_FALSE(s.scale(0.0f, 1.0f));
        EXPECT_FALSE(s.scale(-1.0f, 1.0f));
    }

    // ---- 9) 扩展名决定编码器:jpg 没有 alpha ----
    const std::string jpg_path = dir.file("out.jpg");
    {
        Image c(src);
        ASSERT_TRUE(c.save(jpg_path));
        Image back(jpg_path);
        ASSERT_FALSE(back.empty());
        EXPECT_EQ(back.channels(), 3) << "jpg 不该带 alpha 通道";
    }

    // ---- 10) bmp 往返 ----
    const std::string bmp_path = dir.file("out.bmp");
    {
        Image c(src);
        ASSERT_TRUE(c.save(bmp_path));
        Image back(bmp_path);
        ASSERT_FALSE(back.empty());
        EXPECT_EQ(back.width(), 8);
        EXPECT_EQ(back.height(), 8);
    }

    // ---- 11) 中文路径读写 ----
    const std::string cn_path = dir.file("中文图.png");
    {
        Image c(src);
        ASSERT_TRUE(c.save(cn_path)) << "中文路径写不出来";
        Image back(cn_path);
        ASSERT_FALSE(back.empty()) << "中文路径读不回来";
        EXPECT_EQ(back.width(), 8);
    }

    // ---- 12) 空图的各种操作 ----
    {
        Image none(dir.file("no_such.png"));
        EXPECT_TRUE(none.empty());
        EXPECT_FALSE(none.save(dir.file("x.png")));
        EXPECT_FALSE(none.trim());
        EXPECT_FALSE(none.convertToRGBA());
        EXPECT_FALSE(none.resize(2, 2));
        EXPECT_FALSE(none.crop(0, 0, 1, 1));
    }
}

// ===========================================================================
// 7. ImageStitcher:统一缩放系数 + pivot 对齐
//
// 用两种尺寸差很多的帧,验证:
//   * 所有帧共用一个 scale(不是各自缩到框里)
//   * pivot 决定锚点落在格子的哪个相对位置
// 下面的像素坐标是算出来的,注释里写了推导,改 stitch 时对照着看。
// ===========================================================================

TEST(ImageStitcherTest, UniformScaleAndPivotAlignment)
{
    TempDir dir;

    // 帧 A:4x8 红;帧 B:12x4 蓝。都是不透明,auto_trim 不会改变尺寸
    const std::string a_path = dir.file("a.png");
    const std::string b_path = dir.file("b.png");
    ASSERT_TRUE(make_solid(a_path, 4, 8, 4, 255, 0, 0, 255));
    ASSERT_TRUE(make_solid(b_path, 12, 4, 4, 0, 0, 255, 255));

    Image a(a_path);
    Image b(b_path);
    ASSERT_FALSE(a.empty());
    ASSERT_FALSE(b.empty());

    // 格子 6x6、2 列 1 行、fill=1.0
    //   box = 6x6, max_w = 12, max_h = 8
    //   统一 scale = min(6/12, 6/8) = 0.5
    //   A -> 2x4 ;B -> 6x2
    // 如果按每帧各自缩到框里,A 会变成 3x6 —— 那就是要防的"动画抖动"
    const std::string out_mid = dir.file("sheet_mid.png");
    {
        ImageStitcher st(1, 2, 6, 6, 4);
        ASSERT_TRUE(st.setFillRatio(1.0f));
        ASSERT_TRUE(st.setPivot(0.5f, 0.5f));
        ASSERT_TRUE(st.addImage(a));
        ASSERT_TRUE(st.addImage(b));
        ASSERT_TRUE(st.stitch(out_mid)) << "拼接失败";

        Pixels p;
        ASSERT_TRUE(load_pixels(out_mid, p));
        EXPECT_EQ(p.w, 12);
        EXPECT_EQ(p.h, 6);
        EXPECT_EQ(p.c, 4);

        // A: fw=2 fh=4 -> begin=(0+round(0.5*4), 0+round(0.5*2)) = (2,1)
        EXPECT_EQ(px(p, 2, 1, 0), 255) << "A 的左上角应该在 (2,1)";
        EXPECT_EQ(px(p, 2, 1, 3), 255);
        EXPECT_EQ(px(p, 3, 4, 0), 255) << "A 的右下角应该在 (3,4)";
        EXPECT_EQ(px(p, 1, 1, 3), 0) << "A 左边应该留白";

        // B: fw=6 fh=2 -> begin=(6+round(0.5*0), 0+round(0.5*4)) = (6,2)
        EXPECT_EQ(px(p, 6, 2, 2), 255) << "B 的左上角应该在 (6,2)";
        EXPECT_EQ(px(p, 11, 3, 2), 255) << "B 的右下角应该在 (11,3)";
        EXPECT_EQ(px(p, 6, 1, 3), 0) << "B 上方应该留白";
    }

    // pivot = (0.5, 1.0) 脚底中心:A 落在 y=2..5,B 落在 y=4..5
    const std::string out_bottom = dir.file("sheet_bottom.png");
    {
        ImageStitcher st(1, 2, 6, 6, 4);
        ASSERT_TRUE(st.setFillRatio(1.0f));
        ASSERT_TRUE(st.setPivot(0.5f, 1.0f));
        ASSERT_TRUE(st.addImage(a));
        ASSERT_TRUE(st.addImage(b));
        ASSERT_TRUE(st.stitch(out_bottom));

        Pixels p;
        ASSERT_TRUE(load_pixels(out_bottom, p));
        EXPECT_EQ(px(p, 2, 2, 0), 255) << "A 应该贴到格子底部";
        EXPECT_EQ(px(p, 2, 5, 0), 255);
        EXPECT_EQ(px(p, 2, 1, 3), 0) << "A 上方应该留白";
        EXPECT_EQ(px(p, 6, 4, 2), 255) << "B 应该贴到格子底部";
        EXPECT_EQ(px(p, 6, 5, 2), 255);
    }

    // pivot = (0,0) 左上对齐
    const std::string out_tl = dir.file("sheet_tl.png");
    {
        ImageStitcher st(1, 2, 6, 6, 4);
        ASSERT_TRUE(st.setFillRatio(1.0f));
        ASSERT_TRUE(st.setPivot(0.0f, 0.0f));
        ASSERT_TRUE(st.addImage(a));
        ASSERT_TRUE(st.addImage(b));
        ASSERT_TRUE(st.stitch(out_tl));

        Pixels p;
        ASSERT_TRUE(load_pixels(out_tl, p));
        EXPECT_EQ(px(p, 0, 0, 0), 255) << "A 应该贴左上角";
        EXPECT_EQ(px(p, 6, 0, 2), 255) << "B 应该贴左上角";
    }

    // ---- 参数校验 ----
    {
        ImageStitcher st(1, 2, 6, 6, 4);
        EXPECT_TRUE(st.setFillRatio(0.0f));
        EXPECT_TRUE(st.setFillRatio(1.0f));
        EXPECT_FALSE(st.setFillRatio(-0.1f));
        EXPECT_FALSE(st.setFillRatio(1.1f));

        EXPECT_TRUE(st.setPivot(0.0f, 0.0f));
        EXPECT_TRUE(st.setPivot(1.0f, 1.0f));
        EXPECT_FALSE(st.setPivot(-0.1f, 0.5f));
        EXPECT_FALSE(st.setPivot(0.5f, 1.1f));
    }

    // ---- 容量 ----
    {
        ImageStitcher st(1, 2, 6, 6, 4);
        EXPECT_EQ(st.imageCount(), 2);
        EXPECT_TRUE(st.addImage(a));
        EXPECT_TRUE(st.addImage(a));
        EXPECT_FALSE(st.addImage(a)) << "超过 rows*cols 应该拒绝";

        // 已经加了两帧,不能把容量改小
        EXPECT_FALSE(st.setImageCount(1));
        EXPECT_TRUE(st.setImageCount(2));
        EXPECT_FALSE(st.setImageCount(99));  // 超过 rows*cols
    }

    // ---- 通道:3 通道能进 4 通道图集,反过来不行 ----
    {
        const std::string rgb3 = dir.file("rgb3.png");
        ASSERT_TRUE(make_solid(rgb3, 4, 4, 3, 10, 20, 30, 255));
        Image rgb(rgb3);
        ASSERT_FALSE(rgb.empty());

        ImageStitcher st(1, 1, 6, 6, 4);
        EXPECT_TRUE(st.addImage(rgb)) << "3 通道图应该能自动补 alpha 进 4 通道图集";
    }
    {
        ImageStitcher st(1, 1, 6, 6, 3);
        EXPECT_FALSE(st.addImage(a)) << "4 通道帧不能塞进 3 通道图集";
    }

    // ---- 非法构造 / 空图集 ----
    {
        ImageStitcher bad(0, 0, 0, 0, 4);
        EXPECT_EQ(bad.imageCount(), 0);
        EXPECT_FALSE(bad.addImage(a));
        EXPECT_FALSE(bad.stitch(dir.file("never.png")));
    }
    {
        ImageStitcher empty_st(1, 1, 6, 6, 4);
        EXPECT_FALSE(empty_st.stitch(dir.file("never2.png"))) << "没有帧时不该写出文件";
    }

    // ---- 合并尺寸超单图上限 ----
    {
        ImageStitcher st(1, 2, 5000, 10, 4);  // 5000*2 = 10000 > 8192
        ASSERT_TRUE(st.addImage(a));
        EXPECT_FALSE(st.stitch(dir.file("too_wide.png")));
    }
}

// ===========================================================================
// 8. image_tool:参数校验(黑盒,只看返回文本的分支)
//
// 像素正确性已经在 Image / ImageStitcher 那两层测过了,这里只保证
// "模型给了错的参数时,返回的是一句能指导下一步的报错,而不是崩掉"。
// ===========================================================================

TEST(ImageToolArgsTest, Validation)
{
    TempDir dir;

    const std::string img = dir.file("base.png");
    ASSERT_TRUE(make_solid(img, 8, 8, 4, 200, 100, 50, 255));

    const std::string out = dir.file("out.png");

    // ---- 公共:JSON 与 path ----
    EXPECT_FALSE(ImageTool::image_crop("not json"));
    EXPECT_TRUE(has_text(ImageTool::image_crop(R"({"x":0})"), "缺少非空的字符串参数 path"));
    EXPECT_TRUE(has_text(ImageTool::image_info(json{{"path", dir.file("missing.png")}}.dump()),
                         "无法读取图片"));

    // ---- image_info 正常路径 ----
    {
        const std::string r = text_of(ImageTool::image_info(json{{"path", img}}.dump()));
        EXPECT_NE(r.find("尺寸: 8x8"), std::string::npos) << r;
        EXPECT_NE(r.find("通道: 4"), std::string::npos) << r;
    }

    // ---- image_crop ----
    {
        // 缺参数
        EXPECT_TRUE(has_text(ImageTool::image_crop(json{{"path", img}}.dump()), "需要整数参数"));
        // 负坐标
        EXPECT_TRUE(
            has_text(ImageTool::image_crop(
                         json{{"path", img}, {"x", -1}, {"y", 0}, {"w", 2}, {"h", 2}}.dump()),
                     "x / y 不能为负"));
        // 4.7 必须拒绝(不能静默截断成 4)
        EXPECT_TRUE(
            has_text(ImageTool::image_crop(
                         json{{"path", img}, {"x", 0}, {"y", 0}, {"w", 4.7}, {"h", 4}}.dump()),
                     "需要整数参数"));
        // 越界:报错里要带上图片实际尺寸
        const std::string over = text_of(ImageTool::image_crop(
            json{{"path", img}, {"x", 6}, {"y", 6}, {"w", 4}, {"h", 4}, {"out_path", out}}.dump()));
        EXPECT_NE(over.find("裁剪区域超出图片范围"), std::string::npos) << over;
        EXPECT_NE(over.find("8x8"), std::string::npos) << "越界报错里应该带图片实际尺寸";

        // 正常:4.0 这种"浮点写法的整数"应该能过
        const std::string ok = text_of(ImageTool::image_crop(
            json{{"path", img}, {"x", 0}, {"y", 0}, {"w", 4.0}, {"h", 4.0}, {"out_path", out}}
                .dump()));
        EXPECT_TRUE(starts_with(ok, "已裁剪")) << ok;
    }

    // ---- image_resize ----
    {
        EXPECT_TRUE(has_text(ImageTool::image_resize(json{{"path", img}, {"w", 4}}.dump()),
                             "w 和 h 必须同时给出"));
        EXPECT_TRUE(has_text(ImageTool::image_resize(json{{"path", img}, {"scale_x", 2}}.dump()),
                             "scale_x 和 scale_y 必须同时给出"));
        // 两种方式都不给 / 都给 -> 都是"二选一"
        EXPECT_TRUE(has_text(ImageTool::image_resize(json{{"path", img}}.dump()), "参数二选一"));
        EXPECT_TRUE(has_text(
            ImageTool::image_resize(
                json{{"path", img}, {"w", 4}, {"h", 4}, {"scale_x", 2}, {"scale_y", 2}}.dump()),
            "参数二选一"));
        EXPECT_TRUE(
            has_text(ImageTool::image_resize(json{{"path", img}, {"w", 0}, {"h", 4}}.dump()),
                     "w / h 必须大于 0"));

        const std::string ok = text_of(ImageTool::image_resize(
            json{{"path", img}, {"w", 16}, {"h", 16}, {"out_path", out}}.dump()));
        EXPECT_TRUE(starts_with(ok, "已缩放")) << ok;
        EXPECT_NE(ok.find("16x16"), std::string::npos) << ok;
    }

    // ---- image_trim ----
    {
        // 全不透明的图:没有空白可裁,但应该成功并说明尺寸未变
        const std::string r =
            text_of(ImageTool::image_trim(json{{"path", img}, {"out_path", out}}.dump()));
        EXPECT_TRUE(starts_with(r, "已裁边")) << r;
        EXPECT_NE(r.find("尺寸未变"), std::string::npos) << r;
    }

    // ---- image_stitch ----
    {
        // out_path 必填
        EXPECT_TRUE(has_text(ImageTool::image_stitch(json{{"frames", json::array({img})}}.dump()),
                             "缺少非空的字符串参数 out_path"));
        // frames 必填且非空
        EXPECT_TRUE(has_text(ImageTool::image_stitch(json{{"out_path", out}}.dump()),
                             "缺少数组参数 frames"));
        EXPECT_TRUE(has_text(
            ImageTool::image_stitch(json{{"out_path", out}, {"frames", json::array()}}.dump()),
            "frames 不能为空"));
        // 帧项类型非法
        EXPECT_TRUE(has_text(
            ImageTool::image_stitch(json{{"out_path", out}, {"frames", json::array({123})}}.dump()),
            "必须是图片路径字符串"));
        // 矩形只给一部分
        EXPECT_TRUE(has_text(
            ImageTool::image_stitch(
                json{{"out_path", out}, {"frames", json::array({json{{"path", img}, {"x", 0}}})}}
                    .dump()),
            "四个整数同时给出"));
        // 矩形越界
        EXPECT_TRUE(has_text(
            ImageTool::image_stitch(
                json{{"out_path", out},
                     {"frames",
                      json::array({json{{"path", img}, {"x", 0}, {"y", 0}, {"w", 99}, {"h", 4}}})}}
                    .dump()),
            "矩形超出图片范围"));
        // channels 只能是 3 / 4
        EXPECT_TRUE(has_text(
            ImageTool::image_stitch(
                json{{"out_path", out}, {"frames", json::array({img})}, {"channels", 5}}.dump()),
            "channels 只能是 3 或 4"));
        // 网格放不下
        EXPECT_TRUE(has_text(
            ImageTool::image_stitch(json{
                {"out_path", out}, {"frames", json::array({img, img})}, {"rows", 1}, {"cols", 1}}
                                        .dump()),
            "网格放不下"));
        // ratio 越界
        EXPECT_TRUE(
            has_text(ImageTool::image_stitch(json{
                         {"out_path", out}, {"frames", json::array({img})}, {"fill_ratio", 1.5}}
                                                 .dump()),
                     "fill_ratio 必须在 0 到 1 之间"));
        EXPECT_TRUE(has_text(
            ImageTool::image_stitch(
                json{{"out_path", out}, {"frames", json::array({img})}, {"pivot_y", -0.1}}.dump()),
            "pivot_y 必须在 0 到 1 之间"));
        // auto_trim 类型
        EXPECT_TRUE(
            has_text(ImageTool::image_stitch(json{
                         {"out_path", out}, {"frames", json::array({img})}, {"auto_trim", "yes"}}
                                                 .dump()),
                     "auto_trim 必须是 true 或 false"));

        // 正常:两帧拼 1x2
        const json stitch_args = {
            {"out_path", out},
            {"frames", json::array({img, img})},
            {"rows", 1},
            {"cols", 2},
            {"frame_width", 8},
            {"frame_height", 8},
        };
        const std::string ok = text_of(ImageTool::image_stitch(stitch_args.dump()));
        EXPECT_TRUE(starts_with(ok, "已拼接")) << ok;
        EXPECT_NE(ok.find("16x8"), std::string::npos) << ok;
        EXPECT_TRUE(std::filesystem::exists(encoding::to_path(out)));
    }

    // ---- image_remove_bg:模型缺失时要给出明确提示,不能反复重试 ----
    {
        Image::set_model_path(dir.file("definitely_missing_model.onnx"));
        const std::string r = text_of(ImageTool::image_remove_bg(json{{"path", img}}.dump()));
        EXPECT_NE(r.find("找不到去背景模型"), std::string::npos) << r;
    }
}
