#include "AiLegacyHistory.h"
#include <iostream>

#define CHECK(expr) do { if (!(expr)) { std::cerr << __LINE__ << ": " #expr "\n"; return 1; } } while(false)

int main() {
    using serialctl::qt::legacyHistory;
    const auto path=L"Software\\SerialCtlQtHistoryTest-"+std::to_wstring(GetCurrentProcessId());
    HKEY root=nullptr;
    DWORD disposition=0;
    CHECK(RegCreateKeyExW(HKEY_CURRENT_USER,path.c_str(),0,nullptr,REG_OPTION_VOLATILE,
        KEY_ALL_ACCESS,nullptr,&root,&disposition)==ERROR_SUCCESS);
    CHECK(disposition==REG_CREATED_NEW_KEY);
    struct Cleanup {
        HKEY root;
        std::wstring path;
        ~Cleanup() {
            RegCloseKey(root);
            RegDeleteTreeW(HKEY_CURRENT_USER,path.c_str());
        }
    } cleanup{root,path};
    CHECK(legacyHistory("local","",true,false,root).empty());
    HKEY key=nullptr;
    CHECK(RegCreateKeyExW(root,L"Software\\SerialCtl\\AI",0,nullptr,REG_OPTION_VOLATILE,
        KEY_ALL_ACCESS,nullptr,&key,nullptr)==ERROR_SUCCESS);
    auto write=[&](std::string value, DWORD type=REG_BINARY) {
        return RegSetValueExW(key,L"Threads",0,type,reinterpret_cast<const BYTE*>(value.data()),
                              static_cast<DWORD>(value.size()))==ERROR_SUCCESS;
    };
    CHECK(write(R"([
        {"profile":"host:22/user/project:/work","id":"one","title":"first","targetKey":"ignored"},
        {"profile":"host:22/user","cwd":"/other","id":"two","title":"second"},
        {"profile":"agy:host:22/user","cwd":"/work","id":"three","title":"third"},
        {"profile":"local","cwd":"c:/Test","id":"four","title":"local"},
        {"profile":"gw:https://host/v1","id":"five","title":"gateway","localWorkspace":"ignored"},
        ["id","six"],["title","old"],["profile","local"]
    ])"));
    const auto ssh=legacyHistory("host:22/user","/work",false,false,root);
    CHECK(ssh.size()==1 && ssh[0]["id"]=="one" && ssh[0].size()==2);
    CHECK(legacyHistory("host:22/other","/work",false,false,root).empty());
    CHECK(legacyHistory("local","C:\\Test",true,false,root).at(0)["id"]=="four");
    CHECK(legacyHistory("local","",true,false,root).at(0)["id"]=="six");
    const auto gw=legacyHistory("gw:https://host/v1","",false,true,root);
    CHECK(gw.size()==1 && gw[0]["id"]=="five" && gw[0].size()==2);
    CHECK(write("broken") && legacyHistory("local","",true,false,root).is_null());
    CHECK(write(std::string(65537,' ')) && legacyHistory("local","",true,false,root).is_null());
    CHECK(write("[]",REG_SZ) && legacyHistory("local","",true,false,root).is_null());
    RegCloseKey(key);
    std::cout << "PASS isolated registry history, profile and workspace filtering, legacy pairs, malformed data\n";
}
