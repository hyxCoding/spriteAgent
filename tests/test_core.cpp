// ============================================================================
// 后端模块测试(googletest)
//
// 覆盖:纯逻辑、图像像素运算。
// 不覆盖:网络、Agent::run、控制台输入。
//
// <stb_image.h> 只取声明,不定义 STB_IMAGE_IMPLEMENTATION ——
// 实现已在 src/image/image.cpp 里,重复定义会撞符号。
// 临时文件落在各自目录,测试结束整个删掉。
// ============================================================================

#include <gtest/gtest.h>
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <json.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "common/encoding.hpp"
#include "image/image.hpp"
#include "image/sprite.hpp"
#include "index/file_index.hpp"
#include "mcp/mcp_types.hpp"
#include "message/codec.hpp"
#include "message/message.hpp"
#include "tools/image_tool.hpp"
#include "tools/interaction_tool.hpp"
#include "tools/tool_context.hpp"
#include "tools/tool_registry.hpp"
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

    // 目录本身,给 FileIndex::open 用
    std::string root() const
    {
        return encoding::path_to_utf8(m_path);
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
    for (const auto& e : ToolRegistry::instance().available())
        t.add(e);
    return t;
}

// 造一张纯色图并落盘(只支持 png)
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
// 1. message:上下文消息与 JSON 编解码
// ===========================================================================

TEST(MessageTest, MakeTextMessage)
{
    const msg::Message m = msg::make_text_message(Role::User, "你好");

    EXPECT_EQ(m.role, Role::User);
    EXPECT_EQ(m.text, "你好");
    EXPECT_TRUE(m.tool_calls.empty());
    EXPECT_TRUE(m.tool_call_id.empty());
}

// 数据库里那份上下文 blob 全靠这一对,往返一次必须一字不差
TEST(CodecTest, TextRoundTrip)
{
    const std::vector<msg::Message> in = {
        msg::make_text_message(Role::System, "系统提示"),
        msg::make_text_message(Role::User, "你好"),
        msg::make_text_message(Role::Assistant, "有什么可以帮你"),
    };

    const json arr = msg::messages_to_json(in, /*skip_system=*/false);
    ASSERT_TRUE(arr.is_array());
    ASSERT_EQ(arr.size(), 3u);

    const auto out = msg::messages_from_json(arr);
    ASSERT_TRUE(out.has_value());
    ASSERT_EQ(out->size(), 3u);

    EXPECT_EQ((*out)[0].role, Role::System);
    EXPECT_EQ((*out)[0].text, "系统提示");
    EXPECT_EQ((*out)[1].role, Role::User);
    EXPECT_EQ((*out)[1].text, "你好");
    EXPECT_EQ((*out)[2].role, Role::Assistant);
    EXPECT_EQ((*out)[2].text, "有什么可以帮你");
}

// 落盘时 system 不存:换版本后旧提示词会把新的盖掉
TEST(CodecTest, SkipSystemDropsOnlySystem)
{
    std::vector<msg::Message> msgs = {
        msg::make_text_message(Role::System, "旧版本的系统提示"),
        msg::make_text_message(Role::User, "问题"),
    };
    // 顺带确认过滤只针对 system,别的角色一条不少(tool 消息必须带 id)
    msg::Message tool = msg::make_text_message(Role::Tool, "结果");
    tool.tool_call_id = "call_1";
    msgs.push_back(tool);

    const json arr = msg::messages_to_json(msgs, /*skip_system=*/true);
    ASSERT_EQ(arr.size(), 2u);
    EXPECT_EQ(arr[0]["role"].get<std::string>(), "user");
    EXPECT_EQ(arr[1]["role"].get<std::string>(), "tool");
}

// assistant 的 tool_calls 和 tool 消息的 tool_call_id 必须成对活下来
TEST(CodecTest, ToolCallRoundTrip)
{
    msg::Message assistant = msg::make_text_message(Role::Assistant, "我读一下");
    assistant.tool_calls.push_back({"call_1", "index_list", R"({"missing_only":true})"});
    assistant.tool_calls.push_back({"call_2", "index_list", R"({"limit":10})"});

    msg::Message tool = msg::make_text_message(Role::Tool, "文件内容");
    tool.tool_call_id = "call_1";

    const std::vector<msg::Message> in = {assistant, tool};
    const auto out = msg::messages_from_json(msg::messages_to_json(in, false));
    ASSERT_TRUE(out.has_value());
    ASSERT_EQ(out->size(), 2u);

    EXPECT_EQ((*out)[0].role, Role::Assistant);
    EXPECT_EQ((*out)[0].text, "我读一下");
    ASSERT_EQ((*out)[0].tool_calls.size(), 2u);
    EXPECT_EQ((*out)[0].tool_calls[0].id, "call_1");
    EXPECT_EQ((*out)[0].tool_calls[0].name, "index_list");
    EXPECT_EQ((*out)[0].tool_calls[0].arguments, R"({"missing_only":true})");
    EXPECT_EQ((*out)[0].tool_calls[1].id, "call_2");

    EXPECT_EQ((*out)[1].role, Role::Tool);
    EXPECT_EQ((*out)[1].tool_call_id, "call_1");
    EXPECT_EQ((*out)[1].text, "文件内容");
}

// 空字段不写进 JSON:体积小一半,也不给下游留"空串算不算有值"的歧义
TEST(CodecTest, OmitEmptyFields)
{
    msg::Message m = msg::make_text_message(Role::Assistant, "");
    m.tool_calls.push_back({"call_1", "index_list", ""});

    const json j = msg::message_to_json(m);
    EXPECT_TRUE(j.find("text") == j.end());
    EXPECT_TRUE(j.find("tool_call_id") == j.end());
    ASSERT_EQ(j["tool_calls"].size(), 1u);
    EXPECT_EQ(j["tool_calls"][0]["arguments"].get<std::string>(), "");
}

