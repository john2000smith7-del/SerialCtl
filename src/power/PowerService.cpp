#include "PowerService.h"
#include "OperationAuditLogger.h"
#include <wincrypt.h>
#include "Win32Helpers.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <locale>
#include <random>
#include <set>
#include <shlobj.h>
#include <sstream>
#include <stdexcept>
namespace serialctl {
namespace {
using Vi = unsigned long;
using Vs = long;
struct Visa {
    HMODULE dll = nullptr;
    Vs(WINAPI *openRM)(Vi *) = nullptr;
    Vs(WINAPI *find)(Vi, const char *, Vi *, Vi *, char *) = nullptr;
    Vs(WINAPI *next)(Vi, char *) = nullptr;
    Vs(WINAPI *open)(Vi, const char *, Vi, Vi, Vi *) = nullptr;
    Vs(WINAPI *close)(Vi) = nullptr;
    Vs(WINAPI *attr)(Vi, Vi, std::uint64_t) = nullptr;
    Vs(WINAPI *write)(Vi, const unsigned char *, Vi, Vi *) = nullptr;
    Vs(WINAPI *read)(Vi, unsigned char *, Vi, Vi *) = nullptr;
    Visa() {
        wchar_t sys[MAX_PATH]{};
        GetSystemDirectoryW(sys, MAX_PATH);
        dll = LoadLibraryW((std::wstring(sys) + L"\\visa64.dll").c_str());
        if (!dll)
            return;
#define VISA_PROC(member, name) member = reinterpret_cast<decltype(member)>(GetProcAddress(dll, name))
        VISA_PROC(openRM, "viOpenDefaultRM");
        VISA_PROC(find, "viFindRsrc");
        VISA_PROC(next, "viFindNext");
        VISA_PROC(open, "viOpen");
        VISA_PROC(close, "viClose");
        VISA_PROC(attr, "viSetAttribute");
        VISA_PROC(write, "viWrite");
        VISA_PROC(read, "viRead");
#undef VISA_PROC
        if (!openRM || !find || !next || !open || !close || !attr || !write || !read) {
            FreeLibrary(dll);
            dll = nullptr;
        }
    }
    ~Visa() {
        if (dll)
            FreeLibrary(dll);
    }
};
void Require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}
std::string Decimal(double value) {
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text.precision(12);
    text << value;
    return text.str();
}
std::string ScpiHexPreview(const std::string &bytes) {
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string hex;
    const auto limit = std::min<size_t>(bytes.size(), 64);
    for (size_t i = 0; i < limit; ++i) {
        if (i) hex.push_back(' ');
        auto ch = static_cast<unsigned char>(bytes[i]);
        hex.push_back(digits[ch >> 4]);
        hex.push_back(digits[ch & 15]);
    }
    if (bytes.size() > limit) hex += " ...";
    return hex;
}
Json ValidateChannels(const Json &command) {
    Require(command.contains("channels") && command["channels"].is_array() && !command["channels"].empty() &&
                command["channels"].size() <= 3,
            "Select channels 1..3");
    Json channels = command["channels"];
    std::set<int> unique;
    for (const auto &item : channels) {
        Require(item.is_number_integer() && item >= 1 && item <= 3, "Invalid channel");
        int channel = item.get<int>();
        Require(channel >= 1 && channel <= 3 && unique.insert(channel).second, "Invalid or duplicate channel");
    }
    return channels;
}
std::string Timestamp() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char text[40]{};
    sprintf_s(text, "%04u-%02u-%02u %02u:%02u:%02u.%03u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
              now.wSecond, now.wMilliseconds);
    return text;
}
std::string GeneratePairingCode() {
    static constexpr char kLetters[] = "ABCDEFGHJKLMNPQRSTUVWXYZ";
    static constexpr char kDigits[] = "23456789";
    static constexpr char kAlphaNum[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    std::random_device rd;
    std::mt19937 rng(rd() ^ static_cast<unsigned>(GetTickCount64()));
    std::string code(6, 'A');
    std::uniform_int_distribution<size_t> allDist(0, sizeof(kAlphaNum) - 2);
    for (char &ch : code) ch = kAlphaNum[allDist(rng)];
    std::uniform_int_distribution<size_t> posDist(0, code.size() - 1);
    const size_t letterPos = posDist(rng);
    size_t digitPos = posDist(rng);
    if (digitPos == letterPos) digitPos = (letterPos + 1) % code.size();
    code[letterPos] = kLetters[std::uniform_int_distribution<size_t>(0, sizeof(kLetters) - 2)(rng)];
    code[digitPos] = kDigits[std::uniform_int_distribution<size_t>(0, sizeof(kDigits) - 2)(rng)];
    return code;
}
} // namespace
struct PowerService::Transport {
    Visa visa;
    Vi rm = 0, device = 0;
    HANDLE serial = INVALID_HANDLE_VALUE;
    bool simulated = false;
#ifdef SERIALCTL_POWER_TESTING
    bool testFailOutputReadback = false;
    bool testFailOutputOffWrite = false;
    bool testFailRemoteWrite = false;
    std::string testFailQuery;
    int testZeroFailChannel = 0; // 1..3: fail verify_zero on this channel
    std::string testZeroFailField; // "output", "voltage", "current"
#endif
    std::function<void(const std::string &)> scpiLog;
    Json scpiTrace = Json::array();
    void RecordScpi(const char *direction, const std::string &command, const std::string &value = "",
                    std::uint64_t elapsedMs = 0) {
        Json row = {{"direction", direction}, {"command", command}};
        std::string line;
        if (direction[0] != 'T') {
            row["elapsedMs"] = elapsedMs;
            if (direction[0] == 'R') {
                row["bytes"] = value.size();
                row["hex"] = ScpiHexPreview(value);
                std::string printable = value.substr(0, 96);
                for (auto &ch : printable)
                    if (static_cast<unsigned char>(ch) < 32 || static_cast<unsigned char>(ch) > 126) ch = '.';
                line = "[SCPI RX] " + command + " -> " + printable + " (" + std::to_string(elapsedMs) + " ms)";
                row["reply"] = std::move(printable);
            } else {
                line = "[SCPI ERR] " + command + " : " + value + " (" + std::to_string(elapsedMs) + " ms)";
                row["error"] = value;
            }
        } else {
            line = "[SCPI TX] " + command;
        }
        if (scpiLog) scpiLog(line);
        scpiTrace.push_back(std::move(row));
        if (scpiTrace.size() > 128) scpiTrace.erase(scpiTrace.begin());
    }
    int failAfter = -1;
    Json simulation =
        Json::array({Json{{"voltage", 0.0}, {"current", 0.0}, {"output", false}},
                     Json{{"voltage", 0.0}, {"current", 0.0}, {"output", false}},
                     Json{{"voltage", 0.0}, {"current", 0.0}, {"output", false}}});
    int selected = 0;
    std::string mode = "independent";
    Json writes = Json::array();
    ~Transport() {
        if (device)
            visa.close(device);
        if (rm)
            visa.close(rm);
        if (serial != INVALID_HANDLE_VALUE)
            CloseHandle(serial);
    }
    void Write(std::string command, bool record = true) {
        if (record) RecordScpi("TX", command);
        if (simulated) {
            writes.push_back(command);
#ifdef SERIALCTL_POWER_TESTING
            if (testFailOutputOffWrite && command == "CHAN:OUTP OFF") {
                testFailOutputOffWrite = false;
                throw std::runtime_error("Simulated OFF write failure");
            }
            if (testFailRemoteWrite && command == "SYST:REM")
                throw std::runtime_error("Simulated remote-mode write failure");
#endif
            if (command == "OUTP:PAR ON")
                mode = "parallel";
            else if (command == "OUTP:SER ON")
                mode = "series";
            else if (command == "OUTP:TRAC ON")
                mode = "tracking";
            else if (command == "OUTP:PAR OFF" || command == "OUTP:SER OFF" || command == "OUTP:TRAC OFF")
                mode = "independent";
            else if (command.rfind("INST:NSEL ", 0) == 0)
                selected = std::stoi(command.substr(10)) - 1;
            else if (command.rfind("VOLT ", 0) == 0) {
                const double val = std::stod(command.substr(5));
                simulation[selected]["voltage"] = val;
                if (mode != "independent" && selected == 0)
                    simulation[1]["voltage"] = val;
            } else if (command.rfind("CURR ", 0) == 0) {
                const double val = std::stod(command.substr(5));
                simulation[selected]["current"] = val;
                if (mode != "independent" && selected == 0)
                    simulation[1]["current"] = val;
            } else if (command.rfind("CHAN:OUTP ", 0) == 0) {
                const bool on = command.substr(10) == "ON";
                simulation[selected]["output"] = on;
                if (mode != "independent" && selected < 2) {
                    simulation[0]["output"] = on;
                    simulation[1]["output"] = on;
                }
            }
            return;
        }
        command += "\n";
        DWORD count = 0;
        if (device) {
            Vi written = 0;
            Require(visa.write(device, reinterpret_cast<const unsigned char *>(command.data()),
                               static_cast<Vi>(command.size()), &written) >= 0 &&
                        written == command.size(),
                    "USB write failed");
        } else {
            Require(WriteFile(serial, command.data(), static_cast<DWORD>(command.size()), &count, nullptr) &&
                        count == command.size(),
                    "Serial write failed");
        }
    }
    std::string Query(const std::string &command) {
        const auto started = GetTickCount64();
        RecordScpi("TX", command);
        try {
            auto reply = QueryRaw(command);
            RecordScpi("RX", command, reply, GetTickCount64() - started);
            return reply;
        } catch (const std::exception &e) {
            RecordScpi("ERROR", command, e.what(), GetTickCount64() - started);
            throw std::runtime_error("SCPI query '" + command + "': " + e.what());
        }
    }
    std::string QueryRaw(std::string command) {
        if (simulated) {
#ifdef SERIALCTL_POWER_TESTING
            if (!testFailQuery.empty() && command == testFailQuery)
                throw std::runtime_error("Simulated SCPI query timeout");
            if (testFailOutputReadback && command == "CHAN:OUTP?") {
                testFailOutputReadback = false;
                throw std::runtime_error("Simulated output readback timeout");
            }
            if (testZeroFailChannel == selected + 1) {
                if (testZeroFailField == "output" && command == "CHAN:OUTP?")
                    return "1";
                if (testZeroFailField == "voltage" && command == "VOLT?")
                    return "5.0";
                if (testZeroFailField == "current" && command == "CURR?")
                    return "1.0";
            }
#endif
            if (failAfter == 0)
                throw std::runtime_error("Simulated communication timeout");
            if (failAfter > 0)
                --failAfter;
            if (command == "OUTP:PAR?")
                return mode == "parallel" ? "1" : "0";
            if (command == "OUTP:SER?")
                return mode == "series" ? "1" : "0";
            if (command == "OUTP:TRAC?")
                return mode == "tracking" ? "1" : "0";
            if (command == "SYST:ERR?")
                return "0,\"No error\"";
            if (command == "INST:NSEL?")
                return std::to_string(selected + 1);
            if (command == "*IDN?")
                return "ITECH,IT6332A,SIMULATION,1.0";
            if (command == "CHAN:OUTP?")
                return simulation[selected]["output"].get<bool>() ? "1" : "0";
            const bool enabled = simulation[selected]["output"].get<bool>();
            if (command == "VOLT?")
                return Decimal(simulation[selected]["voltage"].get<double>());
            if (command == "CURR?")
                return Decimal(simulation[selected]["current"].get<double>());
            if (command == "MEAS:VOLT?")
                return enabled ? Decimal(simulation[selected]["voltage"].get<double>()) : "0";
            if (command == "MEAS:CURR?")
                return "0";
            return "0";
        }
        if (serial != INVALID_HANDLE_VALUE)
            PurgeComm(serial, PURGE_RXCLEAR);
        Write(command, false);
        std::string result;
        auto end = GetTickCount64() + 2500;
        while (GetTickCount64() < end && result.size() < 4096) {
            unsigned char buffer[256]{};
            DWORD count = 0;
            bool endOfTransfer = false;
            if (device) {
                Vi got = 0;
                Vs status = visa.read(device, buffer, sizeof(buffer), &got);
                Require(status >= 0, "USB query timeout or read failure");
                count = got;
                endOfTransfer = status != 0x3FFF0006 && count > 0;
            } else {
                if (ReadFile(serial, buffer, sizeof(buffer), &count, nullptr) == FALSE) {
                    DWORD commErrors = 0;
                    COMSTAT stat{};
                    ClearCommError(serial, &commErrors, &stat);
                    throw std::runtime_error("Serial read failed (commErrors=" + std::to_string(commErrors) + ")");
                }
            }
            result.append(reinterpret_cast<char *>(buffer), count);
            const auto lf = result.find('\n');
            if (lf != std::string::npos || (device && endOfTransfer)) {
                if (lf != std::string::npos)
                    result.resize(lf);
                while (!result.empty() && (result.back() == '\r' || result.back() == '\n'))
                    result.pop_back();
                return result;
            }
        }
        std::string extra;
        if (serial != INVALID_HANDLE_VALUE) {
            DWORD commErrors = 0;
            COMSTAT stat{};
            if (ClearCommError(serial, &commErrors, &stat) && (commErrors != 0 || stat.cbInQue != 0))
                extra = "; commErrors=" + std::to_string(commErrors) + ", inQue=" + std::to_string(stat.cbInQue);
        }
        throw std::runtime_error("SCPI response timed out after 2500 ms (received " +
                                 std::to_string(result.size()) + " bytes; hex=" + ScpiHexPreview(result) + extra + ")");
    }
};
std::atomic<bool> PowerService::testEnabled_{false};
namespace {
std::mutex &PowerRegistryMutex() {
    static auto *m = new std::mutex();
    return *m;
}
std::set<PowerService *> &PowerRegistry() {
    static auto *s = new std::set<PowerService *>();
    return *s;
}
} // namespace

