#include "PowerService.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <thread>
#include <vector>
namespace serialctl {
// Stop the real worker at its queue boundary, without sleeping to guess its state.
// Only the test target compiles this seam; the production GUI has no pause API.
struct PowerServiceTestAccess {
    static bool Pause(PowerService &power) {
        std::unique_lock<std::mutex> lock(power.mutex_);
        power.testPauseRequested_ = true;
        power.wake_.notify_all();
        return power.wake_.wait_for(lock, std::chrono::seconds(2), [&] { return power.testWorkerPaused_; });
    }
    static void Resume(PowerService &power) {
        std::lock_guard<std::mutex> lock(power.mutex_);
        power.testPauseRequested_ = false;
        power.wake_.notify_all();
    }
    static size_t Depth(PowerService &power) {
        std::lock_guard<std::mutex> lock(power.mutex_);
        return power.queue_.size();
    }
    static void SetBoardSmokeTestAuthorization(bool authorized) {
        PowerService::testEnabled_ = authorized;
    }
    static void FailNextOutputReadback(PowerService &power) {
        power.FailNextOutputReadbackForTest();
    }
    static void FailNextOutputOffWrite(PowerService &power) {
        power.FailNextOutputOffWriteForTest();
    }
    static void PauseRecoveryOn(PowerService &power) {
        std::lock_guard<std::mutex> lock(power.mutex_);
        power.testPauseRecoveryOn_=true;power.testRecoveryAtOn_=false;
    }
    static bool WaitRecoveryOn(PowerService &power) {
        std::unique_lock<std::mutex> lock(power.mutex_);
        return power.wake_.wait_for(lock,std::chrono::seconds(15),[&]{return power.testRecoveryAtOn_;});
    }
    static void ResumeRecoveryOn(PowerService &power) {
        std::lock_guard<std::mutex> lock(power.mutex_);
        power.testPauseRecoveryOn_=false;power.wake_.notify_all();
    }
    static Json PreserveDisconnectBeforePublishing(PowerService &power) {
        power.Shutdown();
        Json disconnect{{"id", "disconnect"}, {"state", "running"}};
        power.actions_.emplace("disconnect", disconnect);
        power.actions_.emplace("recovery", Json{{"id", "recovery"}, {"state", "running"}});
        power.Disconnect(true, &disconnect);
        return disconnect;
    }
};
} // namespace serialctl
using namespace serialctl;
int failures = 0;
void Expect(bool ok, const char *message) {
    if (!ok) {
        std::cerr << "FAIL " << message << "\n";
        ++failures;
    }
}
Json Wait(PowerService &power, Json action) {
    if (action.contains("error"))
        return action;
    for (int i = 0; i < 100; ++i) {
        auto result = power.Action(action["id"]);
        if (result["state"] != "queued" && result["state"] != "running")
            return result;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return {{"error", "Timeout"}};
}

template <typename Predicate> bool WaitForKeywordTest(Predicate ready) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

void TestKeywordCycle() {
    PowerService power;
    Expect(Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}})).value("state", "") == "completed",
           "Connect keyword test fixture");
    Expect(Wait(power, power.Submit({{"type", "batch"},
                                     {"mode", "independent"},
                                     {"settings", Json::array({Json{{"channels", {1}}, {"voltage", 5.0}, {"current", 1.0}}})}}))
               .value("state", "") == "completed",
           "Save CH1 parameters before keyword cycle");
    using Run = PowerKeywordRun;
    std::vector<Run::Rule> rules{
        {{L"READY", L"go", L"", L"START", L"END", 10, 0}, "READY", "START", "END", {'g', 'o'}, {}},
        {{L"LINK", L"", L"diag", L"START", L"END"}, "LINK", "START", "END", {}, {'d', 'i', 'a', 'g'}},
        {{L"LOGIN", L"", L"unexpected", L"LOGIN WINDOW", L""}, "LOGIN", "LOGIN WINDOW", "", {}, {'x'}},
        {{L"ROUND-MISS", L"", L"check"}, "ROUND-MISS", "", "", {}, {'c', 'h', 'e', 'c', 'k'}}
    };
    std::mutex senderMutex;
    std::vector<std::string> sent;
    Run::Completion firstWrite;
    const auto run = std::make_shared<Run>(1, L"COM fixture", "READY", rules,
        [&](const Bytes &bytes, const std::function<bool()> &allowed, Run::Completion completion, std::wstring &) {
            if (!allowed()) return false;
            std::lock_guard<std::mutex> guard(senderMutex);
            sent.emplace_back(bytes.begin(), bytes.end());
            if (sent.size() == 1) firstWrite = std::move(completion);
            else completion(Run::Delivery::Written, {});
            return true;
        }, [] { return true; }, [](const std::wstring &) {});
    const auto feed = [&](const std::string &bytes) { run->Feed(Bytes(bytes.begin(), bytes.end())); };
    feed("READY START READY END");
    const Json cycle{{"type", "task"}, {"channels", {1}}, {"onMs", 500}, {"offMs", 100}, {"count", 2}};
    Expect(Wait(power, power.Submit(cycle, {}, {}, run)).value("state", "") == "completed",
           "Accept a local keyword cycle");
    Expect(WaitForKeywordTest([&] { return run->Status().state == Run::State::Listening; }), "Open the first detection window");
    feed("REA");
    feed("DY STA");
    feed("RT RE");
    feed("ADY READY EN");
    feed("D READY");
    auto snapshot = run->Status();
    Expect(snapshot.ready && snapshot.counts[0].round == 2 && snapshot.counts[0].window == Run::Window::Closed,
           "Detect split markers and repeated hits only in the configured window");
    Expect(snapshot.counts[1].window == Run::Window::Closed && snapshot.counts[2].window == Run::Window::Waiting,
           "Distinguish zero hits from a detection window that never opens");
    Expect(WaitForKeywordTest([&] { return run->Status().state == Run::State::Draining; }),
           "End detection while waiting for terminal writes");
    Expect(power.State()["channels"][0]["output"] == true, "Do not power off while the terminal write is still in flight");
    {
        std::lock_guard<std::mutex> guard(senderMutex);
        if (firstWrite) firstWrite(Run::Delivery::Written, {});
        else Expect(false, "First action reached the transport");
    }
    Expect(WaitForKeywordTest([&] {
        const auto second = run->Status();
        return second.round == 2 && second.state == Run::State::Listening;
    }), "Open a new window at the next power-on");
    feed("START READY LINK END");
    Expect(WaitForKeywordTest([&] { return run->Status().state == Run::State::Finished; }), "Finish both power rounds");
    snapshot = run->Status();
    Expect(snapshot.counts[0].round == 1 && snapshot.counts[0].total == 3 && snapshot.counts[0].written == 3,
           "Reset per-round counts and retain cumulative captures and writes");
    Expect(snapshot.counts[1].written == 1 && snapshot.counts[2].written == 0 && snapshot.counts[3].written == 2,
           "Execute misses at marker or round end, only for windows that opened");
    {
        std::lock_guard<std::mutex> guard(senderMutex);
        Expect(sent == std::vector<std::string>({"go", "go", "diag", "check", "go", "check"}),
               "Send every hit and miss in capture order");
    }
    Expect(power.State()["channels"][0]["output"] == false, "Normal completion confirms output OFF");

    rules[0].display.hitDelayMs = 2000;
    const auto canceled = std::make_shared<Run>(1, L"COM fixture", "READY", rules,
        [](const Bytes &, const std::function<bool()> &, Run::Completion, std::wstring &) { return false; },
        [] { return true; }, [](const std::wstring &) {});
    Expect(Wait(power, power.Submit(cycle, {}, {}, canceled)).value("state", "") == "completed", "Start cancel fixture");
    Expect(WaitForKeywordTest([&] { return canceled->Status().state == Run::State::Listening; }), "Listen before cancel");
    canceled->Feed(Bytes{'S','T','A','R','T',' ','R','E','A','D','Y'});
    const auto stop = power.Submit({{"type", "stop"}});
    Expect(!canceled->Active() && canceled->Status().counts[0].canceled == 1,
           "Accepting Stop immediately revokes a delayed command");
    Expect(Wait(power, stop).value("state", "") == "completed", "Stop turns the test outputs off");

    // Verify multi-command chains, PauseAll/Resume, PowerOffContinue, and StopTest/RunCommandsStopTest actions.
    std::vector<Run::Rule> actionRules;
    {
        Run::Rule multi;
        multi.display.keyword = L"DUPLEX";
        multi.keyword = "DUPLEX";
        multi.hitAction = PowerKeywordAction::RunCommands;
        multi.missAction = PowerKeywordAction::None;
        multi.hitCommands = {{Bytes{'c', '1'}, L"cmd1", 10, 10}, {Bytes{'c', '2'}, L"cmd2", 10, 0}};
        actionRules.push_back(std::move(multi));

        Run::Rule pauseRule;
        pauseRule.display.keyword = L"HOLD";
        pauseRule.keyword = "HOLD";
        pauseRule.hitAction = PowerKeywordAction::PauseAll;
        actionRules.push_back(std::move(pauseRule));

        Run::Rule cutRule;
        cutRule.display.keyword = L"CUT";
        cutRule.keyword = "CUT";
        cutRule.hitAction = PowerKeywordAction::PowerOffContinue;
        actionRules.push_back(std::move(cutRule));

        Run::Rule stopCmdRule;
        stopCmdRule.display.keyword = L"FINISH";
        stopCmdRule.keyword = "FINISH";
        stopCmdRule.hitAction = PowerKeywordAction::RunCommandsStopTest;
        stopCmdRule.hitCommands = {{Bytes{'b', 'y', 'e'}, L"bye", 0, 0}};
        actionRules.push_back(std::move(stopCmdRule));
    }
    sent.clear();
    const auto advancedRun = std::make_shared<Run>(2, L"COM fixture", "", actionRules,
        [&](const Bytes &bytes, const std::function<bool()> &allowed, Run::Completion completion, std::wstring &) {
            if (!allowed()) return false;
            std::lock_guard<std::mutex> guard(senderMutex);
            sent.emplace_back(bytes.begin(), bytes.end());
            completion(Run::Delivery::Written, {});
            return true;
        }, [] { return true; }, [](const std::wstring &) {});
    const Json longCycle{{"type", "task"}, {"channels", {1}}, {"onMs", 600}, {"offMs", 100}, {"count", 3}};
    Expect(Wait(power, power.Submit(longCycle, {}, {}, advancedRun)).value("state", "") == "completed",
           "Start multi-command and power-action cycle");
    Expect(WaitForKeywordTest([&] { return advancedRun->Status().state == Run::State::Listening; }), "Listen in round 1");
    advancedRun->Feed(Bytes{'D', 'U', 'P', 'L', 'E', 'X'});
    Expect(WaitForKeywordTest([&] {
        std::lock_guard<std::mutex> guard(senderMutex);
        return sent == std::vector<std::string>({"c1", "c2"});
    }), "Execute child commands sequentially");

    advancedRun->Feed(Bytes{'H', 'O', 'L', 'D'});
    Expect(WaitForKeywordTest([&] { return advancedRun->Status().state == Run::State::Paused; }),
           "PauseAll freezes keyword execution and power task");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    Expect(power.State()["task"].value("paused", false) && power.State()["channels"][0]["output"] == true,
           "Power outputs hold steady while paused");
    Expect(advancedRun->Resume(), "Resume paused keyword cycle");
    Expect(WaitForKeywordTest([&] { return !power.State()["task"].value("paused", false); }),
           "Clear paused flag upon Resume");

    advancedRun->Feed(Bytes{'C', 'U', 'T'});
    Expect(WaitForKeywordTest([&] {
        const auto s = advancedRun->Status();
        return s.round == 2 && s.state == Run::State::Listening;
    }), "PowerOffContinue ends current ON phase early and advances to round 2");

    advancedRun->Feed(Bytes{'F', 'I', 'N', 'I', 'S', 'H'});
    Expect(WaitForKeywordTest([&] { return advancedRun->Status().state == Run::State::Finished; }),
           "RunCommandsStopTest writes command then finishes test cleanly");
    {
        std::lock_guard<std::mutex> guard(senderMutex);
        Expect(sent == std::vector<std::string>({"c1", "c2", "bye"}),
               "Verify exact command sequence across multi-command and stop actions");
    }
    Expect(!power.State()["task"].value("running", false) && power.State()["channels"][0]["output"] == true,
           "StopTest/RunCommandsStopTest stops automation while preserving current output state");
    Expect(Wait(power, power.Submit({{"type", "output"}, {"channels", {1}}, {"enabled", false}})).value("state", "") == "completed",
           "Restore output off cleanly");
}

