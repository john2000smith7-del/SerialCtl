// Test-only stdio peer. Never install this executable alongside a real CLI.
#include "json.hpp"
#include <windows.h>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <iostream>
using Json=nlohmann::json;

static int acpFixture() {
    auto model=[](const char* name) { return Json{{"models",{{"currentModelId",name}}}}; };
    auto write=[](const Json& event) { std::cout<<event.dump()<<std::endl; };
    std::string line;
    unsigned next=0;
    const bool reconnect=std::getenv("SERIALCTL_ACP_FIXTURE_RECONNECT")!=nullptr;
    while (std::getline(std::cin,line)) {
        const auto request=Json::parse(line);
        const auto method=request.value("method","");
        if (!request.contains("id")) continue;
        const auto id=request["id"];
        const auto params=request.value("params",Json::object());
        Json result;
        auto update=[&](const std::string& sid,const char* text) {
            write({{"jsonrpc","2.0"},{"method","session/update"},
                   {"params",{{"sessionId",sid},{"update",{{"sessionUpdate","agent_message_chunk"},
                   {"content",{{"type","text"},{"text",text}}}}}}}});
        };
        if (method=="initialize") result={{"protocolVersion",1},{"agentCapabilities",{{"loadSession",true}}}};
        else if (method=="session/new") {
            if (++next>2) {
                write({{"jsonrpc","2.0"},{"id",id},{"error",{{"code",-32000},{"message","fixture creation denied"}}}});
                continue;
            }
            result=next==1 ? model("fixture-confirmed-model") : Json::object();
            result["sessionId"]=next==1 ? (reconnect ? "acp-current" : "acp-first") : "acp-second";
        } else if (method=="session/prompt") {
            if (params.value("sessionId","")!="acp-first") return 9;
            update("acp-first","fixture live reply");
            result={{"stopReason","end_turn"}};
        } else if (method=="session/load") {
            if (params.value("sessionId","")!="acp-first") return 10;
            update("acp-first","fixture restored reply");
            result=model("fixture-restored-model");
        } else return 11;
        write({{"jsonrpc","2.0"},{"id",id},{"result",result}});
    }
    return 0;
}

int main(int argc,char** argv) {
    if (argc>=2 && std::string(argv[1])=="acp") {
        if (argc>=3 && std::string(argv[2])=="--help") return 0;
        return acpFixture();
    }
    if (argc<2 || std::string(argv[1])!="app-server") return 2;
    std::string line;
    while (std::getline(std::cin,line)) {
        auto request=Json::parse(line);
        if (!request.contains("id")) continue;
        auto method=request.value("method","");
        Json result=Json::object();
        if (method=="initialize") result["userAgent"]="attachment-fixture";
        if (method=="model/list") result={{"data",Json::array({{{"id","fixture"},{"model","fixture"},{"isDefault",true}}})},{"nextCursor",nullptr}};
        if (method=="config/read") result["config"]={{"model","fixture"}};
        if (method=="thread/start") result["thread"]={{"id","fixture-thread"}};
        if (method=="turn/start") {
            const auto input=request.at("params").at("input");
            if (input.size()!=2 || input[1]["type"]!="localImage") return 3;
            const auto prompt=input[0]["text"].get<std::string>();
            if (prompt.find("notes.txt")==std::string::npos || prompt.find("photo.png")==std::string::npos) return 4;
            auto path=input[1]["path"].get<std::string>();
            if (path.size()<6 || path.substr(path.size()-6)!="\\2.png") return 5;
            const auto dir=path.substr(0,path.size()-6);
            std::ifstream notes(std::filesystem::u8path(dir+"\\1.txt"),std::ios::binary),image(std::filesystem::u8path(path),std::ios::binary);
            std::string text,bytes;
            std::getline(notes,text);
            std::getline(image,bytes);
            if (text!="snapshot" || (bytes!=std::string("pic\0test",8) && bytes.rfind("\x89PNG",0)!=0)) return 6;
            wchar_t exe[MAX_PATH]{};
            if (!GetModuleFileNameW(nullptr,exe,MAX_PATH)) return 7;
            std::ofstream(std::filesystem::path(exe).parent_path() / "staged.txt",std::ios::binary)<<dir;
            result["turn"]={{"id","fixture-turn"}};
        }
        std::cout<<Json{{"id",request["id"]},{"result",result}}.dump()<<std::endl;
    }
}