std::wstring PowerService::RecoveryFilePath() {
    return SessionLogger::DefaultLogDirectory() + L"\\power-recovery.json";
}

void PowerService::WriteRecoveryFile(const Json &channels) {
    const auto dir = SessionLogger::DefaultLogDirectory();
    if (dir.empty()) return;
    CreateDirectoryW(dir.c_str(), nullptr);
    const auto path = dir + L"\\power-recovery.json";
    Json marker = {{"unconfirmedPowerOff", true}, {"timestamp", Timestamp()}, {"channels", channels}};
    const std::string payload = marker.dump();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(file, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
        FlushFileBuffers(file);
        CloseHandle(file);
    }
}

void PowerService::SyncRecoveryFileAll() {
    std::lock_guard<std::mutex> lock(PowerRegistryMutex());
    unsigned unionMask = 0;
    for (PowerService *svc : PowerRegistry()) {
        if (!svc) continue;
        unionMask |= svc->liveHardwareOutputMask_.load(std::memory_order_relaxed);
    }
    if (unionMask == 0) {
        DeleteFileW(RecoveryFilePath().c_str());
        return;
    }
    Json channels = Json::array();
    for (int i = 0; i < 3; ++i) {
        if (unionMask & (1u << i)) channels.push_back(i + 1);
    }
    WriteRecoveryFile(channels);
}

void PowerService::ClearRecoveryFile() {
    SyncRecoveryFileAll();
}

void PowerService::SyncEmergencyFlagsLocked() {
    const bool connected = state_.value("connected", false);
    const bool taskRunning = state_.contains("task") && state_["task"].value("running", false);
    bool anyOn = false;
    unsigned activeMask = 0;
    if (state_.contains("channels") && state_["channels"].is_array()) {
        for (int i = 0; i < 3 && i < static_cast<int>(state_["channels"].size()); ++i) {
            const auto &out = state_["channels"][i]["output"];
            const bool active = out.is_boolean() ? out.get<bool>() : false;
            emergencyOutputActive_[i].store(active, std::memory_order_relaxed);
            if (active) {
                anyOn = true;
                activeMask |= (1u << i);
            }
        }
    }
    emergencyActionInFlight_.store(connected || !queue_.empty() || taskRunning || anyOn, std::memory_order_relaxed);
    if (transport_ && !transport_->simulated) {
        liveHardwareOutputMask_.store(activeMask, std::memory_order_relaxed);
        if (activeMask != activeRecoveryMask_) {
            if (activeMask != 0 || !state_.value("unconfirmedPowerOff", false)) {
                SyncRecoveryFileAll();
            }
            activeRecoveryMask_ = activeMask;
        }
    } else {
        liveHardwareOutputMask_.store(0, std::memory_order_relaxed);
    }
}

void PowerService::MarkEmergencyRecoveryNeededAll() {
    std::unique_lock<std::mutex> lock(PowerRegistryMutex(), std::try_to_lock);
    if (!lock.owns_lock()) return;
    bool needed = false;
    Json channels = Json::array();
    bool seen[3]{};
    for (PowerService *svc : PowerRegistry()) {
        if (!svc) continue;
        if (svc->emergencyActionInFlight_.load(std::memory_order_relaxed)) needed = true;
        for (int i = 0; i < 3; ++i) {
            if (svc->emergencyOutputActive_[i].load(std::memory_order_relaxed)) {
                needed = true;
                if (!seen[i]) {
                    seen[i] = true;
                    channels.push_back(i + 1);
                }
            }
        }
    }
    if (!needed) return;
    WriteRecoveryFile(channels);
}

bool PowerService::LockPending() const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex &>(mutex_));
    return lockRequested_;
}
bool PowerService::AuthorizeTest(const std::wstring& password) {
    if(password.size()>128)return false;
    const BYTE expected[32]={0x8e,0xf3,0x61,0x9e,0x00,0x68,0x8b,0x1d,0x9b,0x05,0xc8,0x89,0xe1,0xab,0x38,0x7e,0xb1,0xfd,0xa8,0x70,0xd8,0xe7,0x10,0x83,0x1e,0x0b,0xdd,0x5f,0xa4,0x9d,0xcc,0xc1};
    HCRYPTPROV provider=0;HCRYPTHASH hash=0;
    std::wstring material=L"SerialCtl.Test.V1:"+password;
    BYTE result[32]{};DWORD size=sizeof(result);
    bool ok=CryptAcquireContextW(&provider,nullptr,nullptr,PROV_RSA_AES,CRYPT_VERIFYCONTEXT) &&
        CryptCreateHash(provider,CALG_SHA_256,0,0,&hash) &&
        CryptHashData(hash,reinterpret_cast<const BYTE*>(material.data()),static_cast<DWORD>(material.size()*sizeof(wchar_t)),0) &&
        CryptGetHashParam(hash,HP_HASHVAL,result,&size,0);
    if(hash)CryptDestroyHash(hash);if(provider)CryptReleaseContext(provider,0);
    SecureZeroMemory(material.data(),material.size()*sizeof(wchar_t));
    unsigned difference=0;for(unsigned i=0;i<32;++i)difference|=result[i]^expected[i];
    SecureZeroMemory(result,sizeof(result));
    std::lock_guard<std::mutex> lock(mutex_);
    if(ok && !difference && !lockRequested_ && !stopping_) {testEnabled_=true;return true;}return false;
}
void PowerService::DisableTest() {
    testEnabled_=false;++recoveryCancelEpoch_;
    std::lock_guard<std::mutex> lock(mutex_);
    if (boardSmokeCancel_) *boardSmokeCancel_ = true;
    CancelKeywordCycle(L"电源 Test 已锁定");
    for(const auto& item:queue_)actions_[item.id]["state"]="canceled";
    queue_.clear();lockRequested_=true;wake_.notify_all();
}
bool PowerService::VisaAvailable() {
    if (!ConnectionAvailable()) return false;
    Visa visa;
    return visa.dll != nullptr;
}
Json PowerService::UsbResources() {
    Json resources = Json::array();
    if (!ConnectionAvailable()) return resources;
    Visa visa;
    if (!visa.dll)
        return resources;
    Vi rm = 0, list = 0, count = 0;
    char name[512]{};
    if (visa.openRM(&rm) < 0)
        return resources;
    if (visa.find(rm, "USB?*INSTR", &list, &count, name) >= 0) {
        for (Vi i = 0; i < std::min<Vi>(count, 64); ++i) {
            if (i && visa.next(list, name) < 0)
                break;
            resources.push_back(name);
        }
        visa.close(list);
    }
    visa.close(rm);
    return resources;
}
PowerService::PowerService() {
    state_ = {{"id", "power-1"},           {"connected", false},          {"connectionLost", false},
              {"model", "IT6332A"},        {"simulation", false},       {"mode", "independent"},
              {"records", Json::array()},  {"channels", Json::array()}, {"task", {{"running", false}}}};
    for (int i = 1; i <= 3; ++i)
        state_["channels"].push_back({{"channel", i},
                                      {"maxVoltage", i == 3 ? 5 : 30},
                                      {"maxCurrent", i == 3 ? 3 : 6},
                                      {"paramsConfirmed", false},
                                      {"setVoltage", nullptr},
                                      {"setCurrent", nullptr},
                                      {"voltage", nullptr},
                                      {"current", nullptr},
                                      {"power", nullptr},
                                      {"output", nullptr},
                                      {"timestamp", nullptr}});
    bool isFirstInstance = false;
    {
        std::lock_guard<std::mutex> lock(PowerRegistryMutex());
        isFirstInstance = PowerRegistry().empty();
        PowerRegistry().insert(this);
    }
    if (isFirstInstance) {
        std::ifstream recovery(std::filesystem::path(RecoveryFilePath()), std::ios::binary);
        if (recovery) {
            try {
                Json marker = Json::parse(recovery);
                if (marker.is_object() && marker.value("unconfirmedPowerOff", false)) {
                    state_["unconfirmedPowerOff"] = true;
                    if (marker.contains("channels") && marker["channels"].is_array())
                        state_["unconfirmedPowerOffChannels"] = marker["channels"];
                    state_["error"] = u8"上次运行异常退出时电源仍处于活动状态，请核查硬件输出状态";
                }
            } catch (...) {
            }
        }
    }
    thread_ = std::thread(&PowerService::Run, this);
}
PowerService::~PowerService() {
    Shutdown();
    std::lock_guard<std::mutex> lock(PowerRegistryMutex());
    PowerRegistry().erase(this);
}
Json PowerService::State() {
    std::lock_guard<std::mutex> lock(mutex_);
    Json result = state_;
    if (result.contains("task") && result["task"].value("running", false) &&
        result["task"].value("type", std::string()) == "recover") {
        const auto due = result["task"].value("notBeforeOn", std::uint64_t(0));
        const auto now = GetTickCount64();
        result["task"]["remainingMs"] = now < due ? due - now : 0;
    }
    return result;
}
Json PowerService::Action(const std::string &id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = actions_.find(id);
    if (it == actions_.end()) return {{"error", "Action expired or not found"}};
    Json result = it->second;
    if (result.value("state", std::string()) == "running" && result.value("phase", std::string()) == "off_wait") {
        const auto due = result.value("notBeforeOn", std::uint64_t(0));
        const auto now = GetTickCount64();
        result["remainingMs"] = now < due ? due - now : 0;
    }
    return result;
}
void PowerService::CancelRemotePending(const std::string &source) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &entry : actions_) {
        auto &action = entry.second;
        if (action["state"] == "queued" && action["command"].value("source", std::string()) == source)
            action["state"] = "canceled";
    }
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const auto &job) {
        return job.command.value("source", std::string()) == source;
    }), queue_.end());
}
void PowerService::CancelKeywordCycle(const wchar_t *reason) {
    if (auto cycle = keywordCycle_.lock()) cycle->Cancel(reason);
}