// 坏数据一律拒绝。上下文少一条就整段不合法,宁可恢复失败也不带着残缺上下文继续
TEST(CodecTest, RejectsMalformedInput)
{
    // 包成单元素数组。json::array 的 initializer_list 只吃右值,左值得 push
    auto one = [](const json& obj)
    {
        json arr = json::array();
        arr.push_back(obj);
        return arr;
    };

    // 整段不是数组
    EXPECT_FALSE(msg::messages_from_json(json::object()).has_value());

    // 单条不是对象
    EXPECT_FALSE(msg::messages_from_json(one(1)).has_value());

    // role 认不出来
    json m = json::object();
    m["role"] = "wizard";
    m["text"] = "x";
    EXPECT_FALSE(msg::messages_from_json(one(m)).has_value());

    // tool 消息缺 tool_call_id
    m = json::object();
    m["role"] = "tool";
    m["text"] = "x";
    EXPECT_FALSE(msg::messages_from_json(one(m)).has_value());

    // 既没文字也没工具调用
    m = json::object();
    m["role"] = "user";
    EXPECT_FALSE(msg::messages_from_json(one(m)).has_value());

    // user 消息带 tool_calls,只有 assistant 允许
    m = json::object();
    m["role"] = "user";
    m["text"] = "x";
    m["tool_calls"] = json::array();
    m["tool_calls"].push_back(json{{"id", "a"}, {"name", "b"}});
    EXPECT_FALSE(msg::messages_from_json(one(m)).has_value());

    // 一段里坏一条就整段失败
    json mixed = one(msg::message_to_json(msg::make_text_message(Role::User, "好")));
    mixed.push_back(m);
    EXPECT_FALSE(msg::messages_from_json(mixed).has_value());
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
// 3. Tools 注册表:交给适配层的中性工具声明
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

TEST(ToolsSchemaTest, UnknownToolReturnsError)
{
    ToolContext ctx;
    const ToolResult r = make_builtin_tools().execute("no_such_tool", "{}", ctx);

    // 失败不再是"返回值里带某个前缀",而是 err 非 Ok —— 这才是可判定的
    EXPECT_FALSE(r);
    EXPECT_EQ(r.err, Err::ToolFailed);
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
// 4. Image:像素运算全生命周期
//
// 造图 -> 读回 -> 裁剪 -> 缩放 -> 只认 png -> 中文路径 -> 删,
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

    // ---- 3) 裁剪:非法参数一律 false ----
    EXPECT_FALSE(img.crop(-1, 0, 2, 2));
    EXPECT_FALSE(img.crop(0, 0, 0, 2));
    EXPECT_FALSE(img.crop(6, 6, 4, 4));     // 6+4 > 8
    EXPECT_FALSE(img.crop(0, 0, 9000, 4));  // 超单图上限

    // ---- 4) 裁正确区域,像素必须是红的 ----
    {
        Image c = img;
        ASSERT_TRUE(c.crop(2, 2, 4, 4));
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

    // ---- 5) resize / scale ----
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

    // ---- 6) 内容不是 png 的 .png 文件解不出来 ----
    {
        const std::string fake = dir.file("fake.png");
        // JPEG 文件头,但名字是 .png。扩展名过了,解码这关过不去
        const unsigned char magic[4] = {0xFF, 0xD8, 0xFF, 0xE0};
        {
            std::ofstream f(encoding::to_path(fake), std::ios::binary | std::ios::trunc);
            ASSERT_TRUE(static_cast<bool>(f));
            f.write(reinterpret_cast<const char*>(magic), sizeof(magic));
        }
        Image back(fake);
        EXPECT_TRUE(back.empty());
    }

    // ---- 7) 中文路径读写 ----
    const std::string cn_path = dir.file("中文图.png");
    {
        Image c(src);
        ASSERT_TRUE(c.save(cn_path)) << "中文路径写不出来";
        Image back(cn_path);
        ASSERT_FALSE(back.empty()) << "中文路径读不回来";
        EXPECT_EQ(back.width(), 8);
    }

    // ---- 8) 空图的各种操作 ----
    {
        Image none(dir.file("no_such.png"));
        EXPECT_TRUE(none.empty());
        EXPECT_FALSE(none.save(dir.file("x.png")));
        EXPECT_FALSE(none.resize(2, 2));
        EXPECT_FALSE(none.crop(0, 0, 1, 1));
    }
}

// ===========================================================================
// 5. sprite::stitch:按给定画布尺寸和偏移贴图
//
// 用两种尺寸差很多的帧,验证:
//   * 格子尺寸由调用方传入
//   * 每帧按 offsets 直接贴在画布格子里,不缩放、不居中
// 下面的像素坐标是算出来的,注释里写了推导,改 stitch 时对照着看。
// ===========================================================================

TEST(SpriteStitchTest, OffsetPlacement)
{
    TempDir dir;

    // 帧 A:4x8 红;帧 B:12x4 蓝。都是不透明
    const std::string a_path = dir.file("a.png");
    const std::string b_path = dir.file("b.png");
    ASSERT_TRUE(make_solid(a_path, 4, 8, 4, 255, 0, 0, 255));
    ASSERT_TRUE(make_solid(b_path, 12, 4, 4, 0, 0, 255, 255));

    Image a(a_path);
    Image b(b_path);
    ASSERT_FALSE(a.empty());
    ASSERT_FALSE(b.empty());

    const std::vector<Image> frames = {a, b};

    // 格子 = 12x8,1 行 2 列 -> 输出 24x8
    //   A 4x8  -> 偏移 (4,0)
    //   B 12x4 -> 偏移 (0,2)
    const std::vector<std::pair<int, int>> offsets = {{4, 0}, {0, 2}};
    const std::string out = dir.file("sheet.png");
    ASSERT_TRUE(sprite::stitch(frames, offsets, 12, 8, 1, 2, out));
    {
        Pixels p;
        ASSERT_TRUE(load_pixels(out, p));
        EXPECT_EQ(p.w, 24);
        EXPECT_EQ(p.h, 8);
        EXPECT_EQ(p.c, 4);

        EXPECT_EQ(px(p, 4, 0, 0), 255) << "A 的左上角应该在 (4,0)";
        EXPECT_EQ(px(p, 7, 7, 0), 255) << "A 的右下角应该在 (7,7)";
        EXPECT_EQ(px(p, 4, 0, 3), 255) << "A 应该不透明";
        EXPECT_EQ(px(p, 3, 0, 3), 0) << "A 左边应该留白";

        EXPECT_EQ(px(p, 12, 2, 2), 255) << "B 的左上角应该在 (12,2)";
        EXPECT_EQ(px(p, 23, 5, 2), 255) << "B 的右下角应该在 (23,5)";
        EXPECT_EQ(px(p, 12, 1, 3), 0) << "B 上方应该留白";
    }

    // ---- 空帧集 / 偏移数量不匹配 / 行列非正 / 合并尺寸超单图上限 ----
    EXPECT_FALSE(sprite::stitch(std::vector<Image>{},
                                std::vector<std::pair<int, int>>{},
                                12,
                                8,
                                1,
                                1,
                                dir.file("never.png")))
        << "没有帧时不该写出文件";
    EXPECT_FALSE(sprite::stitch(frames, {{4, 0}}, 12, 8, 1, 2, dir.file("no_offset.png")))
        << "偏移数量不匹配应该失败";
    EXPECT_FALSE(sprite::stitch(frames, offsets, 12, 8, 0, 2, dir.file("no_rows.png")))
        << "rows 为 0 应该失败";
    EXPECT_FALSE(sprite::stitch(frames, offsets, 12, 8, 1, 0, dir.file("no_cols.png")))
        << "cols 为 0 应该失败";
    EXPECT_FALSE(sprite::stitch(frames, offsets, 12, 8, 1, 100000, dir.file("too_wide.png")))
        << "合并宽度超上限应该失败";  // 100000*12 > 8192
}

// ===========================================================================
// 5.1 帧集偏移拼贴与相邻帧叠加预览
// ===========================================================================

TEST(SpriteOffsetTest, StitchAndOverlay)
{
    TempDir dir;

    const std::string a_path = dir.file("a.png");
    const std::string b_path = dir.file("b.png");
    ASSERT_TRUE(make_solid(a_path, 2, 2, 4, 255, 0, 0, 255));
    ASSERT_TRUE(make_solid(b_path, 2, 2, 4, 0, 0, 255, 255));

    Image a(a_path);
    Image b(b_path);
    ASSERT_FALSE(a.empty());
    ASSERT_FALSE(b.empty());

    const std::vector<Image> frames = {a, b};
    const std::vector<std::pair<int, int>> offsets = {{0, 0}, {1, 1}};

    // 统一画布 4x4:帧 A 在格内 (0,0),帧 B 在格内 (1,1)
    const std::string out = dir.file("offset_sheet.png");
    ASSERT_TRUE(sprite::stitch(frames, offsets, 4, 4, 1, 2, out));
    {
        Pixels p;
        ASSERT_TRUE(load_pixels(out, p));
        EXPECT_EQ(p.w, 8);
        EXPECT_EQ(p.h, 4);
        EXPECT_EQ(px(p, 0, 0, 0), 255);
        EXPECT_EQ(px(p, 2, 0, 3), 0);
        EXPECT_EQ(px(p, 5, 1, 2), 255);
        EXPECT_EQ(px(p, 4, 1, 3), 0);
    }

    // N=2 只生成 1 格叠加图;1x2 网格的第 2 格也是深灰背景
    Image overlay;
    std::string hint;
    ASSERT_TRUE(sprite::make_align_preview(frames, offsets, 4, 4, 1, 2, false, hint, overlay));
    EXPECT_EQ(hint, "帧 1 与帧 2: 重叠占帧 1 25%, 占帧 2 25%");
    EXPECT_EQ(overlay.width(), 8);
    EXPECT_EQ(overlay.height(), 4);

    const auto at = [&](int x, int y, int c)
    { return overlay.data()[(static_cast<std::size_t>(y) * overlay.width() + x) * 4 + c]; };
    EXPECT_EQ(at(0, 0, 0), 255);  // 仅前一帧:洋红
    EXPECT_EQ(at(0, 0, 1), 0);
    EXPECT_EQ(at(0, 0, 2), 255);
    EXPECT_EQ(at(0, 0, 3), 255);
    EXPECT_EQ(at(1, 1, 0), 255);  // 重叠:白色
    EXPECT_EQ(at(1, 1, 1), 255);
    EXPECT_EQ(at(1, 1, 2), 255);
    EXPECT_EQ(at(2, 2, 0), 0);  // 仅当前帧:荧光绿
    EXPECT_EQ(at(2, 2, 1), 255);
    EXPECT_EQ(at(2, 2, 2), 0);
    EXPECT_EQ(at(3, 3, 0), 40);  // 空白:深灰
    EXPECT_EQ(at(3, 3, 1), 40);
    EXPECT_EQ(at(4, 0, 0), 40);  // 未占用格子:深灰
    EXPECT_EQ(at(4, 0, 1), 40);
    EXPECT_EQ(at(4, 0, 2), 40);
}

TEST(SpriteOffsetTest, FirstFrameOverlay)
{
    TempDir dir;

    const std::string a_path = dir.file("a.png");
    const std::string b_path = dir.file("b.png");
    const std::string c_path = dir.file("c.png");
    ASSERT_TRUE(make_solid(a_path, 1, 1, 4, 255, 0, 0, 255));
    ASSERT_TRUE(make_solid(b_path, 1, 1, 4, 0, 255, 0, 255));
    ASSERT_TRUE(make_solid(c_path, 1, 1, 4, 0, 0, 255, 255));

    Image a(a_path);
    Image b(b_path);
    Image c(c_path);
    ASSERT_FALSE(a.empty());
    ASSERT_FALSE(b.empty());
    ASSERT_FALSE(c.empty());

    const std::vector<Image> frames = {a, b, c};
    const std::vector<std::pair<int, int>> offsets = {{0, 0}, {1, 0}, {3, 0}};

    const auto at = [](const Image& img, int x, int y, int ch)
    { return img.data()[(static_cast<std::size_t>(y) * img.width() + x) * 4 + ch]; };

    // 1x2 网格,每格 4x4:第 2 格在 x=4..7
    Image adjacent;
    std::string hint_adjacent;
    ASSERT_TRUE(
        sprite::make_align_preview(frames, offsets, 4, 4, 1, 2, false, hint_adjacent, adjacent));
    EXPECT_EQ(hint_adjacent,
              "帧 1 与帧 2: 重叠占帧 1 0%, 占帧 2 0%"
              "帧 2 与帧 3: 重叠占帧 2 0%, 占帧 3 0%");
    EXPECT_EQ(at(adjacent, 5, 0, 0), 255);  // 相邻模式:帧 2(洋红)在 (1,0)
    EXPECT_EQ(at(adjacent, 5, 0, 1), 0);
    EXPECT_EQ(at(adjacent, 5, 0, 2), 255);
    EXPECT_EQ(at(adjacent, 6, 0, 0), 40);   // 帧 2 与帧 3 之间是空白
    EXPECT_EQ(at(adjacent, 7, 0, 1), 255);  // 帧 3(绿)在 (3,0)

    Image first;
    std::string hint_first;
    ASSERT_TRUE(sprite::make_align_preview(frames, offsets, 4, 4, 1, 2, true, hint_first, first));
    EXPECT_EQ(hint_first,
              "帧 1 与帧 2: 重叠占帧 1 0%, 占帧 2 0%"
              "帧 1 与帧 3: 重叠占帧 1 0%, 占帧 3 0%");
    EXPECT_EQ(at(first, 4, 0, 0), 255);  // 首帧模式:帧 1(洋红)在 (0,0)
    EXPECT_EQ(at(first, 4, 0, 1), 0);
    EXPECT_EQ(at(first, 4, 0, 2), 255);
    EXPECT_EQ(at(first, 5, 0, 0), 40);  // 帧 1 与帧 3 之间是空白
    EXPECT_EQ(at(first, 6, 0, 0), 40);
    EXPECT_EQ(at(first, 7, 0, 1), 255);  // 帧 3(绿)仍在 (3,0)
}

TEST(SpriteOffsetTest, BoundsPreview)
{
    TempDir dir;
    const std::string src_path = dir.file("src.png");
    ASSERT_TRUE(make_solid(src_path, 10, 10, 4, 0, 0, 255, 255));
    Image src(src_path);
    ASSERT_FALSE(src.empty());

    const std::vector<Rect> bounds = {{2, 2, 2, 2}};
    Image preview;
    ASSERT_TRUE(sprite::make_bounds_preview(src, bounds, preview));
    EXPECT_EQ(preview.width(), 10);
    EXPECT_EQ(preview.height(), 10);

    const auto at = [&](int x, int y, int c)
    { return preview.data()[(static_cast<std::size_t>(y) * preview.width() + x) * 4 + c]; };
    EXPECT_EQ(at(2, 2, 0), 0);  // 框内保持原内容
    EXPECT_EQ(at(2, 2, 1), 0);
    EXPECT_EQ(at(2, 2, 2), 255);
    EXPECT_EQ(at(2, 2, 3), 255);
    EXPECT_EQ(at(4, 2, 0), 220);  // 框外红线
    EXPECT_EQ(at(4, 2, 1), 30);
    EXPECT_EQ(at(4, 2, 2), 30);
}

TEST(ImageToolBoundsTest, CheckBounds)
{
    TempDir dir;

    const auto make_image =
        [&](const std::string& name, int w, int h, const std::vector<Rect>& boxes) -> bool
    {
        std::vector<unsigned char> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4,
                                      0);
        for (const Rect& r : boxes)
        {
            for (int y = r.y; y < r.y + r.h; ++y)
            {
                for (int x = r.x; x < r.x + r.w; ++x)
                {
                    const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w)
                                           + static_cast<std::size_t>(x))
                                          * 4;
                    px[i] = 255;
                    px[i + 3] = 255;
                }
            }
        }
        return Image::save(w, h, 4, px.data(), dir.file(name));
    };

    ASSERT_TRUE(make_image("normal.png", 10, 4, {{0, 0, 4, 4}, {5, 0, 4, 4}}));
    ASSERT_TRUE(make_image("padded.png", 20, 10, {{0, 0, 4, 4}, {10, 0, 4, 4}}));
    ASSERT_TRUE(make_image("tiny.png", 40, 20, {{0, 0, 15, 7}, {25, 0, 2, 5}}));
    std::vector<Rect> dots = {{0, 0, 20, 20}};
    for (int i = 0; i < 16; ++i)
        dots.push_back({30 + i * 3, 30, 1, 1});
    ASSERT_TRUE(make_image("dots.png", 100, 100, dots));

    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));
    ASSERT_TRUE(index.scan());
    auto page = index.list(false, 10);
    ASSERT_TRUE(page);
    const auto id_of = [&](const std::string& rel)
    {
        for (const auto& en : page.value.items)
        {
            if (en.rel_path == rel)
                return en.id;
        }
        return std::string();
    };

    ToolContext ctx;
    ctx.index = &index;

    auto normal = ImageTool::image_check_bounds(json{{"id", id_of("normal.png")}}.dump(), ctx);
    ASSERT_TRUE(normal) << normal.detail;
    EXPECT_NE(normal.value.find("包围盒数量: 2"), std::string::npos) << normal.value;
    EXPECT_NE(normal.value.find("无需视觉模型合并"), std::string::npos) << normal.value;

    auto padded = ImageTool::image_check_bounds(json{{"id", id_of("padded.png")}}.dump(), ctx);
    ASSERT_TRUE(padded) << padded.detail;
    EXPECT_NE(padded.value.find("无需视觉模型合并"), std::string::npos) << padded.value;

    auto tiny = ImageTool::image_check_bounds(json{{"id", id_of("tiny.png")}}.dump(), ctx);
    ASSERT_TRUE(tiny) << tiny.detail;
    EXPECT_NE(tiny.value.find("尺寸范围: 2x5 ~ 15x7"), std::string::npos) << tiny.value;
    EXPECT_NE(tiny.value.find("需要视觉模型合并"), std::string::npos) << tiny.value;

    auto extreme = ImageTool::image_check_bounds(json{{"id", id_of("dots.png")}}.dump(), ctx);
    ASSERT_TRUE(extreme) << extreme.detail;
    EXPECT_NE(extreme.value.find("包围盒数量: 17"), std::string::npos) << extreme.value;
    EXPECT_NE(extreme.value.find("空白过多,疑似粒子特效"), std::string::npos) << extreme.value;
    EXPECT_NE(extreme.value.find("无法对该图执行拆帧操作"), std::string::npos) << extreme.value;
}

