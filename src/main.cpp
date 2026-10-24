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

    if(!agent.load_config("D:/vscode_project/spriteAgent/res/config.json")) {
        std::cout << "大模型配置错误";
        return 0;
    }

    std::vector<nlohmann::json> logs;
    agent.set_debuger([&logs](const nlohmann::json& j)
    {
        logs.push_back(j);
    });

    agent.set_reporter([](const std::string& str){
        if(!str.empty())
        {
            std::cout << "[过程]" << str << std::endl;
        }
    });


    Tools::instance().set_client_provider([&agent](){return agent.current_client();});

    std::vector<msg::Message> msgs;

    std::string assistant = agent.current_client().config.model;
    std::size_t pos = assistant.find_last_of('/');
    if(pos != std::string::npos) {
        assistant = assistant.substr(pos+1);
    }
    std::cout << "下面由 " << assistant << " 为你解决问题\n";

    std::cout << "你: ";
    std::string input;
    while(std::getline(std::cin, input)) {
        if(input == "exit") break;
        if(input.empty()) { continue; } 

        msgs.push_back(msg::make_text_message(Role::User, input));
        std::cout << assistant << ":\n";
        auto reply = agent.run(msgs);
        if(!reply.empty()) {
            std::cout << "[结论]" << reply << "\n";
        }
        std::cout << "====================================================\n你: ";
    }

    std::ofstream ofs("history.json");
    for(const auto& x : msgs) {
        auto jm = msg::message_to_json(x);
        if (jm) ofs << jm->dump(4, ' ', false) << "\n";
    }
    ofs.close();

    ofs.open("logs.json");
    for(const auto& x : logs) {
        ofs << x.dump(4, ' ', false) << "\n";
    }
    ofs.close();
    return 0;
}
