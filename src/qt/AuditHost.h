#pragma once
#include "../logging/OperationAuditLogger.h"

namespace serialctl::qt {
// The supervisor gives each writer its own directory, even for simultaneous starts.
class AuditHost {
    OperationAuditLogger& log_ = OperationAuditLogger::Instance();
    std::string target_;
    bool connected_ = false;
public:
    AuditHost() {
        wchar_t buffer[MAX_PATH]{};
        const auto n = GetEnvironmentVariableW(L"SERIALCTL_QT_AUDIT_DIR", buffer, MAX_PATH);
        SetEnvironmentVariableW(L"SERIALCTL_QT_AUDIT_DIR", nullptr);
        if (!n || n >= MAX_PATH) return;
        const std::wstring path(buffer);
        const auto id = path.substr(path.rfind(L'\\') + 1);
        if (id.size() != 32 || id.find_first_not_of(L"0123456789abcdef") != std::wstring::npos ||
            path.find(L"\\qt-operations\\" + id) == std::wstring::npos) return;
        log_.Configure(path);
        target_ = "session-" + std::string(id.begin(), id.end());
    }
    void start(const char* mode) {
        if (target_.empty()) return;
        connected_ = true;
        log_.Record("MANUAL","session.connect",target_,std::string("mode=") + mode);
    }
    void sent(size_t count) {
        if (connected_) log_.Record("MANUAL","device.send",target_,"bytes=" + std::to_string(count),"queued");
    }
    bool clear() {
        std::wstring error;
        return !target_.empty() && log_.ClearHistory(error);
    }
    ~AuditHost() {
        if (connected_) log_.Record("MANUAL","session.disconnect",target_);
        log_.Shutdown();
    }
};
}