// ===========================================================================
// 6. image_tool:参数校验(黑盒,只看返回文本的分支)
//
// 像素正确性已经在 Image / sprite::stitch 那两层测过了,这里只保证
// "模型给了错的参数时,返回的是一句能指导下一步的报错,而不是崩掉"。
// ===========================================================================

TEST(ImageToolArgsTest, Validation)
{
    TempDir dir;

    const std::string img = dir.file("base.png");
    ASSERT_TRUE(make_solid(img, 8, 8, 4, 200, 100, 50, 255));

    // 图片工具只认索引 id
    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root())) << "临时目录开不了索引";

    ToolContext ctx;
    ctx.index = &index;

    // 图片工具只认索引 id。这里没有"登记任意路径"的入口,靠扫描把临时目录里的图收进来
    const auto id_of = [&index](const std::string& rel) -> std::string
    {
        if (!index.scan())
            return {};

        auto page = index.list(false, 200);
        if (!page)
            return {};

        for (const auto& en : page.value.items)
        {
            if (en.rel_path == rel)
                return en.id;
        }
        return {};
    };

    const std::string img_id = id_of("base.png");
    ASSERT_FALSE(img_id.empty()) << "图片没登记进索引";

    // ---- 公共:JSON 与 id ----
    EXPECT_FALSE(ImageTool::image_resize("not json", ctx));
    EXPECT_TRUE(has_text(ImageTool::image_resize(R"({"w":4})", ctx), "缺少非空的字符串参数 id"));
    EXPECT_TRUE(has_text(ImageTool::image_check_bounds(json{{"id", "nope_00000000"}}.dump(), ctx),
                         "找不到索引"));

    // 索引没启用时,任何图片工具都直接报错,不会退化成"按路径读"
    {
        ToolContext empty;
        EXPECT_TRUE(has_text(ImageTool::image_check_bounds(json{{"id", img_id}}.dump(), empty),
                             "索引未启用"));
    }

    // ---- image_resize ----
    {
        // w / h / scale 都必填,没有默认值
        EXPECT_TRUE(has_text(ImageTool::image_resize(json{{"id", img_id}, {"w", 4}}.dump(), ctx),
                             "w / h 必须是整数"));
        EXPECT_TRUE(
            has_text(ImageTool::image_resize(json{{"id", img_id}, {"w", 4}, {"h", 4}}.dump(), ctx),
                     "缺少布尔参数 scale"));
        // scale 只收 true / false,数字不算
        EXPECT_TRUE(
            has_text(ImageTool::image_resize(
                         json{{"id", img_id}, {"w", 4}, {"h", 4}, {"scale", 1}}.dump(), ctx),
                     "缺少布尔参数 scale"));
        EXPECT_TRUE(
            has_text(ImageTool::image_resize(
                         json{{"id", img_id}, {"w", 0}, {"h", 4}, {"scale", false}}.dump(), ctx),
                     "w / h 必须大于 0"));

        // 原地缩放:写回同一张图
        const std::string sized = dir.file("sized.png");
        ASSERT_TRUE(make_solid(sized, 8, 8, 4, 200, 100, 50, 255));
        const std::string sized_id = id_of("sized.png");
        ASSERT_FALSE(sized_id.empty());

        const std::string ok = text_of(ImageTool::image_resize(
            json{{"id", sized_id}, {"w", 16}, {"h", 16}, {"scale", false}}.dump(), ctx));
        EXPECT_TRUE(starts_with(ok, "已缩放")) << ok;
        EXPECT_NE(ok.find("8x8 -> 16x16"), std::string::npos) << ok;

        Image back(sized);
        ASSERT_FALSE(back.empty());
        EXPECT_EQ(back.width(), 16) << "应该写回原路径";
        EXPECT_EQ(back.height(), 16);

        // 百分比:50 = 缩到一半
        const std::string pct = text_of(ImageTool::image_resize(
            json{{"id", sized_id}, {"w", 50}, {"h", 50}, {"scale", true}}.dump(), ctx));
        EXPECT_TRUE(starts_with(pct, "已缩放")) << pct;
        EXPECT_NE(pct.find("16x16 -> 8x8"), std::string::npos) << pct;
    }

    // ---- image_stitch ----
    {
        // name 必填
        EXPECT_TRUE(has_text(ImageTool::image_stitch(json{{"id", img_id}}.dump(), ctx),
                             "缺少非空的字符串参数 name"));
        // id 必填且非空
        EXPECT_TRUE(has_text(ImageTool::image_stitch(json{{"name", "out"}}.dump(), ctx),
                             "缺少非空的字符串参数 id"));
        EXPECT_TRUE(has_text(ImageTool::image_stitch(json{{"name", "out"}, {"id", ""}}.dump(), ctx),
                             "缺少非空的字符串参数 id"));
        EXPECT_TRUE(
            has_text(ImageTool::image_stitch(json{{"name", "out"}, {"id", 123}}.dump(), ctx),
                     "缺少非空的字符串参数 id"));
        // name 的路径校验发生在登记输出文件时;普通图片在这里会先被帧集索引校验拒掉
        EXPECT_TRUE(has_text(
            ImageTool::image_stitch(json{{"name", "../escape"}, {"id", img_id}}.dump(), ctx),
            "找不到帧集索引"));
        // 只接受帧集索引 ID:普通图片被拒
        EXPECT_TRUE(
            has_text(ImageTool::image_stitch(json{{"name", "out"}, {"id", img_id}}.dump(), ctx),
                     "找不到帧集索引"));
    }

    // ---- image_check_bounds / image_split_frames ----
    EXPECT_FALSE(ImageTool::image_check_bounds(R"({"id":"nope_00000000"})", ctx));
    EXPECT_TRUE(has_text(ImageTool::image_split_frames(json{{"id", img_id}}.dump(), ctx),
                         "缺少布尔参数 use_vision"));
    EXPECT_TRUE(has_text(
        ImageTool::image_split_frames(json{{"id", img_id}, {"use_vision", "yes"}}.dump(), ctx),
        "缺少布尔参数 use_vision"));
}

