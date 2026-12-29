#pragma once
#include "ApiServer.h"
#include "GatewayClient.h"
#include "PowerEndpoint.h"
#include "RemotePowerClient.h"
#include "Win32Helpers.h"
#include <cmath>

namespace serialctl::qt {
// The UI submits one confirmed test. For local connections no active serial sharing
// service or LAN listener is needed; for remote connections this drives the live
// RemotePowerClient path end-to-end. Keep stdin available to stop the worker at every step.
class PowerSelfTest {
    PowerService& device_;
    RemotePowerClient* remote_ = nullptr;
    bool isRemote_ = false;
    std::thread worker_;
    std::atomic_bool running_{false}, canceled_{false};
    std::mutex gate_, reportMutex_;
    Json report_ = Json::object();
    std::string target_, offAction_;

    static void require(bool condition, const char* error) {
        if (!condition) throw std::runtime_error(error);
    }
    void log(const std::string& text) {
        if (!isRemote_) {
            device_.LogTestEvent(L"[SELF-TEST] " + MultiByteToWide(
                reinterpret_cast<const uint8_t*>(text.data()), text.size(), CP_UTF8));
        }
        std::lock_guard<std::mutex> lock(reportMutex_);
        report_["lines"].push_back(text);
    }
    static bool off(const Json& state) {
        if (!state.contains("channels") || state.at("channels").size() != 3) return false;
        for (const auto& ch : state.at("channels")) if (ch.at("output") != false) return false;
        return true;
    }
    void check() const {
        require(!canceled_ && PowerService::ConnectionAvailable(), u8"已取消自检");
    }
    Json read() const {
        check();
        auto s = isRemote_ ? (remote_ ? remote_->State() : Json::object()) : device_.State();
        require(s.value("connected", false) && s.value("connectionId", "") == target_ &&
                !s.value("readbackStale", false) && !s.value("unconfirmedPowerOff", false),
                u8"连接发生变化或读数无效");
        return s;
    }
    template<class Getter> void wait(const Json& accepted, Getter get) {
        if (!accepted.contains("id")) {
            const auto err = accepted.value("error", std::string());
            throw std::runtime_error(err.empty() ? u8"设备未接受自检操作" : (std::string(u8"设备拒绝自检操作：") + err));
        }
        const auto until = GetTickCount64() + 15000;
        while (GetTickCount64() < until) {
            check();
            auto result = get(accepted.at("id").get<std::string>());
            const auto state = result.value("state", "");
            if (state == "completed") return;
            if (state != "running" && state != "queued") {
                const auto err = result.value("error", std::string());
                throw std::runtime_error(err.empty() ? u8"自检操作失败或取消" : (std::string(u8"自检操作失败：") + err));
            }
            Sleep(40);
        }
        throw std::runtime_error(u8"操作超时");
    }
    template<class Getter> std::string waitAnyOutcome(const Json& accepted, Getter get) {
        if (!accepted.contains("id")) return "rejected";
        const auto until = GetTickCount64() + 15000;
        while (GetTickCount64() < until) {
            check();
            auto result = get(accepted.at("id").get<std::string>());
            const auto state = result.value("state", "");
            if (state != "running" && state != "queued") return state;
            Sleep(40);
        }
        throw std::runtime_error(u8"操作超时");
    }
    void submit(const Json& command) {
        Json accepted;
        {
            std::lock_guard<std::mutex> lock(gate_);
            auto cur = read();
            if (isRemote_) {
                require(remote_ != nullptr, u8"远程电源未连接");
                accepted = remote_->Submit(command, cur.value("mode", std::string("independent")));
            } else {
                accepted = device_.Submit(command, {}, command.at("type") == "mode" ? "" : "independent");
            }
        }
        wait(accepted, [this](const auto& id) {
            return isRemote_ ? remote_->Action(id) : device_.Action(id);
        });
    }
    static Json output(int channel, bool enabled) {
        return {{"type", "output"}, {"channels", Json::array({channel})}, {"enabled", enabled}};
    }
    void settle() {
        const auto extra = isRemote_ ? 650 : 150;
        const auto until = GetTickCount64() + read().value("sampleMs", 1000) + extra;
        while (GetTickCount64() < until) { check(); Sleep(25); }
    }
    void loopback() {
        // Dedicated endpoint, random per-run token, and a separate source set.
        std::set<std::string> clients;
        ApiServer server;
        const auto token = ws::RandomHex();
        require(!token.empty(), u8"无法生成回环凭证");
        server.SetAccessToken(token);
        std::wstring error;
        const auto handler = [&](const std::string& op, const std::string& resource, const Json& params) -> Json {
            if (resource != "power-1") return Json::object();
            std::lock_guard<std::mutex> lock(gate_);
            if (canceled_ && op != RemotePowerReleaseOp) return {{"error", "Canceled"}};
            if (op == "power.get") {
                auto state = servePower(device_, target_, clients, RemotePowerStateOp, {{"source", "self-test"}}).at("powerState");
                // ApiResponse reserves top-level error for the current request.
                if (state.contains("error")) {
                    state["lastDeviceError"] = state.at("error");
                    state.erase("error");
                }
                return state;
            }
            return servePower(device_, target_, clients, op, params);
        };
        require(server.Start(handler, error, 17400, 17431, "127.0.0.1", {"127.0.0.1"}), u8"无法启动本机回环服务");
        GatewayClient gateway;
        gateway.SetAccessToken(token);
        gateway.Connect(L"127.0.0.1", server.Port(), &canceled_, 5000);
        require(gateway.Hello().at("instance") == server.Instance(), u8"回环实例不匹配");
        auto request = [&](const char* op, Json params = Json::object()) {
            check();
            return gateway.RequestUntil(op, "power-1", std::move(params), GetTickCount64() + 3000);
        };
        auto code = read().at("pairingCode").get<std::string>();
        require(!code.empty() && request(RemotePowerPairOp, {{"connectionId", target_}, {"pairingCode", code}}).value("paired", false),
                u8"本机配对失败");
        auto state = request(RemotePowerStateOp).at("powerState");
        const auto direct = request("power.get");
        require(state.at("connectionId") == target_ && !state.contains("pairingCode") &&
                direct.at("connectionId") == target_ && !direct.contains("pairingCode"), u8"配对信息隔离失败");
        log(u8"回环配对及状态信息隔离通过");
        auto remote = [&](const Json& cmd) {
            auto reply = request(RemotePowerSubmitOp, {{"connectionId", target_}, {"mode", "independent"},
                                                       {"pairingCode", code}, {"command", cmd}});
            wait(reply.at("action"), [&](const auto& id) {
                return request(RemotePowerActionOp, {{"id", id}, {"pairingCode", code}}).at("action");
            });
        };
        remote({{"type", "parameters"}, {"channels", Json::array({1})}, {"voltage", 2.0}, {"current", 0.15}});
        const auto set = read().at("channels").at(0);
        require(off(read()) && std::abs(set.at("setVoltage").get<double>() - 2.0) <= 0.05 &&
                std::abs(set.at("setCurrent").get<double>() - 0.15) <= 0.05, u8"回环设定值未确认");
        remote(output(1, true));
        settle();
        auto on = request(RemotePowerStateOp).at("powerState").at("channels").at(0);
        remote(output(1, false));
        require(on.at("output") == true && on.value("voltage", 0.0) > 1.5 && off(read()), u8"回环上下电回读失败");
        log(u8"本机回环 CH1 上下电及回读通过");
    }
    bool confirmShutdown() {
        std::string id;
        {
            std::lock_guard<std::mutex> lock(gate_);
            id = offAction_;
        }
        if (id.empty()) return false;
        const auto until = GetTickCount64() + 15000;
        while (GetTickCount64() < until) {
            const auto action = isRemote_ ? (remote_ ? remote_->Action(id) : Json::object()) : device_.Action(id);
            const auto state = action.value("state", "");
            if (state == "completed") {
                const auto result = isRemote_ ? (remote_ ? remote_->State() : Json::object()) : device_.State();
                return result.value("connected", false) && result.value("connectionId", "") == target_ &&
                       !result.value("readbackStale", false) && !result.value("unconfirmedPowerOff", false) && off(result);
            }
            if (state != "queued" && state != "running") return false;
            Sleep(40);
        }
        return false;
    }
    void runLocal() {
        require(read().value("identity", "").find("IT6332A") != std::string::npos && off(read()), u8"型号或初始输出状态不符");
        log(u8"设备识别及三通道关闭状态通过");
        submit({{"type", "mode"}, {"mode", "independent"}});
        require(read().at("mode") == "independent" && off(read()), u8"独立模式未确认");
        log(u8"独立模式回读通过");
        Json settings = Json::array();
        for (int ch : {1, 2, 3})
            settings.push_back({{"channels", Json::array({ch})}, {"voltage", 1.0}, {"current", 0.1}});
        submit({{"type", "batch"}, {"mode", "independent"}, {"settings", settings}});
        const auto setup = read();
        for (auto& c : setup.at("channels"))
            require(c.at("paramsConfirmed") == true && std::abs(c.at("setVoltage").get<double>() - 1) <= 0.05 &&
                    std::abs(c.at("setCurrent").get<double>() - 0.1) <= 0.05, u8"三通道设定值未确认");
        log(u8"三通道 1 V / 0.1 A 回读通过");
        for (int ch : {1, 2, 3}) {
            require(off(read()), u8"上电前其他通道输出未关闭");
            submit(output(ch, true));
            settle();
            const auto c = read().at("channels").at(ch - 1);
            submit(output(ch, false));
            require(c.at("output") == true && c.value("voltage", 0.0) > 0.5 && c.value("current", -1.0) >= 0 &&
                    off(read()), u8"本地上下电回读失败");
            log("CH" + std::to_string(ch) + u8" 本地上下电回读通过");
        }
        loopback();
        submit({{"type", "clear"}});
        const auto finalState = read();
        require(off(finalState), u8"关闭输出未确认");
        for (const auto& c : finalState.at("channels"))
            require(std::abs(c.at("setVoltage").get<double>()) <= 0.01 &&
                    std::abs(c.at("setCurrent").get<double>()) <= 0.01, u8"归零未确认");
        log(u8"三通道归零并关闭输出，自检通过");
    }
    void runRemote() {
        require(read().value("identity", "").find("IT6332A") != std::string::npos && off(read()), u8"远程型号或初始输出状态不符");
        log(u8"远程设备识别及三通道关闭状态通过");
        submit({{"type", "mode"}, {"mode", "independent"}});
        require(read().at("mode") == "independent" && off(read()), u8"远程独立模式未确认");
        log(u8"远程独立模式回读通过");
        // Remote connections enforce local-only batch; set each channel via the
        // permitted per-channel parameters command and verify remote batch rejection.
        submit({{"type", "parameters"}, {"channels", Json::array({1, 2, 3})}, {"voltage", 1.0}, {"current", 0.1}});
        settle();
        const auto setup = read();
        for (auto& c : setup.at("channels"))
            require(c.at("paramsConfirmed") == true && std::abs(c.at("setVoltage").get<double>() - 1.0) <= 0.05 &&
                    std::abs(c.at("setCurrent").get<double>() - 0.1) <= 0.05, u8"远程三通道设定值未确认");
        log(u8"远程三通道 1 V / 0.1 A 设定及回读通过");
        for (int ch : {1, 2, 3}) {
            require(off(read()), u8"远程上电前其他通道输出未关闭");
            submit(output(ch, true));
            settle();
            const auto c = read().at("channels").at(ch - 1);
            submit(output(ch, false));
            settle();
            require(c.at("output") == true && c.value("voltage", 0.0) > 0.5 && c.value("current", -1.0) >= 0 &&
                    off(read()), u8"远程上下电回读失败");
            log("CH" + std::to_string(ch) + u8" 远程上下电及回读通过");
        }
        // Verify remote safety boundary: remote batch must be rejected by host PowerService.
        Json batchAccepted;
        {
            std::lock_guard<std::mutex> lock(gate_);
            auto cur = read();
            batchAccepted = remote_->Submit({
                {"type", "batch"}, {"mode", "independent"},
                {"settings", Json::array({{{"channels", Json::array({1})}, {"voltage", 1.5}, {"current", 0.1}}})}
            }, cur.value("mode", std::string("independent")));
        }
        const auto batchState = waitAnyOutcome(batchAccepted, [this](const auto& id) { return remote_->Action(id); });
        require(batchState != "completed" && off(read()), u8"远程 batch 越权拦截未生效");
        log(u8"远程禁止 batch 批量改参拦截通过");

        // Verify remote CH1 2.0 V / 0.15 A step + ON/OFF readback.
        submit({{"type", "parameters"}, {"channels", Json::array({1})}, {"voltage", 2.0}, {"current", 0.15}});
        settle();
        const auto ch1Set = read().at("channels").at(0);
        require(off(read()) && std::abs(ch1Set.at("setVoltage").get<double>() - 2.0) <= 0.05 &&
                std::abs(ch1Set.at("setCurrent").get<double>() - 0.15) <= 0.05, u8"远程 CH1 2 V 设定未确认");
        submit(output(1, true));
        settle();
        const auto ch1On = read().at("channels").at(0);
        submit(output(1, false));
        settle();
        require(ch1On.at("output") == true && ch1On.value("voltage", 0.0) > 1.5 && off(read()), u8"远程 CH1 2 V 上下电回读失败");
        log(u8"远程 CH1 2 V / 0.15 A 上下电及回读通过");

        submit({{"type", "clear"}});
        settle();
        const auto finalState = read();
        require(off(finalState), u8"远程关闭输出未确认");
        for (const auto& c : finalState.at("channels"))
            require(std::abs(c.at("setVoltage").get<double>()) <= 0.01 &&
                    std::abs(c.at("setCurrent").get<double>()) <= 0.01, u8"远程归零未确认");
        log(u8"远程三通道归零并关闭输出，远程自检通过");
    }
    void run() {
        bool passed = false;
        try {
            if (isRemote_) runRemote();
            else runLocal();
            passed = true;
        } catch (const std::exception& e) {
            cancel();
            bool confirmed = false;
            try { confirmed = confirmShutdown(); } catch (...) {}
            log(std::string(isRemote_ ? u8"远程自检中止。" : u8"自检中止。") + e.what());
            log(confirmed ? u8"三通道已关闭，请核对设定值" : u8"下电未确认，请立即检查设备输出");
        }
        std::lock_guard<std::mutex> lock(reportMutex_);
        report_["passed"] = passed && !canceled_;
        running_ = false;
    }
public:
    explicit PowerSelfTest(PowerService& device) : device_(device) {}
    ~PowerSelfTest() {
        if (running()) cancel();
        if (worker_.joinable()) worker_.join();
    }
    bool running() const { return running_.load(); }
    Json status() {
        std::lock_guard<std::mutex> lock(reportMutex_);
        Json result = report_;
        result["running"] = running();
        return result;
    }
    void cancel() {
        std::lock_guard<std::mutex> lock(gate_);
        if (!running() || canceled_.exchange(true)) return;
        const Json cmd = {{"type", "output"}, {"enabled", false}, {"channels", Json::array({1, 2, 3})}};
        const auto offCmd = isRemote_
            ? (remote_ ? remote_->Submit(cmd, remote_->State().value("mode", std::string("independent"))) : Json::object())
            : device_.Submit(cmd);
        offAction_ = offCmd.value("id", "");
    }
    void finishStop() {
        cancel();
        if (worker_.joinable()) worker_.join();
    }
    void start(const Json& snapshot) {
        require(!running() && !snapshot.value("task", Json::object()).value("running", false) &&
                off(snapshot) && !snapshot.value("readbackStale", false), u8"自检前请停止任务并确认全部通道关闭");
        if (worker_.joinable()) worker_.join();
        isRemote_ = false;
        remote_ = nullptr;
        target_ = snapshot.at("connectionId");
        offAction_.clear();
        report_ = {{"lines", Json::array()}, {"passed", false}, {"target", target_}, {"remote", false}};
        canceled_ = false;
        running_ = true;
        try { worker_ = std::thread([this] { run(); }); }
        catch (...) { running_ = false; throw; }
    }
    void startRemote(const Json& snapshot, RemotePowerClient& remote) {
        require(!running() && !snapshot.value("task", Json::object()).value("running", false) &&
                off(snapshot) && !snapshot.value("readbackStale", false), u8"远程自检前请停止任务并确认全部通道关闭");
        if (worker_.joinable()) worker_.join();
        isRemote_ = true;
        remote_ = &remote;
        target_ = snapshot.at("connectionId");
        offAction_.clear();
        report_ = {{"lines", Json::array()}, {"passed", false}, {"target", target_}, {"remote", true}};
        canceled_ = false;
        running_ = true;
        try { worker_ = std::thread([this] { run(); }); }
        catch (...) { running_ = false; remote_ = nullptr; isRemote_ = false; throw; }
    }
};
}
