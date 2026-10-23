#include "agent.hpp"
#include "config.hpp"
#include "llm_client.hpp"
#include "message/message.hpp"
#include <iostream>
#include <fstream>
#include <utility>
#include "json.hpp"
#include "tools/tools.hpp"

int main() {
    Agent agent;

    LLMClient dots;
    dots.config.api_key = "sk-8ca0be6c3f6075716db5d256817a72111b89ce2cca4312fe";
    dots.config.host = "tokendance.space";
    dots.config.model = "dots-3-note-preview";
    dots.config.path = "/gateway/v1/chat/completions";

    Tools::instance().set_client_provider([&dots](){return dots;});

    agent.add_client(dots);

    std::vector<msg::Message> msgs;

    std::cout << "你: ";
    std::string input;
    while(std::getline(std::cin, input)) {
        if(input == "exit") break;
        if(input.empty()) { continue; } 

        msgs.push_back(msg::make_text_message(Role::User, input));
        auto reply = agent.run(msgs);
        std::cout << '\n';
        if(!reply.empty()) {
            std::cout << "助手:" << reply << "\n";
        }
        std::cout << "你: ";
    }

    std::ofstream ofs("out.json");
    for(const auto& x : msgs) {
        auto jm = msg::message_to_json(x);
        if (jm) ofs << jm->dump(4, ' ', false) << "\n";
    }
    ofs.close();
    return 0;
}