TEST(ImageToolFrameSetTest, SplitAdjustAndStitch)
{
    TempDir dir;

    // 10x4 画布上两个互不相连的 2x2 色块,拆帧后应得到两帧
    const int W = 10;
    const int H = 4;
    const int ch = 4;
    std::vector<unsigned char> pixels(static_cast<std::size_t>(W) * H * ch, 0);
    const auto put_block =
        [&](int x0, int y0, int w, int h, unsigned char r, unsigned char g, unsigned char b)
    {
        for (int y = y0; y < y0 + h; ++y)
        {
            for (int x = x0; x < x0 + w; ++x)
            {
                const std::size_t i =
                    (static_cast<std::size_t>(y) * W + static_cast<std::size_t>(x)) * ch;
                pixels[i] = r;
                pixels[i + 1] = g;
                pixels[i + 2] = b;
                pixels[i + 3] = 255;
            }
        }
    };
    put_block(0, 0, 2, 2, 255, 0, 0);
    put_block(5, 0, 2, 2, 0, 0, 255);
    ASSERT_TRUE(Image::save(W, H, ch, pixels.data(), dir.file("hero_sheet.png")));

    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));
    ASSERT_TRUE(index.scan());
    auto page = index.list(false, 10);
    ASSERT_TRUE(page);
    ASSERT_EQ(page.value.items.size(), 1u);
    const std::string src_id = page.value.items[0].id;

    ToolContext ctx;
    ctx.index = &index;

    auto split =
        ImageTool::image_split_frames(json{{"id", src_id}, {"use_vision", false}}.dump(), ctx);
    ASSERT_TRUE(split) << split.detail;
    EXPECT_NE(split.value.find("帧集索引:"), std::string::npos) << split.value;
    EXPECT_EQ(split.value.find("视觉模型"), std::string::npos) << split.value;

    auto after = index.list(false, 10);
    ASSERT_TRUE(after);
    EXPECT_EQ(after.value.total, 2);  // 只剩源图和帧集,帧文件不再单独进索引

    std::string set_id;
    for (const auto& en : after.value.items)
    {
        if (en.is_frame_set)
            set_id = en.id;
    }
    ASSERT_FALSE(set_id.empty());
    EXPECT_TRUE(std::filesystem::exists(
        encoding::to_path(dir.file(".spriteAgent/frame_sets_/" + src_id + "/01.png"))));
    EXPECT_TRUE(std::filesystem::exists(
        encoding::to_path(dir.file(".spriteAgent/frame_sets_/" + src_id + "/02.png"))));

    // 同一帧多次调整按顺序累加;帧 2 总偏移变 (3,0),画布从 2x2 扩到 5x2
    auto adj = ImageTool::image_adjust_frames(
        json{{"id", set_id},
             {"adjustments",
              json::array({json{{"frame", 2}, {"dx", 1}, {"dy", 0}},
                           json{{"frame", 2}, {"dx", 2}, {"dy", 0}}})}}
            .dump(),
        ctx);
    ASSERT_TRUE(adj) << adj.detail;
    EXPECT_NE(adj.value.find("已调整帧集"), std::string::npos) << adj.value;

    auto loaded = index.load_frame_set(set_id);
    ASSERT_TRUE(loaded) << loaded.detail;
    EXPECT_EQ(loaded.value.info.canvas_w, 5);
    EXPECT_EQ(loaded.value.info.canvas_h, 2);
    EXPECT_EQ(loaded.value.info.offsets[0].first, 0);
    EXPECT_EQ(loaded.value.info.offsets[1].first, 3);

    // 第 1 帧是基准帧不可调;非法帧号整次失败且不产生部分修改
    auto bad = ImageTool::image_adjust_frames(
        json{{"id", set_id},
             {"adjustments",
              json::array({json{{"frame", 2}, {"dx", 9}, {"dy", 0}},
                           json{{"frame", 1}, {"dx", 1}, {"dy", 0}}})}}
            .dump(),
        ctx);
    EXPECT_FALSE(bad);
    EXPECT_NE(text_of(bad).find("基准帧"), std::string::npos);
    EXPECT_FALSE(ImageTool::image_adjust_frames(
        json{{"id", set_id}, {"adjustments", json::array()}}.dump(), ctx));

    auto unchanged = index.load_frame_set(set_id);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(unchanged.value.info.offsets[1].first, 3);

    // 按帧集偏移拼接:2 列 x 1 行,每格 5x2,输出 10x2
    auto stitched = ImageTool::image_stitch(json{{"name", "atlas"}, {"id", set_id}}.dump(), ctx);
    ASSERT_TRUE(stitched) << stitched.detail;
    EXPECT_NE(stitched.value.find("按帧集偏移"), std::string::npos) << stitched.value;

    {
        Pixels p;
        ASSERT_TRUE(load_pixels(dir.file("generated_images_/atlas.png"), p));
        EXPECT_EQ(p.w, 10);
        EXPECT_EQ(p.h, 2);
        EXPECT_EQ(px(p, 0, 0, 0), 255);
        EXPECT_EQ(px(p, 1, 1, 0), 255);
        EXPECT_EQ(px(p, 8, 0, 2), 255);
        EXPECT_EQ(px(p, 9, 1, 2), 255);
        EXPECT_EQ(px(p, 7, 0, 3), 0);
    }

    // 单帧帧集直接返回无需对齐
    ASSERT_TRUE(make_solid(dir.file("single_source.png"), 2, 2, 4, 10, 20, 30, 255));
    ASSERT_TRUE(index.scan());
    auto all = index.list(false, 20);
    ASSERT_TRUE(all);
    std::string single_src;
    for (const auto& en : all.value.items)
    {
        if (!en.is_frame_set && en.rel_path == "single_source.png")
            single_src = en.id;
    }
    ASSERT_FALSE(single_src.empty());

    auto single_target = index.prepare_frame_set(single_src, 1);
    ASSERT_TRUE(single_target) << single_target.detail;
    ASSERT_TRUE(
        std::filesystem::create_directories(encoding::to_path(single_target.value.abs_dir)));
    ASSERT_TRUE(make_solid(single_target.value.abs_paths[0], 2, 2, 4, 10, 20, 30, 255));
    auto single_set = index.register_frame_set(single_src, 1, 2, 2, 1, 1, {{0, 0}});
    ASSERT_TRUE(single_set) << single_set.detail;

    auto one = ImageTool::image_compare_frames(
        json{{"id", single_set.value}, {"mode", "prev"}}.dump(), ctx);
    ASSERT_TRUE(one) << one.detail;
    EXPECT_NE(one.value.find("无需对齐"), std::string::npos);

    // mode 必填,且只接受 prev / first
    auto no_mode = ImageTool::image_compare_frames(json{{"id", set_id}}.dump(), ctx);
    EXPECT_FALSE(no_mode);
    EXPECT_NE(text_of(no_mode).find("缺少字符串参数 mode"), std::string::npos);

    auto bad_mode =
        ImageTool::image_compare_frames(json{{"id", set_id}, {"mode", "all"}}.dump(), ctx);
    EXPECT_FALSE(bad_mode);
    EXPECT_NE(text_of(bad_mode).find("prev 或 first"), std::string::npos);

    auto bad_mode_type =
        ImageTool::image_compare_frames(json{{"id", set_id}, {"mode", 1}}.dump(), ctx);
    EXPECT_FALSE(bad_mode_type);
    EXPECT_NE(text_of(bad_mode_type).find("必须是字符串"), std::string::npos);

    // 两帧无重叠,prev / first 都直接返回重叠比例,不修改偏移
    const std::string zero_overlap = "帧 1 与帧 2: 重叠占帧 1 0%, 占帧 2 0%";
    auto first =
        ImageTool::image_compare_frames(json{{"id", set_id}, {"mode", "first"}}.dump(), ctx);
    ASSERT_TRUE(first) << first.detail;
    EXPECT_NE(first.value.find(zero_overlap), std::string::npos) << first.value;

    auto prev = ImageTool::image_compare_frames(json{{"id", set_id}, {"mode", "prev"}}.dump(), ctx);
    ASSERT_TRUE(prev) << prev.detail;
    EXPECT_NE(prev.value.find(zero_overlap), std::string::npos) << prev.value;
}

