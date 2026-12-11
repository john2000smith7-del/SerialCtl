#pragma once
#include <string>
#include <vector>
#include <windows.h>
namespace serialctl {
struct SerialPortInfo {
    std::wstring port, friendlyName;
};
// Common display and selection logic for terminal and power RS232 dialogs.
// The display name is not a valid device path; always open the raw COM port.
inline std::wstring SerialPortDisplayName(const SerialPortInfo &info) {
    std::wstring label = info.friendlyName.empty() ? info.port : info.friendlyName;
    if (!info.port.empty() && label.find(info.port) == std::wstring::npos)
        label += L" (" + info.port + L")";
    return label;
}
inline std::wstring SerialPortIdentityFirst(const std::wstring &port, std::wstring description) {
    if (port.empty()) return description;
    if (_wcsicmp(description.c_str(), port.c_str()) == 0) return port;
    const auto suffix = L" (" + port + L")";
    if (description.size() >= suffix.size()) {
        const auto start = description.size() - suffix.size();
        if (_wcsicmp(description.c_str() + start, suffix.c_str()) == 0) description.resize(start);
    }
    return description.empty() ? port : port + L" · " + description;
}
inline const SerialPortInfo *SelectedSerialPort(const std::vector<SerialPortInfo> &ports, LRESULT index) {
    return index >= 0 && static_cast<size_t>(index) < ports.size()
        ? &ports[static_cast<size_t>(index)] : nullptr;
}
std::vector<SerialPortInfo> EnumerateSerialPorts();
} // namespace serialctl
