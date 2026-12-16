#include <fcntl.h>
#include <io.h>
// Offline process fixture only. Never shipped and never contacts an SSH host.
#include "AiProtocol.h"
#include "WorkspaceInstructions.h"
#include <cstdlib>
#include <iostream>
#include <string>
#include <windows.h>
using serialctl::ai::Json;
void Send(Json value) {
    std::cout << value.dump() << '\n' << std::flush;
}
int wmain(int argc, wchar_t **argv) {
    bool key = false, probe = false, agyAcp = false, hasProcessPerSessionProbe = false;
    std::wstring passwordPath;
    std::string reverseSpec;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg(argv[i]);
        if (arg == L"-pw")
            return 40; // A plaintext command-line secret is a test failure.
        if (arg == L"-pwfile" && i + 1 < argc)
            passwordPath = argv[++i];
        if (arg == L"-R" && i + 1 < argc) {
            const std::wstring wspec(argv[++i]);
            reverseSpec.assign(wspec.begin(), wspec.end());
        }
        if (arg == L"-hostkey")
            key = true;
        if (arg == L"exit")
            probe = true;
        if (arg.find(L"agy acp") != std::wstring::npos)
            agyAcp = true;
        if (arg.find(L"--process-per-session") != std::wstring::npos)
            hasProcessPerSessionProbe = true;
    }
    if (passwordPath.rfind(L"\\\\.\\pipe\\SerialCtl-Password-", 0) != 0)
        return 41;
    auto pipe = CreateFileW(passwordPath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE)
        return 42;
    std::string password;
    char c = 0;
    DWORD got = 0;
    while (ReadFile(pipe, &c, 1, &got, nullptr) && got && c != '\n')
        password += c;
    CloseHandle(pipe);
    if (password != u8"fixture-only-π")
        return 43;
    SecureZeroMemory(password.data(), password.size());
    if (probe) {
        if (key)
            return 0;
        std::cerr << "The host key is not cached for this server\nkey fingerprint is:\nssh-ed25519 255 "
                     "SHA256:44uodpMmNt68MktdLXKNyvUzZhOewpe0uE2NpYtDoHM\n";
        return 1;
    }
    // Isolated Qt smoke fixture. No command is evaluated and no network is used.
    if (std::getenv("SERIALCTL_FIXTURE_BOARD") && key && argc>1) {
        const std::wstring command(argv[argc-1]);
        _setmode(_fileno(stdout),_O_BINARY);
        if (command.find(L"for tool in git python3 timeout")!=std::wstring::npos) return 0;
        if (command.find(L"python3 -I -u -c")!=std::wstring::npos) {
            if (command.find(L"slow-project.git")!=std::wstring::npos) Sleep(5000);
            std::cout<<"Git: checked out "<<std::string(40,'a')<<std::endl;
            if (command.find(L"/fixture-full.git")!=std::wstring::npos) {
                Json artifact={
                    {"sha256","ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
                    {"commit",std::string(40,'a')},{"started","fixture-time"},{"bytes",3},
                    {"version",{{"command","version"},{"expect","{commit}"}}},
                    {"buildTime",{{"command","date"},{"expect","{build_time}"}}},
                    {"checks",Json::array({{{"name","Status"},{"command","status"},{"expect","ok"}}})},
                    {"flash",{{"ready","fixture-loader"},{"steps",Json::array({
                        {{"command","fixture {tftp_ip} {tftp_file}"},{"expect","fixture-done"}}})}}},
                    {"boot",{{"ready","fixture-booted"}}}};
                std::cout<<"SERIALCTL_SMOKE_RESULT "<<artifact.dump()<<std::endl;
                return 0;
            }
            std::cout<<R"(SERIALCTL_SMOKE_PLAN {"version":{"command":"version","expect":"{commit}"},"buildTime":{"command":"date","expect":"{build_time}"},"checks":[{"name":"status","instructions":[{"command":"status","expect":"ok"},{"command":"uptime","expect":"ready"}]}]})"<<std::endl;
            return 0;
        }
        if (command.find(L"serialctl-smoke-")!=std::wstring::npos) return 0;
    }
    if (agyAcp) {
        if (reverseSpec.empty())
            return 45;
        Send({{"jsonrpc", "2.0"},
              {"method", "fixture/reverseTunnel"},
              {"params", {{"spec", reverseSpec}, {"hasProcessPerSessionProbe", hasProcessPerSessionProbe}}}});
        const char *fwdFailed = std::getenv("SERIALCTL_FIXTURE_FWD_FAILED");
        if (fwdFailed && fwdFailed[0] == '1')
            std::cerr << "Warning: remote port forwarding failed for listen port 17081\n" << std::flush;
    }
    // Offline Qt attachment fixture. Check the wire values without executing commands.
    const bool uploadFixture=std::getenv("SERIALCTL_FIXTURE_UPLOAD")!=nullptr;
    unsigned attempt=0, chunks=0, practiceStep=0;
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto message = Json::parse(line);
        if (!message.contains("method"))
            continue;
        const auto method = message.at("method").get<std::string>();
        const auto id = message.value("id", Json());
        if (method == "initialize") {
            Json initResult = {{"userAgent", "offline-fixture"}};
            const char *httpFalse = std::getenv("SERIALCTL_FIXTURE_MCP_HTTP_FALSE");
            if (httpFalse && httpFalse[0] == '1')
                initResult["agentCapabilities"] = {{"mcpCapabilities", {{"http", false}}}};
            const char *acpLoad = std::getenv("SERIALCTL_FIXTURE_ACP_LOAD");
            if (acpLoad && (*acpLoad == '1' || std::string(acpLoad) == "fallback")) {
                initResult["protocolVersion"] = 1;
                if (!initResult.contains("agentCapabilities"))
                    initResult["agentCapabilities"] = Json::object();
                initResult["agentCapabilities"]["loadSession"] = true;
                initResult["agentCapabilities"]["sessionCapabilities"] = {{"resume", Json::object()}};
            }
            Send({{"id", id}, {"result", initResult}});
        } else if (method == "model/list") {
            Send({{"method", "remoteControl/status/changed"}, {"params", {{"status", "disabled"}}}});
            Send({{"id", id},
                  {"result",
                   {{"data",
                     Json::array({{{"id", "fixture"},
                                   {"model", "fixture"},
                                   {"displayName", "Offline fixture"},
                                   {"isDefault", true},
                                   {"supportedReasoningEfforts", Json::array({{{"reasoningEffort", "high"}}})}}})},
                    {"nextCursor", nullptr}}}});
        } else if (method == "config/read")
            Send({{"id", id}, {"result", {{"config", {{"model", "fixture"}}}}}});
        else if (uploadFixture && method=="command/exec") {
            const auto& args=message.at("params").at("command");
            std::string output;
            if (args.size()==3 && args[2].get<std::string>().find("AGENTS.md")!=std::string::npos) {
                using namespace serialctl::ai;
                if (message.at("params").at("cwd")!="/tmp" || args[0]!="sh" || args[1]!="-c") return 74;
                const auto original=MergeManagedBlock("unmanaged text",{"Check logs"});
                const auto edited=MergeManagedBlock(original,{"Run tests"});
                const auto script=args[2].get<std::string>();
                int code=0;
                switch (++practiceStep) {
                case 1:
                    if (script!=WorkspaceReadCommand()) return 75;
                    output="PRESENT\n"+original;
                    break;
                case 2:
                case 4:
                    if (script!=WorkspaceReplaceCommand(original,true,edited,true)) return 76;
                    if (practiceStep==4) code=1;
                    break;
                case 3:
                    if (script!=WorkspaceReplaceCommand(edited,true,original,true)) return 77;
                    break;
                case 5:
                    if (script!=WorkspaceReadCommand()) return 78;
                    output="ABSENT\n";
                    break;
                case 6:
                    Sleep(350);
                    output="PRESENT\n"+original;
                    break;
                default: return 79;
                }
                Send({{"id",id},{"result",{{"exitCode",code},{"stdout",output},{"stderr",""}}}});
                continue;
            }
            if (args.size()==3 && args[2].get<std::string>().find("mktemp -d /tmp/serialctl-ai.")!=std::string::npos) {
                ++attempt;
                chunks=0;
                if (attempt==3) Sleep(15500);
                if (attempt==4) Sleep(500);
                output=attempt==1 ? "/unexpected/path" : "/tmp/serialctl-ai.0123456789\n";
            } else if (args.size()==6 && args[3]=="serialctl-attachment") {
                const auto data=args[5].get<std::string>();
                const std::string prefix="/tmp/serialctl-ai.0123456789/file-";
                ++chunks;
                if (chunks==1 && args[4]==prefix+"1.txt" && data.size()==65536 && data.substr(0,4)=="eHh4")
                    output=attempt==2 ? "17" : "49152";
                else if (chunks==2 && args[4]==prefix+"1.txt" && data=="eA==") output="49153";
                else if (chunks==3 && args[4]==prefix+"2.png" && data=="iVBORw0KGgo=") output="8";
                else if (chunks==4 && args[4]==prefix+"3" && data.empty()) output="0";
                else return 71;
            } else return 72;
            Send({{"id",id},{"result",{{"exitCode",0},{"stdout",output},{"stderr",""}}}});
        } else if (method == "command/exec") {
            Send({{"id",id},{"result",{{"exitCode",0},{"stdout","/home/linux\n"},{"stderr",""}}}});
        } else if (method == "fs/readDirectory") {
            Send({{"id",id},{"result",{{"entries",Json::array({{{"fileName","fixture-project"},{"isDirectory",true},{"isFile",false}}})}}}});
        } else if (method == "thread/start") {
            const auto toolCount = message["params"].value("dynamicTools", Json::array()).size();
            if (toolCount != 15 && toolCount != serialctl::ai::AllDynamicTools().size())
                return 44;
            if (message["params"].contains("config") &&
                message["params"]["config"].value("web_search", Json()) != "disabled") {
                Send(
                    {{"id", id},
                     {"error",
                      {{"code", -32600}, {"message", "failed to load configuration: expected string in web_search"}}}});
                continue;
            }
            Send({{"id", id}, {"result", {{"thread", {{"id", "fixture-thread"}}}}}});
        } else if (uploadFixture && method=="turn/start") {
            const auto& input=message.at("params").at("input");
            const auto text=input[0].at("text").get<std::string>();
            if (attempt!=5 || chunks!=4 || input.size()!=2 || input[1]["type"]!="localImage" ||
                input[1]["path"]!="/tmp/serialctl-ai.0123456789/file-2.png" ||
                text.find("notes.txt")==std::string::npos || text.find("file-3")==std::string::npos) return 73;
            Send({{"id",id},{"result",{{"turn",{{"id","fixture-turn"}}}}}});
            Send({{"method","turn/completed"},{"params",{{"threadId","fixture-thread"},
                  {"turn",{{"id","fixture-turn"},{"status","completed"}}}}}});
        } else if (method == "turn/start") {
            Send({{"id", id}, {"result", {{"turn", {{"id", "fixture-turn"}}}}}});
            const auto event = Json{{"method", "item/agentMessage/delta"},
                                    {"params",
                                     {{"threadId", "fixture-thread"},
                                      {"turnId", "fixture-turn"},
                                      {"itemId", "reply"},
                                      {"delta", u8"读取真实串口日志。"}}}}
                                   .dump() +
                               "\n";
            for (char byte : event) {
                std::cout.put(byte);
                std::cout.flush();
            }
            Send({{"method", "item/completed"},
                  {"params",
                   {{"threadId", "fixture-thread"},
                    {"turnId", "fixture-turn"},
                    {"item",
                     {{"type", "agentMessage"},
                      {"id", "reply"},
                      {"text", u8"读取真实串口日志。"},
                      {"phase", nullptr}}}}}});
            Send({{"id", 501},
                  {"method", "item/tool/call"},
                  {"params",
                   {{"threadId", "fixture-thread"},
                    {"turnId", "fixture-turn"},
                    {"callId", "read-1"},
                    {"tool", "serialctl_read"},
                    {"arguments", {{"sessionId", "session-7"}, {"lines", 200}}}}}});
        } else if (method == "turn/interrupt") {
            Send({{"id", id}, {"result", Json::object()}});
            Send({{"method", "turn/completed"},
                  {"params",
                   {{"threadId", "fixture-thread"}, {"turn", {{"id", "fixture-turn"}, {"status", "interrupted"}}}}}});
        } else if (method == "session/load") {
            const char *acpLoad = std::getenv("SERIALCTL_FIXTURE_ACP_LOAD");
            if (acpLoad && std::string(acpLoad) == "fallback") {
                Send({{"id", id}, {"error", {{"code", -32601}, {"message", "Method not found"}}}});
                continue;
            }
            const auto sid = message["params"].value("sessionId", std::string("acp-hist-7"));
            auto sendUpdate = [&](Json update) {
                Send({{"jsonrpc", "2.0"},
                      {"method", "session/update"},
                      {"params", {{"sessionId", sid}, {"update", std::move(update)}}}});
            };
            sendUpdate({{"sessionUpdate", "user_message_chunk"},
                        {"content", {{"type", "text"}, {"text", u8"分析工程\n\n[SerialCtl associated terminal session: id=session-7]"}}}});
            sendUpdate({{"sessionUpdate", "agent_thought_chunk"},
                        {"content", {{"type", "text"}, {"text", u8"### 步骤\n- 查看目录"}}}});
            sendUpdate({{"sessionUpdate", "agent_message_chunk"},
                        {"content", {{"type", "text"}, {"text", u8"先列出工作空间目录。"}}}});
            sendUpdate({{"sessionUpdate", "tool_call"},
                        {"toolCallId", "replay-tool-1"},
                        {"title", "Run mcp_serialctl_workspace.list"},
                        {"status", "in_progress"},
                        {"rawInput", {{"depth", 2}}}});
            sendUpdate({{"sessionUpdate", "tool_call_update"},
                        {"toolCallId", "replay-tool-1"},
                        {"status", "completed"},
                        {"rawOutput", {{"entries", Json::array({"src/", "CMakeLists.txt"})}}}});
            sendUpdate({{"sessionUpdate", "agent_message_chunk"},
                        {"content", {{"type", "text"}, {"text", u8"已完成目录检查。"}}}});
            Send({{"id", id}, {"result", {{"modes", {{"currentModeId", "code"}}}}}});
        } else if (method == "session/resume") {
            Send({{"id", id}, {"result", {{"modes", {{"currentModeId", "code"}}}}}});
        }
    }
}