void TestBoundRemoteCommands() {
    PowerService power;
    const Json connect{{"type", "connect"}, {"backend", "simulation"}};
    Expect(Wait(power, power.Submit(connect)).value("state", "") == "completed", "Connect remote power fixture");
    Expect(Wait(power, power.Submit({{"type", "batch"},
                                     {"mode", "independent"},
                                     {"settings", Json::array({
                                         Json{{"channels", {1}}, {"voltage", 5.0}, {"current", 1.0}},
                                         Json{{"channels", {2}}, {"voltage", 5.0}, {"current", 1.0}}
                                     })}}))
               .value("state", "") == "completed",
           "Save CH1 and CH2 parameters before remote output test");
    const auto connection = power.State().at("connectionId").get<std::string>();
    const Json remoteOn{{"type", "output"}, {"channels", {1}}, {"enabled", true}, {"source", "remote-power:1"}};
    Expect(power.Submit(remoteOn, connection, "series").contains("error"), "Reject a stale remote mode");
    const bool paused = PowerServiceTestAccess::Pause(power);
    const auto remote = power.Submit(remoteOn, connection, "independent");
    const auto local = power.Submit({{"type", "output"}, {"channels", {2}}, {"enabled", true}});
    power.CancelRemotePending("remote-power:1");
    PowerServiceTestAccess::Resume(power);
    Expect(paused && Wait(power, remote).value("state", "") == "canceled", "Release cancels only queued remote work");
    Expect(Wait(power, local).value("state", "") == "completed" && power.State()["channels"][1]["output"] == true,
           "Local controls still operate the physical connection");
    const auto disconnect = Wait(power, power.Submit({{"type", "disconnect"}, {"preserveOutputs", true}}));
    if (disconnect.value("state", "") != "completed") std::cerr << "Disconnect receipt: " << disconnect.dump() << '\n';
    Expect(disconnect.value("state", "") == "completed" && disconnect.value("transportDisconnected", false),
           "Disconnect fixture before reconnect");
    Expect(Wait(power, power.Submit(connect)).value("state", "") == "completed", "Reconnect fixture");
    Expect(power.Submit(remoteOn, connection, "independent").contains("error"), "Reject commands bound to the old connection");
}

void TestPreserveDisconnectPublication() {
    PowerService power;
    const auto result = PowerServiceTestAccess::PreserveDisconnectBeforePublishing(power);
    Expect(power.Action("disconnect").value("state", "") == "running",
           "Preserving outputs keeps the disconnect action running until its final receipt is published");
    Expect(power.Action("recovery").value("state", "") == "canceled",
           "Preserving outputs cancels other running work");
    Expect(result.value("state", "") == "completed" && result.value("offConfirmation", "") == "preserved",
           "The final disconnect receipt reports preserved outputs");
}