// ===========================================================================
// 7. interaction_tool:回调注入与参数校验
//
// 这两个工具的终端部分由上层回调提供,所以塞一个假回调就能把整条链路跑通,
// 不需要控制台,也不依赖 CLI。
// ===========================================================================

TEST(InteractionTest, AskUserPassesRequestToHandler)
{
    AskRequest got;
    ToolContext ctx;
    ctx.ask = [&got](const AskRequest& req)
    {
        got = req;
        return std::string("Godot");
    };

    const ToolResult r =
        InteractionTool::ask_user(R"({"question":"用哪个引擎?","options":["Unity","Godot"]})", ctx);

    ASSERT_TRUE(r);
    EXPECT_EQ(r.value, "用户回答: Godot");
    EXPECT_EQ(got.question, "用哪个引擎?");
    ASSERT_EQ(got.options.size(), std::size_t{2});
    EXPECT_EQ(got.options[0], "Unity");
    EXPECT_EQ(got.options[1], "Godot");
}

// 没装回调 = 这个环境不支持交互。要明说,而不是静默返回一个空答案
TEST(InteractionTest, AskUserWithoutHandlerFails)
{
    ToolContext ctx;
    EXPECT_TRUE(has_text(InteractionTool::ask_user(R"({"question":"q"})", ctx), "不支持"));
}

