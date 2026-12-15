// Test-only stdio peer. Never install this executable alongside a real CLI.
#include "json.hpp"
#include <windows.h>
#include <fstream>
#include <filesystem>
#include <iostream>
using Json=nlohmann::json;

int main(int argc,char** argv) {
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