void TestConnectScpiDiagnostics() {
    const std::vector<std::pair<std::string, std::string>> scenarios = {
        {"*IDN?", "identify"},
        {"OUTP:TRAC?", "read_mode"},
        {"INST:NSEL?", "zero_outputs_ch1"},
        {"MEAS:VOLT?", "initial_poll"}
    };
    for (const auto &scenario : scenarios) {
        PowerService power;
        const auto result = Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"},
                                                      {"testFailQuery", scenario.first}}));
        const auto error = result.value("error", std::string());
        Expect(result.value("state", "") == "failed" && result.value("stage", "") == scenario.second &&
                   error.find("Power connect [" + scenario.second + "]") != std::string::npos &&
                   error.find(scenario.first) != std::string::npos,
               "Failed connect identifies the precise stage and SCPI query");
        const auto state = power.State();
        Expect(!state.value("connected", false), "Failed connection releases transport");
        const auto diagnostic = state.value("lastConnectDiagnostic", Json::object());
        Expect(diagnostic.value("stage", "") == scenario.second && diagnostic.value("error", "") == error,
               "Failed connection retains accessible diagnostics");
        bool hasError = false;
        for (const auto &row : result.value("scpiTrace", Json::array())) {
            if (row.value("direction", "") == "ERROR" && row.value("command", "") == scenario.first) hasError = true;
            Expect(row.value("command", "") != "*RST" && row.value("command", "") != "CHAN:OUTP ON",
                   "Connection failure does not reset or enable supply");
        }
        Expect(hasError, "Failed query is present in SCPI trace");
    }
    {
        PowerService power;
        const auto result = Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"},
                                                      {"testFailRemoteWrite", true}}));
        Expect(result.value("state", "") == "failed" && result.value("stage", "") == "enter_remote" &&
                   result.value("error", std::string()).find("remote-mode write failure") != std::string::npos,
               "Remote-control write errors are reported at the correct stage");
        Expect(!power.State().value("connected", false), "Failed remote-mode initialization disconnects");
    }
    {
        PowerService power;
        const auto result = Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}}));
        Expect(result.value("state", "") == "completed", "Simulated power connection completes");
        const auto trace = result.value("scpiTrace", Json::array());
        auto position = [&](const std::string &command) {
            size_t index = 0;
            for (const auto &row : trace) {
                if (row.value("direction", "") == "TX" && row.value("command", "") == command) return index;
                ++index;
            }
            return trace.size();
        };
        Expect(position("*IDN?") < position("SYST:REM") &&
                   position("SYST:REM") < position("OUTP:TRAC?") &&
                   position("OUTP:TRAC?") < position("INST:NSEL 1") &&
                   position("INST:NSEL 1") < position("CHAN:OUTP OFF"),
               "Identity precedes remote-control request and subsequent queries");
        Expect(power.State().value("connected", false) &&
                   power.State().value("lastConnectDiagnostic", Json::object()).value("stage", "") == "complete",
               "Successful connection retains diagnostics");
        for (const auto &row : trace)
            Expect(row.value("command", "") != "*RST" && row.value("command", "") != "CHAN:OUTP ON",
                   "Connection neither resets nor enables the output");
    }
}