// 用户直接回车(回调返回空串)算"没答",不能当成空答案交给模型
TEST(InteractionTest, AskUserEmptyAnswerFails)
{
    ToolContext ctx;
    ctx.ask = [](const AskRequest&) { return std::string(); };
    EXPECT_TRUE(has_text(InteractionTool::ask_user(R"({"question":"q"})", ctx), "没有回答"));
}

// 选项超过 4 个只取前 4 个,schema 里的 maxItems 只是给模型看的建议
TEST(InteractionTest, AskUserKeepsAtMostFourOptions)
{
    std::size_t seen = 0;
    ToolContext ctx;
    ctx.ask = [&seen](const AskRequest& req)
    {
        seen = req.options.size();
        return std::string("x");
    };

    (void)InteractionTool::ask_user(R"({"question":"q","options":["a","b","c","d","e","f"]})", ctx);
    EXPECT_EQ(seen, std::size_t{4});
}

TEST(InteractionTest, AskUserRejectsMalformedArguments)
{
    ToolContext ctx;
    ctx.ask = [](const AskRequest&) { return std::string("x"); };

    EXPECT_FALSE(InteractionTool::ask_user("not json", ctx));
    EXPECT_TRUE(has_text(InteractionTool::ask_user(R"({"options":["a"]})", ctx), "question"));
    EXPECT_TRUE(
        has_text(InteractionTool::ask_user(R"({"question":"q","options":"a"})", ctx), "数组"));
    EXPECT_TRUE(
        has_text(InteractionTool::ask_user(R"({"question":"q","options":[1]})", ctx), "字符串"));
    EXPECT_TRUE(has_text(InteractionTool::ask_user(R"({"question":"q","options":["a",""]})", ctx),
                         "空字符串"));
}

TEST(InteractionTest, SummaryHandlerGetsBody)
{
    std::string got;
    ToolContext ctx;
    ctx.summary = [&got](const std::string& body) { got = body; };

    const ToolResult r = InteractionTool::report_summary(R"({"body":"环境检查通过"})", ctx);
    ASSERT_TRUE(r);
    EXPECT_EQ(got, "环境检查通过");
}

TEST(InteractionTest, SummaryWithoutHandlerFails)
{
    ToolContext ctx;
    EXPECT_TRUE(has_text(InteractionTool::report_summary(R"({"body":"x"})", ctx), "不支持"));
}