bool PowerService::ReserveBoardSmoke(const std::string& owner, const std::string& connectionId,
                                     int channel, std::atomic_bool& cancel) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto task = state_.value("task", Json::object());
    if (owner.empty() || channel < 1 || channel > 3 || cancel || stopping_ || !ConnectionAvailable() ||
        !boardSmokeOwner_.empty() || !state_.value("connected", false) ||
        state_.value("connectionId", std::string()) != connectionId ||
        state_.value("mode", std::string()) != "independent" || state_.value("readbackStale", false) ||
        (task.is_object() && task.value("running", false)) ||
        std::any_of(actions_.begin(), actions_.end(), [](const auto& entry) {
            const auto state = entry.second.value("state", std::string());
            return state == "queued" || state == "running";
        }))
        return false;
    const auto& selected = state_.at("channels").at(channel - 1);
    if (!selected.value("paramsConfirmed", false)) return false;
    const auto& output = selected.at("output");
    if (!output.is_boolean() || output.get<bool>()) return false;
    boardSmokeOwner_ = owner;
    boardSmokeCancel_ = &cancel;
    return true;
}

void PowerService::ReleaseBoardSmoke(const std::string& owner) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (boardSmokeOwner_ == owner) {
        boardSmokeOwner_.clear();
        boardSmokeCancel_ = nullptr;
    }
}

