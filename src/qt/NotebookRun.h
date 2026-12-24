#pragma once
#include "CmdInput.h"
#include "TextOptions.h"
#include "RawTrace.h"
#include "CommandDocument.h"
#include "CommandMacroController.h"
#include "QueuedConnection.h"
#include "Win32Helpers.h"
#include <algorithm>
#include <atomic>
#include <cstdio>

namespace serialctl::qt {
// One helper process owns exactly one session. Keep the plan and write permit
// next to its queue. Only the Qt UI owns the inter-step timer.
class NotebookRun {
public:
    explicit NotebookRun(QueuedConnection& connection, bool cmd, const TextOptions& options, RawTrace& trace,
                         std::function<void(const std::wstring&)> cmdEcho = {},
                         std::function<void(const std::wstring&)> cmdDeviceEcho = {})
        : connection_(connection), cmd_(cmd), options_(options), trace_(trace),
          cmdEcho_(std::move(cmdEcho)), cmdDeviceEcho_(std::move(cmdDeviceEcho)) {}
    ~NotebookRun() { cancel(); }
    bool running() { return macro_.Running(); }

    void begin(const std::wstring& text, unsigned start, unsigned end, unsigned interval, bool repeat) {
        if (macro_.Running()) return;
        if (start > text.size() || end > text.size() || !connection_.IsAuthenticated())
            return done(L"无法发送，选区或连接已变化");
        CommandItem plan;
        plan.name = L"命令笔记";
        plan.intervalMs = interval;
        plan.commands = CommandSelection(text, start, end);
        if (plan.commands.empty()) return done(L"当前行或选区没有可运行的命令");
        if (plan.commands.size() > 1000) return done(L"一次最多发送 1000 行命令，请缩小选区");
        std::wstring fingerprint;
        for (const auto& line : plan.commands) fingerprint += line + L"\n";
        const auto now = GetTickCount64();
        if (fingerprint == previous_ && now - previousAt_ < std::max<DWORD>(350, GetDoubleClickTime()))
            return done(L"已忽略重复提交");
        echo_ = options_.echo;
        if (!macro_.BeginPlan(std::move(plan), Session, cmd_ ? connection_.InputCodePage() : options_.effectivePage(), options_.suffix()))
            return done(L"无法建立发送计划");
        submitted_ = 0;
        round_ = repeat ? 1 : 0;
        previous_ = std::move(fingerprint);
        previousAt_ = now;
        permit_ = std::make_shared<std::atomic_bool>(true);
        next();
    }

    void next() {
        if (!macro_.Running()) return;
        std::wstring command, error;
        if (!macro_.Next(Session, connection_.IsConnected(), command))
            return interrupt(L"连接已变化");
        Bytes bytes;
        std::wstring cmdEchoText;
        if (cmd_) {
            const auto page = connection_.InputCodePage();
            bytes = cmdInput(command, page);
            if (bytes.empty()) return interrupt(L"CMD 编码或命令长度无效");
            cmdEchoText = MultiByteToWide(bytes.data(), bytes.size(), page);
        } else {
            if (!TextOptions::encode(command, macro_.CodePage(), bytes))
                return interrupt(L"当前编码无法无损表示命令，未发送");
        }
        if (bytes.size() > options_.maxBytes)
            return interrupt(L"共享串口单次最多发送 65536 字节，未发送");
        bool acceptedCmd = false;
        if (!connection_.SendObserved(bytes, error,
                [&] {
                    if (cmd_) {
                        acceptedCmd = true;
                        if (cmdEcho_) cmdEcho_(cmdEchoText);
                    }
                },
                [permit = permit_] { return permit->load(); }))
            return interrupt(error);
        if (acceptedCmd && cmdDeviceEcho_) cmdDeviceEcho_(cmdEchoText);
        trace_.record("TX", bytes);
        if (echo_) TextOptions::show(command);
        macro_.Accept();
        if (round_) {
            ++submitted_;
            std::fprintf(stderr, "ROUND %llu\n", round_);
            if (macro_.Complete()) {
                macro_.RestartRound();
                ++round_;
            }
        } else if (macro_.Complete()) {
            permit_.reset();
            return done(macro_.Stop(CommandMacroController::End::Submitted).message);
        }
        std::fprintf(stderr, "WAIT %u\n", unsigned(macro_.Interval()));
        std::fflush(stderr);
    }

    void stop() {
        if (!macro_.Running()) return;
        cancel();
        const auto result = macro_.Stop(CommandMacroController::End::UserStopped);
        if (round_) return done(L"持续发送已停止，累计提交 " + std::to_wstring(submitted_) +
                                L" 条，已提交内容可能继续执行。");
        done(result.message);
    }

private:
    void cancel() {
        if (permit_) permit_->store(false);
        previous_.clear();
    }
    void interrupt(const std::wstring& error) {
        cancel();
        done(macro_.Stop(CommandMacroController::End::Interrupted, error).message);
    }
    static void done(const std::wstring& message) {
        std::fprintf(stderr, "DONE %s\n", WideToMultiByte(message, CP_UTF8).c_str());
        std::fflush(stderr);
    }
    static constexpr std::uint64_t Session = 1;
    QueuedConnection& connection_;
    bool cmd_;
    const TextOptions& options_;
    RawTrace& trace_;
    std::function<void(const std::wstring&)> cmdEcho_;
    std::function<void(const std::wstring&)> cmdDeviceEcho_;
    bool echo_ = false;
    CommandMacroController macro_;
    std::shared_ptr<std::atomic_bool> permit_;
    std::wstring previous_;
    unsigned long long round_ = 0, submitted_ = 0;
    ULONGLONG previousAt_ = 0;
};
}
