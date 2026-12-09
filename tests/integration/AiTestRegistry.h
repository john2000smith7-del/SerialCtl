#pragma once
#include <windows.h>
#include <stdexcept>
#include <string>

namespace serialctl::ui_test {
// Overrides HKCU only in this fixture process. Fail before loading any product settings.
class AiTestRegistry {
  public:
    AiTestRegistry() : name_(L"SerialCtlUiFixture-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                             std::to_wstring(GetTickCount64())) {
        DWORD disposition = 0;
        const auto create = RegCreateKeyExW(HKEY_CURRENT_USER, name_.c_str(), 0, nullptr, REG_OPTION_VOLATILE,
                                            KEY_ALL_ACCESS, nullptr, &root_, &disposition);
        if (create != ERROR_SUCCESS || disposition != REG_CREATED_NEW_KEY) {
            if (root_) RegCloseKey(root_);
            throw std::runtime_error("Cannot create isolated test registry (RegCreateKeyExW=" +
                                     std::to_string(create) + ", disposition=" + std::to_string(disposition) + ")");
        }
        HKEY key = nullptr;
        // Credential Manager is not covered by the HKCU override. Use a fresh target name.
        const auto url = L"http://127.0.0.1:1/" + name_ + L"/v1";
        const bool seeded = RegCreateKeyExW(root_, L"Software\\SerialCtl\\AI", 0, nullptr, REG_OPTION_VOLATILE,
                                            KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS &&
            RegSetValueExW(key, L"GatewayBaseUrl", 0, REG_SZ, reinterpret_cast<const BYTE*>(url.c_str()),
                           static_cast<DWORD>((url.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
        if (key) RegCloseKey(key);
        if (!seeded || RegOverridePredefKey(HKEY_CURRENT_USER, root_) != ERROR_SUCCESS) {
            Cleanup();
            throw std::runtime_error("Cannot override test process HKCU");
        }
    }
    AiTestRegistry(const AiTestRegistry&) = delete;
    AiTestRegistry &operator=(const AiTestRegistry&) = delete;
    ~AiTestRegistry() {
        RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        Cleanup();
    }
  private:
    void Cleanup() {
        RegDeleteTreeW(root_, nullptr);
        RegCloseKey(root_);
        RegDeleteKeyW(HKEY_CURRENT_USER, name_.c_str());
    }
    std::wstring name_;
    HKEY root_ = nullptr;
};
} // namespace serialctl::ui_test