Json PowerService::Submit(const Json &command, const std::string &connectionId, const std::string &expectedMode,
                          std::shared_ptr<PowerCycleObserver> cycle, const std::string& boardSmokeOwner) {
    try {
        const std::string type = command.at("type").get<std::string>();
        Require(!cycle || (type == "task" && connectionId.empty()), "Keyword rules require a local power cycle");
        if (!ConnectionAvailable()) {
#ifdef SERIALCTL_POWER_TESTING
            // Only controlled test targets may exercise the in-memory backend
            // and its actions. Production rejects before queueing any operation.
            if (type == "connect" && command.value("backend", std::string()) != "simulation")
#endif
                return {{"error", ConnectionUnavailableMessage()}, {"code", "FEATURE_NOT_AVAILABLE"}};
        }
        if (type == "connect") {
            const auto backend = command.value("backend", std::string());
            bool allowed = backend == "usb" || backend == "serial";
#ifdef SERIALCTL_POWER_TESTING
            allowed = allowed || backend == "simulation";
#endif
            Require(allowed, "Unsupported production power transport");
        }
        Require(type == "connect" || type == "disconnect" || type == "recover" || type == "output" ||
                    type == "parameters" || type == "task" || type == "stop" || type == "mode" || type == "batch" ||
                    type == "clear" || type == "interval",
                "Unknown power action");
        if (type == "output" || type == "parameters" || type == "task" || type == "recover") {
            auto channels = ValidateChannels(command);
            if (type == "output")
                Require(command.at("enabled").is_boolean(), "Invalid output state");
            if (type == "parameters")
                for (const auto &c : channels) {
                    Require(command.at("voltage").is_number() && command.at("current").is_number(),
                            "Invalid voltage or current");
                    double v = command.at("voltage"), a = command.at("current");
                    int n = c.get<int>();
                    Require(std::isfinite(v) && std::isfinite(a) && v >= 0 && a >= 0 && v <= (n == 3 ? 5 : 30) &&
                                a <= (n == 3 ? 3 : 6),
                            "Voltage or current outside channel range");
                }
            if (type == "task") {
                Require(command.at("onMs").is_number_integer() && command.at("offMs").is_number_integer() &&
                            command.at("count").is_number_integer(),
                        "Invalid timing/count type");
                Require(command.at("onMs") >= 100 && command.at("onMs") <= 604800000 && command.at("offMs") >= 100 &&
                            command.at("offMs") <= 604800000 && command.at("count") >= 1 &&
                            command.at("count") <= 1000000,
                        "Invalid task timings/count");
            }
        }
        auto bounded = [&](const char *key, double low, double high) {
            Require(command.at(key).is_number(), "Expected numeric value");
            double n = command.at(key);
            Require(std::isfinite(n) && n >= low && n <= high, "Value outside range");
        };
        if (type == "mode")
            Require(command.at("mode") == "independent" || command.at("mode") == "parallel" ||
                        command.at("mode") == "series" || command.at("mode") == "tracking",
                    "Unknown channel mode");
        if (type == "batch") {
            const auto src = command.value("source", std::string("local"));
            const bool localGui = connectionId.empty() && (src == "local" || src == "gui");
            Require(localGui, "Batch parameter updates require local GUI");
            Require(command.at("settings").is_array() && !command["settings"].empty() &&
                        command["settings"].size() <= 3,
                    "Invalid parameter batch");
            std::set<int> ids;
            for (const auto &item : command["settings"]) {
                auto channels = ValidateChannels(item);
                Require(item.at("voltage").is_number() && item.at("current").is_number(), "Invalid parameters");
                double v = item["voltage"], a = item["current"];
                auto mode = command.value("mode", std::string("independent"));
                bool group = channels == Json::array({1, 2}) && mode != "independent";
                for (const auto &ch : channels) {
                    int n = ch;
                    Require(ids.insert(n).second, "Duplicate parameter channel");
                    Require(std::isfinite(v) && std::isfinite(a) && v >= 0 && a >= 0 &&
                                v <= (group && mode == "series" ? 60
                                      : n == 3                  ? 5
                                                                : 30) &&
                                a <= (group && mode == "parallel" ? 12
                                      : n == 3                    ? 3
                                                                  : 6),
                            "Parameter outside range");
                }
            }
        }
        if (type == "interval")
            bounded("milliseconds", 1000, 10000);
        std::lock_guard<std::mutex> lock(mutex_);
        Require(!stopping_, "Power service is shutting down");
        const bool emergency = type == "stop" || type == "disconnect" ||
            (type == "output" && !command.at("enabled").get<bool>());
        if (!boardSmokeOwner.empty()) {
            Require(boardSmokeOwner == boardSmokeOwner_, "Board smoke power reservation was released");
            Require(emergency || (boardSmokeCancel_ && !*boardSmokeCancel_), "Board smoke test was stopped");
        } else if (boardSmokeCancel_) {
            Require(emergency, u8"电源通道正在进行板卡测试");
            *boardSmokeCancel_ = true;
        }
        if (!connectionId.empty()) {
            Require(state_.value("connected", false) && state_.value("connectionId", std::string()) == connectionId,
                    u8"远端电源连接已变化");
            Require(type == "stop" || state_.value("mode", std::string()) == expectedMode,
                    u8"远端工作模式已变化，操作未执行");
        }
#ifndef SERIALCTL_POWER_TESTING
        Require(ConnectionAvailable(),ConnectionUnavailableMessage());
#endif
        if (command.contains("requestId")) {
            Require(command["requestId"].is_string() && command["requestId"].get<std::string>().size() <= 128,
                    "Invalid request ID");
            for (const auto &action : actions_)
                if (action.second.value("requestId", std::string()) == command["requestId"].get<std::string>()) {
                    Require(action.second["command"] == command, "Request ID reused with different parameters");
                    return action.second;
                }
        }
        // Validated safety commands have nine possible scopes: stop,
        // disconnect, and the seven nonempty OFF channel sets. Keep at most
        // one pending command per scope, reserving bounded capacity beyond the
        // 128 ordinary slots even when none of that backlog can be canceled.
        const auto safetyScope = [](const Json &item) {
            const auto t = item.at("type").get<std::string>();
            if (t == "stop") return 1;
            if (t == "disconnect") return 2;
            if (t != "output" || item.at("enabled").get<bool>()) return 0;
            int mask = 0;
            for (const auto &channel : item.at("channels"))
                mask |= 1 << (channel.get<int>() - 1);
            return 2 + mask;
        };
        const int scope = safetyScope(command);
        const bool priority = scope != 0;
        Require(priority || queue_.size() < 128, "Power command queue full");
        if (cycle) {
            const auto current = keywordCycle_.lock();
            Require(!current || !current->Healthy(), "A keyword test is already active");
        }
        std::string id = "power-action-" + std::to_string(next_++);
        Json action = {{"id", id},
                       {"state", "queued"},
                       {"command", command},
                       {"requestId", command.value("requestId", std::string())}};
        actions_[id] = action;
        // Invalidate in-flight recovery at acceptance, even while the worker is
        // waiting for a device readback. A queued Stop must not wait for ON.
        if (priority || type == "connect" || type == "mode") ++recoveryCancelEpoch_;
        if (priority) CancelKeywordCycle(L"电源测试已停止或断开");
        if (cycle) keywordCycle_ = cycle;
        auto queued = command;
        if (!boardSmokeOwner.empty() && !emergency) queued["_boardSmokeOwner"] = boardSmokeOwner;
        if (!connectionId.empty()) {
            queued["_connectionId"] = connectionId;
            if (type != "stop") queued["_connectionMode"] = expectedMode;
        }
        if (type == "recover") queued["_recoveryEpoch"] = recoveryCancelEpoch_.load();
        if (priority) {
            for (auto it = queue_.begin(); it != queue_.end();) {
                const auto t = it->command.value("type", std::string());
                if (t == "task" || t == "sequence" || t == "schedule" || t == "recover" ||
                    (t == "output" && it->command.value("enabled", false)) || safetyScope(it->command) == scope) {
                    actions_[it->id]["state"] = "canceled";
                    it = queue_.erase(it);
                } else
                    ++it;
            }
            queue_.push_front({id, std::move(queued), {}});
        } else
            queue_.push_back({id, std::move(queued), std::move(cycle)});
        SyncEmergencyFlagsLocked();
        while (actions_.size() > 256) {
            // Evict the oldest finished action (lowest numeric id). Map key order is
            // lexicographic ("power-action-10" < "power-action-9"), so it cannot be
            // used as age; queued/running actions are never evicted.
            const auto sequence = [](const std::string &key) {
                const auto digits = key.find_last_not_of("0123456789");
                return digits + 1 < key.size() ? std::stoull(key.substr(digits + 1)) : std::uint64_t(0);
            };
            auto oldest = actions_.end();
            for (auto it = actions_.begin(); it != actions_.end(); ++it) {
                if (it->second["state"] == "queued" || it->second["state"] == "running")
                    continue;
                if (oldest == actions_.end() || sequence(it->first) < sequence(oldest->first))
                    oldest = it;
            }
            if (oldest == actions_.end())
                break;
            actions_.erase(oldest);
        }
        wake_.notify_one();
        return action;
    } catch (const std::exception &e) {
        return {{"error", e.what()}};
    }
}
void PowerService::Command(const std::string &command) {
#ifndef SERIALCTL_POWER_TESTING
    Require(ConnectionAvailable(),ConnectionUnavailableMessage());
#endif
    Require(transport_ != nullptr, "Power supply disconnected");
    try {
        transport_->Write(command);
    } catch (const std::exception &e) {
        throw std::runtime_error("SCPI command '" + command + "': " + e.what());
    }
}
std::string PowerService::Query(const std::string &command) {
#ifndef SERIALCTL_POWER_TESTING
    Require(ConnectionAvailable(),ConnectionUnavailableMessage());
#endif
    Require(transport_ != nullptr, "Power supply disconnected");
    return transport_->Query(command);
}
double PowerService::Number(const std::string &command) {
    std::string value = Query(command);
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    double number = 0;
    input >> number;
    if (input.fail() || !std::isfinite(number))
        throw std::runtime_error("Invalid numeric SCPI response to '" + command + "'; hex=" + ScpiHexPreview(value));
    input >> std::ws;
    if (!input.eof())
        throw std::runtime_error("Unexpected SCPI response to '" + command + "'; hex=" + ScpiHexPreview(value));
    return number;
}
void PowerService::Select(int channel) {
    Command("INST:NSEL " + std::to_string(channel));
    Require(Number("INST:NSEL?") == channel, "Channel selection readback differs");
}
void PowerService::Outputs(const Json &channels, bool enabled, Json &result) {
    if (enabled)
        ReadMode();
    auto mode = State().value("mode", std::string("independent"));
    if (mode == "series" || mode == "parallel" || mode == "tracking") {
        bool one = std::find(channels.begin(), channels.end(), Json(1)) != channels.end();
        bool two = std::find(channels.begin(), channels.end(), Json(2)) != channels.end();
        Require(one == two, "Select both CH1 and CH2 in combined mode");
    }
    result = Json::array();
    bool failed = false;
    for (const auto &c : channels) {
        int channel = c.get<int>();
        Json item = {{"channel", channel}, {"state", "skipped"}};
        if (!failed || !enabled) {
            bool readbackFailed = false;
            try {
                if (failed) {
                    Select(channel);
                    const double rb = Number("CHAN:OUTP?");
                    if (rb == 0) {
                        item["state"] = "confirmed";
                        item["output"] = false;
                        std::lock_guard<std::mutex> lock(mutex_);
                        state_["channels"][channel - 1]["output"] = false;
                    } else if (rb == 1) {
                        Command("CHAN:OUTP OFF");
                        const double rbAfter = Number("CHAN:OUTP?");
                        if (rbAfter == 0) {
                            item["state"] = "confirmed";
                            item["output"] = false;
                            std::lock_guard<std::mutex> lock(mutex_);
                            state_["channels"][channel - 1]["output"] = false;
                        } else {
                            item["state"] = "unknown";
                            item["error"] = "OFF readback unconfirmed after prior failure";
                            std::lock_guard<std::mutex> lock(mutex_);
                            state_["channels"][channel - 1]["output"] = nullptr;
                        }
                    } else {
                        item["state"] = "unknown";
                        item["error"] = "Invalid channel output readback";
                        std::lock_guard<std::mutex> lock(mutex_);
                        state_["channels"][channel - 1]["output"] = nullptr;
                    }
                    result.push_back(item);
                    continue;
                }
                Select(channel);
                bool cachedUnknown = false;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    cachedUnknown = state_["channels"][channel - 1]["output"].is_null();
                }
                if (cachedUnknown) {
                    const double pre = Number("CHAN:OUTP?");
                    Require(pre == 0 || pre == 1, "Invalid channel output readback");
                    const bool preOn = pre == 1;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        state_["channels"][channel - 1]["output"] = preOn;
                    }
                    if (preOn == enabled) {
                        item["state"] = "confirmed";
                        item["output"] = preOn;
                        result.push_back(item);
                        continue;
                    }
                }
                if (enabled && task_.is_object() && task_.value("type",std::string()) == "recover") {
#ifdef SERIALCTL_POWER_TESTING
                    {
                        std::unique_lock<std::mutex> lock(mutex_);
                        if (testPauseRecoveryOn_) {
                            testRecoveryAtOn_ = true; wake_.notify_all();
                            wake_.wait(lock,[this] {return stopping_ || !testPauseRecoveryOn_;});
                        }
                    }
#endif
                    if (taskRecoveryEpoch_ != recoveryCancelEpoch_.load()) {
                        result.push_back({{"channel",channel},{"state","canceled"}});
                        return;
                    }
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (taskRecoveryEpoch_ != recoveryCancelEpoch_.load()) {
                        result.push_back({{"channel",channel},{"state","canceled"}});
                        return;
                    }
                    actions_[task_.at("actionId").get<std::string>()]["onStartedAt"] = GetTickCount64();
                }
                if(enabled && task_.is_object() && task_.value("type",std::string())=="recover" &&
                    taskRecoveryEpoch_ != recoveryCancelEpoch_.load()) return;
                Command(enabled ? "CHAN:OUTP ON" : "CHAN:OUTP OFF");
                readbackFailed = true;
                const double readback = Number("CHAN:OUTP?");
                Require(readback == 0 || readback == 1, "Invalid channel output readback");
                const bool confirmed = readback == 1;
                Require(confirmed == enabled, "Output readback differs");
                item["state"] = "confirmed";
                item["output"] = confirmed;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    state_["channels"][channel - 1]["output"] = confirmed;
                }
            } catch (const std::exception &e) {
                failed = true;
                item["state"] = "unknown";
                item["error"] = e.what();
                if (!enabled && !readbackFailed) {
                    // Write itself failed; read back first to confirm before retrying OFF.
                    try {
                        Select(channel);
                        const double rb = Number("CHAN:OUTP?");
                        if (rb == 1) {
                            Command("CHAN:OUTP OFF");
                            item["shutdownAttempt"] = "written-unconfirmed";
                        } else if (rb == 0) {
                            item["shutdownAttempt"] = "confirmed-off";
                        } else {
                            item["shutdownAttempt"] = "unknown-readback";
                        }
                    } catch (...) {
                        item["shutdownAttempt"] = "failed";
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    state_["channels"][channel - 1]["output"] = nullptr;
                }
            }
        }
        result.push_back(item);
    }
    log_.WriteStatus(
        MultiByteToWide(reinterpret_cast<const std::uint8_t *>(result.dump().data()), result.dump().size(), CP_UTF8));
    if (failed && enabled) {
        for (auto &item : result) {
            int channel = item["channel"];
            try {
                Select(channel);
                const double rb = Number("CHAN:OUTP?");
                if (rb == 1) {
                    Command("CHAN:OUTP OFF");
                    item["shutdownAttempt"] = "written-unconfirmed";
                } else if (rb == 0) {
                    item["shutdownAttempt"] = "confirmed-off";
                } else {
                    item["shutdownAttempt"] = "unknown-readback";
                }
            } catch (...) {
                item["shutdownAttempt"] = "failed";
            }
            std::lock_guard<std::mutex> lock(mutex_);
            state_["channels"][channel - 1]["output"] = nullptr;
        }
    }
    if (failed)
        throw std::runtime_error("Output operation incomplete; inspect per-channel result");
}
void PowerService::StopTask(Json *offResults, bool finished, bool preserveOutputs) {
    auto cycle = std::move(activeCycle_);
    cyclePaused_ = false;
    cyclePausedRemaining_ = 0;
    if (cycle && !finished) cycle->Cancel(L"电源测试已停止");
    if (owned_.empty())
        return;
    Json channels = owned_;
    Json completed = task_;
    if (completed.is_object() && completed.value("type", std::string()) == "recover") {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto id = completed.value("actionId", std::string());
        if (actions_.count(id) && actions_[id].value("state", std::string()) == "running") {
            actions_[id]["state"] = "canceled";
            actions_[id]["error"] = "Recovery stopped; no further automatic ON will be submitted";
        }
    }
    task_ = Json();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (completed.is_object())
            state_["task"] = completed;
        state_["task"]["running"] = false;
        state_["task"]["paused"] = false;
    }
    if (!preserveOutputs) {
        try {
            if (transport_) {
                Json result;
                Outputs(channels, false, offResults ? *offResults : result);
            }
        } catch (...) {
            if (cycle) cycle->Cancel(L"电源掉电未确认，测试已停止");
            throw;
        }
    }
    if (cycle && finished) cycle->Finish();
    owned_ = Json::array();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_["ownedChannels"] = owned_;
    }
}
void PowerService::Disconnect(bool preserveOutputs, Json *action, bool manualDisconnect) {
    Json targetOffChannels = owned_;
    Json offResults = Json::array();
    bool stopFailed = false;
    std::string stopError;
    bool wasConnected = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        wasConnected = state_.value("connected", false);
    }
    if (preserveOutputs) {
        if (activeCycle_) activeCycle_->Cancel(L"电源连接已断开");
        activeCycle_.reset();
        owned_ = Json::array();
        task_ = Json();
        const auto disconnectId = action ? action->at("id").get<std::string>() : std::string();
        std::lock_guard<std::mutex> lock(mutex_);
        state_["task"] = {{"running", false}};
        state_["ownedChannels"] = owned_;
        // The disconnect receipt stays running until Execute publishes the result.
        for (auto &entry : actions_) {
            if (entry.first != disconnectId && entry.second.value("state", std::string()) == "running")
                entry.second["state"] = "canceled";
        }
    } else {
        try {
            StopTask(&offResults);
            if ((manualDisconnect || stopping_) && transport_) {
                Json activeManual = Json::array();
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    const auto &channels = state_["channels"];
                    const auto mode = state_.value("mode", std::string("independent"));
                    for (int i = 0; i < 3 && i < static_cast<int>(channels.size()); ++i) {
                        const int ch = i + 1;
                        const bool alreadyOwned = std::any_of(targetOffChannels.begin(), targetOffChannels.end(),
                                                              [ch](const Json &c) { return c.is_number_integer() && c.get<int>() == ch; });
                        if (!alreadyOwned && channels[i].value("output", Json()).is_boolean() &&
                            channels[i]["output"].get<bool>()) {
                            activeManual.push_back(ch);
                            targetOffChannels.push_back(ch);
                        }
                    }
                    if (mode != "independent") {
                        const bool has1 = std::find(activeManual.begin(), activeManual.end(), Json(1)) != activeManual.end();
                        const bool has2 = std::find(activeManual.begin(), activeManual.end(), Json(2)) != activeManual.end();
                        if (has1 != has2) {
                            const int missing = has1 ? 2 : 1;
                            activeManual.push_back(missing);
                            targetOffChannels.push_back(missing);
                        }
                    }
                }
                if (!activeManual.empty()) {
                    Json manualOffResults = Json::array();
                    Outputs(activeManual, false, manualOffResults);
                    for (auto &item : manualOffResults) offResults.push_back(std::move(item));
                }
            }
        } catch (const std::exception &e) {
            stopFailed = true;
            stopError = e.what();
            std::lock_guard<std::mutex> lock(mutex_);
            state_["error"] = e.what();
        }
    }
    if (manualDisconnect && transport_) {
        try {
            transport_->Write("SYST:BEEP");
        } catch (...) {
        }
    }
