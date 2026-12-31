#pragma once
#include "PowerKeywordRun.h"
#include "QueuedConnection.h"
#include "SessionService.h"
#include "TextOptions.h"

namespace serialctl::qt {
// The matching engine must see raw RX and the actual write completion from this queue.
class KeywordEndpoint {
    using Json = nlohmann::json;
    using Run = PowerKeywordRun;
    std::mutex mutex_;
    std::shared_ptr<Run> current_;
    static void report(const Json& msg) {
        auto line = "KEYWORD " + msg.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fflush(stderr);
    }
    static std::wstring wide(const std::string& value) {
        return MultiByteToWide(reinterpret_cast<const uint8_t*>(value.data()), value.size(), CP_UTF8);
    }
    static std::shared_ptr<Run> compile(const Json& msg, const std::shared_ptr<QueuedConnection>& queue,
                                        const TextOptions& options, bool cmd) {
        if (!queue->IsConnected() || queue->TransferActive()) throw std::runtime_error(u8"终端未连接或正在传输");
        const auto input = queue->InputCodePage() ? queue->InputCodePage() : options.effectivePage();
        const auto output = queue->OutputCodePage() ? queue->OutputCodePage() : options.effectivePage();
        auto encode = [](const std::wstring& value, unsigned page) {
            Bytes bytes;
            if (!value.empty() && !TextOptions::encode(value, page, bytes))
                throw std::runtime_error(u8"当前编码不能表示关键词或命令");
            return bytes;
        };
        const auto match = [&](const std::wstring& value) {
            auto bytes = encode(value, output);
            return std::string(bytes.begin(), bytes.end());
        };
        const auto& config = msg.at("config");
        const auto& rows = config.at("rules");
        if (!rows.is_array() || rows.empty() || rows.size() > 64) throw std::runtime_error(u8"请配置 1–64 条关键词规则");
        std::vector<Run::Rule> rules;
        for (const auto& row : rows) {
            Run::Rule rule;
            rule.display.keyword = wide(row.at("keyword"));
            rule.display.begin = wide(row.value("begin",""));
            rule.display.end = wide(row.value("end",""));
            rule.keyword = match(rule.display.keyword);
            rule.begin = match(rule.display.begin);
            rule.end = match(rule.display.end);
            if (rule.keyword.empty()) throw std::runtime_error(u8"关键词不能为空");
            rule.display.hitDelayMs = row.value("hitDelayMs",0u);
            rule.display.missDelayMs = row.value("missDelayMs",0u);
            rule.hitAction = ParsePowerKeywordAction(row.at("hitAction"));
            rule.missAction = ParsePowerKeywordAction(row.at("missAction"));
            for (const auto& item : row.at("commands")) {
                auto text = wide(item.at("text"));
                if (text.empty()) continue;
                const auto trigger = item.at("trigger").get<std::string>();
                auto bytes = encode(text + options.suffix(), input);
                if (cmd) bytes = SessionService::CmdBatch(bytes);
                Run::Command action{std::move(bytes),text,item.at("delayMs"),item.at("intervalMs")};
                if (trigger == "hit" || trigger == "both") rule.hitCommands.push_back(action);
                if (trigger == "miss" || trigger == "both") rule.missCommands.push_back(action);
            }
            const auto needs = [](PowerKeywordAction a) {
                return a == PowerKeywordAction::RunCommands || a == PowerKeywordAction::RunCommandsStopTest;
            };
            if ((needs(rule.hitAction) && rule.hitCommands.empty()) ||
                (needs(rule.missAction) && rule.missCommands.empty()))
                throw std::runtime_error(u8"请为执行命令的动作填写命令");
            rules.push_back(std::move(rule));
        }
        std::weak_ptr<QueuedConnection> bound = queue;
        auto valid = [bound,input,output] {
            auto link = bound.lock();
            return link && link->IsConnected() && !link->TransferActive() &&
                   (!link->InputCodePage() || link->InputCodePage() == input) &&
                   (!link->OutputCodePage() || link->OutputCodePage() == output);
        };
        auto send = [bound,valid](const Bytes& bytes, const std::function<bool()>& permit,
                                  Run::Completion done, std::wstring& error) {
            auto link = bound.lock();
            if (!link || !valid()) { error = L"关联终端不可用"; return false; }
            return link->SendObserved(bytes,error,{},permit,[done](auto result,const auto& detail) {
                using Write = QueuedConnection::WriteResult;
                done(result == Write::Written ? Run::Delivery::Written :
                    result == Write::NotWritten ? Run::Delivery::NotWritten : Run::Delivery::Unknown, detail);
            });
        };
        const auto id = msg.at("run").get<unsigned>();
        return std::make_shared<Run>(id,wide(msg.at("target")),match(wide(config.value("ready",""))),
            std::move(rules),send,valid,[id](const std::wstring& event) {
                report({{"run",id},{"audit",WideToMultiByte(event,CP_UTF8)}});
            });
    }

public:
    void feed(const Bytes& data) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (current_) current_->Feed(data);
    }
    void cancel() {
        std::shared_ptr<Run> old;
        { std::lock_guard<std::mutex> lock(mutex_); old.swap(current_); }
        if (old) old->Cancel(L"终端配置变更或任务结束");
    }
    void handle(const Json& msg, const std::shared_ptr<QueuedConnection>& queue,
                const TextOptions& options, bool cmd) {
        const auto id = msg.at("run").get<unsigned>();
        const auto op = msg.at("cycle").get<std::string>();
        Json result{{"run",id},{"cycle",op},{"ticket",msg.value("ticket",0u)}};
        try {
            if (op == "prepare") {
                cancel();
                auto run = compile(msg,queue,options,cmd);
                std::lock_guard<std::mutex> lock(mutex_);
                current_ = std::move(run);
            }
            std::shared_ptr<Run> run;
            { std::lock_guard<std::mutex> lock(mutex_); run = current_; }
            if (!run || run->Session() != id) throw std::runtime_error(u8"终端任务已失效");
            if (op == "cancel") { cancel(); return; }
            if (op == "finish") { run->Finish(); cancel(); return; }
            if (op == "begin") result["done"] = run->BeginRound();
            if (op == "end") result["done"] = run->EndRound();
            if (op == "resume") result["done"] = run->Resume();
            if (op == "poll") result["action"] = int(run->PollAction());
            result["ok"] = run->Healthy();
            const auto status = run->Status();
            result["round"] = status.round;
            result["paused"] = status.state == Run::State::Paused;
            result["ready"] = status.ready;
            result["timedOut"] = status.timedOut;
            for (const auto& c : status.counts)
                result["counts"].push_back({{"hits",c.total},{"misses",c.missTotal},{"written",c.written},{"failed",c.failed}});
        } catch (const std::exception& e) { result["error"] = e.what(); }
        report(result);
    }
};
}