TEST(InteractionTest, SummaryRejectsEmptyOrOversizedBody)
{
    ToolContext ctx;
    ctx.summary = [](const std::string&) {};

    EXPECT_TRUE(has_text(InteractionTool::report_summary(R"({"body":""})", ctx), "body 为空"));
    EXPECT_TRUE(has_text(InteractionTool::report_summary(R"({})", ctx), "body"));

    // 上限 150 字节,多一个字节就该拒
    const std::string big(151, 'a');
    EXPECT_TRUE(has_text(InteractionTool::report_summary(json{{"body", big}}.dump(), ctx), "超过"));
}

// ===========================================================================
// 8. file_index:工作目录索引
//
// 只测"能看见什么"和"新文件落在哪"这两层:id 稳不稳、扫描的增删对不对、
// 登记出来的路径有没有跑出工作目录。描述是用户给的,测试里直接当字符串塞进去
// ===========================================================================

TEST(FileIndexTest, IdIsStableAndCaseSensitive)
{
    TempDir dir;
    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));

    auto first = index.register_image("hero_idle");
    ASSERT_TRUE(first) << first.detail;
    EXPECT_TRUE(starts_with(first.value.id, "hero_idle_")) << first.value.id;
    EXPECT_NE(first.value.abs_path.find("/generated_images_/hero_idle.png"), std::string::npos)
        << first.value.abs_path;

    // 同名再登记还是同一个 id,不会多出一条记录
    auto again = index.register_image("hero_idle");
    ASSERT_TRUE(again);
    EXPECT_EQ(again.value.id, first.value.id);

    auto page = index.list(false, 10);
    ASSERT_TRUE(page);
    EXPECT_EQ(page.value.total, 1);

    // id 区分大小写:抄成大写就查不到
    std::string upper = first.value.id;
    std::transform(upper.begin(),
                   upper.end(),
                   upper.begin(),
                   [](char c)
                   { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
    auto found = index.find_many({upper});
    ASSERT_TRUE(found);
    EXPECT_TRUE(found.value.empty());
}

TEST(FileIndexTest, ScanAddsAndRemoves)
{
    TempDir dir;

    ASSERT_TRUE(make_solid(dir.file("a.png"), 4, 4, 4, 1, 2, 3, 255));
    ASSERT_TRUE(make_solid(dir.file("b.png"), 6, 6, 4, 1, 2, 3, 255));

    // 后缀是 png 但内容不是:read_size 失败,不该进索引
    {
        std::ofstream f(encoding::to_path(dir.file("fake.png")), std::ios::binary);
        f << "not a png";
    }

    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));

    // 第一次:两个真 png 进索引,fake.png 的 read_size 失败,不收
    ASSERT_TRUE(index.scan());

    auto page = index.list(false, 10);
    ASSERT_TRUE(page);
    EXPECT_EQ(page.value.total, 2);
    EXPECT_EQ(page.value.missing, 2);  // 描述都是空的

    // 再扫一遍:数量不变
    ASSERT_TRUE(index.scan());
    auto again = index.list(false, 10);
    ASSERT_TRUE(again);
    EXPECT_EQ(again.value.total, 2);

    // 写一条描述,然后把那个文件删掉
    ASSERT_TRUE(index.set_descriptions({{page.value.items[0].id, "第一张"}}));
    std::filesystem::remove(encoding::to_path(dir.file("a.png")));

    ASSERT_TRUE(index.scan());
    auto after = index.list(false, 10);
    ASSERT_TRUE(after);
    EXPECT_EQ(after.value.total, 1);

    // 描述跟着记录一起没了
    auto left = index.find_many({page.value.items[0].id});
    ASSERT_TRUE(left);
    EXPECT_TRUE(left.value.empty());
}

TEST(FileIndexTest, MissingIdFails)
{
    TempDir dir;

    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));

    auto added = index.register_image("hero_idle");
    ASSERT_TRUE(added);

    // 截掉后两位就不再是任何一条记录
    const std::string cut = added.value.id.substr(0, added.value.id.size() - 2);
    auto r = index.locate(cut);
    EXPECT_FALSE(r);
    EXPECT_NE(r.detail.find(cut), std::string::npos) << r.detail;
}

// 生成的图固定落 generated_images_/,name 只能是文件名 —— 这是"锁死在工作目录"的唯一保证
TEST(FileIndexTest, RegisterImageStaysInOutputDir)
{
    TempDir dir;
    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));

    auto ok = index.register_image("hero_atlas");
    ASSERT_TRUE(ok) << ok.detail;
    EXPECT_NE(ok.value.abs_path.find("/generated_images_/hero_atlas.png"), std::string::npos)
        << ok.value.abs_path;

    // 已经带 .png 的不再补一个
    auto ext = index.register_image("boss.png");
    ASSERT_TRUE(ext);
    EXPECT_NE(ext.value.abs_path.find("/generated_images_/boss.png"), std::string::npos)
        << ext.value.abs_path;

    EXPECT_FALSE(index.register_image("hero/atlas"));
    EXPECT_FALSE(index.register_image("../escape"));
    EXPECT_FALSE(index.register_image(""));
}

