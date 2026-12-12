#pragma once
#include "FilePaths.h"
#include "TransferController.h"
#include "Win32Helpers.h"
#include "json.hpp"
#include <cstdio>

namespace serialctl::qt {
class TransferBridge {
    xfer::TransferController controller_;
    std::wstring error_;

  public:
    void handle(const std::string& data, const std::shared_ptr<QueuedConnection>& connection) {
        const auto request = nlohmann::json::parse(data, nullptr, false);
        const auto op = request.is_object() ? request.value("op", "") : "";
        if (op == "start") {
            error_.clear();
            const int protocol = request.value("protocol", -1);
            const auto path = request.value("path", "");
            xfer::TransferController::Request task;
            task.connection = connection;
            // Qt ships the native worker inside the session helper, not serialctl.exe.
            task.enginePath = ModuleFilePath();
            task.session = 1; // Each helper owns exactly one session.
            task.source = L"Serial";
            task.path = MultiByteToWide(reinterpret_cast<const uint8_t*>(path.data()), path.size(), CP_UTF8);
            task.options.direction = request.value("receive", false) ? xfer::Direction::Receive : xfer::Direction::Send;
            if (task.options.direction == xfer::Direction::Receive && protocol < 2)
                task.options.expectedReceiveBytes = request.value("length", std::uint64_t(0));
            if (protocol < 0 || protocol > 3 || task.options.expectedReceiveBytes > task.options.receiveLimit ||
                task.path.empty() || task.path.find(L'\0') != std::wstring::npos) {
                error_ = L"传输参数或路径无效";
            } else {
                task.options.protocol = static_cast<xfer::Protocol>(protocol);
                controller_.Start(std::move(task), error_);
            }
        } else if (op == "cancel") controller_.Cancel();
        else if (op == "finish") controller_.FinishRawReceive();

        const auto state = controller_.State();
        const bool ok = error_.empty();
        const nlohmann::json reply = {
            {"supported", connection->SupportsTransfer()}, {"busy", state.busy},
            {"success", ok && state.success}, {"cancelled", state.cancelled},
            {"stopping", state.stopping || state.finishing}, {"bytes", ok ? state.bytes : 0},
            {"total", ok ? state.total : 0}, {"ack", state.peerAcknowledged},
            {"padding", state.includesPadding}, {"protocol", static_cast<int>(state.protocol)},
            {"receive", state.direction == xfer::Direction::Receive}, {"length", state.expectedReceiveBytes},
            {"path", WideToMultiByte(state.path, CP_UTF8)}, {"partial", WideToMultiByte(state.partial, CP_UTF8)},
            {"note", WideToMultiByte(ok ? state.note : error_, CP_UTF8)}
        };
        const auto line = "XFER " + reply.dump() + "\n";
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fflush(stderr);
    }
};
}