void TestNativeRecoveryTimingAndCancel() {
    PowerService power;
    Expect(Wait(power,power.Submit({{"type","connect"},{"backend","simulation"}})).value("state","")=="completed", "Recovery fixture uses controlled device transport only");
    Expect(Wait(power,power.Submit({{"type","batch"},{"mode","independent"},
        {"settings",Json::array({Json{{"channels",{1}},{"voltage",5.0},{"current",1.0}}})}})).value("state","")=="completed",
        "Confirm CH1 parameters before recovery test");
    const auto ready=power.State();
    auto recovery=power.Submit({{"type","recover"},{"channels",{1}},{"identity",ready["identity"]},{"mode",ready["mode"]}});
    Json result;
    for(int i=0;i<300;++i) {
        result=power.Action(recovery.at("id"));
        if(result.value("state","")=="completed" || result.value("state","")=="failed") break;
        if(result.value("phase","")=="off_wait") {
            const auto observed=power.State();
            // Action and State are separate snapshots. The worker may legally
            // submit ON after the deadline between these reads. Only assert
            // OFF for a state observed before that deadline; final submission
            // timestamps below still verify the complete >=10000ms interval.
            if(GetTickCount64()<result.at("notBeforeOn").get<std::uint64_t>())
                Expect(observed["channels"][0]["output"]==false,"Confirmed-OFF channel stays off throughout native wait");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    Expect(result.value("state","")=="completed" && result.contains("onSubmittedAt") && result.contains("offConfirmedAt") &&
        result["onSubmittedAt"].get<std::uint64_t>()-result["offConfirmedAt"].get<std::uint64_t>()>=10000,
        "Native recovery never submits ON before 10000ms after actual OFF readback");
    Expect(power.State()["channels"][0]["output"]==true && power.State()["channels"][1]["output"]==false,
        "Recovery readback energizes only the selected channel");
    auto canceled=power.Submit({{"type","recover"},{"channels",{1}},{"identity",ready["identity"]},{"mode",ready["mode"]}});
    for(int i=0;i<100 && power.Action(canceled.at("id")).value("phase","")!="off_wait";++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    Expect(Wait(power,power.Submit({{"type","stop"}})).value("state","")=="completed", "Stop cancels pending recovery");
    Expect(power.Action(canceled.at("id")).value("state","")=="canceled" && power.State()["channels"][0]["output"]==false,
        "Stopped recovery remains OFF and reports canceled rather than completed");
    auto early=Wait(power,power.Submit({{"type","output"},{"channels",{1}},{"enabled",true}}));
    Expect(early.value("state","")=="completed" && power.State().value("connected",false) && power.State()["channels"][0]["output"]==true,
        "Direct ON succeeds without 10s OFF interval cooldown");
}

void TestStopDuringRecoveryReadback() {
    PowerService power;
    Expect(Wait(power,power.Submit({{"type","connect"},{"backend","simulation"}})).value("state","")=="completed","Readback-race fixture connects controlled transport");
    const auto ready=power.State();
    PowerServiceTestAccess::PauseRecoveryOn(power);
    auto recovery=power.Submit({{"type","recover"},{"channels",{1}},{"identity",ready["identity"]},{"mode",ready["mode"]}});
    const bool paused=PowerServiceTestAccess::WaitRecoveryOn(power);
    Expect(paused,"Worker reaches native post-select readback boundary after the full OFF interval");
    auto stop=power.Submit({{"type","stop"}});
    Expect(!stop.contains("error") && stop.value("state","")=="queued","Stop accepts immediately while device worker is inside output preparation");
    PowerServiceTestAccess::ResumeRecoveryOn(power);
    Expect(Wait(power,stop).value("state","")=="completed","Queued stop completes after readback resumes");
    const auto action=power.Action(recovery.at("id"));
    Expect(action.value("state","")=="canceled" && !action.contains("onStartedAt"),"Canceled recovery must never reach an ON submission");
    const auto state=power.State();
    Expect(state.value("connected",false) && state["channels"][0]["output"]==false,"Readback-time stop leaves the device connected and confirmed OFF");
    for(const auto &line : state.value("testWrites",Json::array()))
        Expect(line!="CHAN:OUTP ON","Actual simulated SCPI trace contains no ON after readback-time stop");
}

void TestQueuedRecoveryCanceledBeforeStart() {
    PowerService power;
    Expect(Wait(power,power.Submit({{"type","connect"},{"backend","simulation"}})).value("state","")=="completed","Queued-cancel fixture connects controlled transport");
    const auto ready=power.State();
    const bool paused=PowerServiceTestAccess::Pause(power);
    Expect(paused,"Worker pauses before the recovery is executed");
    if(!paused) return;
    auto recovery=power.Submit({{"type","recover"},{"channels",{1}},{"identity",ready["identity"]},{"mode",ready["mode"]}});
    Expect(!recovery.contains("error") && recovery.value("state","")=="queued","Recovery waits in the queue while the worker is paused");
    // A mode change invalidates the recovery epoch at acceptance but, unlike
    // stop, leaves the recover command queued, so the worker really reaches
    // "Recovery canceled before start" when it dequeues the stale recovery.
    auto mode=power.Submit({{"type","mode"},{"mode","independent"}});
    Expect(!mode.contains("error"),"Epoch-invalidating command is accepted behind the queued recovery");
    PowerServiceTestAccess::Resume(power);
    const auto action=Wait(power,recovery);
    Expect(action.value("state","")=="canceled","Recovery canceled before start reports canceled, not failed");
    Expect(action.value("error","")=="Recovery canceled before start","Cancellation reason is the pre-start epoch check");
    Expect(!action.contains("onStartedAt"),"Recovery canceled before start never reaches ON");
    Wait(power,mode);
    const auto state=power.State();
    Expect(!state.contains("error"),"Canceled recovery does not pollute the global error state");
    Expect(state["channels"][0]["output"]==false,"Recovery canceled before start leaves the channel OFF");
    for(const auto &line : state.value("testWrites",Json::array()))
        Expect(line!="CHAN:OUTP ON","Canceled queued recovery issues no ON command");
    // Stop cancels a queued recovery at acceptance; the final state is canceled too.
    const bool pausedAgain=PowerServiceTestAccess::Pause(power);
    Expect(pausedAgain,"Worker pauses again for the stop variant");
    if(!pausedAgain) return;
    auto second=power.Submit({{"type","recover"},{"channels",{1}},{"identity",ready["identity"]},{"mode",ready["mode"]}});
    auto stop=power.Submit({{"type","stop"}});
    Expect(!second.contains("error") && !stop.contains("error"),"Recovery and stop are both accepted while paused");
    PowerServiceTestAccess::Resume(power);
    Expect(Wait(power,stop).value("state","")=="completed","Stop completes after the worker resumes");
    Expect(power.Action(second.at("id")).value("state","")=="canceled","Stop leaves the queued recovery canceled");
}

void TestSafetyAtCapacity(Json safety) {
    PowerService power;
    Expect(Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}}))["state"] == "completed",
           "capacity test connects the production simulated backend");
    Expect(Wait(power, power.Submit({{"type", "batch"},
                                     {"mode", "independent"},
                                     {"settings", Json::array({
                                         Json{{"channels", {1}}, {"voltage", 5.0}, {"current", 1.0}},
                                         Json{{"channels", {2}}, {"voltage", 5.0}, {"current", 1.0}},
                                         Json{{"channels", {3}}, {"voltage", 3.3}, {"current", 1.0}}
                                     })}}))["state"] == "completed",
           "capacity test saves parameters before output ON");
    Wait(power, power.Submit({{"type", "output"}, {"channels", {3}}, {"enabled", true}}));
    Wait(power, power.Submit({{"type", "task"}, {"channels", {1}},
                             {"onMs", 10000}, {"offMs", 10000}, {"count", 10}}));
    const bool paused = PowerServiceTestAccess::Pause(power);
    Expect(paused, "worker acknowledges pause before the queue is filled");
    if (!paused) return;

    std::vector<std::string> pending;
    for (int i = 0; i < 128; ++i) {
        auto action = power.Submit({{"type", "output"}, {"channels", {2}}, {"enabled", true},
                                    {"requestId", "capacity-on-" + std::to_string(i)}});
        Expect(!action.contains("error"), "all 128 pending ON commands are accepted");
        if (!action.contains("error")) pending.push_back(action["id"]);
    }
    Expect(PowerServiceTestAccess::Depth(power) == 128, "test reaches the actual queue capacity");
    auto invalid = power.Submit({{"type", "output"}, {"channels", {4}}, {"enabled", false}});
    Expect(invalid.contains("error") && PowerServiceTestAccess::Depth(power) == 128,
           "invalid safety request does not cancel queued work");
    auto conflict = power.Submit({{"type", "output"}, {"channels", {2}}, {"enabled", false},
                                  {"requestId", "capacity-on-0"}});
    Expect(conflict.contains("error") && PowerServiceTestAccess::Depth(power) == 128,
           "conflicting request ID does not cancel queued work");

    auto accepted = power.Submit(safety);
    Expect(!accepted.contains("error") && accepted.value("state", "") == "queued",
           "OFF/stop/disconnect at capacity is accepted as queued, not completed");
    Expect(PowerServiceTestAccess::Depth(power) == 1, "safety command replaces the pending ON backlog");
    for (const auto &id : pending)
        Expect(power.Action(id).value("state", "") == "canceled", "every stale pending ON is canceled");
    PowerServiceTestAccess::Resume(power);

    auto result = Wait(power, accepted);
    Expect(result.value("state", "") == "completed", "accepted safety command executes on the real worker");
    auto state = power.State();
    if (safety["type"] == "disconnect") {
        Expect(!state.value("connected", true) && state["channels"][0]["output"].is_null(),
               "disconnect does not report a known output after losing the transport");
    } else {
        Expect(state["channels"][0]["output"] == false && state["channels"][1]["output"] == false &&
                   state["channels"][2]["output"] == true,
               "selected/owned CH1 is off, canceled CH2 ON never executes, unselected CH3 stays on");
    }
}

void TestSafetyReserveAndCoalescing() {
    PowerService power;
    const bool paused = PowerServiceTestAccess::Pause(power);
    Expect(paused, "worker pause is deterministic for reserve testing");
    if (!paused) return;
    Json first = {{"type", "parameters"}, {"channels", {1}}, {"voltage", 1}, {"current", 1},
                  {"requestId", "ordinary-0"}};
    auto original = power.Submit(first);
    for (int i = 1; i < 128; ++i) {
        auto command = first;
        command["requestId"] = "ordinary-" + std::to_string(i);
        Expect(!power.Submit(command).contains("error"), "noncancelable backlog reaches 128");
    }
    Expect(power.Submit(first).value("id", "") == original.value("id", "missing"),
           "identical request is returned without reenqueueing even when full");
    auto extra = first;
    extra["requestId"] = "ordinary-overflow";
    Expect(power.Submit(extra).contains("error"), "ordinary overflow is still rejected");
    Json previous = Json::array();

    // Seven nonempty channel sets, stop and disconnect: at most nine safety slots.
    // Reverse channel order to check semantic scope, not JSON array ordering.
    for (int repeat = 0; repeat < 40; ++repeat) {
        for (int mask = 1; mask < 8; ++mask) {
            Json channels = Json::array();
            for (int channel = 3; channel >= 1; --channel)
                if (mask & (1 << (channel - 1))) channels.push_back(channel);
            if (repeat % 2) std::reverse(channels.begin(), channels.end());
            auto off = power.Submit({{"type", "output"}, {"channels", channels}, {"enabled", false},
                                      {"source", repeat % 2 ? "local" : "network"}});
            Expect(!off.contains("error"), "each OFF scope has reserved capacity");
            if (repeat == 0) previous.push_back(off);
            if (repeat == 1 && !previous[mask - 1].contains("error"))
                Expect(power.Action(previous[mask - 1]["id"]).value("state", "") == "canceled",
                       "coalescing reports superseded OFF as canceled, never completed");
            Expect(PowerServiceTestAccess::Depth(power) <= 137, "repeated OFF cannot grow the queue without bound");
        }
        Expect(!power.Submit({{"type", "stop"}}).contains("error"), "stop has reserved capacity");
        Expect(!power.Submit({{"type", "disconnect"}}).contains("error"), "disconnect has reserved capacity");
        Expect(PowerServiceTestAccess::Depth(power) == 137, "all safety scopes coexist in a bounded queue");
    }
    Expect(power.Action(original["id"]).value("state", "") == "queued",
           "safety reserve does not evict unrelated ordinary work");
    power.Shutdown(); // Must wake a paused worker and reject all further work.
    Expect(power.Submit({{"type", "stop"}}).contains("error") && PowerServiceTestAccess::Depth(power) == 0,
           "shutdown remains authoritative and drains the test queue");
}