#ifdef SERIALCTL_POWER_TESTING
    if (transport_ && transport_->simulated) {
        std::lock_guard<std::mutex> lock(mutex_);
        state_["testWrites"] = transport_->writes;
    }
#endif
    transport_.reset();
    if (!stopping_) SetThreadExecutionState(ES_CONTINUOUS);
    log_.Stop();
    measurements_.Stop();
    std::lock_guard<std::mutex> lock(mutex_);
    const bool unexpectedLoss = !manualDisconnect && wasConnected && !stopping_;
    state_["connected"] = false;
    state_.erase("port");
    state_["connectionLost"] = unexpectedLoss;
    state_.erase("pollRetryCount");
    if (manualDisconnect)
        state_["disconnectReason"] = "manual";
    else if (unexpectedLoss)
        state_["disconnectReason"] = "lost";
    state_.erase("connectionId");
    state_.erase("pairingCode");
    state_["task"]["running"] = false;
    task_ = Json();
    owned_ = Json::array();
    state_["ownedChannels"] = owned_;
    state_["readbackStale"] = !unexpectedLoss && preserveOutputs &&
        std::any_of(state_["channels"].begin(), state_["channels"].end(),
                    [](const Json &channel) { return channel["output"].is_boolean(); });

    Json unconfirmed = Json::array();
    if (stopFailed) {
        for (const auto &channel : targetOffChannels) {
            const auto confirmed = std::any_of(offResults.begin(), offResults.end(), [&](const Json &result) {
                return result["channel"] == channel && result["state"] == "confirmed";
            });
            if (!confirmed) unconfirmed.push_back(channel);
        }
        state_["unconfirmedPowerOff"] = true;
        state_["unconfirmedPowerOffChannels"] = unconfirmed;
    } else if (unexpectedLoss) {
        state_["unconfirmedPowerOff"] = true;
    }

    if (action) {
        (*action)["transportDisconnected"] = true;
        (*action)["offResults"] = std::move(offResults);
        if (preserveOutputs) {
            (*action)["offConfirmation"] = "preserved";
            (*action)["state"] = "completed";
        } else if (stopFailed) {
            (*action)["offConfirmation"] = "failed";
            (*action)["state"] = "failed";
            (*action)["error"] = stopError;
            (*action)["unconfirmedChannels"] = unconfirmed;
        } else {
            (*action)["offConfirmation"] = targetOffChannels.empty() ? "not_required" : "confirmed";
            (*action)["state"] = "completed";
        }
    }

    for (auto &channel : state_["channels"])
        channel["paramsConfirmed"] = false;

    if (preserveOutputs && !unexpectedLoss) {
        SyncEmergencyFlagsLocked();
        return;
    }
    for (auto &channel : state_["channels"]) {
        channel["output"] = nullptr;
        channel["voltage"] = nullptr;
        channel["current"] = nullptr;
        channel["power"] = nullptr;
        channel.erase("protection");
    }
    SyncEmergencyFlagsLocked();
    if (!stopFailed && !unexpectedLoss && !state_.value("unconfirmedPowerOff", false)) {
        ClearRecoveryFile();
        activeRecoveryMask_ = 0;
    }
}
void PowerService::Execute(const std::string &id, const Json &command,
                           const std::shared_ptr<PowerCycleObserver> &cycle) {
    Json action;
    bool communication = false;
    std::string connectStage;
    std::unique_ptr<Transport> connectingTransport;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (actions_[id]["state"] == "canceled") return;
        if (command.contains("_boardSmokeOwner") &&
            (command["_boardSmokeOwner"] != boardSmokeOwner_ || !boardSmokeCancel_ || *boardSmokeCancel_)) {
            actions_[id]["state"] = "canceled";
            return;
        }
        if (command.contains("_connectionId") &&
            (!state_.value("connected", false) || state_.value("connectionId", std::string()) != command["_connectionId"])) {
            actions_[id]["state"] = "canceled";
            return;
        }
        if (command.contains("_connectionMode") && state_.value("mode", std::string()) != command["_connectionMode"]) {
            actions_[id]["state"] = "failed";
            actions_[id]["error"] = u8"远端工作模式已变化，操作未执行";
            return;
        }
        actions_[id]["state"] = "running";
        action = actions_[id];
    }
    try {
        std::string type = command["type"];
        if (type == "connect") {
            connectStage = "open_transport";
            Require(!transport_, "Already connected");
            {
                std::lock_guard<std::mutex> lock(mutex_);
                state_["connectionLost"] = false;
                state_.erase("disconnectReason");
                for (auto &ch : state_["channels"])
                    ch["paramsConfirmed"] = false;
            }
            connectingTransport = std::make_unique<Transport>();
            auto *transport = connectingTransport.get();
            std::string backend = command.at("backend");
            if (backend == "simulation") {
                transport->simulated = true;
                transport->failAfter = command.value("testFailAfterReads", -1);
#ifdef SERIALCTL_POWER_TESTING
                transport->testFailQuery = command.value("testFailQuery", std::string());
                transport->testFailRemoteWrite = command.value("testFailRemoteWrite", false);
                transport->testZeroFailChannel = command.value("testZeroFailChannel", 0);
                transport->testZeroFailField = command.value("testZeroFailField", std::string());
                if (command.contains("testInitialMode") && command["testInitialMode"].is_string())
                    transport->mode = command["testInitialMode"].get<std::string>();
                if (command.contains("testInitialChannels") && command["testInitialChannels"].is_array()) {
                    for (size_t i = 0; i < 3 && i < command["testInitialChannels"].size(); ++i) {
                        const auto &src = command["testInitialChannels"][i];
                        if (src.contains("voltage")) transport->simulation[i]["voltage"] = src["voltage"];
                        if (src.contains("current")) transport->simulation[i]["current"] = src["current"];
                        if (src.contains("output")) transport->simulation[i]["output"] = src["output"];
                    }
                }
#endif
            } else if (backend == "usb") {
                throw std::runtime_error("USB power connection is disabled; use RS232 serial or remote");
            } else if (backend == "serial") {
                std::wstring port = MultiByteToWide(
                    reinterpret_cast<const std::uint8_t *>(command.at("port").get_ref<const std::string &>().data()),
                    command.at("port").get_ref<const std::string &>().size(), CP_UTF8);
                Require(port.rfind(L"COM", 0) == 0 && port.size() > 3 && port.size() <= 12 &&
                            port.find_first_not_of(L"0123456789", 3) == std::wstring::npos,
                        "Invalid COM name");
                const int baud = command.value("baud", 115200);
                const int dataBits = command.value("dataBits", 8);
                const int parity = command.value("parity", 0);
                const int stopBits = command.value("stopBits", 0);
                Require(baud > 0 && dataBits >= 5 && dataBits <= 8 &&
                            (parity == NOPARITY || parity == ODDPARITY || parity == EVENPARITY) &&
                            (stopBits == ONESTOPBIT || stopBits == TWOSTOPBITS),
                        "Invalid serial parameters");
                transport->serial = CreateFileW((L"\\\\.\\" + port).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                                OPEN_EXISTING, 0, nullptr);
                Require(transport->serial != INVALID_HANDLE_VALUE, "COM busy or unavailable");
                SetupComm(transport->serial, 4096, 4096);
                DCB dcb{};
                dcb.DCBlength = sizeof(dcb);
                Require(GetCommState(transport->serial, &dcb) != FALSE, "Cannot read COM settings");
                dcb.BaudRate = static_cast<DWORD>(baud);
                dcb.ByteSize = static_cast<BYTE>(dataBits);
                dcb.Parity = static_cast<BYTE>(parity);
                dcb.StopBits = static_cast<BYTE>(stopBits);
                dcb.fBinary = TRUE;
                dcb.fParity = dcb.Parity != NOPARITY;
                dcb.fOutxCtsFlow = FALSE;
                dcb.fOutxDsrFlow = FALSE;
                dcb.fDsrSensitivity = FALSE;
                dcb.fOutX = dcb.fInX = FALSE;
                dcb.fErrorChar = FALSE;
                dcb.fNull = FALSE;
                dcb.fAbortOnError = FALSE;
                dcb.fDtrControl = DTR_CONTROL_ENABLE;
                dcb.fRtsControl = RTS_CONTROL_ENABLE;
                Require(SetCommState(transport->serial, &dcb) != FALSE, "Invalid serial configuration");
                COMMTIMEOUTS timeouts{MAXDWORD, MAXDWORD, 250, 0, 2500};
                Require(SetCommTimeouts(transport->serial, &timeouts) != FALSE, "Cannot set COM timeout");
                Require(PurgeComm(transport->serial, PURGE_RXCLEAR | PURGE_TXCLEAR) != FALSE,
                        "Cannot clear COM buffers");
            } else
                throw std::runtime_error("Unknown connection backend");
            connectStage = "identify";
            std::string identity = transport->Query("*IDN?");
            auto comma = identity.find(',');
            auto nextComma = comma == std::string::npos ? std::string::npos : identity.find(',', comma + 1);
            std::string model =
                comma == std::string::npos ? std::string() : identity.substr(comma + 1, nextComma - comma - 1);
            model.erase(
                std::remove_if(model.begin(), model.end(), [](unsigned char c) { return std::isspace(c) != 0; }),
                model.end());
            Require(model == "IT6332A", "Instrument is not IT6332A");
            connectStage = "enter_remote";
            transport->Write("SYST:REM");
            transport_ = std::move(connectingTransport);
            connectStage = "read_mode";
            ReadMode();
            ZeroAllChannels(&connectStage);
            connectStage = "beep";
            Command("SYST:BEEP");
            std::wstring error;
            log_.Start(L"IT6332A", error);
            if (transport_) {
                for (const auto &entry : transport_->scpiTrace) {
                    const auto dir = entry.value("direction", std::string());
                    const auto cmd = entry.value("command", std::string());
                    std::string line;
                    if (dir == "TX") line = "[SCPI TX] " + cmd;
                    else if (dir == "RX")
                        line = "[SCPI RX] " + cmd + " -> " + entry.value("reply", std::string()) +
                               " (" + std::to_string(entry.value("elapsedMs", std::uint64_t{0})) + " ms)";
                    else
                        line = "[SCPI ERR] " + cmd + " : " + entry.value("error", std::string());
                    log_.WriteStatus(MultiByteToWide(reinterpret_cast<const std::uint8_t *>(line.data()),
                                                     line.size(), CP_UTF8));
                }
                transport_->scpiLog = [this](const std::string &line) {
                    if (polling_ && line.rfind("[SCPI ERR]", 0) != 0) return;
                    log_.WriteStatus(MultiByteToWide(reinterpret_cast<const std::uint8_t *>(line.data()),
                                                     line.size(), CP_UTF8));
                };
            }
            std::wstring csvError;
            measurements_.Start(L"IT6332A", csvError, true);
            const std::string header = "timestamp,channel,voltage_V,current_A,power_W,output\r\n";
            measurements_.WriteRaw(Bytes(header.begin(), header.end()));
            {
                std::lock_guard<std::mutex> lock(mutex_);
                state_["connected"] = true;
                state_["connectionLost"] = false;
                state_.erase("disconnectReason");
                state_["identity"] = identity;
                state_["backend"] = backend;
                if (backend == "serial" && command.contains("port") && command["port"].is_string())
                    state_["port"] = command["port"];
                else
                    state_.erase("port");
                state_["simulation"] = backend == "simulation";
                state_.erase("error");
                state_.erase("logError");
                for (auto &ch : state_["channels"])
                    ch["paramsConfirmed"] = false;
                state_["csvPath"] = WideToMultiByte(measurements_.Path(), CP_UTF8);
                if (!csvError.empty())
                    state_["logError"] = WideToMultiByte(csvError, CP_UTF8);
                state_["logPath"] = WideToMultiByte(log_.Path(), CP_UTF8);
                if (!error.empty())
                    state_["logError"] = WideToMultiByte(error, CP_UTF8);
            }
            connectStage = "initial_poll";
            Poll();
            pollAt_ = GetTickCount64() + pollInterval_;
            action["scpiTrace"] = transport_->scpiTrace;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                state_["connectionId"] = id;
                state_["pairingCode"] = GeneratePairingCode();
                state_["lastConnectDiagnostic"] = {{"stage", "complete"}, {"trace", action["scpiTrace"]}};
            }
            connectStage.clear();
        } else if (type == "disconnect")
            Disconnect(command.value("preserveOutputs", false), &action, true);
        else if (type == "stop") {
            const bool hadOwned = !owned_.empty();
            StopTask();
            if (!hadOwned && transport_) {
                Json active = Json::array();
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    const auto mode = state_.value("mode", std::string("independent"));
                    for (int i = 0; i < 3; ++i) {
                        const auto &out = state_["channels"][i]["output"];
                        if (!out.is_boolean() || out.get<bool>())
                            active.push_back(i + 1);
                    }
                    if (mode != "independent") {
                        bool has1 = std::find(active.begin(), active.end(), Json(1)) != active.end();
                        bool has2 = std::find(active.begin(), active.end(), Json(2)) != active.end();
                        if (has1 != has2) {
                            if (!has1) active.push_back(1);
                            if (!has2) active.push_back(2);
                        }
                    }
                }
                if (!active.empty()) {
                    communication = true;
                    Outputs(active, false, action["channels"]);
                }
            }
        } else if (type == "recover") {
            Require(command.at("_recoveryEpoch").get<std::uint64_t>() == recoveryCancelEpoch_.load(), "Recovery canceled before start");
            const auto state = State();
            Require(transport_ && state.value("connected", false), "Supply disconnected");
            Require(command.value("identity", std::string()) == state.value("identity", std::string()) &&
                command.value("mode", std::string()) == state.value("mode", std::string()), "Recovery identity/mode changed");
            Require(task_.is_null() || task_.empty(), "A task is already running");
            Require(owned_.empty(), "Stop the previous task first");
            communication = true;
            owned_ = command.at("channels");
            Outputs(owned_, false, action["offChannels"]);
            const auto confirmed = GetTickCount64();
            taskAt_ = confirmed + 10000;
            for (const auto &channel : owned_) recoveryNotBefore_[channel.get<int>() - 1] = taskAt_;
            task_ = command;
            taskRecoveryEpoch_ = command.at("_recoveryEpoch").get<std::uint64_t>();
            task_.erase("_recoveryEpoch");
            task_["actionId"] = id;
            task_["phase"] = "off_wait";
            task_["offConfirmedAt"] = confirmed;
            task_["notBeforeOn"] = taskAt_;
            task_["completed"] = 0;
            task_["count"] = 1;
            task_["running"] = true;
            action["phase"] = "off_wait";
            action["offConfirmedAt"] = confirmed;
            action["notBeforeOn"] = taskAt_;
            std::lock_guard<std::mutex> lock(mutex_);
            state_["task"] = task_;
            state_["ownedChannels"] = owned_;
        }
        else if (type == "output") {
            if (command["enabled"].get<bool>()) {
                Require(task_.is_null() || task_.empty(), "Stop the running task before manual output ON");
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    for (const auto &channel : command.at("channels")) {
                        const int ch = channel.get<int>();
                        Require(state_["channels"][ch - 1].value("paramsConfirmed", false),
                                ("CH" + std::to_string(ch) + " parameters must be set and saved before turning output ON").c_str());
                    }
                }
            }
            if (!command["enabled"].get<bool>()) {
                if (task_.is_object() && task_.value("type", std::string()) == "recover") StopTask();
                if (activeCycle_) activeCycle_->Cancel(L"电源输出已手动关闭");
                activeCycle_.reset();
                task_ = Json();
                std::lock_guard<std::mutex> lock(mutex_);
                state_["task"]["running"] = false;
            }
            communication = true;
            Outputs(command["channels"], command["enabled"], action["channels"]);
            Poll();
        } else if (type == "clear") {
            Require(transport_ != nullptr, "Supply disconnected");
            communication = true;
            StopTask();
            ReadMode();
            ZeroAllChannels();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (auto &ch : state_["channels"]) {
                    ch["paramsConfirmed"] = false;
                    ch["setVoltage"] = 0.0;
                    ch["setCurrent"] = 0.0;
                }
            }
            Poll();
        } else if (type == "parameters") {
            Require(task_.is_null() || task_.empty(), "Stop the running task before changing parameters");
            communication = true;
            Json result = Json::array();
            for (const auto &c : command["channels"]) {
                int channel = c.get<int>();
                try {
                    Select(channel);
                    Command("VOLT " + Decimal(command["voltage"]));
                    Command("CURR " + Decimal(command["current"]));
                    CheckScpi();
                    double v = Number("VOLT?"), a = Number("CURR?");
                    Require(std::abs(v - command["voltage"].get<double>()) < 0.02 &&
                                std::abs(a - command["current"].get<double>()) < 0.02,
                            "Parameter readback differs");
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        state_["channels"][channel - 1]["paramsConfirmed"] = true;
                        state_["channels"][channel - 1]["setVoltage"] = v;
                        state_["channels"][channel - 1]["setCurrent"] = a;
                    }
                    result.push_back({{"channel", channel}, {"voltage", v}, {"current", a}});
                } catch (const std::exception &e) {
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        state_["channels"][channel - 1]["paramsConfirmed"] = false;
                    }
                    throw std::runtime_error("CH" + std::to_string(channel) + ": " + e.what());
                }
            }
            action["channels"] = result;
            Poll();
        } else if (type == "task") {
            Require(transport_ != nullptr, "Supply disconnected");
            Require(task_.is_null() || task_.empty(), "A task is already running");
            Require(owned_.empty(), "Stop and power off the previous canceled task first");
            Require(!cycle || cycle->Healthy(), "Keyword test canceled or terminal disconnected");
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (const auto &c : command["channels"]) {
                    const int ch = c.get<int>();
                    Require(state_["channels"][ch - 1].value("paramsConfirmed", false),
                            ("CH" + std::to_string(ch) + " parameters are not confirmed in current connection").c_str());
                }
            }
            task_ = command;
            activeCycle_ = cycle;
            owned_ = command["channels"];
            task_["completed"] = 0;
            task_["phase"] = "off";
            task_["index"] = 0;
            cyclePaused_ = false;
            cyclePausedRemaining_ = 0;
            taskAt_ = GetTickCount64() + command.value("startMs", 0ull);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                state_["task"] = task_;
                state_["task"]["running"] = true;
                state_["ownedChannels"] = owned_;
            }
        } else {
            Require(task_.is_null() || task_.empty() || type == "interval", "Stop the running task first");
            communication = type != "interval";
            Extended(command, action);
        }
        if (type != "recover" && (!action.contains("state") || action["state"] != "failed")) action["state"] = "completed";
    } catch (const std::exception &e) {
        if (cycle) cycle->Cancel(L"关键字测试未能启动");
        action["state"] = "failed";
        if(command.value("type",std::string()) == "recover" && command.contains("_recoveryEpoch") &&
            command["_recoveryEpoch"].get<std::uint64_t>() != recoveryCancelEpoch_.load()) action["state"] = "canceled";
        const auto failure = connectStage.empty() ? std::string(e.what()) :
                             "Power connect [" + connectStage + "]: " + e.what();
        action["error"] = failure;
        if (command.value("type", std::string()) == "connect") {
            action["stage"] = connectStage;
            const auto *failedTransport = transport_ ? transport_.get() : connectingTransport.get();
            action["scpiTrace"] = failedTransport ? failedTransport->scpiTrace : Json::array();
        }
        action["timestamp"] = Timestamp();
        if (command.value("type", std::string()) == "connect" || communication) {
            Disconnect();
            std::lock_guard<std::mutex> lock(mutex_);
            CancelKeywordCycle(L"电源通信失败");
            for (auto &job : queue_)
                actions_[job.id]["state"] = "canceled";
            queue_.clear();
        }
        // A canceled recovery keeps its "canceled" state and must not pollute the
        // global error; only real failures update state_["error"]. The status log
        // is written once, after the common record below.
        if (action["state"] == "failed") {
            std::lock_guard<std::mutex> lock(mutex_);
            state_["error"] = failure;
            if (command.value("type", std::string()) == "connect")
                state_["lastConnectDiagnostic"] = {{"stage", connectStage}, {"error", failure},
                                                    {"trace", action["scpiTrace"]}};
        }
    }
    action["timestamp"] = Timestamp();
    log_.WriteStatus(
        MultiByteToWide(reinterpret_cast<const std::uint8_t *>(action.dump().data()), action.dump().size(), CP_UTF8));
    {
        std::lock_guard<std::mutex> lock(mutex_);
        actions_[id] = action;
        auto record = Json{{"timestamp", action["timestamp"]},
                           {"source", command.value("source", std::string("local"))},
                           {"operation", command["type"]},
                           {"result", action.value("error", action.value("state", std::string()))}};
        if (action.contains("unconfirmedChannels")) {
            record["unconfirmedChannels"] = action["unconfirmedChannels"];
            record["offResults"] = action["offResults"];
        }
        if (command["type"] == "disconnect") state_["lastDisconnectActionId"] = id;
        state_["records"].push_back(std::move(record));
        if (state_["records"].size() > 200)
            state_["records"].erase(state_["records"].begin());
        if (transport_ && transport_->simulated)
            state_["testWrites"] = transport_->writes;
        SyncEmergencyFlagsLocked();
    }
    const auto src = command.value("source", std::string("local"));
    const std::string category = src.rfind("ai:", 0) == 0 ? "AI" : (src == "mcp" ? "MCP" : "MANUAL");
    OperationAuditLogger::Instance().Record(
        category, "power." + command.value("type", std::string()),
        src, action.dump(), action.value("state", std::string("unknown")));
}
void PowerService::Poll(bool fullSettings) {
    struct PollGuard {
        bool &flag;
        explicit PollGuard(bool &f) : flag(f) { flag = true; }
        ~PollGuard() { flag = false; }
    } guard(polling_);
    if (fullSettings) {
        ReadMode();
    }
    Json channels = State()["channels"];
    bool anyOutputOn = false;
    for (int i = 0; i < 3; ++i) {
        Select(i + 1);
        auto &c = channels[i];
        if (fullSettings || !c["setVoltage"].is_number()) {
            c["setVoltage"] = Number("VOLT?");
        }
        if (fullSettings || !c["setCurrent"].is_number()) {
            c["setCurrent"] = Number("CURR?");
        }
        const double output = Number("CHAN:OUTP?");
        Require(output == 0 || output == 1, "Invalid channel output readback");
        c["output"] = output == 1;
        anyOutputOn = anyOutputOn || (output == 1);
        c["voltage"] = Number("MEAS:VOLT?");
        c["current"] = Number("MEAS:CURR?");
        c["power"] = c["voltage"].get<double>() * c["current"].get<double>();
        c["timestamp"] = Timestamp();
        std::string csv = c["timestamp"].get<std::string>() + "," + std::to_string(i + 1) + "," +
                          Decimal(c["voltage"]) + "," + Decimal(c["current"]) + "," + Decimal(c["power"]) + "," +
                          (c["output"].get<bool>() ? "ON" : "OFF") + "\r\n";
        measurements_.WriteRaw(Bytes(csv.begin(), csv.end()));
    }
    if (transport_ && !transport_->simulated) {
        SetThreadExecutionState(anyOutputOn ? (ES_CONTINUOUS | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    state_["channels"] = channels;
    state_["readbackStale"] = false;
    state_.erase("pollRetryCount");
    state_["unconfirmedPowerOff"] = false;
    state_.erase("unconfirmedPowerOffChannels");
    SyncEmergencyFlagsLocked();
    if (!anyOutputOn) {
        ClearRecoveryFile();
        activeRecoveryMask_ = 0;
    }
    if (!measurements_.Error().empty())
        state_["logError"] = WideToMultiByte(measurements_.Error(), CP_UTF8);
    if (!log_.Error().empty())
        state_["logError"] = WideToMultiByte(log_.Error(), CP_UTF8);
}
#ifdef SERIALCTL_POWER_TESTING
void PowerService::FailNextOutputReadbackForTest() {
    std::lock_guard<std::mutex> lock(mutex_);
    Require(testWorkerPaused_ && transport_ && transport_->simulated, "Pause the simulation before fault injection");
    transport_->testFailOutputReadback = true;
}
void PowerService::FailNextOutputOffWriteForTest() {
    std::lock_guard<std::mutex> lock(mutex_);
    Require(testWorkerPaused_ && transport_ && transport_->simulated, "Pause the simulation before fault injection");
    transport_->testFailOutputOffWrite = true;
}
#endif
void PowerService::Run() {
    int consecutivePollFailures = 0;
    unsigned pollCycleCount = 0;
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait_for(lock, std::chrono::milliseconds(50), [this] {
                bool ready = stopping_ || lockRequested_ || !queue_.empty();
#ifdef SERIALCTL_POWER_TESTING
                ready = ready || testPauseRequested_;
#endif
                return ready;
            });
#ifdef SERIALCTL_POWER_TESTING
            if (testPauseRequested_) {
                testWorkerPaused_ = true;
                wake_.notify_all();
                wake_.wait(lock, [this] { return stopping_ || !testPauseRequested_; });
                testWorkerPaused_ = false;
            }
#endif
            if (stopping_)
                break;
            if(lockRequested_) {
                lock.unlock(); Disconnect(true); lock.lock(); lockRequested_=false;
                continue;
            }
            if (!queue_.empty()) {
                job = std::move(queue_.front());
                queue_.pop_front();
            }
        }
        if (!job.id.empty()) {
#ifndef SERIALCTL_POWER_TESTING
            if(!ConnectionAvailable()) {std::lock_guard<std::mutex> guard(mutex_);actions_[job.id]["state"]="canceled";continue;}
#endif
            Execute(job.id, job.command, job.cycle);
        }
        #ifndef SERIALCTL_POWER_TESTING
        if(!ConnectionAvailable())continue;
#endif
        if (!transport_) {
            consecutivePollFailures = 0;
            pollCycleCount = 0;
            continue;
        }
        try {
            auto now = GetTickCount64();
            if (activeCycle_) {
                if (!activeCycle_->Healthy()) {
                    StopTask();
                } else {
                    using CycleAction = PowerCycleObserver::CycleAction;
                    const auto cycleAction = activeCycle_->PollAction();
                    if (cycleAction == CycleAction::StopPowerOff) {
                        StopTask(nullptr, true, false);
                    } else if (cycleAction == CycleAction::StopKeepPower) {
                        StopTask(nullptr, true, true);
                    } else if (cycleAction == CycleAction::Pause) {
                        if (!cyclePaused_) {
                            cyclePaused_ = true;
                            cyclePausedRemaining_ = taskAt_ > now ? taskAt_ - now : 0;
                            std::lock_guard<std::mutex> lock(mutex_);
                            if (state_["task"].is_object()) state_["task"]["paused"] = true;
                        }
                        taskAt_ = now + cyclePausedRemaining_;
                    } else {
                        if (cyclePaused_) {
                            cyclePaused_ = false;
                            taskAt_ = now + cyclePausedRemaining_;
                            std::lock_guard<std::mutex> lock(mutex_);
                            if (state_["task"].is_object()) state_["task"]["paused"] = false;
                        }
                        if (cycleAction == CycleAction::PowerOffContinue &&
                            task_.is_object() && task_.value("type", std::string()) == "task" &&
                            task_.value("phase", std::string()) == "on") {
                            AdvanceTask(true);
                        } else if (!task_.is_null() && !task_.empty() && now >= taskAt_) {
                            AdvanceTask();
                        }
                    }
                }
            } else if (!task_.is_null() && !task_.empty() && now >= taskAt_) {
                AdvanceTask();
            }
            if (now >= pollAt_) {
                Poll((pollCycleCount++ % 5) == 0);
                consecutivePollFailures = 0;
                pollAt_ = GetTickCount64() + pollInterval_;
            }
        } catch (const std::exception &e) {
            std::string error = e.what();
            const bool canRetry = transport_ && !stopping_ && !lockRequested_ &&
                                  (!task_.is_object() || task_.value("type", std::string()) != "recover") &&
                                  consecutivePollFailures < 5;
            if (canRetry) {
                ++consecutivePollFailures;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    state_["readbackStale"] = true;
                    state_["pollRetryCount"] = consecutivePollFailures;
                }
                const ULONGLONG retryDelayMs = transport_->simulated ? 20ULL : 3000ULL;
                log_.WriteStatus(
                    L"电源状态轮询失败，3秒后重试（" + std::to_wstring(consecutivePollFailures) + L"/5）：" +
                    MultiByteToWide(reinterpret_cast<const std::uint8_t *>(error.data()), error.size(), CP_UTF8));
                pollAt_ = GetTickCount64() + retryDelayMs;
                continue;
            }
            consecutivePollFailures = 0;
            const auto recoveryId = task_.is_object() && task_.value("type", std::string()) == "recover" ?
                task_.value("actionId", std::string()) : std::string();
            log_.WriteStatus(
                MultiByteToWide(reinterpret_cast<const std::uint8_t *>(error.data()), error.size(), CP_UTF8));
            Disconnect();
            std::lock_guard<std::mutex> lock(mutex_);
            state_["error"] = error;
            if (!recoveryId.empty() && actions_.count(recoveryId)) {
                actions_[recoveryId]["state"] = "failed";
                actions_[recoveryId]["error"] = error;
            }
        }
    }
    Disconnect();
}
void PowerService::RequestShutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (boardSmokeCancel_) *boardSmokeCancel_ = true;
        if (!stopping_) {
            stopping_ = true;
            ++recoveryCancelEpoch_;
        }
        CancelKeywordCycle(L"应用正在退出");
        queue_.clear();
        wake_.notify_all();
    }
}
void PowerService::Shutdown() {
    RequestShutdown();
    if (thread_.joinable())
        thread_.join();
}
bool PowerService::ExportLog(bool csv, const std::wstring &path, std::wstring &error) {
    return csv ? measurements_.SaveCopy(path, error) : log_.SaveCopy(path, error);
}
SessionLogger::ExportPoint PowerService::CaptureLogExportPoint(bool csv) {
    return csv ? measurements_.CaptureExportPoint() : log_.CaptureExportPoint();
}
bool PowerService::ExportLog(bool csv, const std::wstring &path, SessionLogger::ExportPoint point,
                             std::wstring &error, const std::atomic<bool> *cancel,
                             const SessionLogger::ExportProgress &progress) {
    return csv ? measurements_.SaveCopy(path, std::move(point), error, cancel, progress) :
                 log_.SaveCopy(path, std::move(point), error, cancel, progress);
}
void PowerService::CheckScpi() {
    auto error = Query("SYST:ERR?");
    std::istringstream in(error);
    in.imbue(std::locale::classic());
    int code = 0;
    in >> code;
    Require(!in.fail(), "Invalid device error response");
    if (code)
        throw std::runtime_error("Device rejected command: " + error);
}
void PowerService::ReadMode() {
    const bool track = Number("OUTP:TRAC?") != 0, series = Number("OUTP:SER?") != 0,
               parallel = Number("OUTP:PAR?") != 0;
    Require(static_cast<int>(track) + series + parallel <= 1, "Conflicting device channel combination");
    std::lock_guard<std::mutex> lock(mutex_);
    state_["mode"] = parallel ? "parallel" : series ? "series" : track ? "tracking" : "independent";
}
void PowerService::ZeroAllChannels(std::string *stage) {
    const std::string activeMode = State().value("mode", std::string("independent"));
    const bool combinedMode = activeMode != "independent";
    for (int ch : {1, 2, 3}) {
        if (stage) *stage = "zero_outputs_ch" + std::to_string(ch);
        Select(ch);
        if (!combinedMode || ch != 2)
            Command("CHAN:OUTP OFF");
        const double out = Number("CHAN:OUTP?");
        Require(out == 0, ("CH" + std::to_string(ch) + " output OFF readback failed").c_str());
    }
    for (int ch : {1, 2, 3}) {
        if (combinedMode && ch == 2)
            continue;
        if (stage) *stage = "zero_parameters_ch" + std::to_string(ch);
        Select(ch);
        Command("VOLT 0");
        Command("CURR 0");
    }
    for (int ch : {1, 2, 3}) {
        if (stage) *stage = "verify_zero_ch" + std::to_string(ch);
        Select(ch);
        Require(Number("CHAN:OUTP?") == 0,
                ("CH" + std::to_string(ch) + " output is not OFF after zeroing").c_str());
        Require(std::abs(Number("VOLT?")) < 0.01,
                ("CH" + std::to_string(ch) + " voltage setpoint is not 0 V after zeroing").c_str());
        Require(std::abs(Number("CURR?")) < 0.01,
                ("CH" + std::to_string(ch) + " current limit is not 0 A after zeroing").c_str());
    }
}
void PowerService::ChangeMode(const std::string &mode) {
    StopTask();
    Json off;
    Outputs(Json::array({1, 2, 3}), false, off);
    // Release every existing combination before applying the next one (manual p.41).
    Command("INST:COM:SER NONE");
    Command("INST:COM:PARA NONE");
    Command("INST:COM:TRAC NONE");
    Command("OUTP:SER OFF");
    Command("OUTP:PAR OFF");
    Command("OUTP:TRAC OFF");
    CheckScpi();
    if (mode != "independent")
        Command(mode == "parallel" ? "OUTP:PAR ON" : mode == "series" ? "OUTP:SER ON" : "OUTP:TRAC ON");
    CheckScpi();
    ReadMode();
    Require(State()["mode"] == mode, "Mode readback differs");
    Outputs(Json::array({1, 2, 3}), false, off);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &ch : state_["channels"])
            ch["paramsConfirmed"] = false;
    }
    Poll();
}
void PowerService::SetParameters(const Json &settings) {
    const auto mode = State().value("mode", std::string("independent"));
    // Validate the complete batch against the current instrument limits before any write.
    Json expanded = Json::array();
    for (const auto &item : settings) {
        const auto channels = ValidateChannels(item);
        bool group = channels == Json::array({1, 2}) && mode != "independent";
        if (mode != "independent" && (std::find(channels.begin(), channels.end(), Json(1)) != channels.end() ||
                                      std::find(channels.begin(), channels.end(), Json(2)) != channels.end()))
            Require(group, "Select the complete channel group");
        double v = item.at("voltage"), a = item.at("current");
        if (group && mode == "series")
            v /= 2;
        if (group && mode == "parallel")
            a /= 2;
        for (auto ch : channels) {
            int n = ch;
            Require(v >= 0 && a >= 0 && std::isfinite(v) && std::isfinite(a) && v <= (n == 3 ? 5 : 30) &&
                        a <= (n == 3 ? 3 : 6),
                    ("CH" + std::to_string(n) + ": Parameter outside physical channel range").c_str());
            expanded.push_back({{"channel", n}, {"voltage", v}, {"current", a}, {"write", !(group && n == 2)}});
        }
    }
    for (const auto &item : expanded) {
        const int ch = item["channel"].get<int>();
        if (!item["write"].get<bool>()) continue;
        try {
            Select(ch);
            Command("VOLT " + Decimal(item["voltage"]));
            Command("CURR " + Decimal(item["current"]));
            CheckScpi();
        } catch (const std::exception &e) {
            std::lock_guard<std::mutex> lock(mutex_);
            state_["channels"][ch - 1]["paramsConfirmed"] = false;
            throw std::runtime_error("CH" + std::to_string(ch) + ": " + e.what());
        }
    }
    for (const auto &item : expanded) {
        const int ch = item["channel"].get<int>();
        try {
            Select(ch);
            const double readV = Number("VOLT?");
            const double readA = Number("CURR?");
            Require(std::abs(readV - item["voltage"].get<double>()) < 0.02 &&
                        std::abs(readA - item["current"].get<double>()) < 0.02,
                    "Parameter readback differs");
            std::lock_guard<std::mutex> lock(mutex_);
            state_["channels"][ch - 1]["paramsConfirmed"] = true;
            state_["channels"][ch - 1]["setVoltage"] = readV;
            state_["channels"][ch - 1]["setCurrent"] = readA;
        } catch (const std::exception &e) {
            std::lock_guard<std::mutex> lock(mutex_);
            state_["channels"][ch - 1]["paramsConfirmed"] = false;
            throw std::runtime_error("CH" + std::to_string(ch) + ": " + e.what());
        }
    }
    Poll();
}
void PowerService::Extended(const Json &command, Json &) {
    const auto type = command.at("type").get<std::string>();
    if (type == "interval") {
        pollInterval_ = command["milliseconds"];
        std::lock_guard<std::mutex> lock(mutex_);
        state_["sampleMs"] = pollInterval_;
        return;
    }
    Require(transport_ != nullptr, "Supply disconnected");
    if (type == "mode") {
        ChangeMode(command["mode"]);
        return;
    }
    if (type == "batch") {
        Require(command.value("mode", std::string("independent")) == State()["mode"],
                "Device mode changed; read it before applying settings");
        SetParameters(command["settings"]);
        return;
    }
    throw std::runtime_error("Unknown power action");
}
void PowerService::AdvanceTask(bool forcePowerOff) {
    const auto type = task_.value("type", std::string("task"));
    Json result;
    if (type == "recover") {
        Require(GetTickCount64() >= task_.at("notBeforeOn").get<std::uint64_t>(), "Recovery delay not elapsed");
        ReadMode();
        if(taskRecoveryEpoch_ != recoveryCancelEpoch_.load()) {StopTask();return;}
        const auto current = State();
        Require(current.value("connected",false) && current.value("identity",std::string()) == task_.value("identity",std::string()) &&
            current.value("mode",std::string()) == task_.value("mode",std::string()), "Recovery device identity/mode changed; pending ON canceled");
        const auto id = task_.at("actionId").get<std::string>();
        const auto beforeOn = GetTickCount64();
        Outputs(owned_, true, result);
        if(taskRecoveryEpoch_ != recoveryCancelEpoch_.load()) {StopTask();return;}
        task_["phase"] = "on_confirmed";
        task_["completed"] = 1;
        task_["running"] = false;
        task_["onSubmittedAt"] = beforeOn;
        task_["onConfirmedAt"] = GetTickCount64();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            actions_[id]["state"] = "completed";
            actions_[id]["phase"] = "on_confirmed";
            actions_[id]["channels"] = result;
            actions_[id]["onSubmittedAt"] = beforeOn;
            actions_[id]["onConfirmedAt"] = task_["onConfirmedAt"];
            state_["task"] = task_;
            state_["ownedChannels"] = Json::array();
            state_["records"].push_back({{"timestamp", Timestamp()}, {"source", "ai:desktop"},
                {"operation", "recover"}, {"result", "completed; OFF readback then >=10000ms before ON submission"}});
            if (state_["records"].size() > 200) state_["records"].erase(state_["records"].begin());
        }
        const auto record = Json{{"type", "recover"}, {"id", id}, {"state", "completed"},
            {"offConfirmedAt", task_["offConfirmedAt"]}, {"onSubmittedAt", beforeOn}, {"channels", result}}.dump();
        log_.WriteStatus(MultiByteToWide(reinterpret_cast<const std::uint8_t *>(record.data()), record.size(), CP_UTF8));
        task_ = Json();
        owned_ = Json::array();
        return;
    }
    bool on = !forcePowerOff && task_["phase"] == "off";
    if (activeCycle_ && !forcePowerOff) {
        if (on && (!activeCycle_->BeginRound() || !activeCycle_->Healthy())) { StopTask(); return; }
        if (!on && !activeCycle_->EndRound()) return;
    }
    Outputs(owned_, on, result);
    task_["phase"] = on ? "on" : "off";
    taskAt_ = GetTickCount64() + task_[on ? "onMs" : "offMs"].get<std::uint64_t>();
    if (!on) {
        task_["completed"] = task_["completed"].get<int>() + 1;
        if (task_["completed"] >= task_["count"]) {
            StopTask(nullptr, true);
            return;
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    state_["task"] = task_;
    state_["task"]["running"] = true;
}
} // namespace serialctl
