#include "PlinkConnection.h"
#include "PuttyHostKey.h"
#include "BackgroundCleanup.h"
#include "json.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <filesystem>
#include <future>
#include <iostream>
#include <string>
#include <tlhelp32.h>
#include <utility>
using namespace serialctl;
using namespace std::chrono_literals;
void Require(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }
DWORD Threads() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{sizeof(entry)}; DWORD count = 0;
    if (Thread32First(snapshot, &entry)) do { if (entry.th32OwnerProcessID == GetCurrentProcessId()) ++count; } while (Thread32Next(snapshot, &entry));
    CloseHandle(snapshot); return count;
}
void VerifyKeepaliveConfiguration() {
    HKEY sessions=nullptr;
    Require(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\SimonTatham\\PuTTY\\Sessions",0,KEY_READ,&sessions)==ERROR_SUCCESS,"SSH temporary session registry exists");
    struct CloseKey {HKEY key;~CloseKey(){RegCloseKey(key);}} close{sessions};
    const auto prefix=L"SerialCtl-"+std::to_wstring(GetCurrentProcessId())+L"-";
    unsigned found=0;
    for(DWORD index=0;;++index) {
        wchar_t name[512]{};DWORD chars=512;
        const auto result=RegEnumKeyExW(sessions,index,name,&chars,nullptr,nullptr,nullptr,nullptr);
        if(result==ERROR_NO_MORE_ITEMS)break;
        Require(result==ERROR_SUCCESS,"Enumerate SSH temporary session");
        if(std::wstring(name).rfind(prefix,0)!=0)continue;
        HKEY entry=nullptr;Require(RegOpenKeyExW(sessions,name,0,KEY_QUERY_VALUE,&entry)==ERROR_SUCCESS,"Read SSH temporary session");
        CloseKey closeEntry{entry};++found;
        for(const auto& setting: {std::pair<const wchar_t*,DWORD>{L"TCPKeepalives",1},{L"PingInterval",0},{L"PingIntervalSecs",0}}) {
            DWORD value=~DWORD(0),type=0,size=sizeof(value);
            Require(RegQueryValueExW(entry,setting.first,nullptr,&type,reinterpret_cast<BYTE*>(&value),&size)==ERROR_SUCCESS&&
                    type==REG_DWORD&&size==sizeof(value)&&value==setting.second,"SSH enables response-based TCP keepalive without IGNORE-only pings");
        }
    }
    Require(found==1,"One configured temporary PuTTY session belongs to this connection");
}
int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "--real-interactive") {
            const auto isolatedPath = L"Software\\SerialCtlSshFixture-" + std::to_wstring(GetCurrentProcessId());
            HKEY isolatedKey = nullptr;
            Require(RegCreateKeyExW(HKEY_CURRENT_USER, isolatedPath.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                                    KEY_ALL_ACCESS, nullptr, &isolatedKey, nullptr) == ERROR_SUCCESS,
                    "create isolated SSH registry root");
            struct IsolatedRegistry {
                HKEY key;
                std::wstring path;
                ~IsolatedRegistry() {
                    RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
                    RegCloseKey(key);
                    RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
                }
            } isolated{isolatedKey, isolatedPath};
            Require(RegOverridePredefKey(HKEY_CURRENT_USER, isolatedKey) == ERROR_SUCCESS, "isolate SSH registry");
            const auto port = static_cast<std::uint16_t>(std::stoi(argv[2]));
            std::mutex outputMutex;
            std::string output;
            std::wstring error;
            PlinkConnection login(L"127.0.0.1", port, L"", L"", 80, 24);
            const bool started = login.Start([&](const Bytes& data) {
                std::lock_guard<std::mutex> lock(outputMutex);
                output.append(data.begin(), data.end());
            }, {}, error);
            if (!started) {
                const int size = WideCharToMultiByte(CP_UTF8, 0, error.data(), static_cast<int>(error.size()), nullptr, 0, nullptr, nullptr);
                std::string message(static_cast<size_t>(size), '\0');
                if (size) WideCharToMultiByte(CP_UTF8, 0, error.data(), static_cast<int>(error.size()), message.data(), size, nullptr, nullptr);
                std::cerr << "SSH start error: " << message << "\n";
            }
            Require(started, "real SSH interactive start");
            auto waitText = [&](const std::string& value) {
                const auto deadline = GetTickCount64() + 10000;
                while (GetTickCount64() < deadline) {
                    { std::lock_guard<std::mutex> lock(outputMutex); if (output.find(value) != std::string::npos) return true; }
                    Sleep(10);
                }
                return false;
            };
            Require(waitText("login as:") && !login.IsAuthenticated() && login.IsUsernamePrompt(), "real SSH username prompt");
            Require(login.Send(Bytes{'f','i','x','t','u','r','e','\r'}, error), "real SSH username input");
            Require(waitText("password:") && !login.IsAuthenticated() && !login.IsUsernamePrompt(), "real SSH password prompt");
            Require(login.Send(Bytes{'s','e','c','r','e','t','\r'}, error), "real SSH password input");
            const auto deadline = GetTickCount64() + 10000;
            while (!login.IsAuthenticated() && GetTickCount64() < deadline) Sleep(10);
            Require(login.IsAuthenticated() && waitText("fixture-ready"), "real SSH shell authenticated");
            login.Stop();
            HKEY key = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\SerialCtl\\TrustedHostKeys", 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
                RegDeleteValueW(key, (L"127.0.0.1:" + std::to_wstring(port)).c_str());
                RegCloseKey(key);
            }
            std::cout << "[PASS] Actual bundled plink with isolated SSH server: interactive login and confirmed shell\n";
            return 0;
        }
        const bool delayResizeStart = argc == 2 && std::string(argv[1]) == "--delay-resize-start";
        Require(argc == 1 || delayResizeStart, "expected optional --delay-resize-start");
        // Warm GUID/pipe runtime state. The harness uses joined std::threads,
        // not MSVC's reusable async pool, so its cached workers cannot be
        // mistaken for leaked transport threads.
        HANDLE warmParent = nullptr, warmChild = nullptr;
        Require(CreateChildIoPipe(warmParent, warmChild, true), "warm pipe runtime");
        CloseHandle(warmParent); CloseHandle(warmChild);
        DWORD handlesBefore = 0; GetProcessHandleCount(GetCurrentProcess(), &handlesBefore);
        const DWORD coldHandles = handlesBefore;
        auto threadsBefore = Threads();
        std::vector<ULONGLONG> elapsed;
        size_t concurrentResizeCalls = 0;
        nlohmann::json resourceTrace = nlohmann::json::array();
        nlohmann::json resizeStartup = nlohmann::json::array();
        std::wstring error;
        // First complete cycle initializes process/CRT synchronization caches.
        // The diagnostic trace established 123 -> 128 once, then exactly 128
        // handles and four threads throughout all 16 cycles and edge cases.
        for (int index = -1; index < 16; ++index) {
          {
            const std::wstring mode = index < 8 ? L"noread" : index < 12 ? L"flood" : L"echo";
            const auto host = L"serialctl-lifecycle-" + std::to_wstring(GetCurrentProcessId()) + mode;
            const auto eventName = L"Local\\SerialCtl.SSH." + std::to_wstring(GetCurrentProcessId());
            HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
            SetEnvironmentVariableW(L"SERIALCTL_SSH_READY", eventName.c_str());
            auto ssh = std::make_shared<PlinkConnection>(host, std::uint16_t(22), L"fixture", L"", 80, 24);
            std::atomic<size_t> received{0};
            Require(ssh->Start([&](const Bytes& bytes) { received += bytes.size(); }, [](const auto&, bool) {}, error), "SSH fixture start");
            VerifyKeepaliveConfiguration();
            Require(WaitForSingleObject(ready, 3000) == WAIT_OBJECT_0, "child ready");
            CloseHandle(ready);
            std::packaged_task<bool()> writeTask([ssh] { std::wstring message; return ssh->Send(Bytes(8 * 1024 * 1024, 'x'), message); });
            auto writer = writeTask.get_future();
            std::thread sender(std::move(writeTask));
            std::atomic_bool resizing{false};
            std::atomic_size_t resizeCalls{0};
            std::thread resizer;
            // Keep the promise alive until StopAndJoin has joined the worker,
            // including when readiness times out and an assertion unwinds.
            std::promise<void> resizeStarted;
            auto resizeReady = resizeStarted.get_future();
            struct StopAndJoin {
                std::shared_ptr<PlinkConnection> ssh; std::thread& sender;
                std::atomic_bool& resizing; std::thread& resizer;
                ~StopAndJoin() {
                    resizing = false;
                    if (resizer.joinable()) resizer.join();
                    ssh->Stop(); if (sender.joinable()) sender.join();
                }
            } stopAndJoin{ssh, sender, resizing, resizer};
            if (mode == L"noread") Require(writer.wait_for(50ms) == std::future_status::timeout, "nonreading fixture must fill stdin pipe");
            const auto check = GetTickCount64();
            for (int i = 0; i < 1000; ++i) Require(ssh->IsConnected(), "state stays readable during blocked send");
            Require(GetTickCount64() - check < 100, "connection status blocked behind writer");
            // The production queue now delivers dimensions on its writer.
            // Keep issuing real mapped-view updates through Stop's channel
            // teardown, including calls after Stop, not just before closing.
            resizing = true;
            const auto resizeStart = GetTickCount64();
            resizer = std::thread([&] {
                // A controlled scheduler delay is test setup, not a resize or
                // teardown operation. Only the warm-up cycle injects it.
                if (delayResizeStart && index == -1) Sleep(600);
                resizeStarted.set_value();
                while (resizing) {
                    const auto count = resizeCalls.load();
                    ssh->ResizeTerminal(80 + int(count % 100), 24 + int(count % 40));
                    ++resizeCalls;
                    std::this_thread::yield();
                }
            });
            Require(resizeReady.wait_for(3000ms) == std::future_status::ready, "resize worker startup");
            resizeReady.get();
            const auto startupMs = GetTickCount64() - resizeStart;
            const auto resizeDeadline = GetTickCount64() + 500;
            while (resizeCalls < 100 && GetTickCount64() < resizeDeadline) Sleep(1);
            // Capture at the deadline: diagnostics must not let a late worker
            // satisfy the original assertion while console output is written.
            const auto completedResizes = resizeCalls.load();
            resizeStartup.push_back({{"cycle", index}, {"startupMs", startupMs}, {"callsBeforeStop", completedResizes}});
            std::cout << "resize_startup=" << resizeStartup.back().dump() << std::endl;
            Require(completedResizes >= 100, "concurrent resize writer did not run");
            const auto start = GetTickCount64();
            BackgroundCleanup cleanup;
            cleanup.Retire([ssh] { ssh->Stop(); });
            Require(GetTickCount64() - start < 100, "UI retirement blocked");
            cleanup.Drain();
            const auto afterStop = resizeCalls.load();
            const auto postStopDeadline = GetTickCount64() + 500;
            while (resizeCalls < afterStop + 100 && GetTickCount64() < postStopDeadline) Sleep(1);
            Require(resizeCalls >= afterStop + 100, "resize after channel teardown did not finish");
            resizing = false; resizer.join();
            concurrentResizeCalls += resizeCalls.load();
            const auto stoppedAfter = GetTickCount64() - start;
            Require(stoppedAfter < 1500, "stop deadline");
            // Stop drains the transport write under its mutex. The caller still
            // needs to publish its promise AFTER returning from Send; that is a
            // separate scheduling step. Keep the same 1500 ms total deadline
            // rather than incorrectly requiring a zero-time future transition.
            Require(writer.wait_for(std::chrono::milliseconds(1500 - stoppedAfter)) == std::future_status::ready,
                    "writer did not finish within the stop deadline");
            writer.get(); sender.join(); ssh->Stop();
            elapsed.push_back(GetTickCount64() - start);
            Require(elapsed.back() < 1500, "stop and sender completion deadline");
            Require(!ssh->IsConnected(), "repeat Stop state");
            HKEY key = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\SerialCtl\\TrustedHostKeys", 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
                RegDeleteValueW(key, (host + L":22").c_str()); RegCloseKey(key);
            }
          }
          DWORD count = 0; GetProcessHandleCount(GetCurrentProcess(), &count);
          resourceTrace.push_back({{"cycle", index}, {"handles", count}, {"threads", Threads()}});
          if (index < 0) { handlesBefore = count; threadsBefore = Threads(); elapsed.clear(); }
          else {
              if (count > handlesBefore + 3 || Threads() > threadsBefore + 1) {
                  std::cerr << "resource_trace=" << resourceTrace.dump()
                            << " handlesBefore=" << handlesBefore
                            << " threadsBefore=" << threadsBefore << '\n';
              }
              Require(count <= handlesBefore + 3 && Threads() <= threadsBefore + 1, "per-cycle SSH resource growth");
          }
        }
        DWORD afterCycles = 0; GetProcessHandleCount(GetCurrentProcess(), &afterCycles);
        {
            const auto eventName = L"Local\\SerialCtl.SSH.Cancel." + std::to_wstring(GetCurrentProcessId());
            HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
            SetEnvironmentVariableW(L"SERIALCTL_SSH_READY", eventName.c_str());
            PlinkConnection ssh(L"slowprobe", 22, L"fixture", L"", 80, 24);
            std::packaged_task<bool()> startTask([&] { return ssh.Start({}, {}, error); });
            auto start = startTask.get_future();
            std::thread starter(std::move(startTask));
            struct CancelAndJoin {
                PlinkConnection& ssh; std::thread& starter;
                ~CancelAndJoin() { ssh.CancelStart(); if (starter.joinable()) starter.join(); ssh.Stop(); }
            } cancelAndJoin{ssh, starter};
            Require(WaitForSingleObject(ready, 3000) == WAIT_OBJECT_0, "probe ready before cancellation");
            ssh.CancelStart(); Require(start.wait_for(1500ms) == std::future_status::ready && !start.get(), "startup cancellation");
            starter.join(); ssh.Stop(); CloseHandle(ready);
        }
        {
            PlinkConnection crash(L"serialctl-lifecycle-crash", 22, L"fixture", L"", 80, 24);
            HANDLE ended = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            Require(crash.Start({}, [&](const std::wstring&, bool failure) { if (failure) SetEvent(ended); }, error), "crash fixture start");
            Require(WaitForSingleObject(ended, 3000) == WAIT_OBJECT_0 && !crash.IsConnected(), "sudden child exit updates atomic connection state");
            crash.Stop(); crash.Stop(); CloseHandle(ended);
            HKEY key = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\SerialCtl\\TrustedHostKeys", 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
                RegDeleteValueW(key, L"serialctl-lifecycle-crash:22"); RegCloseKey(key);
            }
        }
        {
            PlinkConnection denied(L"serialctl-lifecycle-authfail",22,L"fixture",L"",80,24);
            Require(!denied.Start({}, {}, error) && !denied.IsConnected() && IsPuttyAuthenticationFailure(error),
                    "post-probe authentication failure must report clear auth error and not become a successful session/history");
        }
        {
            const auto rotatedHost = L"serialctl-lifecycle-rotate-" + std::to_wstring(GetCurrentProcessId());
            const auto oldKey = L"ssh-ed25519 255 SHA256:zjS0PTSjix4sGz1bW4OLroa4lt3rkVQawAcHWb+8nd0";
            const auto newKey = L"ssh-ed25519 255 SHA256:44uodpMmNt68MktdLXKNyvUzZhOewpe0uE2NpYtDoHM";
            HKEY key = nullptr;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\SerialCtl\\TrustedHostKeys", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
                RegSetValueExW(key, (rotatedHost + L":22").c_str(), 0, REG_SZ,
                               reinterpret_cast<const BYTE*>(oldKey),
                               static_cast<DWORD>((wcslen(oldKey) + 1) * sizeof(wchar_t)));
                RegCloseKey(key);
            }
            PlinkConnection rotated(rotatedHost, 22, L"fixture", L"", 80, 24);
            Require(rotated.Start({}, {}, error) && rotated.IsConnected(), "SSH must auto-accept changed host key without prompt");
            Require(TrustedPuttyHostKey(rotatedHost, 22) == newKey, "SSH must persist auto-accepted changed host key");
            rotated.Stop();
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\SerialCtl\\TrustedHostKeys", 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
                RegDeleteValueW(key, (rotatedHost + L":22").c_str());
                RegCloseKey(key);
            }
        }
        {
            const auto host = L"serialctl-lifecycle-interactive-" + std::to_wstring(GetCurrentProcessId());
            std::atomic_bool sawPrompt{false};
            PlinkConnection login(host, 22, L"", L"", 80, 24);
            Require(login.Start([&](const Bytes&) { sawPrompt = true; }, {}, error), "interactive SSH starts with prompt");
            const auto promptDeadline = GetTickCount64() + 3000;
            while (!sawPrompt && GetTickCount64() < promptDeadline) Sleep(10);
            Require(sawPrompt && login.IsConnected() && !login.IsAuthenticated(), "prompt visible while login remains pending");
            Require(login.Send(Bytes{'f','i','x','t','u','r','e','\r'}, error), "send interactive username");
            Sleep(100);
            Require(!login.IsAuthenticated(), "username alone does not mark login complete");
            Require(login.Send(Bytes{'s','e','c','r','e','t','\r'}, error), "send interactive password");
            const auto loginDeadline = GetTickCount64() + 3000;
            while (!login.IsAuthenticated() && GetTickCount64() < loginDeadline) Sleep(10);
            Require(login.IsAuthenticated(), "only shell confirmation marks interactive login complete");
            login.Stop();
            HKEY key = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\SerialCtl\\TrustedHostKeys", 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
                RegDeleteValueW(key, (host + L":22").c_str());
                RegCloseKey(key);
            }
        }
        SetEnvironmentVariableW(L"SERIALCTL_SSH_READY", nullptr);
        DWORD handlesAfter = 0; GetProcessHandleCount(GetCurrentProcess(), &handlesAfter);
        const auto threadsAfter = Threads();
        std::cout << "resource_trace=" << nlohmann::json({{"cycles", resourceTrace}, {"afterCycles", afterCycles}, {"coldHandles", coldHandles}}).dump() << '\n';
        std::cout << "resources handles=" << handlesBefore << "->" << handlesAfter << " threads=" << threadsBefore << "->" << threadsAfter << '\n';
        Require(handlesAfter <= handlesBefore + 3 && threadsAfter <= threadsBefore + 1, "SSH handle/thread growth");
        std::sort(elapsed.begin(), elapsed.end());
        nlohmann::json evidence{{"samples", elapsed}, {"maxMs", elapsed.back()}, {"p50Ms", elapsed[elapsed.size()/2]},
            {"concurrentResizeCalls", concurrentResizeCalls}, {"resizeThroughStop", "PASS"},
            {"coldHandles", coldHandles}, {"handlesBefore", handlesBefore}, {"handlesAfter", handlesAfter}, {"threadsBefore", threadsBefore}, {"threadsAfter", threadsAfter},
            {"resourceTrace", resourceTrace},
            {"resizeStartup", resizeStartup}, {"startupDelayInjected", delayResizeStart},
            {"scope", "controlled child processes, no SSH server or UART hardware"}};
        std::cout << evidence.dump() << '\n';
        wchar_t directory[32768]{};
        if (GetEnvironmentVariableW(L"SERIALCTL_EVIDENCE_DIR", directory, 32768)) {
            const auto file = delayResizeStart ? L"ssh-lifecycle-delayed-start.json" : L"ssh-lifecycle.json";
            std::ofstream(std::filesystem::path(directory) / file) << evidence.dump(2);
        }
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