void TestSafetyReadbackFailureAtCapacity() {
    PowerService power;
    auto ready = Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}}));
    Expect(ready.value("state", "") == "completed", "readback fault starts after initial identification");
    const bool paused = PowerServiceTestAccess::Pause(power);
    Expect(paused, "readback fault worker pauses before saturation");
    if (!paused) return;
    PowerServiceTestAccess::FailNextOutputReadback(power);
    for (int i = 0; i < 128; ++i)
        Expect(!power.Submit({{"type", "output"}, {"channels", {2}}, {"enabled", true}}).contains("error"),
               "readback fault test fills all ordinary slots");
    auto off = power.Submit({{"type", "output"}, {"channels", {1}}, {"enabled", false}, {"source", "network"}});
    Expect(!off.contains("error"), "OFF is admitted before the readback fault occurs");
    PowerServiceTestAccess::Resume(power);
    auto failed = Wait(power, off);
    const auto state = power.State();
    Expect(failed.value("state", "") == "failed" && failed.contains("error") &&
               !state.value("connected", true) && state["channels"][0]["output"].is_null(),
           "failed OFF readback remains failed/unknown, never confirmed off");
}

void TestDisconnectOutputConfirmation(const std::string &scenario) {
    PowerService power;
    Expect(Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}})).value("state", "") == "completed",
           "Connected simulation for disconnect test");
    Expect(Wait(power, power.Submit({{"type", "batch"},
                                     {"mode", "independent"},
                                     {"settings", Json::array({
                                         Json{{"channels", {1}}, {"voltage", 5.0}, {"current", 1.0}},
                                         Json{{"channels", {2}}, {"voltage", 5.0}, {"current", 1.0}}
                                     })}})).value("state", "") == "completed",
           "Save CH1/CH2 parameters for disconnect test");
    Expect(Wait(power, power.Submit({{"type", "output"}, {"channels", {1, 2}}, {"enabled", true}})).value("state", "") == "completed",
           "Both owned and unowned channel start with verified ON readback");
    Expect(Wait(power, power.Submit({{"type", "task"}, {"channels", {1}}, {"onMs", 200}, {"offMs", 60000}, {"count", 1}})).value("state", "") == "completed",
           "Task owns CH1 only");
    const bool paused = PowerServiceTestAccess::Pause(power);
    Expect(paused, "paused worker for disconnect fault injection");
    if (!paused) return;
    const auto before = power.State();
    if (scenario == "write") PowerServiceTestAccess::FailNextOutputOffWrite(power);
    if (scenario == "readback") PowerServiceTestAccess::FailNextOutputReadback(power);
    const bool preserve = scenario == "preserved";
    auto disconnect = power.Submit({{"type", "disconnect"}, {"source", "local"}, {"preserveOutputs", preserve}});
    PowerServiceTestAccess::Resume(power);
    const auto result = Wait(power, disconnect);
    const auto state = power.State();
    Expect(result.value("transportDisconnected", false) == true, "transportDisconnected is true");
    Expect(!state.value("connected", true), "power transport disconnected");
    const auto writes = state.value("testWrites", Json::array());
    auto selected = std::string();
    unsigned offWrites = 0;
    for (size_t index = before.value("testWrites", Json::array()).size(); index < writes.size(); ++index) {
        const auto line = writes[index].get<std::string>();
        if (line.rfind("INST:NSEL ", 0) == 0) selected = line;
        if (line == "CHAN:OUTP OFF") {
            Expect(selected == "INST:NSEL 1" || (scenario == "confirmed" && selected == "INST:NSEL 2"),
                   "Disconnect only sends OFF to active/owned channels");
            ++offWrites;
        }
    }
    const auto offResults = result.value("offResults", Json::array());
    std::cout << "disconnect " << scenario << ": " << result.dump() << ", outputs="
              << Json::array({state["channels"][0]["output"], state["channels"][1]["output"], state["channels"][2]["output"]}).dump()
              << ", offWrites=" << offWrites << '\n';
    if (scenario == "write" || scenario == "readback") {
        Expect(result.value("state", "") == "failed" && result.value("offConfirmation", "") == "failed",
               "OFF write and readback failures leave the disconnect action failed");
        Expect(result.value("unconfirmedChannels", Json::array()) == Json::array({1}), "Only owned CH1 has an unconfirmed OFF");
        Expect(offResults.size() == 1 && offResults[0]["state"] == "unknown" &&
               offResults[0]["error"] ==
                   (scenario == "write" ? "SCPI command 'CHAN:OUTP OFF': Simulated OFF write failure"
                                        : "SCPI query 'CHAN:OUTP?': Simulated output readback timeout"),
               "Disconnect action retains the actual stage and error");
        const unsigned expectedOffWrites = scenario == "write" ? 2u : 1u;
        Expect(offWrites == expectedOffWrites && state["channels"][0]["output"].is_null(),
               "Readback failure does not repeat OFF write; write failure confirms still-ON before retry");
        const auto repeated = Wait(power, power.Submit({{"type", "disconnect"}}));
        Expect(repeated.value("offConfirmation", "") == "not_required" && power.State().value("unconfirmedPowerOff", false),
               "Repeating disconnect cannot clear an unconfirmed OFF");
        const auto unread = Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}, {"testFailAfterReads", 6}}));
        Expect(unread.value("state", "") == "failed" && power.State().value("unconfirmedPowerOff", false) &&
               power.State()["unconfirmedPowerOffChannels"] == Json::array({1}), "Reconnect that fails readback cannot clear the warning");
        const auto read = Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}}));
        Expect(read.value("state", "") == "completed" && !power.State().value("unconfirmedPowerOff", true),
               "Successful hardware readback clears the unconfirmed OFF warning");
    } else if (preserve) {
        Expect(result.value("state", "") == "completed" && result.value("offConfirmation", "") == "preserved" &&
               offResults.empty() && offWrites == 0 && state.value("readbackStale", false) &&
               state["channels"][0]["output"] == true && state["channels"][1]["output"] == true,
               "Preserve outputs does not write OFF and retains both last readings");
    } else {
        Expect(result.value("state", "") == "completed" && result.value("offConfirmation", "") == "confirmed" &&
               offResults.size() == 2 && offResults[0]["state"] == "confirmed" && offResults[0]["output"] == false &&
               offResults[1]["state"] == "confirmed" && offResults[1]["output"] == false && offWrites == 2,
               "Successful disconnect writes and confirms OFF for active CH1 and CH2");
    }
}

