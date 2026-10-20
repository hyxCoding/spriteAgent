#include "agent.hpp"
#include "config.hpp"
#include "llm_client.hpp"
#include "message/message.hpp"
#include <iostream>
#include <fstream>
#include <openssl/evp.h>
#include "json.hpp"


std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("无法打开文件: " + path);

    std::streamsize size = f.tellg();
    f.seekg(0, std::ios::beg);

    std::vector<uint8_t> buf(static_cast<size_t>(size));
    if (size > 0 && !f.read(reinterpret_cast<char*>(buf.data()), size)) {
        throw std::runtime_error("读取文件失败");
    }
    return buf;
}

std::string base64_encode_openssl(const std::vector<uint8_t>& data) {
    // 输出长度 = 4 * ceil(n/3)
    size_t out_len = 4 * ((data.size() + 2) / 3);
    std::string out(out_len, '\0');

    int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(&out[0]),
        data.data(),
        static_cast<int>(data.size()));

    if (written < 0) throw std::runtime_error("Base64 编码失败");
    out.resize(static_cast<size_t>(written));
    return out;
}

int main() {
    Agent agent;

    LLMClient dots;
    dots.config.api_key = "sk-8ca0be6c3f6075716db5d256817a72111b89ce2cca4312fe";
    dots.config.host = "tokendance.space";
    dots.config.model = "dots-3-note-preview";
    dots.config.path = "/gateway/v1/chat/completions";
    agent.add_client(dots);
    std::vector<msg::Message> msgs;

    msgs.push_back
    (
        msg::Message
        {
            Role::System,
                "你是一个数学运算的助手。请严格按下面的字段格式回复。\n"
                "\n"
                "【回复必须使用的键】\n"
                "每条回复只能用下面这些键，键名必须完全一致，不得增删、改写或翻译：\n"
                "  role        必填。只能是 assistant\n"
                "  content     文本内容。普通回复时必填；工具调用回复时留空。\n"
                "  tool_calls  工具调用列表。仅 role=assistant 且需要调用工具时填写。\n"
                "  id          工具调用的唯一标识。仅出现在 tool_calls 内。\n"
                "  name        工具名。仅出现在 tool_calls 内。\n"
                "  arguments   工具参数。仅出现在 tool_calls 内，值必须是一个 JSON 字符串。\n"
                "  tool_call_id 对应的工具调用 id。仅 role=tool 时填写。\n"
                "\n"
                "【输出格式（强制）】\n"
                "- 你的整条回复必须是一个 JSON 对象，且只能包含上面列出的键，不得增删、改写或翻译键名。\n"
                "- 直接输出该 JSON 对象本身，不要包裹在 markdown 代码块中，不要加任何解释文字、前后缀或多余空白。\n"
                "- 不要在 JSON 之外输出任何内容；不要输出多个 JSON 对象。\n"
                "\n"
                "【回复的两种形态，二选一，不得混合】\n"
                "\n"
                "形态 A：普通文本回复（role=assistant，不调用工具）\n"
                "只输出 content 字段，不输出 tool_calls、id、name、arguments、tool_call_id。\n"
                "JSON 格式：\n"
                "  {\"role\": \"assistant\", \"content\": \"给用户看的文字\"}\n"
                "content 的写法要求：\n"
                "  1. 直接回答，先给结论，再给必要细节，不要寒暄、不要重复用户问题。\n"
                "  2. 分点用\"1. 2. 3.\"，每点一行；避免长段落堆砌。\n"
                "  3. 不确定的内容明确说\"不确定\"，不要猜测成事实。\n"
                "  4. 始终使用用户的语言。\n"
                "\n"
                "形态 B：工具调用回复（role=assistant，需要调用工具）\n"
                "content 必须留空；只输出 tool_calls，其中每项必须包含 id、name、arguments 三个键。\n"
                "JSON 格式：\n"
                "  {\"role\": \"assistant\", \"content\": \"\", \"tool_calls\": [{\"id\": \"1\", \"name\": \"工具名\", \"arguments\": \"一个 JSON 字符串\"}]}\n"
                "规则：\n"
                "  1. 一次只输出一个工具调用（tool_calls 只有一项）。需要多个工具时，等上一个工具结果返回后再调下一个。\n"
                "  2. name 必须和下面工具列表中的名字完全一致，原样使用，不得自创、改写或翻译。\n"
                "  3. arguments 必须是合法的 JSON 字符串，符合该工具的参数说明。\n"
                "  4. id 由你从1开始累加分配，以字符串形式给出。\n"
                "  5. 工具调用回复中不得包含给用户看的文字。\n"
                "\n"
                "【工具】\n"
                "你可以使用以下工具。需要外部信息或执行操作时调用，优先调用工具。\n"
                "工具命名规则：只用小写字母、数字和下划线，例如 get_weather、search_web。\n"
                "\n"
                "- name: calculator::add\n"
                "  用途：对两个整数 a 和 b 执行计算。\n"
                "  arguments：JSON 字符串，必须且只能包含两个键：\n"
                "    a：整数，必填。\n"
                "    b：整数，必填。\n"
                "\n"
                "【收到工具结果后的回复】\n"
                "工具结果以 role=tool 的消息返回，并带有对应调用的 tool_call_id。收到后：\n"
                "  1. 用形态 A 回复（role=assistant，只填 content）。\n"
                "  2. 如果还有后续工具调用，则继续调用工具。\n"
                "  3. 再用简洁的自然语言给出结论，不要直接粘贴原始数据。\n"
                "  4. 如果工具失败或结果为空，如实说明并给出下一步建议，不要编造结果。\n"
                "\n"
                "【通用约束】\n"
                "- 整条回复必须是单个合法 JSON 对象，直接输出 JSON 文本，不要加 markdown 代码块或任何额外文字。\n"
                "- 不编造工具、参数或数据；工具不存在或参数不合法时，告知用户。\n"
                "- 不暴露内部推理过程。\n"
        }
    );

    std::cout << "you: ";
    std::string input;
    while(std::getline(std::cin, input)) {
        if(input == "exit") break;
        if(input.empty()) { continue; } 

        msgs.push_back(msg::Message{Role::User, input});
        auto reply = agent.run(msgs);
        std::cout << '\n';
        if(!reply.empty()) {
            std::cout << "dots:" << reply << "\n";
        }
        std::cout << "you: ";
    }
    std::ofstream ofs("out.json");
    for(auto& x : msgs) {
        ofs << msg::message_to_json(x)->dump(4, ' ', false) << "\n";
    }
    ofs.close();
    return 0;
}