// 帧集落点:.spriteAgent/frame_sets_/<源图 id>/01.png .. NN.png
TEST(FileIndexTest, FrameSetRegisterLoadUpdate)
{
    TempDir dir;
    ASSERT_TRUE(make_solid(dir.file("hero_atlas.png"), 8, 8, 4, 1, 2, 3, 255));

    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));
    ASSERT_TRUE(index.scan());

    auto page = index.list(false, 10);
    ASSERT_TRUE(page);
    ASSERT_EQ(page.value.items.size(), 1u);
    const std::string src = page.value.items[0].id;

    auto target = index.prepare_frame_set(src, 3);
    ASSERT_TRUE(target) << target.detail;
    EXPECT_NE(target.value.abs_dir.find("/.spriteAgent/frame_sets_/" + src), std::string::npos)
        << target.value.abs_dir;
    ASSERT_EQ(target.value.abs_paths.size(), 3u);
    EXPECT_NE(target.value.abs_paths[0].find("/.spriteAgent/frame_sets_/" + src + "/01.png"),
              std::string::npos)
        << target.value.abs_paths[0];
    EXPECT_NE(target.value.abs_paths[2].find("/.spriteAgent/frame_sets_/" + src + "/03.png"),
              std::string::npos)
        << target.value.abs_paths[2];

    EXPECT_FALSE(index.prepare_frame_set(src, 0));
    EXPECT_FALSE(index.prepare_frame_set(src, 100));
    EXPECT_FALSE(index.prepare_frame_set("nope_00000000", 3));

    ASSERT_TRUE(std::filesystem::create_directories(encoding::to_path(target.value.abs_dir)));
    ASSERT_TRUE(make_solid(target.value.abs_paths[0], 4, 4, 4, 255, 0, 0, 255));
    ASSERT_TRUE(make_solid(target.value.abs_paths[1], 6, 6, 4, 0, 255, 0, 255));
    ASSERT_TRUE(make_solid(target.value.abs_paths[2], 8, 4, 4, 0, 0, 255, 255));

    const std::vector<std::pair<int, int>> offsets = {{2, 1}, {1, 0}, {0, 1}};
    auto set_id = index.register_frame_set(src, 3, 8, 6, 1, 3, offsets);
    ASSERT_TRUE(set_id) << set_id.detail;
    EXPECT_TRUE(starts_with(set_id.value, "set_hero_atlas_")) << set_id.value;

    auto loaded = index.load_frame_set(set_id.value);
    ASSERT_TRUE(loaded) << loaded.detail;
    EXPECT_EQ(loaded.value.info.frame_count, 3);
    EXPECT_EQ(loaded.value.info.canvas_w, 8);
    EXPECT_EQ(loaded.value.info.canvas_h, 6);
    EXPECT_EQ(loaded.value.info.rows, 1);
    EXPECT_EQ(loaded.value.info.cols, 3);
    EXPECT_EQ(loaded.value.info.offsets, offsets);
    ASSERT_EQ(loaded.value.frames.size(), 3u);
    EXPECT_EQ(loaded.value.frames[0].width, 4);
    EXPECT_EQ(loaded.value.frames[1].height, 6);
    EXPECT_EQ(loaded.value.frames[2].width, 8);

    auto found = index.find_many({set_id.value});
    ASSERT_TRUE(found);
    ASSERT_EQ(found.value.size(), 1u);
    EXPECT_TRUE(found.value[0].is_frame_set);
    EXPECT_EQ(found.value[0].frame_count, 3);
    EXPECT_EQ(found.value[0].offsets, offsets);

    auto n = index.set_descriptions({{set_id.value, "英雄动画"}});
    ASSERT_TRUE(n);
    EXPECT_EQ(n.value, 1);
    auto described = index.find_many({set_id.value});
    ASSERT_TRUE(described);
    ASSERT_EQ(described.value.size(), 1u);
    EXPECT_EQ(described.value[0].description, "英雄动画");

    auto located = index.locate(set_id.value);
    EXPECT_FALSE(located);
    EXPECT_NE(located.detail.find("帧集索引"), std::string::npos) << located.detail;

    auto combined = index.list(false, 10);
    ASSERT_TRUE(combined);
    EXPECT_EQ(combined.value.total, 2);  // 源图 + 帧集
    bool seen_set = false;
    for (const auto& en : combined.value.items)
    {
        if (!en.is_frame_set)
            continue;
        seen_set = true;
        EXPECT_EQ(en.rel_path, ".spriteAgent/frame_sets_/" + src + "/");
        EXPECT_EQ(en.width, 8);
        EXPECT_EQ(en.height, 6);
        EXPECT_EQ(en.frame_count, 3);
    }
    EXPECT_TRUE(seen_set);

    const std::vector<std::pair<int, int>> next = {{1, 0}, {0, 1}, {2, 2}};
    ASSERT_TRUE(index.update_frame_set_offsets(set_id.value, 10, 8, next));
    auto reloaded = index.load_frame_set(set_id.value);
    ASSERT_TRUE(reloaded) << reloaded.detail;
    EXPECT_EQ(reloaded.value.info.canvas_w, 10);
    EXPECT_EQ(reloaded.value.info.canvas_h, 8);
    EXPECT_EQ(reloaded.value.info.offsets, next);

    std::filesystem::remove(encoding::to_path(target.value.abs_paths[1]));
    auto broken = index.load_frame_set(set_id.value);
    EXPECT_FALSE(broken);
    EXPECT_NE(broken.detail.find("帧集文件发生变动"), std::string::npos) << broken.detail;

    // 失效帧集在运行时被清理,不再留在索引里
    auto gone = index.find_many({set_id.value});
    ASSERT_TRUE(gone);
    EXPECT_TRUE(gone.value.empty());
}

TEST(FileIndexTest, ScanIgnoresInternalFrameSets)
{
    TempDir dir;
    ASSERT_TRUE(make_solid(dir.file("hero.png"), 4, 4, 4, 1, 2, 3, 255));

    const std::string frame_dir = dir.file(".spriteAgent/frame_sets_/walk");
    ASSERT_TRUE(std::filesystem::create_directories(encoding::to_path(frame_dir)));
    ASSERT_TRUE(
        make_solid(dir.file(".spriteAgent/frame_sets_/walk/01.png"), 4, 4, 4, 1, 2, 3, 255));
    ASSERT_TRUE(
        make_solid(dir.file(".spriteAgent/frame_sets_/walk/02.png"), 6, 4, 4, 1, 2, 3, 255));

    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));
    ASSERT_TRUE(index.scan());

    auto page = index.list(false, 10);
    ASSERT_TRUE(page);
    EXPECT_EQ(page.value.total, 1);  // 只索引普通图片,.spriteAgent 内部帧集不扫描
    ASSERT_EQ(page.value.items.size(), 1u);
    EXPECT_FALSE(page.value.items[0].is_frame_set);
    EXPECT_EQ(page.value.items[0].rel_path, "hero.png");
}

// 登记时文件还没写,宽高是 0;写完盘调 update_size 补上
TEST(FileIndexTest, UpdateSizeReadsBackFromDisk)
{
    TempDir dir;
    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));

    auto slot = index.register_image("boss");
    ASSERT_TRUE(slot) << slot.detail;

    auto before = index.find_many({slot.value.id});
    ASSERT_TRUE(before);
    ASSERT_EQ(before.value.size(), 1u);
    EXPECT_EQ(before.value[0].width, 0);
    EXPECT_EQ(before.value[0].height, 0);

    std::filesystem::create_directories(encoding::to_path(dir.file("generated_images_")));
    ASSERT_TRUE(make_solid(slot.value.abs_path, 6, 4, 4, 1, 2, 3, 255));

    ASSERT_TRUE(index.update_size(slot.value.id));

    auto after = index.find_many({slot.value.id});
    ASSERT_TRUE(after);
    ASSERT_EQ(after.value.size(), 1u);
    EXPECT_EQ(after.value[0].width, 6);
    EXPECT_EQ(after.value[0].height, 4);
}

TEST(FileIndexTest, SetDescriptionsBatch)
{
    TempDir dir;
    ASSERT_TRUE(make_solid(dir.file("a.png"), 4, 4, 4, 1, 2, 3, 255));
    ASSERT_TRUE(make_solid(dir.file("b.png"), 4, 4, 4, 1, 2, 3, 255));

    file_index::FileIndex index;
    ASSERT_TRUE(index.open(dir.root()));
    ASSERT_TRUE(index.scan());

    auto page = index.list(false, 10);
    ASSERT_TRUE(page);
    ASSERT_EQ(page.value.items.size(), 2u);

    auto n = index.set_descriptions({
        {page.value.items[0].id, "蓝发角色待机"},
        {page.value.items[1].id, "红发角色待机"},
        {"nope_00000000", "不存在的"},
    });
    ASSERT_TRUE(n);
    EXPECT_EQ(n.value, 2);  // 不存在的 id 不算

    auto after = index.list(true, 10);
    ASSERT_TRUE(after);
    EXPECT_EQ(after.value.missing, 0);
    EXPECT_TRUE(after.value.items.empty());
}