void TestConnectZeroingAndFailures() {
    // 1. Pre-existing non-zero settings and active outputs must be cleared and verified on connect.
    {
        PowerService power;
        const auto connect = Wait(power, power.Submit({
            {"type", "connect"},
            {"backend", "simulation"},
            {"testInitialMode", "independent"},
            {"testInitialChannels", Json::array({
                Json{{"voltage", 12.0}, {"current", 2.5}, {"output", true}},
                Json{{"voltage", 5.0}, {"current", 1.0}, {"output", true}},
                Json{{"voltage", 3.3}, {"current", 0.5}, {"output", false}}
            })}
        }));
        Expect(connect["state"] == "completed", "Connect with pre-existing non-zero outputs completes");
        const auto st = power.State();
        Expect(st["connected"] == true, "Connected flag is true after zeroing");
        for (int i = 0; i < 3; ++i) {
            Expect(st["channels"][i]["paramsConfirmed"] == false &&
                       st["channels"][i]["output"] == false &&
                       st["channels"][i]["setVoltage"] == 0.0 &&
                       st["channels"][i]["setCurrent"] == 0.0,
                   "Each channel is OFF / 0 V / 0 A and unconfirmed after connect");
        }
        Expect(Wait(power, power.Submit({{"type", "output"}, {"channels", {1}}, {"enabled", true}})).value("state", "") == "failed",
               "Direct output ON is rejected before saving parameters");
        const auto writes = st.value("testWrites", Json::array());
        Expect(std::count(writes.begin(), writes.end(), Json("SYST:BEEP")) == 1,
               "Connect triggers SYST:BEEP exactly once after zeroing readback");
        const auto disc = Wait(power, power.Submit({{"type", "disconnect"}}));
        Expect(disc["state"] == "completed", "Active disconnect succeeds");
        const auto afterDisc = power.State();
        Expect(afterDisc["connected"] == false && afterDisc["disconnectReason"] == "manual" &&
                   afterDisc["connectionLost"] == false,
               "Active disconnect records manual disconnect state");
        const auto discWrites = afterDisc.value("testWrites", Json::array());
        Expect(std::count(discWrites.begin(), discWrites.end(), Json("SYST:BEEP")) == 2,
               "Active disconnect triggers SYST:BEEP once before closing transport");
    }
    // 2. Combined mode (series) connect zeroing.
    {
        PowerService power;
        const auto connect = Wait(power, power.Submit({
            {"type", "connect"},
            {"backend", "simulation"},
            {"testInitialMode", "series"},
            {"testInitialChannels", Json::array({
                Json{{"voltage", 10.0}, {"current", 2.0}, {"output", true}},
                Json{{"voltage", 10.0}, {"current", 2.0}, {"output", true}},
                Json{{"voltage", 3.3}, {"current", 1.0}, {"output", true}}
            })}
        }));
        Expect(connect["state"] == "completed" && power.State()["mode"] == "series",
               "Combined series mode zeroing on connect succeeds");
        for (int i = 0; i < 3; ++i)
            Expect(power.State()["channels"][i]["output"] == false &&
                       power.State()["channels"][i]["setVoltage"] == 0.0 &&
                       power.State()["channels"][i]["setCurrent"] == 0.0,
                   "Combined mode connect leaves all 3 channels OFF / 0 V / 0 A");
    }
    // 3. Any channel failing verify_zero blocks connection and task start, reporting stage & channel.
    for (int ch = 1; ch <= 3; ++ch) {
        PowerService power;
        const auto fail = Wait(power, power.Submit({
            {"type", "connect"},
            {"backend", "simulation"},
            {"testZeroFailChannel", ch},
            {"testZeroFailField", "voltage"}
        }));
        Expect(fail["state"] == "failed" &&
                   fail.value("stage", std::string()) == ("verify_zero_ch" + std::to_string(ch)) &&
                   fail.value("error", std::string()).find("CH" + std::to_string(ch)) != std::string::npos,
               "Zeroing verification failure reports exact stage and channel");
        Expect(power.State()["connected"] == false, "Failed zeroing keeps supply disconnected");
        Expect(Wait(power, power.Submit({{"type", "task"}, {"channels", {ch}}, {"onMs", 100}, {"offMs", 100}, {"count", 1}}))["state"] == "failed",
               "Cannot start cycle task when connect zeroing failed");
    }
    // 4. Unexpected connection loss marks connectionLost=true and outputs unknown.
    {
        PowerService power;
        Expect(Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}, {"testFailAfterReads", 47}}))["state"] == "completed",
               "Connect succeeds before scheduled communication loss");
        for (int i = 0; i < 120 && power.State()["connected"] == true; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const auto st = power.State();
        Expect(st["connected"] == false && st["connectionLost"] == true &&
                   st["disconnectReason"] == "lost" && st["unconfirmedPowerOff"] == true &&
                   st["channels"][0]["output"].is_null() && st["channels"][0]["paramsConfirmed"] == false,
               "Unexpected loss marks connectionLost and outputs unknown");
    }
}

void TestBoardSmokeReservation() {
    std::atomic_bool cancel{false};
    PowerService power;
    const auto connected = Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}}));
    Expect(connected.value("state", "") == "completed", "Connect board smoke power fixture");
    const auto id = power.State().value("connectionId", std::string());
    const Json on{{"type", "output"}, {"channels", {1}}, {"enabled", true}};
    const Json off{{"type", "output"}, {"channels", {1}}, {"enabled", false}};
    Expect(!power.ReserveBoardSmoke("locked", id, 1, cancel), "Board smoke respects the local authorization gate");
    PowerServiceTestAccess::SetBoardSmokeTestAuthorization(true);
    Expect(!power.ReserveBoardSmoke("stale", "old connection", 1, cancel), "Reject stale power binding");
    Expect(!power.ReserveBoardSmoke("unsaved", id, 1, cancel), "Board smoke rejects unconfirmed power parameters");
    Expect(Wait(power, power.Submit({{"type", "parameters"}, {"channels", {1}},
                                     {"voltage", 3.3}, {"current", 1.0}})).value("state", "") == "completed",
           "Save board smoke channel parameters before reserving power");
    Expect(power.ReserveBoardSmoke("smoke", id, 1, cancel), "Reserve observed OFF channel");
    Expect(power.Submit(on).contains("error"), "Independent ON cannot race a board smoke run");
    Expect(Wait(power, power.Submit(on, id, "independent", {}, "smoke")).value("state", "") == "completed",
           "Board smoke owner can turn on the selected output");
    Expect(Wait(power, power.Submit(off)).value("state", "") == "completed" && cancel,
           "Emergency OFF overrides a board smoke run and signals cancellation");
    Expect(power.Submit(on, id, "independent", {}, "smoke").contains("error"), "Canceled owner cannot turn power back on");
    power.ReleaseBoardSmoke("smoke");
    Expect(Wait(power, power.Submit(on)).value("state", "") == "completed", "Normal controls resume after release");
    Expect(Wait(power, power.Submit(off)).value("state", "") == "completed", "Restore fixture output to OFF");
    PowerServiceTestAccess::SetBoardSmokeTestAuthorization(false);
}

void TestShutdownTurnsOffManualOutputs() {
    PowerService power;
    Expect(Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}})).value("state", "") == "completed",
           "Connect simulation for shutdown manual-OFF test");
    Expect(Wait(power, power.Submit({{"type", "batch"}, {"mode", "independent"}, {"settings", Json::array({
        Json{{"channels", {1}}, {"voltage", 3.3}, {"current", 0.5}},
        Json{{"channels", {3}}, {"voltage", 1.8}, {"current", 0.2}}
    })}})).value("state", "") == "completed", "Save CH1 and CH3 for shutdown test");
    Expect(Wait(power, power.Submit({{"type", "output"}, {"channels", {1, 3}}, {"enabled", true}})).value("state", "") == "completed",
           "Manually turn CH1 and CH3 ON without starting any task");
    const size_t beforeWrites = power.State().value("testWrites", Json::array()).size();
    power.Shutdown();
    const auto st = power.State();
    const auto writes = st.value("testWrites", Json::array());
    std::string selected;
    bool ch1Off = false, ch3Off = false;
    for (size_t i = beforeWrites; i < writes.size(); ++i) {
        const auto line = writes[i].get<std::string>();
        if (line.rfind("INST:NSEL ", 0) == 0) selected = line;
        if (line == "CHAN:OUTP OFF") {
            if (selected == "INST:NSEL 1") ch1Off = true;
            if (selected == "INST:NSEL 3") ch3Off = true;
        }
    }
    Expect(!st.value("connected", true) && ch1Off && ch3Off && !st.value("unconfirmedPowerOff", true),
           "Shutdown powers off all manually enabled channels cleanly");
}

int main() {
    TestShutdownTurnsOffManualOutputs();
    TestBoardSmokeReservation();
    TestConnectZeroingAndFailures();
    TestKeywordCycle();
    TestBoundRemoteCommands();
    TestPreserveDisconnectPublication();
    TestConnectScpiDiagnostics();
    for (const auto *scenario : {"write", "readback", "confirmed", "preserved"})
        TestDisconnectOutputConfirmation(scenario);
    TestNativeRecoveryTimingAndCancel();
    TestStopDuringRecoveryReadback();
    TestQueuedRecoveryCanceledBeforeStart();
    TestSafetyAtCapacity({{"type", "output"}, {"channels", {1}}, {"enabled", false}, {"source", "local"}});
    TestSafetyAtCapacity({{"type", "output"}, {"channels", {1}}, {"enabled", false}, {"source", "network"}});
    TestSafetyAtCapacity({{"type", "stop"}, {"source", "local"}});
    TestSafetyAtCapacity({{"type", "disconnect"}, {"source", "local"}});
    TestSafetyReserveAndCoalescing();
    TestSafetyReadbackFailureAtCapacity();
    PowerService power;
    Expect(Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}}))["state"] == "completed",
           "simulation identification and readback");
    Expect(power.Submit({{"type", "output"}, {"channels", Json::array()}, {"enabled", true}}).contains("error"),
           "empty selection rejected");
    Expect(power.Submit({{"type", "output"}, {"channels", Json::array({1, 4})}, {"enabled", true}}).contains("error"),
           "invalid batch rejected before hardware access");
    Expect(power.Submit({{"type", "parameters"}, {"channels", Json::array({3})}, {"voltage", 30}, {"current", 1}})
               .contains("error"),
           "CH3 voltage limit");
    Expect(power.Submit({{"type", "output"}, {"channels", Json::array({4294967297ull})}, {"enabled", true}})
               .contains("error"),
           "oversized channel cannot truncate to CH1");
    Expect(
        power.Submit({{"type", "task"}, {"channels", Json::array({1})}, {"onMs", 100.5}, {"offMs", 100}, {"count", 1}})
            .contains("error"),
        "fractional integer timing rejected");
    auto set = Wait(
        power,
        power.Submit({{"type", "batch"},
                      {"mode", "independent"},
                      {"settings", Json::array({
                          Json{{"channels", {1}}, {"voltage", 12.0}, {"current", 2.0}},
                          Json{{"channels", {2}}, {"voltage", 5.0}, {"current", 1.0}},
                          Json{{"channels", {3}}, {"voltage", 3.3}, {"current", 1.0}}
                      })}}));
    Expect(set["state"] == "completed" && power.State()["channels"][0]["setVoltage"] == 12.0 &&
               power.State()["channels"][0]["paramsConfirmed"] == true,
           "parameter readback");
    Json on = {{"type", "output"}, {"channels", Json::array({1, 3})}, {"enabled", true}, {"requestId", "test-on"}};
    auto action = Wait(power, power.Submit(on));
    Expect(action["state"] == "completed", "batch output on");
    Expect(power.State()["channels"][0]["output"] == true && power.State()["channels"][1]["output"] == false &&
               power.State()["channels"][2]["output"] == true,
           "unselected CH2 untouched");
    Expect(power.Submit(on)["id"] == action["id"], "request ID deduplication");
    on["enabled"] = false;
    Expect(power.Submit(on).contains("error"), "request ID conflict rejected");
    auto task = Wait(
        power, power.Submit(
                   {{"type", "task"}, {"channels", Json::array({1, 2})}, {"onMs", 100}, {"offMs", 100}, {"count", 2}}));
    Expect(task["state"] == "completed", "task accepted");
    for (int i = 0; i < 100 && power.State()["task"].value("running", false); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto state = power.State();
    Expect(state["task"]["running"] == false && state["channels"][0]["output"] == false &&
               state["channels"][1]["output"] == false && state["channels"][2]["output"] == true,
           "completed task shuts off only its owned channels");
    Wait(power,
         power.Submit(
             {{"type", "task"}, {"channels", Json::array({2})}, {"onMs", 5000}, {"offMs", 5000}, {"count", 10}}));
    auto conflict =
        Wait(power,
             power.Submit({{"type", "output"}, {"channels", Json::array({2})}, {"enabled", true}, {"source", "api"}}));
    Expect(conflict["state"] == "failed" && power.State()["connected"] == true &&
               power.State()["task"].value("running", false),
           "remote manual ON cannot override an active local task");
    auto stop = Wait(power, power.Submit({{"type", "stop"}}));
    Expect(stop["state"] == "completed" && power.State()["channels"][1]["output"] == false,
           "stop disables owned output");
    Wait(power,
         power.Submit(
             {{"type", "task"}, {"channels", Json::array({2, 3})}, {"onMs", 10000}, {"offMs", 10000}, {"count", 10}}));
    Wait(power, power.Submit({{"type", "output"}, {"channels", Json::array({2})}, {"enabled", false}}));
    Expect(!power.State()["task"].value("running", false) && power.State()["ownedChannels"] == Json::array({2, 3}),
           "manual off cancels future on and retains cleanup ownership");
    Wait(power, power.Submit({{"type", "stop"}}));
    Expect(power.State()["channels"][2]["output"] == false, "stop handles channels retained after manual off");
    const auto csv = power.State().value("csvPath", std::string());
    Expect(!csv.empty(), "measurement CSV created");
    std::wstring exportError;
    const auto exportedCsv = std::filesystem::path(csv).replace_filename(L"power-export-test.csv").wstring();
    const auto exportedLog = std::filesystem::path(csv).replace_filename(L"power-export-test.log").wstring();
    Expect(power.ExportLog(true, exportedCsv, exportError) && power.ExportLog(false, exportedLog, exportError),
           "CSV and operation log export succeed");
    DeleteFileW(exportedCsv.c_str());
    DeleteFileW(exportedLog.c_str());
    power.Shutdown();
    Expect(power.State()["connected"] == false && power.State()["channels"][0]["output"].is_null(),
           "disconnected state is unknown");
    PowerService failure;
    auto fault =
        Wait(failure, failure.Submit({{"type", "connect"}, {"backend", "simulation"}, {"testFailAfterReads", 0}}));
    Expect(fault["state"] == "failed" && !failure.State()["connected"].get<bool>(),
           "query timeout does not claim connection");
    PowerService interrupted;
    auto ready = Wait(interrupted,
                      interrupted.Submit({{"type", "connect"}, {"backend", "simulation"}, {"testFailAfterReads", 80}}));
    Expect(ready["state"] == "completed", "fault injection leaves initial readback intact");
    Expect(Wait(interrupted, interrupted.Submit({{"type", "batch"},
                                                 {"mode", "independent"},
                                                 {"settings", Json::array({
                                                     Json{{"channels", {1}}, {"voltage", 5.0}, {"current", 1.0}},
                                                     Json{{"channels", {2}}, {"voltage", 5.0}, {"current", 1.0}}
                                                 })}}))["state"] == "completed",
           "Save parameters before partial energize fault injection");
    auto partial = Wait(interrupted,
                        interrupted.Submit({{"type", "output"}, {"channels", Json::array({1, 2})}, {"enabled", true}}));
    Expect(partial["state"] == "failed" && partial["channels"][0].contains("shutdownAttempt") &&
               !interrupted.State()["connected"].get<bool>(),
           "failed energizing attempts shutdown and inhibits later writes");
    PowerService extended;
    Expect(Wait(extended, extended.Submit({{"type", "connect"}, {"backend", "simulation"}}))["state"] == "completed",
           "extended instrument setup");
    auto mode = Wait(extended, extended.Submit({{"type", "mode"}, {"mode", "parallel"}}));
    Expect(mode["state"] == "completed" && extended.State()["mode"] == "parallel", "parallel mode readback");
    auto group =
        Wait(extended,
             extended.Submit(
                 {{"type", "batch"},
                  {"mode", "parallel"},
                  {"settings",
                   Json::array({Json{{"channels", Json::array({1, 2})}, {"voltage", 12.0}, {"current", 10.0}}})}}));
    Expect(group["state"] == "completed" && extended.State()["channels"][0]["setCurrent"] == 5.0 &&
               extended.State()["channels"][1]["setCurrent"] == 5.0,
           "parallel total current divided across both channels");
    auto subset =
        Wait(extended, extended.Submit({{"type", "output"}, {"channels", Json::array({1})}, {"enabled", true}}));
    Expect(subset["state"] == "failed", "combined output rejects partial selection");
    Wait(extended, extended.Submit({{"type", "connect"}, {"backend", "simulation"}}));
    Wait(extended, extended.Submit({{"type", "mode"}, {"mode", "series"}}));
    auto series = Wait(
        extended, extended.Submit(
                      {{"type", "batch"},
                       {"mode", "series"},
                       {"settings",
                        Json::array({Json{{"channels", Json::array({1, 2})}, {"voltage", 48.0}, {"current", 2.0}}})}}));
    Expect(series["state"] == "completed" && extended.State()["channels"][0]["setVoltage"] == 24.0 &&
               extended.State()["channels"][1]["setVoltage"] == 24.0,
           "series total voltage divided across both channels");
    Wait(extended, extended.Submit({{"type", "output"}, {"channels", Json::array({1, 2})}, {"enabled", true}}));
    Wait(extended, extended.Submit({{"type", "mode"}, {"mode", "independent"}}));
    Expect(extended.State()["channels"][0]["output"] == false && extended.State()["channels"][1]["output"] == false,
           "mode switch leaves related outputs off");
    auto writes = extended.State()["testWrites"];
    auto release = std::find(writes.begin(), writes.end(), Json("INST:COM:PARA NONE"));
    Expect(release != writes.end(), "mode transitions release existing combination");
    Expect(extended
               .Submit(
                   {{"type", "batch"},
                    {"mode", "independent"},
                    {"settings", Json::array({Json{{"channels", Json::array({1})}, {"voltage", 12}, {"current", 2}},
                                              Json{{"channels", Json::array({3})}, {"voltage", 12}, {"current", 2}}})}})
               .contains("error"),
           "invalid final item rejects whole batch before any write");
    auto batch =
        Wait(extended,
             extended.Submit(
                 {{"type", "batch"},
                  {"mode", "independent"},
                  {"settings", Json::array({Json{{"channels", Json::array({1})}, {"voltage", 3}, {"current", 1}},
                                            Json{{"channels", Json::array({3})}, {"voltage", 5}, {"current", 2}}})}}));
    Expect(batch["state"] == "completed" && extended.State()["channels"][0]["setVoltage"] == 3 &&
               extended.State()["channels"][2]["setVoltage"] == 5 &&
               extended.State()["channels"][0]["paramsConfirmed"] == true &&
               extended.State()["channels"][2]["paramsConfirmed"] == true,
           "independent settings remain distinct and confirmed");
    const auto rejectedRemoteBatch = extended.Submit(
        Json{{"type", "batch"}, {"source", "gui"}, {"steps", Json::array()}},
        "remote-ws-1");
    Expect(rejectedRemoteBatch.contains("error") && !rejectedRemoteBatch["error"].get<std::string>().empty(),
           "batch power commands reject non-local connectionId");
    const auto rejectedRemoteSourceBatch = extended.Submit(
        Json{{"type", "batch"}, {"source", "remote-power:1"}, {"steps", Json::array()}},
        "");
    Expect(rejectedRemoteSourceBatch.contains("error") &&
               !rejectedRemoteSourceBatch["error"].get<std::string>().empty(),
           "batch power commands reject unbound remote source");

    // Verify clear resets all parameters & paramsConfirmed, and blocks output ON until re-saved.
    Expect(Wait(extended, extended.Submit({{"type", "output"}, {"channels", {1}}, {"enabled", true}}))["state"] == "completed",
           "Turn CH1 ON after batch save");
    const auto cleared = Wait(extended, extended.Submit({{"type", "clear"}}));
    Expect(cleared["state"] == "completed", "Clear power parameters completes");
    for (int i = 0; i < 3; ++i) {
        Expect(extended.State()["channels"][i]["output"] == false &&
                   extended.State()["channels"][i]["setVoltage"] == 0.0 &&
                   extended.State()["channels"][i]["setCurrent"] == 0.0 &&
                   extended.State()["channels"][i]["paramsConfirmed"] == false,
               "Clear zeroes V/I, turns outputs OFF, and unlocks paramsConfirmed");
    }
    Expect(Wait(extended, extended.Submit({{"type", "output"}, {"channels", {1}}, {"enabled", true}}))["state"] == "failed",
           "Output ON is rejected after clear until re-saved");

    // Batch settings stay local; authorized output and clear keep their existing behavior.
    const auto connId = extended.State().at("connectionId").get<std::string>();
    const Json localBatch{{"type", "batch"}, {"mode", "independent"}, {"source", "gui"},
        {"settings", Json::array({Json{{"channels", {1}}, {"voltage", 6.0}, {"current", 1.5}}})}};
    auto remoteBatch = localBatch;
    remoteBatch["source"] = "remote-power:1";
    const auto beforeBatch = extended.State()["channels"][0];
    const auto denied = extended.Submit(remoteBatch, connId, "independent");
    const auto afterDenial = extended.State()["channels"][0];
    Expect(denied.value("error", "") == "Batch parameter updates require local GUI" && !denied.contains("id") &&
               afterDenial["setVoltage"] == beforeBatch["setVoltage"] &&
               afterDenial["setCurrent"] == beforeBatch["setCurrent"] && afterDenial["paramsConfirmed"] == false,
           "Bound remote batch is not queued and does not change parameters");
    Expect(Wait(extended, extended.Submit(localBatch))["state"] == "completed" &&
               extended.State()["channels"][0]["paramsConfirmed"] == true &&
               extended.State()["channels"][0]["setVoltage"] == 6.0 &&
               extended.State()["channels"][0]["setCurrent"] == 1.5,
           "Local GUI batch updates still require successful parameter readback");
    const auto remoteOn = Wait(extended, extended.Submit(
        Json{{"type", "output"}, {"channels", {1}}, {"enabled", true}, {"source", "remote-power:1"}},
        connId, "independent"));
    Expect(remoteOn["state"] == "completed" && extended.State()["channels"][0]["output"] == true,
           "Authorized remote-power client can turn output ON after save");
    const auto remoteClear = Wait(extended, extended.Submit(
        Json{{"type", "clear"}, {"source", "remote-power:1"}},
        connId, "independent"));
    Expect(remoteClear["state"] == "completed" &&
               extended.State()["channels"][0]["output"] == false &&
               extended.State()["channels"][0]["paramsConfirmed"] == false,
           "Authorized remote-power client can clear parameters");
    for (const auto *removed : {"protection", "deviceTimer", "trigger", "sequence", "schedule", "step", "settings", "diagnostic"})
        Expect(extended.Submit({{"type", removed}}).contains("error"), "removed power action is rejected");
    Expect(!extended.State()["records"].empty(), "bounded action history includes local operations");
    return failures ? 1 : 0;
}
