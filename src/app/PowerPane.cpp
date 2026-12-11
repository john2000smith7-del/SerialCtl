#include "PowerPane.h"
#include "RemotePowerProtocol.h"
#include "SerialPorts.h"
#include "UiStyle.h"
#include "Win32Helpers.h"
#include <cmath>
#include <commctrl.h>
#include <commdlg.h>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <shellapi.h>
#include <shlobj.h>
#include <sstream>
#include <windowsx.h>
namespace serialctl {
namespace {
constexpr int Connect = 10, Disconnect = 11, EditVBase = 30, EditCBase = 34, Start = 40, Stop = 41, Save = 42,
              SetParams = 81, ClearParams = 82, SaveParams = 83, PowerOn = 84, PowerOff = 85;
LRESULT CALLBACK PowerValuePlaceholder(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, PowerValuePlaceholder, id);
    if (message == WM_PAINT || message == WM_PRINTCLIENT) {
        wchar_t value[3]{};
        GetWindowTextW(hwnd, value, 3);
        if (value[0] == L'—' && value[1] == 0 && (GetWindowLongPtrW(hwnd, GWL_STYLE) & ES_READONLY)) {
            PAINTSTRUCT paint{};
            HDC dc = message == WM_PAINT ? BeginPaint(hwnd, &paint) : reinterpret_cast<HDC>(w);
            RECT area{};
            GetClientRect(hwnd, &area);
            const auto colors = UiTheme(*reinterpret_cast<const bool*>(data));
            const auto background = CreateSolidBrush(colors.field);
            FillRect(dc, &area, background);
            DeleteObject(background);
            const int mid = (area.top + area.bottom) / 2;
            RECT line{area.left + 2, mid - 1, (std::min)(area.right, area.left + 14), mid + 1};
            const auto ink = CreateSolidBrush(colors.muted);
            FillRect(dc, &line, ink);
            DeleteObject(ink);
            if (message == WM_PAINT) EndPaint(hwnd, &paint);
            return 0;
        }
    }
    return DefSubclassProc(hwnd, message, w, l);
}
std::wstring Wide(const std::string &s) {
    return MultiByteToWide(reinterpret_cast<const std::uint8_t *>(s.data()), s.size(), CP_UTF8);
}
bool SelectedParamsConfirmed(const Json &state, const Json &selection) {
    if (!state.value("connected", false) || !state.contains("channels") || !state["channels"].is_array() ||
        state["channels"].size() < 3 || selection.empty())
        return false;
    for (const auto &ch : selection) {
        if (!ch.is_number_integer()) return false;
        const int idx = ch.get<int>() - 1;
        if (idx < 0 || idx >= 3) return false;
        const auto &c = state["channels"][idx];
        if (!c.value("paramsConfirmed", false) || !c["setVoltage"].is_number() || !c["setCurrent"].is_number())
            return false;
    }
    return true;
}
std::wstring Value(const Json &value, const wchar_t *suffix = L"") {
    if (!value.is_number())
        return L"—";
    wchar_t text[64]{};
    swprintf_s(text, L"%.3f%s", value.get<double>(), suffix);
    return text;
}
double Parse(const std::wstring &text) {
    std::wistringstream in(text);
    in.imbue(std::locale::classic());
    double n = 0;
    in >> n;
    if (in.fail())
        throw std::runtime_error("请输入有效数值");
    in >> std::ws;
    if (!std::isfinite(n) || std::abs(n) > 1e9)
        throw std::runtime_error("数值超出范围");
    if (!in.eof())
        throw std::runtime_error("请输入有效数值");
    return n;
}
struct ResourceScan {
    std::atomic<bool> done{false};
    std::atomic<bool> cancel{false};
    int kind = 0;
    std::vector<SerialPortInfo> ports;
    RemotePowerTarget remote;
    std::wstring error;
};
struct ConnectionDialog {
    PowerPane *pane;
    HFONT font;
    bool dark;
    PowerService *service;
    HWND kind, port, baud, bits, parity, stop, error, host, pairingLabel, pairingCode;
    std::vector<SerialPortInfo> ports; // Indexed exactly as the visible RS232 entries.
    std::wstring preferredPort;        // Preserve the raw COM selection across a refresh.
    std::shared_ptr<ResourceScan> scan;
    RemotePowerTarget remote;
};
} // namespace
PowerPane::~PowerPane() {
    if (titleFont_)
        DeleteObject(titleFont_);
    if (valueFont_)
        DeleteObject(valueFont_);
    if (smallFont_)
        DeleteObject(smallFont_);
    if (brush_)
        DeleteObject(brush_);
    if (fieldBrush_)
        DeleteObject(fieldBrush_);
    if (surfaceBrush_)
        DeleteObject(surfaceBrush_);
    if (panelBrush_) DeleteObject(panelBrush_);
}
void PowerPane::BeginShutdown() {
    closing_ = true;
    selfTestCancel_ = true;
    if (const auto run = std::atomic_load(&keywordRun_)) run->Cancel(L"应用正在退出");
    remote_.Detach();
    if (window_) KillTimer(window_, 1);
}
void PowerPane::WaitForBackground() {
    for (auto &worker : resourceScanWorkers_) worker.Drain();
    selfTestWorker_.Drain();
    remote_.Join();
    std::atomic_store(&keywordRun_, std::shared_ptr<PowerKeywordRun>{});
}
bool PowerPane::Create(HWND parent, HFONT font, bool dark, PowerService *service) {
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&common);
    font_ = font;
    service_ = service;
    dark_ = dark;
    HDC dc = GetDC(parent);
    dpi_ = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(parent, dc);
    LOGFONTW face{};
    GetObjectW(font, sizeof(face), &face);
    face.lfWeight = FW_SEMIBOLD;
    face.lfHeight = MulDiv(-18, dpi_, 96);
    titleFont_ = CreateFontIndirectW(&face);
    LOGFONTW monoFace = face;
    wcscpy_s(monoFace.lfFaceName, L"Consolas");
    monoFace.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    monoFace.lfHeight = MulDiv(-20, dpi_, 96);
    valueFont_ = CreateFontIndirectW(&monoFace);
    face.lfHeight = MulDiv(-13, dpi_, 96);
    face.lfWeight = FW_NORMAL;
    smallFont_ = CreateFontIndirectW(&face);
    fieldStyle_.font = font;
    fieldStyle_.dpi = dpi_;
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"SerialCtlPowerPane";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    window_ = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"电源管理",
                              WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 400, 500, parent, nullptr,
                              wc.hInstance, this);
    return window_ != nullptr;
}
HWND PowerPane::Child(const wchar_t *type, const wchar_t *text, int id, DWORD style) {
    auto h = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 0, 0, window_,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    controls_[id] = h;
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    if (id >= 90 && _wcsicmp(type, L"BUTTON") != 0)
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), FALSE);
    if (_wcsicmp(type, L"BUTTON") == 0 && (style & BS_TYPEMASK) == BS_OWNERDRAW)
        UiStyleButton(h);
    if (_wcsicmp(type, L"BUTTON") == 0 && (style & BS_TYPEMASK) == BS_AUTOCHECKBOX)
        UiStyleCheckBox(h, &fieldStyle_, (id >= 20 && id <= 22) || id == KeywordEnableId);
    if (_wcsicmp(type, L"EDIT") == 0)
        UiStyleField(h, &fieldStyle_);
    return h;
}
std::wstring PowerPane::Text(HWND h) {
    int length = GetWindowTextLengthW(h);
    std::wstring text(length + 1, L'\0');
    GetWindowTextW(h, text.data(), length + 1);
    text.resize(length);
    return text;
}
void PowerPane::Theme(bool dark) {
    dark_ = dark;
    if (brush_)
        DeleteObject(brush_);
    if (fieldBrush_)
        DeleteObject(fieldBrush_);
    if (surfaceBrush_)
        DeleteObject(surfaceBrush_);
    if (panelBrush_) DeleteObject(panelBrush_);
    auto c = UiTheme(dark);
    brush_ = CreateSolidBrush(c.field);
    fieldBrush_ = CreateSolidBrush(c.raised);
    surfaceBrush_ = CreateSolidBrush(c.surface);
    panelBrush_ = CreateSolidBrush(UiAiTheme(dark).surface);
    for (const auto &entry : controls_) {
        const bool card = GetParent(entry.second) == body_ && (tab_ != 0 || (entry.first >= 20 && entry.first <= 39));
        const COLORREF backdrop = card ? c.surface : UiAiTheme(dark).surface;
        SetPropW(entry.second, L"SerialCtl.Backdrop", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(backdrop) + 1));
    }
    ThemeKeywords();
    if (window_)
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}
Json PowerPane::Selection() {
    Json selected = Json::array();
    for (int i = 0; i < 3; ++i)
        if (SendMessageW(check_[i], BM_GETCHECK, 0, 0) == BST_CHECKED)
            selected.push_back(i + 1);
    if (draftMode_ != 0 && !selected.empty()) {
        bool related = std::find(selected.begin(), selected.end(), Json(1)) != selected.end() ||
                       std::find(selected.begin(), selected.end(), Json(2)) != selected.end();
        if (related) {
            selected = Json::array({1, 2});
            if (SendMessageW(check_[2], BM_GETCHECK, 0, 0) == BST_CHECKED)
                selected.push_back(3);
        }
    }
    return selected;
}
std::string PowerPane::Submit(Json command) {
    command["source"] = "local";
    const std::string cmdType = command.value("type", std::string());
    const bool emergencyStop = (cmdType == "stop") || (cmdType == "output" && !command.value("enabled", true));
    if (emergencyStop) {
        selfTestCancel_ = true;
        pendingActions_.clear();
        action_.clear();
        saveParamsActionId_.clear();
    }
    Json result;
    if (cmdType == "disconnect") {
        result = DisconnectConnection(command.value("preserveOutputs", false));
    } else if (command["type"] == "connect") {
        remote_.Detach();
        result = service_->Submit(command);
    } else if (remote_.Active() || state_.contains("remoteHost")) {
        result = remote_.Submit(command, state_.value("mode", std::string("independent")));
    } else {
        result = service_->Submit(command);
    }
    std::string submittedId;
    if (result.contains("error"))
        MessageBoxW(window_, Wide(result["error"]).c_str(), L"电源管理", MB_OK | MB_ICONWARNING);
    else if (result.contains("id")) {
        submittedId = result["id"];
        action_ = submittedId;
        pendingActions_.push_back(action_);
    }
    Refresh();
    return submittedId;
}
bool PowerPane::HasConnection() {
    return remote_.Active() || (service_ && service_->State().value("connected", false));
}
bool PowerPane::CardConnectionBusy() {
    if (!service_) return false;
    const auto state = ViewState();
    return !pendingActions_.empty() || (remote_.Active() && !state.value("connected", false)) ||
        state.value("task", Json::object()).value("running", false);
}
std::string PowerPane::CardConnectionIdentity() {
    if (!service_) return {};
    const auto state = ViewState();
    return Json::array({state.value("connectionId", std::string{}), state.value("remoteHost", std::string{}),
                        state.value("connected", false)}).dump();
}
Json PowerPane::ViewState() {
    auto remote = remote_.State();
    if (remote.is_null()) return service_ ? service_->State() : Json::object();
    if (!remote.value("connected", false))
        remote["channels"] = Json::array({Json::object(), Json::object(), Json::object()});
    return remote;
}
Json PowerPane::DisconnectConnection(bool preserveOutputs) {
    selfTestCancel_ = true;
    if (remote_.Active() || state_.contains("remoteHost")) {
        remote_.Detach();
        Refresh();
        PostMessageW(GetParent(window_), PowerStateChanged, 0, 0);
        return {{"state", "completed"}};
    }
    return service_->Submit({{"type", "disconnect"}, {"source", "local"}, {"preserveOutputs", preserveOutputs}});
}
void PowerPane::SetRecoveryTarget(const std::string &id, const std::wstring &label, bool eligible) {
    if (id != recoveryTarget_ || !eligible) {
        if (recoveryBinding_.is_object()) {
            const auto task = service_->State().value("task", Json::object());
            if (task.value("running", false) && task.value("type", std::string()) == "recover")
                service_->Submit({{"type", "stop"}, {"source", "recovery-target-changed"}});
        }
        recoveryBinding_ = nullptr;
        SendMessageW(Control(248), BM_SETCHECK, BST_UNCHECKED, 0);
    }
    recoveryTarget_ = id;
    recoveryLabel_ = label;
    recoveryEligible_ = eligible;
    if (tab_ == 1 && (keywordEnabled_ || std::atomic_load(&keywordRun_))) RefreshKeywords();
    if (Control(248)) EnableWindow(Control(248), eligible && !remote_.Active() && service_->State().value("connected", false));
}
Json PowerPane::RecoveryBinding() {
    if (remote_.Active()) return {{"enabled", false}};
    const auto current = service_->State();
    if (!recoveryBinding_.is_object() || !recoveryEligible_ || !current.value("connected", false) ||
        SendMessageW(Control(248), BM_GETCHECK, 0, 0) != BST_CHECKED ||
        recoveryBinding_.value("sessionId", std::string()) != recoveryTarget_ ||
        recoveryBinding_.value("identity", std::string()) != current.value("identity", std::string()) ||
        recoveryBinding_.value("mode", std::string()) != current.value("mode", std::string()) ||
        recoveryBinding_.value("channels", Json::array()) != Selection())
        return {{"enabled", false}, {"sessionId", recoveryTarget_}};
    Json result = recoveryBinding_;
    result["enabled"] = true;
    result["minimumOffMs"] = 10000;
    return result;
}
std::wstring PowerPane::TaskPath() {
#ifdef SERIALCTL_AI_TESTING
    if (!fixtureTaskPath_.empty()) return fixtureTaskPath_;
#endif
    wchar_t root[MAX_PATH]{};
    SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, root);
    std::wstring dir = std::wstring(root) + L"\\SerialCtl";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return dir + L"\\power-task.ini";
}
void PowerPane::LoadTask() {
    auto path = TaskPath();
    wchar_t text[64]{};
    for (auto item :
         {std::pair<HWND, const wchar_t *>{onTime_, L"OnSeconds"}, {offTime_, L"OffSeconds"}, {count_, L"Count"}}) {
        GetPrivateProfileStringW(L"Task", item.second, item.first == count_ ? L"10" : L"5", text, 64, path.c_str());
        SetWindowTextW(item.first, text);
    }
    int channels = GetPrivateProfileIntW(L"Task", L"Channels", 1, path.c_str());
    for (int i = 0; i < 3; ++i)
        SendMessageW(check_[i], BM_SETCHECK, (channels & (1 << i)) ? BST_CHECKED : BST_UNCHECKED, 0);
    keywordEnabled_ = GetPrivateProfileIntW(L"Task", L"KeywordEnabled", 0, path.c_str()) != 0;
    if (HWND enable = Control(KeywordEnableId))
        SendMessageW(enable, BM_SETCHECK, keywordEnabled_ ? BST_CHECKED : BST_UNCHECKED, 0);
}
void PowerPane::SaveTask() {
    auto path = TaskPath();
    int mask = 0;
    for (int i = 0; i < 3; ++i)
        if (SendMessageW(check_[i], BM_GETCHECK, 0, 0) == BST_CHECKED)
            mask |= 1 << i;
    bool ok = WritePrivateProfileStringW(L"Task", L"Channels", std::to_wstring(mask).c_str(), path.c_str()) != FALSE;
    ok = WritePrivateProfileStringW(L"Task", L"KeywordEnabled", keywordEnabled_ ? L"1" : L"0", path.c_str()) && ok;
    for (auto item :
         {std::pair<HWND, const wchar_t *>{onTime_, L"OnSeconds"}, {offTime_, L"OffSeconds"}, {count_, L"Count"}})
        ok = WritePrivateProfileStringW(L"Task", item.second, Text(item.first).c_str(), path.c_str()) && ok;
    if (!ok)
        MessageBoxW(window_, L"任务保存失败", L"电源管理", MB_OK | MB_ICONERROR);
}
void PowerPane::Action(int id) {
    refreshRequired_=true;
    try {
        if (id == 248) {
            recoveryBinding_ = nullptr;
            if (SendMessageW(Control(248), BM_GETCHECK, 0, 0) == BST_CHECKED && recoveryEligible_ &&
                state_.value("connected", false) && !Selection().empty())
                recoveryBinding_ = {{"sessionId", recoveryTarget_}, {"label", WideToMultiByte(recoveryLabel_, CP_UTF8)},
                    {"channels", Selection()}, {"identity", state_.value("identity", std::string())},
                    {"mode", state_.value("mode", std::string())}};
            else {
                SendMessageW(Control(248), BM_SETCHECK, BST_UNCHECKED, 0);
                const auto task = state_.value("task", Json::object());
                if (task.value("running", false) && task.value("type", std::string()) == "recover")
                    service_->Submit({{"type", "stop"}, {"source", "recovery-disabled"}});
            }
            Refresh();
            return;
        }
        if (id == 80) {
            SelectMode();
            return;
        }
        if (id >= 90 && id <= 92) {
            if (tab_ == id - 90) return;
            const int old = tab_ + 90;
            tab_ = id - 90;
            if (tab_ != 0 && editingParams_) {
                editingParams_ = false;
                SyncParamEdits(true);
            }
            scroll_ = 0;
            Layout();
            InvalidateRect(Control(old), nullptr, FALSE);
            InvalidateRect(Control(id), nullptr, FALSE);
            InvalidateRect(window_, nullptr, FALSE);
            return;
        }
        if (id >= 20 && id <= 22) {
            if (draftMode_ != 0 && id != 22)
                SendMessageW(check_[id == 20 ? 1 : 0], BM_SETCHECK, SendMessageW(check_[id - 20], BM_GETCHECK, 0, 0),
                             0);
            if (editingParams_) SyncParamEdits(false);
            InvalidateRect(window_, nullptr, FALSE);
            return;
        }
        if (id == Connect) {
            if (!UiTryAcquireActionCooldown(Control(Connect), Connect, 300)) return;
            ShowConnection();
        } else if (id == Disconnect) {
            editingParams_ = false;
            saveParamsActionId_.clear();
            Submit({{"type", "disconnect"}, {"preserveOutputs", false}});
        } else if (id == ClearParams) {
            if (!UiTryAcquireActionCooldown(Control(ClearParams), ClearParams, 300)) return;
            editingParams_ = false;
            saveParamsActionId_.clear();
            SyncParamEdits(true);
            Submit({{"type", "clear"}});
        } else if (id == SetParams) {
            if (!UiTryAcquireActionCooldown(Control(SetParams), SetParams, 300)) return;
            if (editingParams_) {
                editingParams_ = false;
                SyncParamEdits(true);
            } else {
                EnterParamEdit();
            }
        } else if (id == SaveParams) {
            if (!UiTryAcquireActionCooldown(Control(SaveParams), SaveParams, 300)) return;
            SaveParamEdits();
        } else if (id == PowerOn) {
            if (!UiTryAcquireActionCooldown(Control(PowerOn), PowerOn, 300)) return;
            const auto selected = Selection();
            if (selected.empty()) throw std::runtime_error("请先勾选要上电的通道");
            if (editingParams_ || !saveParamsActionId_.empty())
                throw std::runtime_error("请先保存电源参数后再上电");
            if (!SelectedParamsConfirmed(state_, selected))
                throw std::runtime_error("请先点击「设置」并「保存」确认所选通道的电压和限流参数");
            Submit({{"type", "output"}, {"channels", selected}, {"enabled", true}});
        } else if (id == PowerOff) {
            const bool running = state_.value("task", Json::object()).value("running", false);
            if (running) {
                Submit({{"type", "stop"}});
            } else {
                const auto selected = Selection();
                Submit({{"type", "output"},
                        {"channels", selected.empty() ? Json::array({1, 2, 3}) : selected},
                        {"enabled", false}});
            }
        } else if (id == Start) {
            if (!UiTryAcquireActionCooldown(Control(Start), Start, 300)) return;
            if (!action_.empty()) {
                MessageBoxW(window_, L"已有电源任务或命令正在执行中，请先等待完成或点击停止。", L"电源管理", MB_OK | MB_ICONINFORMATION);
                return;
            }
            const auto selected = Selection();
            if (selected.empty())
                throw std::runtime_error("请先选择通道");
            if (!SelectedParamsConfirmed(state_, selected))
                throw std::runtime_error("请先点击「设置」确认所选通道的电压和限流参数");
            auto millis = [&](HWND h) {
                double seconds = Parse(Text(h));
                if (seconds < 0 || seconds > 604800)
                    throw std::runtime_error("时间超出范围");
                return static_cast<long long>(std::llround(seconds * 1000));
            };
            double count = Parse(Text(count_));
            if (std::floor(count) != count || count < 1 || count > 1000000)
                throw std::runtime_error("循环次数必须为 1–1000000 的整数");
            Json cycle = {{"type", "task"}, {"channels", selected}, {"onMs", millis(onTime_)},
                          {"offMs", millis(offTime_)}, {"count", static_cast<long long>(count)}};
                if (!keywordEnabled_) Submit(std::move(cycle));
                else {
                    if (remote_.Active() || state_.contains("remoteHost"))
                        throw std::runtime_error("启用关键字检测需要本机 USB 或 RS232 电源连接");
                    if (!keywordTarget_ || (keywordConfig_.rules.empty() && keywordConfig_.ready.empty()))
                        throw std::runtime_error("请先配置关键字或上电完成标志");
                    if (const auto previous = std::atomic_load(&keywordRun_); previous && previous->Active())
                        throw std::runtime_error("关键字检测正在运行");
                    auto run = keywordTarget_(keywordConfig_);
                    std::atomic_store(&keywordRun_, run);
                    keywordSession_ = run->Session();
                    cycle["source"] = "local";
                    const auto result = service_->Submit(cycle, {}, {}, run);
                    if (result.contains("error")) {
                        run->Cancel(L"电源未接受关键字检测任务");
                        throw std::runtime_error(result.at("error").get<std::string>());
                    }
                    action_ = result.at("id").get<std::string>();
                    pendingActions_.push_back(action_);
                }
        } else if (id == Stop) {
            selfTestCancel_ = true;
            Submit({{"type", "stop"}});
        } else if (id == Save)
            TaskFile(true);
        else if (id == 44)
            TaskFile(false);
        else if (id == 100) {
            paused_ = !paused_;
            SetWindowTextW(Control(100), paused_ ? L"继续显示" : L"暂停显示");
        } else if (id == 101 || id == 240)
            Export(true);
        else if (id == 241)
            Export(false);
        else if (id == 103)
            Submit({{"type", "interval"},
                    {"milliseconds", SendMessageW(Control(103), CB_GETCURSEL, 0, 0) == 1 ? 2000 : 1000}});
        else if (id == KeywordEnableId) {
            keywordEnabled_ = SendMessageW(Control(KeywordEnableId), BM_GETCHECK, 0, 0) == BST_CHECKED;
            SaveTask();
            Layout();
            RefreshKeywords();
        } else if (id == KeywordConfigId)
            ConfigureKeywords();
        else if (id == KeywordResumeId) {
            if (const auto run = std::atomic_load(&keywordRun_); run && run->Active()) {
                run->Resume();
                RefreshKeywords();
            }
        } else if (id == SelfTestId) {
            if (!UiTryAcquireActionCooldown(Control(SelfTestId), SelfTestId, 300)) return;
            RunSelfTest();
        }
        Refresh();
    } catch (const std::exception &e) {
        MessageBoxW(GetAncestor(window_, GA_ROOT), Wide(e.what()).c_str(), L"电源管理", MB_OK | MB_ICONWARNING);
    }
}

void PowerPane::Refresh() {
    if (!service_)
        return;
    if (!PowerService::ConnectionAvailable() && remote_.Active()) remote_.Detach();
    bool wasConnected = state_.value("connected", false);
    auto nextState = ViewState();
    const bool remoteChanged = state_.value("remoteHost", std::string()) != nextState.value("remoteHost", std::string()) ||
        state_.value("remoteLost", false) != nextState.value("remoteLost", false);
    const bool remote = nextState.contains("remoteHost");
    bool remoteParametersChanged = false;
    if (remote && wasConnected && nextState.value("connected", false)) {
        for (size_t i = 0; i < 3; ++i) {
            const auto &before = state_.at("channels").at(i);
            const auto &after = nextState.at("channels").at(i);
            for (const char *key : {"setVoltage", "setCurrent"})
                remoteParametersChanged |= before.value(key, Json()) != after.value(key, Json());
        }
    }
    if (tab_ == 1 && (keywordEnabled_ || std::atomic_load(&keywordRun_)) && IsWindowVisible(window_))
        RefreshKeywords();
    if(nextState==state_ && pendingActions_.empty() && !refreshRequired_)return;
    const bool disconnectRecorded = nextState.value("lastDisconnectActionId", "") != state_.value("lastDisconnectActionId", "");
    const bool warningChanged = state_.value("unconfirmedPowerOff", false) != nextState.value("unconfirmedPowerOff", false);
    const bool lostNow = nextState.value("connectionLost", false);
    if (!wasLost_ && lostNow)
        MessageBeep(MB_ICONHAND);
    wasLost_ = lostNow;
    state_=std::move(nextState);
    refreshRequired_=false;
    bool connected = state_.value("connected", false), running = state_["task"].value("running", false);
    if (!connected || running) {
        editingParams_ = false;
        saveParamsActionId_.clear();
    }
    if (wasConnected != connected) {
        Layout();
        if (!connected) {
            history_.clear();
            sampleStamp_.clear();
        }
    }
    if (wasConnected != connected || disconnectRecorded || warningChanged || remoteChanged)
        PostMessageW(GetParent(window_), PowerStateChanged, 0, 0);
    bool finished = false;
    bool saveFinished = false;
    bool saveFailed = false;
    std::vector<std::pair<std::wstring, UINT>> notices;
    Json result;
    for (auto it = pendingActions_.begin(); !reporting_ && it != pendingActions_.end();) {
        result = it->rfind("remote-power-", 0) == 0 ? remote_.Action(*it) : service_->Action(*it);
        auto status = result.value("state", std::string());
        if (status == "completed" || status == "failed" || status == "canceled") {
            if (!saveParamsActionId_.empty() && *it == saveParamsActionId_) {
                saveFinished = true;
                saveFailed = (status != "completed");
                saveParamsActionId_.clear();
            }
            it = pendingActions_.erase(it);
            finished = true;
            if (status == "failed")
                notices.emplace_back(Wide(result.value("error", std::string("操作失败"))), MB_ICONWARNING);
        } else
            ++it;
    }
    if (saveFinished && !saveFailed)
        editingParams_ = false;
    action_ = pendingActions_.empty() ? std::string() : pendingActions_.front();
    if (connected && (finished || !wasConnected || remoteParametersChanged ||
                      (action_.empty() && state_.value("mode", std::string("independent")) != Mode()))) {
        auto mode = state_.value("mode", std::string("independent"));
        int index = mode == "parallel" ? 1 : mode == "series" ? 2 : mode == "tracking" ? 3 : 0;
        bool changed = index != draftMode_;
        draftMode_ = index;
        SendMessageW(Control(80), CB_SETCURSEL, index, 0);
        if (changed && index != 0) {
            bool selected = SendMessageW(check_[0], BM_GETCHECK, 0, 0) == BST_CHECKED ||
                            SendMessageW(check_[1], BM_GETCHECK, 0, 0) == BST_CHECKED;
            for (int i = 0; i < 2; ++i)
                SendMessageW(check_[i], BM_SETCHECK, selected ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        if (changed) {
            editingParams_ = false;
            saveParamsActionId_.clear();
            Layout();
        }
    }
    const auto selected = Selection();
    const bool savingParams = !saveParamsActionId_.empty();
    SyncParamEdits(!editingParams_ || (saveFinished && !saveFailed));
    EnableWindow(buttons_[0], !connected && !remote_.Active() && action_.empty());
    EnableWindow(buttons_[1], connected || remote_.Active());
    EnableWindow(Control(ClearParams), connected && !running && !savingParams);
    EnableWindow(Control(SetParams), connected && !running && !savingParams && (editingParams_ || !selected.empty()));
    EnableWindow(Control(SaveParams), connected && editingParams_ && !running && !savingParams && !selected.empty());
    EnableWindow(Control(PowerOn), connected && !editingParams_ && !savingParams && !running && !selected.empty() &&
        SelectedParamsConfirmed(state_, selected));
    EnableWindow(Control(PowerOff), connected);
    EnableWindow(Control(80), !running && action_.empty() && !editingParams_ && !savingParams);
    for (int id : {ClearParams, SetParams, SaveParams, PowerOn, PowerOff}) {
        if (HWND btn = Control(id)) InvalidateRect(btn, nullptr, FALSE);
    }
    EnableWindow(Control(103), PowerService::ConnectionAvailable());
    const auto keywordRun = std::atomic_load(&keywordRun_);
    const bool keywordActive = keywordRun && keywordRun->Active();
    const bool keywordPaused = keywordActive && keywordRun->Status().state == PowerKeywordRun::State::Paused;
    EnableWindow(start_, connected && !running && !keywordActive && !selected.empty() &&
        SelectedParamsConfirmed(state_, selected) && (!keywordEnabled_ || !remote));
    EnableWindow(Control(KeywordEnableId), !keywordActive && !running && !remote);
    EnableWindow(Control(KeywordConfigId), !keywordActive);
    EnableWindow(Control(KeywordResumeId), keywordPaused);
    ShowWindow(Control(KeywordResumeId), tab_ == 1 && keywordPaused ? SW_SHOW : SW_HIDE);
    EnableWindow(Control(44), !keywordActive);
    EnableWindow(stop_, connected);
    EnableWindow(Control(241), !logExportBusy_ && state_.contains("logPath"));
    EnableWindow(Control(101), !logExportBusy_ && state_.contains("csvPath"));
    EnableWindow(Control(240), !logExportBusy_ && state_.contains("csvPath"));
    EnableWindow(Control(248), connected && !remote && recoveryEligible_ && !selected.empty());
    if (Control(SelfTestId))
        EnableWindow(Control(SelfTestId), connected && !remote && !running && !selfTestRunning_.load() && action_.empty());
    if (recoveryBinding_.is_object() && !RecoveryBinding().value("enabled", false)) {
        recoveryBinding_ = nullptr;
        SendMessageW(Control(248), BM_SETCHECK, BST_UNCHECKED, 0);
        if (!remote && state_.value("task", Json::object()).value("type", std::string()) == "recover" && running)
            service_->Submit({{"type", "stop"}, {"source", "recovery-binding-invalidated"}});
    }
    if (connected && !paused_) {
        auto stamp = state_["channels"][0]["timestamp"];
        if (stamp.is_string() && stamp.get<std::string>() != sampleStamp_) {
            sampleStamp_ = stamp;
            history_.push_back(state_["channels"]);
            if (history_.size() > 150)
                history_.pop_front();
        }
    }
    InvalidateRect(window_, nullptr, FALSE);
    InvalidateRect(body_, nullptr, FALSE);
    if (!notices.empty()) {
        reporting_ = true;
        for (auto &notice : notices)
            MessageBoxW(GetAncestor(window_, GA_ROOT), notice.first.c_str(), L"电源管理", MB_OK | notice.second);
        reporting_ = false;
    }
}
std::string PowerPane::Mode() const {
    static const char *modes[] = {"independent", "parallel", "series", "tracking"};
    return modes[std::clamp(draftMode_, 0, 3)];
}
HWND PowerPane::Combo(int id, const std::vector<std::wstring> &items, int selected) {
    HWND h = Child(L"COMBOBOX", L"", id, CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS);
    for (const auto &s : items)
        SendMessageW(h, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
    SendMessageW(h, CB_SETCURSEL, selected, 0);
    UiStyleField(h, &fieldStyle_);
    return h;
}
void PowerPane::CreateControls() {
    buttons_[0] = Child(L"BUTTON", L"连接", Connect, BS_OWNERDRAW);
    buttons_[1] = Child(L"BUTTON", L"断开", Disconnect, BS_OWNERDRAW);
    for (int i = 0; i < 3; ++i) {
        check_[i] = Child(L"BUTTON", (L"CH" + std::to_wstring(i + 1)).c_str(), 20 + i, BS_AUTOCHECKBOX);
        editVoltage_[i] = Child(L"EDIT", L"—", EditVBase + i, ES_AUTOHSCROLL | ES_READONLY);
        editCurrent_[i] = Child(L"EDIT", L"—", EditCBase + i, ES_AUTOHSCROLL | ES_READONLY);
        for (auto field : {editVoltage_[i], editCurrent_[i]})
            SetWindowSubclass(field, PowerValuePlaceholder, 119, reinterpret_cast<DWORD_PTR>(&dark_));
    }
    Combo(80, {L"独立", L"CH1＋CH2 并联", L"CH1＋CH2 串联", L"跟踪"});
    Child(L"BUTTON", L"清空", ClearParams, BS_OWNERDRAW);
    Child(L"BUTTON", L"设置", SetParams, BS_OWNERDRAW);
    Child(L"BUTTON", L"保存", SaveParams, BS_OWNERDRAW);
    Child(L"BUTTON", L"上电", PowerOn, BS_OWNERDRAW);
    Child(L"BUTTON", L"下电", PowerOff, BS_OWNERDRAW);
    for (int i = 0; i < 3; ++i)
        Child(L"BUTTON", std::vector<std::wstring>{L"监测", L"自动化", L"日志"}[i].c_str(), 90 + i, BS_OWNERDRAW);
    Child(L"BUTTON", L"暂停显示", 100, BS_OWNERDRAW);
    Child(L"BUTTON", L"导出 CSV", 101, BS_OWNERDRAW);
    Combo(103, {L"1 秒", L"2 秒"});
    onTime_ = Child(L"EDIT", L"5", 70, ES_AUTOHSCROLL);
    offTime_ = Child(L"EDIT", L"5", 71, ES_AUTOHSCROLL);
    count_ = Child(L"EDIT", L"10", 72, ES_NUMBER);
    start_ = Child(L"BUTTON", L"开始测试", Start, BS_OWNERDRAW);
    stop_ = Child(L"BUTTON", L"停止并掉电", Stop, BS_OWNERDRAW);
    save_ = Child(L"BUTTON", L"保存", Save, BS_OWNERDRAW);
    Child(L"BUTTON", L"载入", 44, BS_OWNERDRAW);
    Child(L"BUTTON", L"启用关键字检测", KeywordEnableId, BS_AUTOCHECKBOX);
    Child(L"BUTTON", L"关键字配置", KeywordConfigId, BS_OWNERDRAW);
    Child(L"BUTTON", L"继续测试", KeywordResumeId, BS_OWNERDRAW);
    Child(WC_LISTVIEWW, L"关键字统计", KeywordStatsId, LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS);
    const auto keywordStatus = Child(L"STATIC", L"", KeywordStatusId, SS_LEFT | SS_NOPREFIX);
    SetWindowLongPtrW(keywordStatus, GWL_STYLE, GetWindowLongPtrW(keywordStatus, GWL_STYLE) & ~WS_TABSTOP);
    Child(L"BUTTON", L"测量 CSV", 240, BS_OWNERDRAW);
    Child(L"BUTTON", L"导出日志", 241, BS_OWNERDRAW);
    Child(L"BUTTON", L"允许 AI 恢复关联串口", 248, BS_AUTOCHECKBOX);
    Child(L"BUTTON", L"一键自检", SelfTestId, BS_OWNERDRAW);
    LoadTask();
    LoadKeywords();
    for (const auto &entry : controls_) {
        const int id = entry.first;
        if (id != Connect && id != Disconnect && id != PowerOn && id != PowerOff && id != Start &&
            id != Stop && id != Save && id != 44 && id != 248 && id != SelfTestId &&
            !(id >= 90 && id <= 92))
        {
            SetParent(entry.second, body_);
            if (auto frame = reinterpret_cast<HWND>(GetPropW(entry.second, L"SerialCtl.FieldFrame"))) SetParent(frame, body_);
        }
    }
}
void PowerPane::SelectMode() {
    int selected = static_cast<int>(SendMessageW(Control(80), CB_GETCURSEL, 0, 0));
    if (selected < 0 || selected == draftMode_)
        return;
    editingParams_ = false;
    saveParamsActionId_.clear();
    int old = draftMode_;
    if (old == 0) {
        independentSelection_ = 0;
        for (int i = 0; i < 3; ++i)
            if (SendMessageW(check_[i], BM_GETCHECK, 0, 0) == BST_CHECKED)
                independentSelection_ |= 1 << i;
    }
    draftMode_ = selected;
    if (state_.value("connected", false)) {
        if (MessageBoxW(GetAncestor(window_, GA_ROOT),
                        L"切换工作模式前将关闭三路输出，切换完成后保持掉电。请确认接线与所选模式一致。",
                        L"切换工作模式", MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
            draftMode_ = old;
            SendMessageW(Control(80), CB_SETCURSEL, old, 0);
            return;
        }
        Submit({{"type", "mode"}, {"mode", Mode()}});
    }
    if (selected == 0)
        for (int i = 0; i < 3; ++i)
            SendMessageW(check_[i], BM_SETCHECK, independentSelection_ & (1 << i) ? BST_CHECKED : BST_UNCHECKED, 0);
    if (draftMode_ != 0) {
        bool combinedSelected = SendMessageW(check_[0], BM_GETCHECK, 0, 0) == BST_CHECKED ||
                                SendMessageW(check_[1], BM_GETCHECK, 0, 0) == BST_CHECKED;
        SendMessageW(check_[0], BM_SETCHECK, combinedSelected ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(check_[1], BM_SETCHECK, combinedSelected ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    Layout();
    Refresh();
}
void PowerPane::Layout() {
    if (!body_) return;
    UiLayoutBatch batch;
    UiLayoutBatch bodyBatch;
    currentLayout_ = &bodyBatch;
    RECT client{}; GetClientRect(window_, &client);
    const auto d = [this](int n) { return MulDiv(n, dpi_, 96); };
    const int width = static_cast<int>(client.right);
    const bool connected = state_.value("connected", false);
    for (const auto &entry : controls_) {
        const bool card = GetParent(entry.second) == body_ && (tab_ != 0 || (entry.first >= 20 && entry.first <= 39));
        const COLORREF backdrop = card ? UiTheme(dark_).surface : UiAiTheme(dark_).surface;
        SetPropW(entry.second, L"SerialCtl.Backdrop", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(backdrop) + 1));
    }
    const bool recovery = state_.value("task", Json::object()).value("running", false) &&
        state_["task"].value("type", std::string()) == "recover";
    for (const auto &entry : controls_)
        (GetParent(entry.second) == body_ ? bodyBatch : batch).Show(entry.second, SW_HIDE);
    auto fixed = [&](int id, int x, int y, int w, int h) {
        batch.Move(Control(id), x, y, std::max(1, w), h);
        batch.Show(Control(id), SW_SHOW);
    };
    const int headerHeight = width < d(400) ? d(52) : d(36);
    fixed(connected ? Disconnect : Connect, width - d(96), 0, d(96), d(36));
    HDC dc = GetDC(window_); const auto old = SelectObject(dc, font_);
    int x = 0, y = headerHeight + d(12);
    for (int id : {90, 91, 92, SelfTestId}) {
        const auto label = Text(Control(id)); SIZE size{};
        GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &size);
        const int w = std::min(width, static_cast<int>(size.cx) + d(28));
        if (x && x + w > width) { x = 0; y += d(44); }
        fixed(id, x, y, w, d(32)); x += w + d(12);
    }
    SelectObject(dc, old); ReleaseDC(window_, dc);
    bodyTop_ = y + d(44);
    const int actionRows = tab_ == 1 && width < d(440) ? 2 : 1;
    const int footerHeight = d(36 + 12 + 36 * actionRows + 12 * (actionRows - 1));
    footerTop_ = std::max(bodyTop_ + d(48), static_cast<int>(client.bottom) - footerHeight);
    bodyHeight_ = std::max(d(48), footerTop_ - bodyTop_ - d(12));
    batch.Move(body_, 0, bodyTop_, width, bodyHeight_, TRUE);
    batch.Show(body_, SW_SHOW);
    SetWindowTextW(Control(248), width < d(400) ? L"允许 AI 恢复" : L"允许 AI 恢复关联串口");
    fixed(248, 0, footerTop_ + d(4), std::max(d(112), width - (recovery ? d(108) : 0)), d(28));
    SetWindowTextW(stop_, recovery && tab_ != 1 ? L"停止恢复" : L"停止并掉电");
    const int actionTop = footerTop_ + d(48);
    if (tab_ == 1) {
        const int ids[]{Start, Stop, Save, 44};
        const int cols = actionRows == 1 ? 4 : 2;
        const int w = (width - (cols - 1) * d(12)) / cols;
        for (int i = 0; i < 4; ++i) fixed(ids[i], (i % cols) * (w + d(12)),
            actionTop + (i / cols) * d(48), w, d(36));
        SetWindowTextW(start_, L"开始测试");
    } else {
        const int button = d(width < d(400) ? 84 : 96);
        const int gap = d(12);
        fixed(PowerOn, width - button * 2 - gap, actionTop, button, d(36));
        fixed(PowerOff, width - button, actionTop, button, d(36));
    }
    auto measure = [&](int w) {
        bodyWidth_ = w;
        channelRects_ = {};
        cardColumns_ = w >= d(780) ? 3 : 1;
        const bool group = draftMode_ == 1 || draftMode_ == 2;
        if (tab_ == 0) {
            const bool narrowMode = w < d(520);
            cardTop_ = narrowMode ? d(88) : d(52);
            cardWidth_ = (w - d(12) * (cardColumns_ - 1)) / cardColumns_;
            cardHeight_ = d(cardWidth_ >= d(440) ? 144 : 180);
            const int btnGap = d(8);
            const int btnW = narrowMode ? std::max(d(56), (w - btnGap * 2) / 3) : d(68);
            const int actionGroupW = btnW * 3 + btnGap * 2;
            const int modeWidth = narrowMode ? w - d(76) : std::min(d(200), w - d(76) - actionGroupW - d(12));
            bodyBatch.Move(Control(80), d(76), -scroll_, std::max(d(64), modeWidth), d(180));
            bodyBatch.ComboVisibleHeight(Control(80), d(28)); bodyBatch.Show(Control(80), SW_SHOW);
            const int btnY = (narrowMode ? d(40) : 0) - scroll_;
            const int btnStartX = narrowMode ? 0 : (w - actionGroupW);
            const int actionIds[]{ClearParams, SetParams, SaveParams};
            for (int b = 0; b < 3; ++b) {
                bodyBatch.Move(Control(actionIds[b]), btnStartX + b * (btnW + btnGap), btnY, btnW, d(28));
                bodyBatch.Show(Control(actionIds[b]), SW_SHOW);
            }
            int bottom = cardTop_;
            for (int i = 0; i < 3; ++i) {
                if (group && i == 1) continue;
                const int index = group && i == 2 ? 1 : i;
                const int col = i % cardColumns_;
                int left = col * (cardWidth_ + d(12));
                int cw = cardWidth_;
                if (group && cardColumns_ == 3 && i == 0) cw = cardWidth_ * 2 + d(12);
                const int top = cardTop_ + (index / cardColumns_) * (cardHeight_ + d(12));
                channelRects_[i] = {left, top, left + cw, top + cardHeight_};
                bottom = std::max(bottom, top + cardHeight_);
                SetWindowTextW(check_[i], group && i == 0 ? L"CH1＋CH2" : (L"CH" + std::to_wstring(i + 1)).c_str());
                bodyBatch.Move(check_[i], left + d(16), top + d(8) - scroll_, d(group && i == 0 ? 144 : 72), d(28));
                bodyBatch.Show(check_[i], SW_SHOW);

                const bool combined = group && i == 0;
                const bool inlineFields = cw >= d(440);
                const int half = (cw - d(44)) / 2;
                const int vLabelW = d(combined ? 104 : 96);
                const int aLabelW = d(combined ? 116 : 96);
                const int vLeft = left + d(16) + vLabelW;
                const int vRight = left + (inlineFields ? half : cw - d(16));
                const int currentLeft = left + (inlineFields ? d(28) + half : d(16));
                const int aLeft = currentLeft + aLabelW;
                const int aRight = left + cw - d(16);
                const int vTop = top + d(104) - scroll_;
                const int aTop = top + d(inlineFields ? 104 : 140) - scroll_;
                bodyBatch.Move(editVoltage_[i], vLeft, vTop, std::max(d(48), vRight - vLeft), d(28));
                bodyBatch.Show(editVoltage_[i], SW_SHOW);
                bodyBatch.Move(editCurrent_[i], aLeft, aTop, std::max(d(48), aRight - aLeft), d(28));
                bodyBatch.Show(editCurrent_[i], SW_SHOW);
            }
            detailsInset_ = 0;
            detailsTop_ = bottom + d(20);
        } else {
            detailsInset_ = d(16);
            detailsTop_ = d(16);
        }
        DetailsLayout(std::max(d(100), w - detailsInset_ * 2), detailsTop_);
    };
    measure(width);
    if (contentHeight_ > bodyHeight_) measure(std::max(d(100), width - d(16)));
    const int clamped = std::clamp(scroll_, 0, std::max(0, contentHeight_ - bodyHeight_));
    if (clamped != scroll_) { scroll_ = clamped; measure(bodyWidth_); }
    currentLayout_ = nullptr;
    batch.Commit();
    bodyBatch.Commit();
    InvalidateRect(body_, nullptr, FALSE);
    InvalidateRect(window_, nullptr, FALSE);
}

void PowerPane::DetailsLayout(int width, int top) {
    const auto d = [this](int n) { return MulDiv(n, dpi_, 96); };
    const int w = MulDiv(width, 96, dpi_);
    detailLabels_.clear();
    keywordCard_ = {};
    taskCard_ = {};
    auto label = [&](const std::wstring &text, int x, int y, int size, int height = 24) {
        detailLabels_.push_back({text, {detailsInset_ + d(x), top + d(y), detailsInset_ + d(x + size), top + d(y + height)}});
    };
    auto move = [&](int id, int x, int y, int size, int height = 28) {
        HWND h = Control(id); if (!h) return;
        wchar_t cls[32]{}; GetClassNameW(h, cls, 32);
        const bool combo = _wcsicmp(cls, L"COMBOBOX") == 0;
        currentLayout_->Move(h, detailsInset_ + d(x), top + d(y) - scroll_, d(std::max(1, size)), d(combo ? 180 : height));
        if (combo) currentLayout_->ComboVisibleHeight(h, d(height));
        currentLayout_->Show(h, SW_SHOW);
    };
    auto flow = [&](const std::vector<int> &ids, int y) {
        int x = 0;
        HDC dc = GetDC(window_); const auto old = SelectObject(dc, font_);
        for (int id : ids) {
            const auto text = Text(Control(id)); SIZE extent{};
            GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &extent);
            const int size = std::min(w, std::max(72, MulDiv(extent.cx, 96, dpi_) + 32));
            if (x && x + size > w) { x = 0; y += 44; }
            move(id, x, y, size, 32); x += size + 12;
        }
        SelectObject(dc, old); ReleaseDC(window_, dc);
        return y + 44;
    };
    auto fields = [&](const std::vector<std::pair<int, std::wstring>> &items, int y, int columns = 0) {
        const int cols = columns ? columns : w >= 420 ? 2 : 1;
        const int size = (w - (cols - 1) * 12) / cols;
        for (size_t i = 0; i < items.size(); ++i) {
            const int x = static_cast<int>(i % cols) * (size + 12);
            const int row = y + static_cast<int>(i / cols) * 72;
            label(items[i].second, x, row, size);
            move(items[i].first, x, row + 28, size);
        }
        return y + static_cast<int>((items.size() + cols - 1) / cols) * 72;
    };
    int y = 0;
    if (tab_ == 0) {
        label(L"实时趋势", 0, 0, w);
        y = flow({100, 101}, 32);
        label(L"采样", 0, y, 64); move(103, 76, y, std::min(104, w - 76));
        detailStatusTop_ = top + d(y + 44);
        contentHeight_ = detailStatusTop_ + d(w < 360 ? 400 : 200);
        return;
    }
    if (tab_ == 1) {
        y = fields({{70, L"上电时长（秒）"}, {71, L"断电等待（秒）"}, {72, L"循环次数"}}, y);
        label(L"自动化测试选项", 0, y, w);
        const auto run = std::atomic_load(&keywordRun_);
        const bool keywordActive = run && run->Active();
        const bool keywordPaused = keywordActive && run->Status().state == PowerKeywordRun::State::Paused;
        const int optionY = y + 28;
        const int cfgW = std::min(120, std::max(88, (w - 12) / 3));
        const int resumeW = keywordPaused ? std::min(104, std::max(84, (w - 24) / 3)) : 0;
        if (w >= 300) {
            const int chkW = std::max(112, w - cfgW - (resumeW ? resumeW + 12 : 0) - 12);
            move(KeywordEnableId, 0, optionY, chkW, 32);
            move(KeywordConfigId, chkW + 12, optionY, cfgW, 32);
            if (keywordPaused) move(KeywordResumeId, chkW + 12 + cfgW + 12, optionY, resumeW, 32);
            y = optionY + 44;
        } else {
            move(KeywordEnableId, 0, optionY, w, 28);
            y = keywordPaused ? flow({KeywordConfigId, KeywordResumeId}, optionY + 34)
                              : flow({KeywordConfigId}, optionY + 34);
        }
        if (keywordEnabled_ || run) {
            const int tableWidth = w - 24;
            const int tableHeight = keywordConfig_.rules.empty() ? 64 : 132;
            const bool showDetails = keywordActive || !keywordConfigError_.empty() || remote_.Active();
            const int tableTop = showDetails ? 72 : 32;
            const int cardHeight = tableTop + tableHeight + 12;
            keywordCard_ = {detailsInset_, top + d(y), detailsInset_ + width, top + d(y + cardHeight)};
            label(L"关键字统计", 12, y + 4, tableWidth);
            move(KeywordStatusId, 12, y + 29, tableWidth, showDetails ? 40 : 0);
            move(KeywordStatsId, 12, y + tableTop, tableWidth, tableHeight);
            LayoutKeywords(tableWidth);
            y += cardHeight + 12;
        }
        const auto task = state_.value("task", Json::object());
        const bool recovering = task.value("running", false) && task.value("type", std::string()) == "recover";
        const int taskHeight = recovering ? 152 : state_.contains("error") ? 96 : 68;
        taskCard_ = {detailsInset_, top + d(y), detailsInset_ + width, top + d(y + taskHeight)};
        label(L"任务状态", 12, y + 4, w - 24);
        detailStatusTop_ = top + d(y + 30);
        contentHeight_ = taskCard_.bottom;
    } else {
        y = flow({240, 241}, 0);
        label(L"操作记录", 0, y + 12, w);
        detailStatusTop_ = top + d(y + 44);
        const auto records = state_.value("records", Json::array());
        contentHeight_ = detailStatusTop_ + d(static_cast<int>(std::min<size_t>(12, records.size())) * 64 + 32);
    }
    contentHeight_ += d(16);
}

void PowerPane::Paint(HDC dc) {
    RECT r{}; GetClientRect(window_, &r);
    const auto d = [this](int n) { return MulDiv(n, dpi_, 96); };
    const auto c = UiTheme(dark_);
    FillRect(dc, &r, panelBrush_);
    auto text = [&](const std::wstring &value, RECT box, HFONT font, COLORREF ink, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
        const auto old = SelectObject(dc, font); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, ink);
        DrawTextW(dc, value.c_str(), -1, &box, flags | DT_NOPREFIX); SelectObject(dc, old);
    };
    const bool narrow = r.right < d(400);
    icons_.Draw(dc, ToolbarIcon::Power, {0, d(8), d(18), d(26)}, dark_);
    text(L"IT6332A", {d(28),0,r.right-d(108),d(36)}, titleFont_,c.text);
    std::wstring connectionLabel = state_.value("connected", false)
        ? (state_.contains("pairingCode") && !state_["pairingCode"].get<std::string>().empty()
               ? L"已连接 · 配对码 " + Wide(state_["pairingCode"].get<std::string>())
               : std::wstring(L"已连接"))
        : state_.value("disconnectReason", std::string()) == "manual"
            ? std::wstring(L"已断开")
            : std::wstring(L"未连接");
    const int retryCount = state_.value("pollRetryCount", 0);
    if (retryCount > 0)
        connectionLabel += L" · 通信重试(" + std::to_wstring(retryCount) + L"/5)";
    else if (state_.value("readbackStale", false))
        connectionLabel += L" · 上次读回";
    COLORREF statusColor = c.muted;
    if (state_.contains("remoteHost")) {
        connectionLabel = (state_.value("remoteLost", false) ? L"远程已断开 · " :
                           state_.value("connected", false) ? L"远程 · " : L"正在连接 · ") +
                          Wide(state_["remoteHost"]);
        if (state_.value("connected", false) && !remote_.PairingCode().empty())
            connectionLabel += L" · 配对码 " + Wide(remote_.PairingCode());
        if (state_.value("remoteLost", false)) statusColor = c.danger;
    } else if (!state_.value("connected", false) && state_.value("connectionLost", false)) {
        connectionLabel = L"连接丢失";
        statusColor = c.danger;
    } else if (!state_.value("connected", false) && state_.value("unconfirmedPowerOff", false)) {
        connectionLabel = L"输出未知";
        for (const auto &channel : state_.value("unconfirmedPowerOffChannels", Json::array()))
            connectionLabel += L" CH" + std::to_wstring(channel.get<int>());
        statusColor = c.danger;
    }
    text(connectionLabel,
        {narrow ? 0 : d(124), narrow ? d(28) : 0, r.right-d(108), narrow ? d(52) : d(36)}, smallFont_, statusColor);
    UiSeparator(dc, 0, r.right, bodyTop_ - d(8), c.border);
    UiSeparator(dc, 0, r.right, footerTop_ - d(8), c.border);
    if (tab_ != 1) {
        const auto selection = Selection();
        std::wstring selected;
        if (!state_.value("connected", false)) {
            selected = L"未连接";
        } else if (!saveParamsActionId_.empty()) {
            selected = L"正在写入并回读确认…";
        } else if (editingParams_) {
            selected = L"编辑中 · 修改后请点击「保存」锁定参数";
        } else if (selection.empty()) {
            selected = L"请勾选要控制的通道";
        } else {
            selected = L"已选";
            for (auto channel : selection) selected += L" CH" + std::to_wstring(channel.get<int>());
            selected += SelectedParamsConfirmed(state_, selection) ? L" · 已保存锁定" : L" · 请先设置并保存";
        }
        const int rightReserve = r.right < d(400) ? 192 : 216;
        text(selected, {0,footerTop_+d(48), std::max(d(64), static_cast<int>(r.right) - d(rightReserve)), footerTop_+d(84)},smallFont_,
             editingParams_ ? c.accent : c.muted);
    }
}

void PowerPane::PaintBody(HDC dc) {
    RECT r{}; GetClientRect(body_, &r);
    const auto d = [this](int n) { return MulDiv(n, dpi_, 96); };
    const auto c = UiTheme(dark_);
    FillRect(dc, &r, panelBrush_);
    const int saved = SaveDC(dc);
    SetViewportOrgEx(dc,0,-scroll_,nullptr);
    auto text = [&](const std::wstring &value, RECT box, HFONT font, COLORREF ink) {
        const auto old = SelectObject(dc,font); SetBkMode(dc,TRANSPARENT); SetTextColor(dc,ink);
        DrawTextW(dc,value.c_str(),-1,&box,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        SelectObject(dc,old);
    };
    if (tab_ == 0) {
        const auto unconfirmed = state_.value("unconfirmedPowerOffChannels", Json::array());
        text(L"工作模式",{0,0,d(72),d(28)},font_,c.text);
        for (int i=0;i<3;++i) {
            const RECT card=channelRects_[i];
            if (card.right<=card.left) continue;
            UiCardBox(dc,card,c.surface,UiPanelBorder(dark_),UiCardRadius(dpi_),dark_);
            if (!state_.contains("channels")) continue;
            auto channel=state_["channels"][i];
            const bool combined=(draftMode_==1||draftMode_==2)&&i==0;
            if (combined) {
                const auto other=state_["channels"][1];
                for (const char *key : {"voltage","current","power"}) {
                    if (!channel[key].is_number() || !other[key].is_number()) channel[key]=nullptr;
                    else if (std::string(key)=="power" || (draftMode_==1&&std::string(key)=="current") ||
                        (draftMode_==2&&std::string(key)=="voltage"))
                        channel[key]=channel[key].get<double>()+other[key].get<double>();
                }
                if (channel["output"]!=other["output"]) channel["output"]=nullptr;
            }
            const int left=card.left, top=card.top, width=card.right-card.left;
            const bool lost = state_.value("connectionLost", false);
            const bool offUnconfirmed = lost || std::find(unconfirmed.begin(), unconfirmed.end(), Json(i + 1)) != unconfirmed.end() ||
                (combined && std::find(unconfirmed.begin(), unconfirmed.end(), Json(2)) != unconfirmed.end());
            const std::wstring status = (state_.value("readbackStale", false) ? std::wstring(L"上次 · ") : std::wstring()) +
                (offUnconfirmed ? L"未知" : channel["output"].is_boolean() ? (channel["output"].get<bool>() ? L"输出中" : L"已关闭") :
                state_.value("connected", false) ? L"未知" : L"未连接");
            RECT statusBox{left+d(combined?164:100),top+d(8),card.right-d(16),top+d(36)};
            const auto old=SelectObject(dc,smallFont_); SetTextColor(dc,offUnconfirmed ? c.danger : c.muted); SetBkMode(dc,TRANSPARENT);
            DrawTextW(dc,status.c_str(),-1,&statusBox,DT_RIGHT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS); SelectObject(dc,old);
            const wchar_t *labels[]{L"电压（V）",L"电流（A）",L"功率（W）"};
            const char *keys[]{"voltage","current","power"};
            const int col=(width-d(32))/3;
            for (int n=0;n<3;++n) {
                const int x=left+d(16)+n*col;
                text(labels[n],{x,top+d(40),x+col,top+d(64)},smallFont_,c.muted);
                text(Value(channel[keys[n]]),{x,top+d(64),x+col,top+d(94)},valueFont_,c.text);
            }
            const bool inlineFields=width>=d(440);
            const int half=(width-d(44))/2;
            const int vLabelW = d(combined ? 104 : 96);
            text(combined&&draftMode_==2?L"总电压（V）":L"设定电压（V）",
                {left+d(16),top+d(104),left+d(16)+vLabelW,top+d(132)},smallFont_,c.muted);
            const int currentLeft=left+(inlineFields?d(28)+half:d(16));
            const int aLabelW = d(combined ? 116 : 96);
            text(combined&&draftMode_==1?L"总电流限值（A）":L"电流限值（A）",
                {currentLeft,top+d(inlineFields?104:140),currentLeft+aLabelW,top+d(inlineFields?132:168)},smallFont_,c.muted);
        }
    } else UiCardBox(dc,{0,0,bodyWidth_,contentHeight_},c.surface,UiPanelBorder(dark_),UiCardRadius(dpi_),dark_);
    PaintDetails(dc,bodyWidth_-detailsInset_*2,detailsTop_);
    RestoreDC(dc,saved);
    if (contentHeight_>bodyHeight_) {
        UiDrawScrollbarThumb(dc, ScrollThumb(), dpi_, c);
    }
}

void PowerPane::PaintDetails(HDC dc,int width,int) {
    const auto d=[this](int n){return MulDiv(n,dpi_,96);};
    const auto c=UiTheme(dark_);
    auto text=[&](const std::wstring &value,RECT box,COLORREF color,HFONT font=nullptr,UINT flags=DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS){
        const auto old=SelectObject(dc,font?font:smallFont_);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,color);
        DrawTextW(dc,value.c_str(),-1,&box,flags|DT_NOPREFIX);SelectObject(dc,old);
    };
    if (tab_ == 1) {
        for (const auto& card : {keywordCard_, taskCard_})
            if (!IsRectEmpty(&card)) UiBox(dc, card, c.surface, c.border, d(8));
    }
    for(const auto &label:detailLabels_) text(label.first,label.second,c.muted);
    if(tab_==0){
        const bool stack=width<d(360);
        const int plotWidth=stack?width:(width-d(12))/2;
        for(int metric=0;metric<2;++metric){
            const int x=stack?0:metric*(plotWidth+d(12));
            const int y=detailStatusTop_+(stack?metric*d(200):0);
            UiCardBox(dc,{x,y,x+plotWidth,y+d(188)},c.surface,c.border,UiCardRadius(dpi_),dark_);
            text(metric?L"电流（A）":L"电压（V）",{x+d(12),y+d(8),x+plotWidth-d(12),y+d(32)},c.muted);
            const int left=x+d(12),right=x+plotWidth-d(12),top=y+d(44),bottom=y+d(172);
            for(int n=0;n<=4;++n) UiSeparator(dc,left,right,top+(bottom-top)*n/4,c.border);
            double maximum=0.001;
            for(const auto &sample:history_) for(const auto &channel:sample){const auto value=channel[metric?"current":"voltage"];if(value.is_number())maximum=std::max(maximum,value.get<double>());}
            for(int channel=0;channel<3;++channel){
                std::vector<POINT> points;size_t index=0;
                for(const auto &sample:history_){
                    const auto value=sample[channel][metric?"current":"voltage"];
                    if(value.is_number())points.push_back({left+static_cast<LONG>((right-left)*index/std::max<size_t>(1,history_.size()-1)),
                        bottom-static_cast<LONG>((bottom-top)*std::clamp(value.get<double>()/maximum,0.0,1.0))});
                    ++index;
                }
                UiPolyline(dc,points.data(),static_cast<int>(points.size()),channel==0?c.accent:channel==1?c.text:c.muted,1.0f);
            }
        }
    }else if(tab_==1){
        const auto task=state_.value("task",Json::object());
        const bool running=task.value("running",false);
        std::wstring status=running?L"运行中":L"未运行";
        if(task.value("type",std::string())=="recover")status=running?
            L"断电等待 · "+std::to_wstring((task.value("remainingMs",std::uint64_t(0))+999)/1000)+L" 秒":
            task.value("phase",std::string())=="on_confirmed"?L"上电已确认":L"恢复已停止";
        else if(running)status = (task.value("paused",false)?L"已暂停":L"运行中")+std::wstring(L" · 第 ")+std::to_wstring(task.value("completed",0)+1)+L" / "+std::to_wstring(task.value("count",1))+L" 轮";
        if(state_.contains("error"))status=Wide(state_["error"]);
        const bool recoverRunning = task.value("type", std::string()) == "recover" && running;
        text(status,{taskCard_.left+d(12),detailStatusTop_,taskCard_.right-d(12),taskCard_.bottom-d(8)},
            state_.contains("error")?c.danger:c.text,font_,DT_LEFT|DT_WORDBREAK);
        if(recoverRunning){
            text(L"确认断电后等待满 10 秒，再上电并读取设备启动日志。",
                {taskCard_.left+d(12),detailStatusTop_+d(56),taskCard_.right-d(12),taskCard_.bottom-d(8)},c.muted,nullptr,DT_LEFT|DT_WORDBREAK);
        }
    }else if(tab_==2){
        const auto records=state_.value("records",Json::array());
        const size_t start=records.size()>12?records.size()-12:0;
        for(size_t index=start;index<records.size();++index){
            const auto &record=records[index];const int y=detailStatusTop_+static_cast<int>(index-start)*d(64);
            text(Wide(record.value("timestamp",std::string()))+L" · "+Wide(record.value("operation",std::string())),
                {detailsInset_,y,detailsInset_+width,y+d(28)},c.text);
            auto outcome = Wide(record.value("result",std::string()));
            if (record.contains("unconfirmedChannels")) {
                outcome = L"输出未知";
                for (const auto &channel : record["unconfirmedChannels"])
                    outcome += L" CH" + std::to_wstring(channel.get<int>());
                outcome += L" · " + Wide(record.value("result",std::string()));
            }
            text(Wide(record.value("source",std::string()))+L" · "+outcome,
                {detailsInset_,y+d(28),detailsInset_+width,y+d(56)},c.muted);
        }
    }
}

LRESULT CALLBACK PowerPane::BodyProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data){
    auto *self=reinterpret_cast<PowerPane*>(data);
    if(m==WM_PAINT){PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);RECT r{};GetClientRect(h,&r);{UiBufferedPaint paint(dc,r);self->PaintBody(paint.Dc());}EndPaint(h,&ps);return 0;}
    if(m==WM_ERASEBKGND)return 1;
    if(m==WM_MOUSEWHEEL){self->Scroll(self->scroll_-GET_WHEEL_DELTA_WPARAM(w)/WHEEL_DELTA*MulDiv(48,self->dpi_,96));return 0;}
    if(m==WM_LBUTTONDOWN){
        RECT r{};GetClientRect(h,&r);
        if(GET_X_LPARAM(l)>=r.right-MulDiv(16,self->dpi_,96)&&self->contentHeight_>self->bodyHeight_){
            const auto thumb=self->ScrollThumb();const int y=GET_Y_LPARAM(l);
            self->scrollGrab_ = y>=thumb.top && y<thumb.bottom ? y-thumb.top : (thumb.bottom-thumb.top)/2;
            self->scrolling_=true;SetCapture(h);
        }
    }
    if((m==WM_MOUSEMOVE&&self->scrolling_)||(m==WM_LBUTTONDOWN&&self->scrolling_)){
        const auto thumb=self->ScrollThumb();
        self->Scroll(static_cast<int>(static_cast<long long>(GET_Y_LPARAM(l)-self->scrollGrab_)*
            std::max(0,self->contentHeight_-self->bodyHeight_)/std::max(1,self->bodyHeight_-static_cast<int>(thumb.bottom-thumb.top))));return 0;
    }
    if(m==WM_LBUTTONUP||m==WM_CAPTURECHANGED){self->scrolling_=false;if(GetCapture()==h)ReleaseCapture();}
    if(m==WM_COMMAND||m==WM_DRAWITEM||m==WM_MEASUREITEM||m==WM_CTLCOLORSTATIC||m==WM_CTLCOLORBTN||
        m==WM_CTLCOLOREDIT||m==WM_CTLCOLORLISTBOX||m==WM_NOTIFY)return SendMessageW(self->window_,m,w,l);
    if(m==WM_NCDESTROY)RemoveWindowSubclass(h,BodyProc,id);
    return DefSubclassProc(h,m,w,l);
}

RECT PowerPane::ScrollThumb() const {
    RECT r{}; GetClientRect(body_,&r);
    const int height=std::min(bodyHeight_,std::max(MulDiv(28,dpi_,96),static_cast<int>(static_cast<long long>(bodyHeight_)*bodyHeight_/std::max(1,contentHeight_))));
    const int top=static_cast<int>(static_cast<long long>(scroll_)*(bodyHeight_-height)/std::max(1,contentHeight_-bodyHeight_));
    return {r.right-MulDiv(8,dpi_,96),top,r.right-MulDiv(3,dpi_,96),top+height};
}
void PowerPane::Scroll(int position) {
    const int next=std::clamp(position,0,std::max(0,contentHeight_-bodyHeight_));
    if(next==scroll_)return;
    const int delta=scroll_-next;scroll_=next;
    UiRedrawScope redraw(body_);
    std::vector<std::pair<HWND,RECT>> moves;
    for(HWND child=GetWindow(body_,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)) {
        RECT bounds{};GetWindowRect(child,&bounds);MapWindowPoints(nullptr,body_,reinterpret_cast<POINT*>(&bounds),2);
        OffsetRect(&bounds,0,delta);moves.push_back({child,bounds});
    }
    const UINT flags=SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOREDRAW|SWP_NOCOPYBITS;
    auto batch=BeginDeferWindowPos(static_cast<int>(moves.size()));
    for(const auto& move:moves) {
        if(!batch)break;
        batch=DeferWindowPos(batch,move.first,nullptr,move.second.left,move.second.top,0,0,flags);
    }
    if(!batch || !EndDeferWindowPos(batch))
        for(const auto& move:moves) SetWindowPos(move.first,nullptr,move.second.left,move.second.top,0,0,flags);
    InvalidateRect(body_,nullptr,FALSE);
}
LRESULT CALLBACK PowerPane::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto *self = reinterpret_cast<PowerPane *>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCCREATE) {
        self = static_cast<PowerPane *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
        self->window_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
        return DefWindowProcW(h, m, w, l);
    if (self->closing_ && (m == WM_TIMER || m == WM_COMMAND)) return 0;
    if (m == WM_CREATE) {
        self->Theme(self->dark_);
        self->body_ = CreateWindowExW(WS_EX_CONTROLPARENT,L"STATIC",L"",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
            0,0,100,100,h,nullptr,GetModuleHandleW(nullptr),nullptr);
        SetWindowSubclass(self->body_,BodyProc,1,reinterpret_cast<DWORD_PTR>(self));
        self->CreateControls();
        self->Refresh();
        SetTimer(h, 1, 250, nullptr);
        return 0;
    }
    if (m == WM_MOUSEWHEEL) {
        self->Scroll(self->scroll_ - GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA * MulDiv(48, self->dpi_, 96));
        return 0;
    }
    if (m == WM_SIZE) {
        self->Layout();
        return 0;
    }
    if (m == WM_DESTROY) {
        KillTimer(h, 1);
        return 0;
    }
    if (m == WM_APP + 11) {
        self->selfTestRunning_ = false;
        self->Refresh();
        if (!self->closing_ && !self->selfTestSummary_.empty()) {
            MessageBoxW(GetAncestor(h, GA_ROOT), self->selfTestSummary_.c_str(), L"电源一键自检",
                        MB_OK | (self->selfTestPassed_ ? MB_ICONINFORMATION : MB_ICONWARNING));
        }
        return 0;
    }
    if (m == WM_TIMER) {
        HWND focus = GetFocus();
        if (focus && focus != self->lastFocus_ && IsChild(self->body_, focus) && IsWindowVisible(focus)) {
            RECT field{}, view{};
            GetWindowRect(focus, &field);
            MapWindowPoints(HWND_DESKTOP, self->body_, reinterpret_cast<POINT *>(&field), 2);
            GetClientRect(self->body_, &view);
            if (field.top < 0)
                self->Scroll(self->scroll_ + field.top);
            else if (field.bottom > view.bottom)
                self->Scroll(self->scroll_ + field.bottom - view.bottom);
        }
        self->lastFocus_ = focus;
        self->Refresh();
        return 0;
    }
    if (m == WM_COMMAND && (HIWORD(w) == BN_CLICKED || HIWORD(w) == CBN_SELCHANGE ||
                           (LOWORD(w) == Connect && HIWORD(w) == BN_DOUBLECLICKED))) {
        const int cmdId = LOWORD(w);
        if (!(cmdId >= EditVBase && cmdId < EditCBase + 3) && !(cmdId >= 70 && cmdId <= 72)) {
            self->Action(cmdId);
            return 0;
        }
    }
    if (m == WM_ERASEBKGND)
        return 1;
    if (m == WM_MEASUREITEM) {
        auto &item = *reinterpret_cast<MEASUREITEMSTRUCT *>(l);
        if (item.CtlType == ODT_COMBOBOX) {
            item.itemHeight = MulDiv(28, self->dpi_, 96);
            return TRUE;
        }
    }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        RECT rect{};
        GetClientRect(h, &rect);
        HDC buffer = CreateCompatibleDC(dc);
        HBITMAP bitmap = CreateCompatibleBitmap(dc, rect.right, rect.bottom);
        auto old = SelectObject(buffer, bitmap);
        self->Paint(buffer);
        BitBlt(dc, 0, 0, rect.right, rect.bottom, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, old);
        DeleteObject(bitmap);
        DeleteDC(buffer);
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_CTLCOLORSTATIC || m == WM_CTLCOLORBTN || m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX) {
        auto c = UiTheme(self->dark_);
        SetTextColor(reinterpret_cast<HDC>(w), c.text);
        int id = GetDlgCtrlID(reinterpret_cast<HWND>(l));
        wchar_t cls[24]{};
        GetClassNameW(reinterpret_cast<HWND>(l), cls, 24);
        bool edit = _wcsicmp(cls, L"EDIT") == 0;
        if (edit || m == WM_CTLCOLORLISTBOX) {
            const bool readOnly = edit && (GetWindowLongPtrW(reinterpret_cast<HWND>(l), GWL_STYLE) & ES_READONLY) != 0;
            SetTextColor(reinterpret_cast<HDC>(w),
                         (IsWindowEnabled(reinterpret_cast<HWND>(l)) && !readOnly) ? c.text : c.muted);
            SetBkColor(reinterpret_cast<HDC>(w), c.field);
            return reinterpret_cast<LRESULT>(self->brush_);
        }
        bool channel = (id >= 20 && id <= 22) || id == KeywordStatusId || id == KeywordEnableId;
        SetBkColor(reinterpret_cast<HDC>(w), m == WM_CTLCOLOREDIT ? c.field : channel ? c.surface : c.raised);
        return reinterpret_cast<LRESULT>(m == WM_CTLCOLOREDIT ? self->brush_
                                         : channel            ? self->surfaceBrush_
                                                              : self->fieldBrush_);
    }
    if (m == WM_DRAWITEM) {
        auto item = *reinterpret_cast<DRAWITEMSTRUCT *>(l);
        if (item.CtlType == ODT_COMBOBOX) {
            UiDrawComboItem(item, self->fieldStyle_);
            return TRUE;
        }
        UiBufferedPaint paint(item.hDC, item.rcItem);
        item.hDC = paint.Dc();
        auto c = UiTheme(self->dark_);
        bool primary = item.CtlID == Connect || item.CtlID == Start || item.CtlID == IDOK ||
                       (item.CtlID == SaveParams && self->editingParams_) ||
                       (item.CtlID == PowerOn && !self->editingParams_);
        bool mainTab = item.CtlID >= 90 && item.CtlID <= 92;
        bool active = mainTab && item.CtlID == static_cast<UINT>(90 + self->tab_);
        if (mainTab) {
            const bool enabled = !(item.itemState & ODS_DISABLED);
            const bool hovered = enabled && GetPropW(item.hwndItem, L"SerialCtl.PowerHover");
            const bool pressed = enabled && (item.itemState & ODS_SELECTED);
            HBRUSH background = CreateSolidBrush(UiControlBackdrop(item.hwndItem, UiAiTheme(self->dark_).surface));
            FillRect(item.hDC, &item.rcItem, background);
            DeleteObject(background);
            const auto visual = UiButtonVisual(c, enabled, pressed, hovered);
            const COLORREF base = UiControlBackdrop(item.hwndItem, UiAiTheme(self->dark_).surface);
            const COLORREF fill = pressed ? c.accent : (active || hovered) ? (self->dark_ ? c.surface : c.raised) : base;
            if (fill != base)
                UiBox(item.hDC, item.rcItem, fill, fill, UiCapsuleRadius(item.rcItem));
            UiButtonKeyboardFocus(item.hDC, item.rcItem, item.itemState, self->dpi_,
                UiFocusInk(self->dark_, !(item.itemState & ODS_DISABLED) && (primary || (item.itemState & ODS_SELECTED))));
            SetBkMode(item.hDC, TRANSPARENT);
            SetTextColor(item.hDC, visual.ink);
            auto old = SelectObject(item.hDC, self->font_);
            auto label = self->Text(item.hwndItem);
            RECT rect = UiCapsuleContentRect(item.rcItem, self->dpi_);
            DrawTextW(item.hDC, label.c_str(), -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(item.hDC, old);
            return TRUE;
        }
        wchar_t parentClass[32]{};
        GetClassNameW(GetParent(item.hwndItem), parentClass, 32);
        HBRUSH outside = CreateSolidBrush(UiControlBackdrop(item.hwndItem,
            _wcsicmp(parentClass, L"#32770") == 0 ? c.surface : c.field));
        FillRect(item.hDC, &item.rcItem, outside);
        DeleteObject(outside);
        const auto visual = UiButtonVisual(c, !(item.itemState & ODS_DISABLED), item.itemState & ODS_SELECTED,
                                           GetPropW(item.hwndItem, L"SerialCtl.PowerHover") != nullptr, primary);
        UiBox(item.hDC, item.rcItem, visual.fill, (item.itemState & ODS_DISABLED) ? UiPanelBorder(self->dark_) : visual.border,
              UiCapsuleRadius(item.rcItem));
        UiButtonKeyboardFocus(item.hDC, item.rcItem, item.itemState, self->dpi_,
                UiFocusInk(self->dark_, !(item.itemState & ODS_DISABLED) && (primary || (item.itemState & ODS_SELECTED))));
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, (item.itemState & ODS_DISABLED)                  ? c.muted
                               : (item.itemState & ODS_SELECTED)                ? visual.ink
                               : (item.CtlID == Stop || item.CtlID == PowerOff) ? c.danger
                                                                                : visual.ink);
        auto old = SelectObject(item.hDC, self->font_);
        RECT rect = UiCapsuleContentRect(item.rcItem, self->dpi_);
        auto value = self->Text(item.hwndItem);
        if (!UiDrawButtonGlyph(item.hDC, item, GetTextColor(item.hDC), self->dpi_))
            DrawTextW(item.hDC, value.c_str(), -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(item.hDC, old);
        return TRUE;
    }
    if (m == WM_NOTIFY) {
        const auto &notice = *reinterpret_cast<NMHDR *>(l);
        if (notice.idFrom == KeywordStatsId && notice.code == NM_CUSTOMDRAW) {
            auto &draw = *reinterpret_cast<NMLVCUSTOMDRAW *>(l);
            const auto c = UiTheme(self->dark_);
            if (draw.nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (draw.nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
            if (draw.nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                const auto row = static_cast<int>(draw.nmcd.dwItemSpec);
                const COLORREF rowBg = (row % 2 == 1) ? c.raised : c.surface;
                draw.clrTextBk = rowBg;
                draw.clrText = c.text;
                const auto col = draw.iSubItem;
                const auto run = std::atomic_load(&self->keywordRun_);
                const auto snap = run ? run->Status() : PowerKeywordRun::Snapshot{};
                if (static_cast<size_t>(row) < snap.counts.size() && snap.round) {
                    const auto &cnt = snap.counts[static_cast<size_t>(row)];
                    if (col == 1 && cnt.total > 0) draw.clrText = c.accent;
                    else if (col == 2 && cnt.missTotal > 0) draw.clrText = c.danger;
                    else if (col == 4) {
                        if (cnt.failed || cnt.canceled) draw.clrText = c.danger;
                        else if (cnt.round) draw.clrText = c.accent;
                        else if (cnt.window == PowerKeywordRun::Window::Closed) draw.clrText = c.muted;
                    }
                }
                return CDRF_NEWFONT;
            }
        }
    }
    return DefWindowProcW(h, m, w, l);
}
void PowerPane::ShowConnection() {
    if (HasConnection() || !action_.empty()) return;
    ConnectionDialog data{this, font_, dark_, service_};
    struct Template {
        DLGTEMPLATE dialog;
        WORD menu = 0, cls = 0, title = 0;
    };
    Template t{};
    t.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    t.dialog.cx = 238;
    t.dialog.cy = 240;
    UiDialogBoxIndirectOwned(GetModuleHandleW(nullptr), &t.dialog, GetAncestor(window_, GA_ROOT), ConnectProc,
                            reinterpret_cast<LPARAM>(&data));
}
INT_PTR CALLBACK PowerPane::ConnectProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto *data = reinterpret_cast<ConnectionDialog *>(GetWindowLongPtrW(h, DWLP_USER));
    if (m == WM_INITDIALOG) {
        data = reinterpret_cast<ConnectionDialog *>(l);
        SetWindowLongPtrW(h, DWLP_USER, reinterpret_cast<LONG_PTR>(data));
        SetWindowTextW(h, L"连接电源");
        int dpi = data->pane->dpi_;
        auto d = [dpi](int v) { return MulDiv(v, dpi, 96); };
        UiResizeDialog(h, dpi, 436, 376);
        auto add = [&](const wchar_t *cls, const wchar_t *text, int id, int x, int y, int width, DWORD style = 0,
                       int height = 28) {
            const bool combo = _wcsicmp(cls, L"COMBOBOX") == 0;
            if (combo)
                style |= CBS_OWNERDRAWFIXED | CBS_HASSTRINGS;
            if (_wcsicmp(cls, L"STATIC") == 0)
                style |= SS_NOPREFIX;
            auto c =
                CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, d(x), d(y), d(width), d(height), h,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(data->font), TRUE);
            if (_wcsicmp(cls, L"BUTTON") == 0 && (style & BS_TYPEMASK) == BS_OWNERDRAW)
                UiStyleButton(c);
            if (_wcsicmp(cls, L"EDIT") == 0 || _wcsicmp(cls, L"COMBOBOX") == 0)
                UiStyleField(c, &data->pane->fieldStyle_);
            if (combo) {
                RECT bounds{};
                GetWindowRect(c, &bounds);
                const int current = static_cast<int>(SendMessageW(c, CB_GETITEMHEIGHT, static_cast<WPARAM>(-1), 0));
                SendMessageW(c, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1),
                             std::max(1, current + d(28) - static_cast<int>(bounds.bottom - bounds.top)));
            }
            return c;
        };
        if (!PowerService::ConnectionAvailable()) {
            UiResizeDialog(h, dpi, 360, 132);
            add(L"STATIC", Wide(PowerService::ConnectionUnavailableMessage()).c_str(), -1, 16, 16, 328, 0, 48);
            add(L"BUTTON", L"确定", IDOK, 248, 80, 96, WS_TABSTOP | BS_OWNERDRAW, 36);
            RECT owner{}, rect{};
            GetWindowRect(GetParent(h), &owner);
            GetWindowRect(h, &rect);
            SetWindowPos(h, nullptr, owner.left + (owner.right - owner.left - (rect.right - rect.left)) / 2,
                         owner.top + (owner.bottom - owner.top - (rect.bottom - rect.top)) / 2, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER);
            return TRUE;
        }
        add(L"STATIC", L"连接方式", -1, 16, 12, 200);
        data->kind = add(L"COMBOBOX", L"", 100, 16, 40, 404, CBS_DROPDOWNLIST | WS_TABSTOP, 200);
        for (auto text : {L"RS232 串口", L"远程"})
            SendMessageW(data->kind, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
        SendMessageW(data->kind, CB_SETCURSEL, 0, 0);
        add(L"STATIC", L"COM 口", 114, 16, 80, 200);
        data->port = add(L"COMBOBOX", L"", 102, 16, 108, 300, WS_TABSTOP | CBS_DROPDOWNLIST, 200);
        data->host = add(L"EDIT", L"", 115, 16, 108, 300, ES_AUTOHSCROLL | WS_TABSTOP);
        SendMessageW(data->host, EM_SETLIMITTEXT, 15, 0);
        UiSetButtonGlyph(add(L"BUTTON", L"刷新", 103, 328, 108, 92, WS_TABSTOP | BS_OWNERDRAW), UiGlyph::Refresh, L"刷新设备列表");
        data->pairingLabel = add(L"STATIC", L"配对码", 117, 16, 156, 200);
        data->pairingCode = add(L"EDIT", L"", 118, 16, 184, 404, ES_UPPERCASE | ES_AUTOHSCROLL | WS_TABSTOP);
        SendMessageW(data->pairingCode, EM_SETLIMITTEXT, 16, 0);
        add(L"STATIC", L"波特率", 110, 16, 156, 92);
        add(L"STATIC", L"数据位", 111, 120, 156, 92);
        add(L"STATIC", L"校验", 112, 224, 156, 92);
        add(L"STATIC", L"停止位", 113, 328, 156, 92);
        data->baud = add(L"EDIT", L"115200", 104, 16, 184, 92, ES_NUMBER | WS_TABSTOP);
        data->bits = add(L"EDIT", L"8", 105, 120, 184, 92, ES_NUMBER | WS_TABSTOP);
        data->parity = add(L"COMBOBOX", L"", 106, 224, 184, 92, CBS_DROPDOWNLIST | WS_TABSTOP, 120);
        for (auto text : {L"无", L"奇", L"偶"})
            SendMessageW(data->parity, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
        SendMessageW(data->parity, CB_SETCURSEL, 0, 0);
        data->stop = add(L"COMBOBOX", L"", 107, 328, 184, 92, CBS_DROPDOWNLIST | WS_TABSTOP, 100);
        for (auto text : {L"1", L"2"})
            SendMessageW(data->stop, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
        SendMessageW(data->stop, CB_SETCURSEL, 0, 0);
        data->error = add(L"STATIC", L"", 108, 16, 156, 404, 0, 56);
        add(L"STATIC", L"提示：本次连接会关闭 CH1、CH2、CH3 正在提供的输出，并清零三路设定值。", 116, 16, 268, 404, 0, 48);
        add(L"BUTTON", L"取消", IDCANCEL, 216, 324, 96, WS_TABSTOP | BS_OWNERDRAW, 36);
        add(L"BUTTON", L"连接", IDOK, 324, 324, 96, WS_TABSTOP | BS_OWNERDRAW, 36);
        RECT owner{}, rect{};
        GetWindowRect(GetParent(h), &owner);
        GetWindowRect(h, &rect);
        SetWindowPos(h, nullptr, owner.left + (owner.right - owner.left - (rect.right - rect.left)) / 2,
                     owner.top + (owner.bottom - owner.top - (rect.bottom - rect.top)) / 2, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER);
        SendMessageW(h, WM_COMMAND, MAKEWPARAM(100, CBN_SELCHANGE), 0);
        return TRUE;
    }
    if (!data)
        return FALSE;
    if (m == WM_DESTROY && data->scan) {
        data->scan->cancel = true;
        return FALSE;
    }
    if (m == WM_TIMER && w == 209) {
        if (!data->scan || !data->scan->done) return TRUE;
        KillTimer(h, 209);
        const int kind = static_cast<int>(SendMessageW(data->kind, CB_GETCURSEL, 0, 0));
        if (kind != data->scan->kind) return TRUE;
        if (kind == 1) {
            data->remote = std::move(data->scan->remote);
            const auto message = data->remote.port
                ? std::wstring(L"已发现 IT6332A · RS232 · ") + data->remote.host + L":" +
                  std::to_wstring(data->remote.port) + L"，请输入配对码后连接"
                : data->scan->error;
            SetWindowTextW(data->error, message.c_str());
            EnableWindow(GetDlgItem(h, IDOK), data->remote.port != 0);
            EnableWindow(GetDlgItem(h, 103), TRUE);
            return TRUE;
        }
        HWND combo = data->port;
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        data->ports = std::move(data->scan->ports);
        for (const auto &port : data->ports) {
            const auto label = SerialPortDisplayName(port);
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        if (kind == 0) {
            // Match the detailed terminal list without truncating long USB/driver names.
            const int minimumWidth = MulDiv(300, data->pane->dpi_, 96);
            int droppedWidth = minimumWidth;
            if (HDC dc = GetDC(combo)) {
                const HGDIOBJ previous = SelectObject(dc, data->font);
                for (const auto &port : data->ports) {
                    const auto label = SerialPortDisplayName(port);
                    SIZE extent{};
                    if (GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &extent))
                        droppedWidth = std::max(droppedWidth, static_cast<int>(extent.cx) + MulDiv(48, data->pane->dpi_, 96));
                }
                SelectObject(dc, previous);
                ReleaseDC(combo, dc);
            }
            RECT work{};
            if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0))
                droppedWidth = std::min(droppedWidth, std::max(minimumWidth, static_cast<int>(work.right - work.left) - MulDiv(32, data->pane->dpi_, 96)));
            SendMessageW(combo, CB_SETDROPPEDWIDTH, static_cast<WPARAM>(droppedWidth), 0);
        }
        const bool any = SendMessageW(combo, CB_GETCOUNT, 0, 0) > 0;
        int selected = 0;
        if (kind == 0 && !data->preferredPort.empty()) {
            for (size_t i = 0; i < data->ports.size(); ++i) {
                if (data->ports[i].port == data->preferredPort) {
                    selected = static_cast<int>(i);
                    break;
                }
            }
        }
        SendMessageW(combo, CB_SETCURSEL, any ? selected : static_cast<WPARAM>(-1), 0);
        EnableWindow(GetDlgItem(h, IDOK), any);
        EnableWindow(GetDlgItem(h, 103), TRUE);
        SetWindowTextW(data->error, any ? L"" : kind == 0 && !PowerService::VisaAvailable()
            ? L"USB 电源需要手动安装 NI-VISA Runtime。" : L"未发现设备，请检查连接后刷新。");
        return TRUE;
    }
    if (m == WM_DRAWITEM || m == WM_MEASUREITEM)
        return Proc(data->pane->window_, m, w, l);
    if (m == WM_CTLCOLORDLG || m == WM_CTLCOLORSTATIC || m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX ||
        m == WM_CTLCOLORBTN) {
        auto c = UiTheme(data->dark);
        SetTextColor(reinterpret_cast<HDC>(w), c.text);
        const bool field = m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX;
        SetBkColor(reinterpret_cast<HDC>(w), field ? c.field : c.surface);
        return reinterpret_cast<INT_PTR>(field ? data->pane->brush_ : data->pane->surfaceBrush_);
    }
    if (m == WM_ERASEBKGND) {
        RECT rect{};
        GetClientRect(h, &rect);
        FillRect(reinterpret_cast<HDC>(w), &rect, data->pane->surfaceBrush_);
        return TRUE;
    }
    if (m == WM_COMMAND) {
        int id = LOWORD(w);
        if (!PowerService::ConnectionAvailable()) {
            if (id == IDOK || id == IDCANCEL)
                UiEndOwnedDialog(h, id);
            return TRUE;
        }
        int kind = static_cast<int>(SendMessageW(data->kind, CB_GETCURSEL, 0, 0));
        if (id == 115 && HIWORD(w) == EN_CHANGE && kind == 1) {
            if (data->scan) data->scan->cancel = true;
            data->scan.reset();
            data->remote = {};
            KillTimer(h, 209);
            EnableWindow(GetDlgItem(h, IDOK), FALSE);
            EnableWindow(GetDlgItem(h, 103), TRUE);
            SetWindowTextW(data->error, L"点击刷新查找远端已连接的电源。");
            return TRUE;
        }
        if ((id == 100 && HIWORD(w) == CBN_SELCHANGE) || (id == 103 && HIWORD(w) == BN_CLICKED)) {
            if (data->scan) data->scan->cancel = true;
            data->scan.reset();
            data->remote = {};
            KillTimer(h, 209);
            auto d = [data](int x) { return MulDiv(x, data->pane->dpi_, 96); };
            constexpr int footer = 324;
            MoveWindow(GetDlgItem(h, IDCANCEL), d(216), d(footer), d(96), d(36), TRUE);
            MoveWindow(GetDlgItem(h, IDOK), d(324), d(footer), d(96), d(36), TRUE);
            MoveWindow(data->error, d(16), d(220), d(404), d(44), TRUE);
            MoveWindow(GetDlgItem(h, 116), d(16), d(268), d(404), d(48), TRUE);
            for (int i = 104; i <= 107; ++i)
                ShowWindow(GetDlgItem(h, i), kind == 0 ? SW_SHOW : SW_HIDE);
            for (int i = 110; i <= 113; ++i)
                ShowWindow(GetDlgItem(h, i), kind == 0 ? SW_SHOW : SW_HIDE);
            ShowWindow(data->port, kind == 0 ? SW_SHOW : SW_HIDE);
            ShowWindow(data->host, kind == 1 ? SW_SHOW : SW_HIDE);
            ShowWindow(data->pairingLabel, kind == 1 ? SW_SHOW : SW_HIDE);
            ShowWindow(data->pairingCode, kind == 1 ? SW_SHOW : SW_HIDE);
            SetWindowTextW(GetDlgItem(h, 114), kind == 1 ? L"远端电脑 IP" : L"COM 口");
            const auto refresh = GetDlgItem(h, 103);
            UiSetButtonGlyph(refresh, UiGlyph::Refresh, kind == 1 ? L"刷新远端电源" : L"刷新串口列表");
            HWND field = kind == 1 ? data->host : data->port;
            RECT bounds{};
            GetWindowRect(field, &bounds);
            MapWindowPoints(HWND_DESKTOP, h, reinterpret_cast<POINT *>(&bounds), 2);
            MoveWindow(refresh, d(328), bounds.top, d(92), bounds.bottom - bounds.top, TRUE);
            if (kind == 1) {
                EnableWindow(GetDlgItem(h, IDOK), FALSE);
                EnableWindow(refresh, TRUE);
                SetWindowTextW(data->error, L"输入远端电脑 IPv4 地址，点击刷新后填写配对码。");
                if (id == 100) return TRUE;
                const auto host = data->pane->Text(data->host);
                if (host.empty()) return TRUE;
                auto job = data->scan = std::make_shared<ResourceScan>();
                job->kind = kind;
                EnableWindow(refresh, FALSE);
                SetWindowTextW(data->error, L"正在查找远端电源…");
                try {
                    data->pane->resourceScanWorkers_[2].Retire([job, host] {
                        try {
                            job->remote = RemotePowerClient::Discover(host, job->cancel);
                        } catch (const std::exception &e) {
                            job->error = Wide(e.what());
                        }
                        job->done = true;
                    });
                    SetTimer(h, 209, 40, nullptr);
                } catch (const std::exception &e) {
                    EnableWindow(refresh, TRUE);
                    SetWindowTextW(data->error, Wide(e.what()).c_str());
                }
                return TRUE;
            }
            HWND combo = data->port;
            {
                const auto index = SendMessageW(data->port, CB_GETCURSEL, 0, 0);
                if (const auto *selected = SelectedSerialPort(data->ports, index))
                    data->preferredPort = selected->port;
            }
            SendMessageW(combo, CB_RESETCONTENT, 0, 0);
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"正在查找设备…"));
            SendMessageW(combo, CB_SETCURSEL, 0, 0);
            EnableWindow(GetDlgItem(h, IDOK), FALSE);
            EnableWindow(GetDlgItem(h, 103), FALSE);
            auto job = data->scan = std::make_shared<ResourceScan>();
            job->kind = kind;
            data->pane->resourceScanWorkers_[1].Retire([job] {
                try {
                    job->ports = EnumerateSerialPorts();
                } catch (...) { }
                job->done = true;
            });
            SetTimer(h, 209, 40, nullptr);
            return TRUE;
        }
        if (id == IDCANCEL) {
            UiEndOwnedDialog(h, IDCANCEL);
            return TRUE;
        }
        if (id == IDOK) {
            try {
                if (kind == 1) {
                    if (!data->remote.port || data->remote.host != data->pane->Text(data->host))
                        throw std::runtime_error(u8"请先刷新并确认远端电源");
                    if (data->pane->HasConnection())
                        throw std::runtime_error(u8"请先断开当前电源连接");
                    auto codeW = data->pane->Text(data->pairingCode);
                    while (!codeW.empty() && iswspace(codeW.front())) codeW.erase(codeW.begin());
                    while (!codeW.empty() && iswspace(codeW.back())) codeW.pop_back();
                    for (auto &ch : codeW) ch = static_cast<wchar_t>(towupper(ch));
                    const std::string code = WideToMultiByte(codeW, CP_UTF8);
                    std::atomic_bool pairCancel{false};
                    RemotePowerClient::VerifyPairing(data->remote, code, pairCancel);
                    data->remote.pairingCode = code;
                    data->pane->remote_.Attach(data->remote);
                    data->pane->Refresh();
                    UiEndOwnedDialog(h, IDOK);
                    return TRUE;
                }
                if (kind != 0)
                    throw std::runtime_error("请选择串口或远程连接");
                Json command = {{"type", "connect"}, {"backend", "serial"}};
                {
                    const auto index = SendMessageW(data->port, CB_GETCURSEL, 0, 0);
                    const auto *selected = SelectedSerialPort(data->ports, index);
                    if (!selected)
                        throw std::runtime_error("请选择有效串口");
                    command["port"] = WideToMultiByte(selected->port, CP_UTF8);
                    command["baud"] = std::stoi(data->pane->Text(data->baud));
                    command["dataBits"] = std::stoi(data->pane->Text(data->bits));
                    command["parity"] = SendMessageW(data->parity, CB_GETCURSEL, 0, 0);
                    command["stopBits"] = SendMessageW(data->stop, CB_GETCURSEL, 0, 0) == 1 ? 2 : 0;
                }
                data->pane->Submit(command);
                UiEndOwnedDialog(h, IDOK);
            } catch (const std::exception &e) {
                SetWindowTextW(data->error, Wide(e.what()).c_str());
            }
            return TRUE;
        }
    }
    return FALSE;
}
std::wstring PowerPane::ChooseFile(bool save, const wchar_t *filter, const wchar_t *extension) {
    wchar_t path[32768]{};
    OPENFILENAMEW file{};
    file.lStructSize = sizeof(file);
    file.hwndOwner = GetAncestor(window_, GA_ROOT);
    file.lpstrFilter = filter;
    file.lpstrFile = path;
    file.nMaxFile = 32768;
    file.lpstrDefExt = extension;
    file.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? GetSaveFileNameW(&file) : GetOpenFileNameW(&file)) ? path : L"";
}
void PowerPane::SetLogExportBusy(bool busy) {
    logExportBusy_ = busy;
    EnableWindow(Control(241), !busy && state_.contains("logPath"));
    EnableWindow(Control(101), !busy && state_.contains("csvPath"));
    EnableWindow(Control(240), !busy && state_.contains("csvPath"));
}
void PowerPane::Export(bool csv) {
    if (logExportBusy_) throw std::runtime_error("已有日志正在导出，可在设置中取消");
    if (!logExportHandler_) throw std::runtime_error("后台日志导出不可用");
    const auto key = csv ? "csvPath" : "logPath";
    if (!state_.contains(key)) throw std::runtime_error("尚无日志文件");
    const auto before = service_->CaptureLogExportPoint(csv);
    if (before.root.empty() || WideToMultiByte(before.root, CP_UTF8) != state_[key].get<std::string>())
        throw std::runtime_error("原电源日志已变化，请刷新后重新导出");
    auto path = ChooseFile(true, csv ? L"CSV 文件\0*.csv\0\0" : L"日志文件\0*.log\0\0", csv ? L"csv" : L"log");
    if (path.empty()) return;
    auto point = service_->CaptureLogExportPoint(csv);
    if (point.generation != before.generation || point.root != before.root)
        throw std::runtime_error("原电源日志已切换，未导出");
    logExportHandler_(csv, path, std::move(point));
}

namespace {
Json ReadPowerFile(const std::wstring &path) {
    std::ifstream file(std::filesystem::path(path), std::ios::binary);
    if (!file)
        throw std::runtime_error("无法读取方案文件");
    file.seekg(0, std::ios::end);
    auto size = file.tellg();
    if (size < 0 || size > 1024 * 1024)
        throw std::runtime_error("方案文件过大");
    file.seekg(0);
    Json result;
    file >> result;
    return result;
}
void WritePowerFile(const std::wstring &path, const Json &value) {
    const auto temporary = path + L".tmp";
    {
        std::ofstream file(std::filesystem::path(temporary), std::ios::binary | std::ios::trunc);
        if (!file)
            throw std::runtime_error("无法保存方案");
        file << value.dump(2);
        file.flush();
        if (!file) {
            DeleteFileW(temporary.c_str());
            throw std::runtime_error("方案写入失败");
        }
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        throw std::runtime_error("无法替换方案文件");
    }
}
} // namespace
std::wstring PowerPane::KeywordConfigPath() {
    return std::filesystem::path(TaskPath()).replace_filename(L"power-keywords.json").wstring();
}

void PowerPane::LoadKeywords() {
    const auto path = KeywordConfigPath();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    try {
        keywordConfig_ = DecodeKeywords(ReadPowerFile(path));
    } catch (const std::exception &) {
        keywordConfigError_ = L"无法读取已保存的关键字配置";
    }
}

void PowerPane::SaveKeywords(PowerKeywordConfig config) {
    const auto encoded = EncodeKeywords(config);
    if (encoded.dump(2).size() > 1024 * 1024)
        throw std::runtime_error("关键字配置文件过大");
    WritePowerFile(KeywordConfigPath(), encoded);
    keywordConfig_ = std::move(config);
    keywordConfigError_.clear();
    std::atomic_store(&keywordRun_, std::shared_ptr<PowerKeywordRun>{});
    keywordSession_ = 0;
    refreshRequired_ = true;
}

void PowerPane::TaskFile(bool save) {
    auto path = ChooseFile(save, L"电源任务\0*.json\0\0", L"json");
    if (path.empty())
        return;
    if (save) {
        Json fields = Json::object();
        for (int id : {70, 71, 72})
            fields[std::to_string(id)] = WideToMultiByte(Text(Control(id)), CP_UTF8);
        Json task = {{"format", "SerialCtl.PowerTask.1"}, {"view", 0}, {"channels", Selection()},
                     {"fields", fields}, {"keywordEnabled", keywordEnabled_}};
        if (keywordEnabled_) task["keywords"] = EncodeKeywords(keywordConfig_);
        WritePowerFile(path, task);
        SaveTask();
    } else {
        auto file = ReadPowerFile(path);
        if (file.at("format") != "SerialCtl.PowerTask.1" || !file.at("channels").is_array() ||
            file["channels"].size() > 3)
            throw std::runtime_error("任务格式不正确");
        for (auto ch : file["channels"])
            if (!ch.is_number_integer() || ch < 1 || ch > 3)
                throw std::runtime_error("无效任务通道");
        for (int id : {70, 71, 72})
            if (!file.at("fields").at(std::to_string(id)).is_string() ||
                file["fields"][std::to_string(id)].get<std::string>().size() > 128)
                throw std::runtime_error("无效任务字段");
        if (file.contains("keywords")) SaveKeywords(DecodeKeywords(file.at("keywords")));
        keywordEnabled_ = file.value("keywordEnabled", file.contains("keywords"));
        if (HWND enable = Control(KeywordEnableId))
            SendMessageW(enable, BM_SETCHECK, keywordEnabled_ ? BST_CHECKED : BST_UNCHECKED, 0);
        for (int id : {70, 71, 72})
            SetWindowTextW(Control(id), Wide(file["fields"][std::to_string(id)]).c_str());
        for (int i = 0; i < 3; ++i)
            SendMessageW(check_[i], BM_SETCHECK,
                         std::find(file["channels"].begin(), file["channels"].end(), Json(i + 1)) !=
                                 file["channels"].end()
                             ? BST_CHECKED
                             : BST_UNCHECKED,
                         0);
        Layout();
    }
}
void PowerPane::SyncParamEdits(bool forceValues) {
    const bool connected = state_.value("connected", false);
    const bool group = draftMode_ == 1 || draftMode_ == 2;
    const bool canEdit = connected && editingParams_ && saveParamsActionId_.empty();
    if (HWND btn = Control(SetParams)) {
        const wchar_t *label = editingParams_ ? L"取消" : L"设置";
        if (Text(btn) != label) {
            SetWindowTextW(btn, label);
            InvalidateRect(btn, nullptr, FALSE);
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (!editVoltage_[i] || !editCurrent_[i]) continue;
        const bool combined = group && i == 0;
        const bool selected = SendMessageW(check_[i], BM_GETCHECK, 0, 0) == BST_CHECKED;
        const bool editable = canEdit && !(group && i == 1) && selected;
        if (forceValues || !editingParams_) {
            std::wstring textV = L"—", textA = L"—";
            if (connected && state_.contains("channels") && state_["channels"].is_array() &&
                state_["channels"].size() >= 3) {
                const auto &c = state_["channels"][i];
                Json setV = c.contains("setVoltage") ? c["setVoltage"] : Json(nullptr);
                Json setA = c.contains("setCurrent") ? c["setCurrent"] : Json(nullptr);
                if (combined) {
                    const auto &c2 = state_["channels"][1];
                    if (draftMode_ == 2 && setV.is_number() && c2["setVoltage"].is_number())
                        setV = setV.get<double>() + c2["setVoltage"].get<double>();
                    if (draftMode_ == 1 && setA.is_number() && c2["setCurrent"].is_number())
                        setA = setA.get<double>() + c2["setCurrent"].get<double>();
                }
                textV = Value(setV);
                textA = Value(setA);
            }
            if (Text(editVoltage_[i]) != textV) SetWindowTextW(editVoltage_[i], textV.c_str());
            if (Text(editCurrent_[i]) != textA) SetWindowTextW(editCurrent_[i], textA.c_str());
        }
        const bool wasReadOnlyV = (GetWindowLongPtrW(editVoltage_[i], GWL_STYLE) & ES_READONLY) != 0;
        const bool wasReadOnlyA = (GetWindowLongPtrW(editCurrent_[i], GWL_STYLE) & ES_READONLY) != 0;
        if (wasReadOnlyV != !editable) {
            SendMessageW(editVoltage_[i], EM_SETREADONLY, editable ? FALSE : TRUE, 0);
            InvalidateRect(editVoltage_[i], nullptr, FALSE);
        }
        if (wasReadOnlyA != !editable) {
            SendMessageW(editCurrent_[i], EM_SETREADONLY, editable ? FALSE : TRUE, 0);
            InvalidateRect(editCurrent_[i], nullptr, FALSE);
        }
    }
}

void PowerPane::EnterParamEdit() {
    if (!state_.value("connected", false) || state_["task"].value("running", false) || !saveParamsActionId_.empty())
        return;
    if (state_.contains("channels") && state_["channels"].is_array()) {
        for (const auto &ch : state_["channels"]) {
            if (ch.contains("output") && ch["output"].is_boolean() && ch["output"].get<bool>()) {
                MessageBoxW(GetAncestor(window_, GA_ROOT), L"当前有通道正在输出，请先点击「下电」再修改电源参数。",
                            L"电源管理", MB_OK | MB_ICONWARNING);
                return;
            }
        }
    }
    const auto selection = Selection();
    if (selection.empty()) {
        MessageBoxW(GetAncestor(window_, GA_ROOT), L"请先勾选要设置的通道", L"电源管理", MB_OK | MB_ICONINFORMATION);
        return;
    }
    editingParams_ = true;
    SyncParamEdits(true);
    const bool group = draftMode_ != 0;
    for (int i = 0; i < 3; ++i) {
        if (group && i == 1) continue;
        if (SendMessageW(check_[i], BM_GETCHECK, 0, 0) == BST_CHECKED && editVoltage_[i]) {
            SetFocus(editVoltage_[i]);
            SendMessageW(editVoltage_[i], EM_SETSEL, 0, -1);
            break;
        }
    }
}

void PowerPane::SaveParamEdits() {
    if (!state_.value("connected", false) || !editingParams_ || !saveParamsActionId_.empty() ||
        state_["task"].value("running", false))
        return;
    const auto selection = Selection();
    if (selection.empty()) {
        MessageBoxW(GetAncestor(window_, GA_ROOT), L"请先勾选要保存的通道", L"电源管理", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const bool group = draftMode_ != 0;
    Json settings = Json::array();
    bool needsHighVoltageConfirm = false;
    std::wstring confirmDetails;
    for (int i = 0; i < 3; ++i) {
        if (group && i == 1) continue;
        if (SendMessageW(check_[i], BM_GETCHECK, 0, 0) != BST_CHECKED) continue;
        const bool combined = group && i == 0;
        const std::wstring label = combined ? L"CH1＋CH2" : (L"CH" + std::to_wstring(i + 1));
        const Json channels = combined ? Json::array({1, 2}) : Json::array({i + 1});
        const double maxV = combined ? (draftMode_ == 2 ? 60.0 : 30.0) : (i == 2 ? 5.0 : 30.0);
        const double maxA = combined ? (draftMode_ == 1 ? 12.0 : 6.0) : (i == 2 ? 3.0 : 6.0);
        double v = 0.0, a = 0.0;
        try {
            v = Parse(Text(editVoltage_[i]));
            a = Parse(Text(editCurrent_[i]));
        } catch (const std::exception &e) {
            throw std::runtime_error(WideToMultiByte(label, CP_UTF8) + ": " + e.what());
        }
        if (v < 0 || v > maxV || a < 0 || a > maxA) {
            wchar_t msg[128]{};
            swprintf_s(msg, L"%s 参数超出范围（电压 0–%.1f V，限流 0–%.1f A）", label.c_str(), maxV, maxA);
            throw std::runtime_error(WideToMultiByte(msg, CP_UTF8));
        }
        double prevV = 0.0;
        bool hasPrev = false;
        if (state_.contains("channels") && state_["channels"].is_array() && state_["channels"].size() >= 3) {
            const auto &c = state_["channels"][i];
            if (c.contains("setVoltage") && c["setVoltage"].is_number()) {
                prevV = c["setVoltage"].get<double>();
                hasPrev = true;
                if (combined && draftMode_ == 2 && state_["channels"][1]["setVoltage"].is_number())
                    prevV += state_["channels"][1]["setVoltage"].get<double>();
            }
        }
        if (v >= 5.0 || (hasPrev && (v - prevV) > 1.0)) {
            needsHighVoltageConfirm = true;
            wchar_t line[128]{};
            swprintf_s(line, L"%s 设定 %.3f V", label.c_str(), v);
            if (!confirmDetails.empty()) confirmDetails += L"、";
            confirmDetails += line;
        }
        settings.push_back({{"channels", channels}, {"voltage", v}, {"current", a}});
    }
    if (settings.empty()) return;
    if (needsHighVoltageConfirm) {
        const std::wstring msg = L"检测到高压或较大幅度升压（" + confirmDetails +
                                 L"；单次设定 >= 5.0V 或升压 > +1.0V）。\n\n请确认负载安全，是否继续写入并锁定设定？";
        if (MessageBoxW(GetAncestor(window_, GA_ROOT), msg.c_str(), L"电源安全确认",
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
    }
    const std::string id = Submit({{"type", "batch"}, {"mode", Mode()}, {"settings", settings}});
    if (!id.empty()) {
        saveParamsActionId_ = id;
        for (int i = 0; i < 3; ++i) {
            if (editVoltage_[i]) SendMessageW(editVoltage_[i], EM_SETREADONLY, TRUE, 0);
            if (editCurrent_[i]) SendMessageW(editCurrent_[i], EM_SETREADONLY, TRUE, 0);
        }
    }
}



void PowerPane::RunSelfTest() {
    if (selfTestRunning_.load() || !service_ || !state_.value("connected", false) || remote_.Active()) return;
    selfTestRunning_ = true;
    selfTestCancel_ = false;
    selfTestPassed_ = false;
    selfTestSummary_.clear();
    Refresh();

    HWND notifyWindow = window_;
    PowerService *service = service_;
    selfTestWorker_.Retire([this, notifyWindow, service]() {
        std::vector<std::wstring> report;
        int passed = 0, failed = 0;
        auto logLine = [&](const std::wstring &msg) {
            service->LogTestEvent(L"[SELF-TEST] " + msg);
            report.push_back(msg);
        };
        auto recordStep = [&](const std::wstring &name, bool ok, const std::wstring &detail) {
            if (ok) {
                ++passed;
                logLine(L"[PASS] " + name + L" : " + detail);
            } else {
                ++failed;
                logLine(L"[FAIL] " + name + L" : " + detail);
            }
        };
        auto waitLocalAction = [&](const Json &command, const std::string &expectedMode = {}) -> Json {
            const Json accepted = service->Submit(command, {}, expectedMode);
            if (accepted.contains("error")) {
                throw std::runtime_error(accepted.at("error").get<std::string>());
            }
            const std::string actionId = accepted.at("id").get<std::string>();
            const auto deadline = GetTickCount64() + 15000;
            while (GetTickCount64() < deadline && !selfTestCancel_.load()) {
                Json action = service->Action(actionId);
                const auto st = action.value("state", std::string());
                if (st == "completed") return action;
                if (st == "failed" || st == "canceled")
                    throw std::runtime_error(action.value("error", std::string("Action " + st)));
                Sleep(40);
            }
            throw std::runtime_error("Local action timed out");
        };

        logLine(L"=== 开始电源一键自检（本地硬件指令 + 127.0.0.1 远程控制）===");
        try {
            if (selfTestCancel_.load()) throw std::runtime_error("Self-test canceled");
            // 1. 设备识别与连接状态检查
            try {
                const auto st = service->State();
                const auto idnStr = st.value("identity", std::string());
                const bool ok = st.value("connected", false) && idnStr.find("IT6332A") != std::string::npos;
                recordStep(L"1. 设备识别与连接状态", ok, Wide(idnStr));
            } catch (const std::exception &e) {
                recordStep(L"1. 设备识别与连接状态", false, Wide(e.what()));
            }
            if (selfTestCancel_.load()) throw std::runtime_error("Self-test canceled");

            // 2. 切换独立模式并回读
            try {
                waitLocalAction({{"type", "mode"}, {"mode", "independent"}});
                const auto m = service->State().value("mode", std::string());
                recordStep(L"2. 独立模式切换与回读", m == "independent", L"mode=" + Wide(m));
            } catch (const std::exception &e) {
                recordStep(L"2. 独立模式切换与回读", false, Wide(e.what()));
            }
            if (selfTestCancel_.load()) throw std::runtime_error("Self-test canceled");

            // 3. 三通道设压限流 (1.0V / 0.1A) 与回读
            try {
                Json settings = Json::array();
                for (int ch : {1, 2, 3})
                    settings.push_back({{"channels", Json::array({ch})}, {"voltage", 1.0}, {"current", 0.1}});
                waitLocalAction({{"type", "batch"}, {"mode", "independent"}, {"settings", settings}}, "independent");
                const auto st = service->State();
                std::wstring detail;
                bool ok = true;
                for (int i = 0; i < 3; ++i) {
                    const double sv = st["channels"][i].value("setVoltage", -1.0);
                    const double sa = st["channels"][i].value("setCurrent", -1.0);
                    if (std::abs(sv - 1.0) > 0.05 || std::abs(sa - 0.1) > 0.05) ok = false;
                    wchar_t buf[64]{};
                    swprintf_s(buf, L"CH%d=%.2fV/%.2fA ", i + 1, sv, sa);
                    detail += buf;
                }
                recordStep(L"3. 三通道设压限流与回读", ok, detail);
            } catch (const std::exception &e) {
                recordStep(L"3. 三通道设压限流与回读", false, Wide(e.what()));
            }
            if (selfTestCancel_.load()) throw std::runtime_error("Self-test canceled");

            // 4. 本地逐通道上电 -> 空载电压测量(允许0A) -> 下电
            for (int ch : {1, 2, 3}) {
                if (selfTestCancel_.load()) throw std::runtime_error("Self-test canceled");
                try {
                    waitLocalAction({{"type", "output"}, {"channels", Json::array({ch})}, {"enabled", true}},
                                    "independent");
                    if (selfTestCancel_.load()) {
                        waitLocalAction({{"type", "output"}, {"channels", Json::array({ch})}, {"enabled", false}},
                                        "independent");
                        throw std::runtime_error("Self-test canceled");
                    }
                    Sleep(1100);
                    const auto stOn = service->State();
                    const auto &c = stOn["channels"][ch - 1];
                    const bool outOn = c.value("output", false);
                    const double mv = c.value("voltage", 0.0);
                    const double ma = c.value("current", 0.0);
                    waitLocalAction({{"type", "output"}, {"channels", Json::array({ch})}, {"enabled", false}},
                                    "independent");
                    const auto stOff = service->State();
                    const bool outOff = !stOff["channels"][ch - 1].value("output", true);
                    const bool ok = outOn && outOff && mv > 0.5 && ma >= 0.0;
                    wchar_t buf[128]{};
                    swprintf_s(buf, L"ON=%d, MEAS=%.3fV/%.3fA(空载允许0A), OFF=%d", outOn ? 1 : 0, mv, ma,
                               outOff ? 1 : 0);
                    recordStep(L"4." + std::to_wstring(ch) + L" CH" + std::to_wstring(ch) + L" 本地上下电", ok, buf);
                } catch (const std::exception &e) {
                    recordStep(L"4." + std::to_wstring(ch) + L" CH" + std::to_wstring(ch) + L" 本地上下电", false,
                               Wide(e.what()));
                    if (selfTestCancel_.load()) throw;
                }
            }
            if (selfTestCancel_.load()) throw std::runtime_error("Self-test canceled");

            // 5. 127.0.0.1 远程控制配对与闭环测试 + 6. 归零 + 7. 安全策略校验
            bool remoteStateIsolated = false;
            bool remoteGetIsolated = false;
            try {
                const auto pairingCode = service->State().value("pairingCode", std::string());
                const auto target = RemotePowerClient::Discover(L"127.0.0.1", selfTestCancel_);
                RemotePowerClient::VerifyPairing(target, pairingCode, selfTestCancel_);
                GatewayClient gw;
                const auto deadline = GetTickCount64() + 5000;
                TcpAddresses addrs;
                std::wstring err;
                if (!ResolveTcpAddresses(L"127.0.0.1", deadline, addrs, err, &selfTestCancel_))
                    throw std::runtime_error(WideToMultiByte(err, CP_UTF8));
                gw.ConnectUntil(L"127.0.0.1", target.port, addrs, &selfTestCancel_, deadline);

                auto remoteSubmitAndWait = [&](const Json &cmd) -> Json {
                    if (selfTestCancel_.load()) throw std::runtime_error("Self-test canceled");
                    const Json reply = gw.RequestUntil(RemotePowerSubmitOp, "power-1",
                                                       {{"connectionId", target.connectionId},
                                                        {"mode", "independent"},
                                                        {"pairingCode", pairingCode},
                                                        {"command", cmd}},
                                                       GetTickCount64() + 5000);
                    const Json &submit = reply.contains("action") ? reply.at("action") : reply;
                    if (submit.contains("error"))
                        throw std::runtime_error(submit.at("error").get<std::string>());
                    const std::string aid = submit.at("id").get<std::string>();
                    const auto waitEnd = GetTickCount64() + 15000;
                    while (GetTickCount64() < waitEnd && !selfTestCancel_.load()) {
                        const Json actReply = gw.RequestUntil(RemotePowerActionOp, "power-1",
                                                            {{"id", aid}, {"pairingCode", pairingCode}},
                                                            GetTickCount64() + 3000);
                        const Json &act = actReply.contains("action") ? actReply.at("action") : actReply;
                        const auto st = act.value("state", std::string());
                        if (st == "completed") return act;
                        if (st == "failed" || st == "canceled")
                            throw std::runtime_error(act.value("error", std::string("Remote action " + st)));
                        Sleep(40);
                    }
                    throw std::runtime_error(selfTestCancel_.load() ? "Self-test canceled" : "Remote action timed out");
                };

                const Json rState0 = gw.RequestUntil(RemotePowerStateOp, "power-1", Json::object(),
                                                     GetTickCount64() + 3000);
                const Json &rPower0 = rState0.at("powerState");
                const bool rConn = rPower0.value("connected", false);
                remoteStateIsolated = !rPower0.contains("pairingCode");
                const Json rGet0 = gw.RequestUntil("power.get", "power-1", Json::object(),
                                                   GetTickCount64() + 3000);
                remoteGetIsolated = !rGet0.contains("pairingCode");
                remoteSubmitAndWait({{"type", "parameters"},
                                     {"channels", Json::array({1})},
                                     {"voltage", 2.0},
                                     {"current", 0.15}});
                if (selfTestCancel_.load()) throw std::runtime_error("Self-test canceled");
                remoteSubmitAndWait({{"type", "output"}, {"channels", Json::array({1})}, {"enabled", true}});
                Sleep(1100);
                const Json rStateOn = gw.RequestUntil(RemotePowerStateOp, "power-1", Json::object(),
                                                      GetTickCount64() + 3000);
                const auto &ch1 = rStateOn.at("powerState").at("channels")[0];
                const bool rOn = ch1.value("output", false);
                const double rVolt = ch1.value("voltage", 0.0);
                remoteSubmitAndWait({{"type", "output"}, {"channels", Json::array({1})}, {"enabled", false}});
                const bool ok = rConn && rOn && rVolt > 1.5;
                wchar_t buf[192]{};
                swprintf_s(buf, L"127.0.0.1:%u, 配对码=%s, 远程设2.0V上电=%d, 回读=%.3fV", target.port,
                           Wide(pairingCode).c_str(), rOn ? 1 : 0, rVolt);
                recordStep(L"5. 127.0.0.1 远程控制闭环", ok, buf);
            } catch (const std::exception &e) {
                recordStep(L"5. 127.0.0.1 远程控制闭环", false, Wide(e.what()));
                if (selfTestCancel_.load()) throw;
            }

            // 6. 归零清理与最终状态校验
            try {
                waitLocalAction({{"type", "clear"}});
                const auto st = service->State();
                bool ok = true;
                for (int i = 0; i < 3; ++i) {
                    if (st["channels"][i].value("output", true) ||
                        std::abs(st["channels"][i].value("setVoltage", 1.0)) > 0.01 ||
                        std::abs(st["channels"][i].value("setCurrent", 1.0)) > 0.01)
                        ok = false;
                }
                recordStep(L"6. 归零清理与最终状态校验", ok, L"三通道均已 OFF 且电压/限流归零");
            } catch (const std::exception &e) {
                recordStep(L"6. 归零清理与最终状态校验", false, Wide(e.what()));
            }

            // 7. 安全策略校验（停机防复上电 / 不明态先读回 / 配对码隔离）
            try {
                const auto localState = service->State();
                const bool localHasCode = !localState.value("pairingCode", std::string()).empty();
                bool allConfirmedOff = true;
                for (int i = 0; i < 3; ++i) {
                    const auto &out = localState["channels"][i]["output"];
                    if (!out.is_boolean() || out.get<bool>()) allConfirmedOff = false;
                }
                const bool ok = localHasCode && remoteStateIsolated && remoteGetIsolated &&
                                !selfTestCancel_.load() && allConfirmedOff;
                wchar_t buf[192]{};
                swprintf_s(buf, L"本地配对码=%d, 远程state隔离=%d, 远程get隔离=%d, 全通道回读确认OFF=%d",
                           localHasCode ? 1 : 0, remoteStateIsolated ? 1 : 0, remoteGetIsolated ? 1 : 0,
                           allConfirmedOff ? 1 : 0);
                recordStep(L"7. 安全策略校验（配对码隔离/回读确认/停机防复上电）", ok, buf);
            } catch (const std::exception &e) {
                recordStep(L"7. 安全策略校验（配对码隔离/回读确认/停机防复上电）", false, Wide(e.what()));
            }
        } catch (const std::exception &e) {
            recordStep(L"自检异常中止", false, Wide(e.what()));
            if (selfTestCancel_.load()) {
                logLine(L"[INFO] 自检已停止，未再下发后续上电指令");
            }
        }

        selfTestPassed_ = (failed == 0 && passed > 0);
        std::wstring summary = L"电源一键自检完成：通过 " + std::to_wstring(passed) + L" 项，失败 " +
                               std::to_wstring(failed) + L" 项。\n\n";
        for (const auto &line : report) summary += line + L"\n";
        summary += L"\n请点击「日志 → 导出日志」保存完整 SCPI 收发日志。";
        logLine(L"=== 自检结束：通过 " + std::to_wstring(passed) + L" 项，失败 " + std::to_wstring(failed) +
                L" 项 ===");
        selfTestSummary_ = std::move(summary);
        if (!closing_ && IsWindow(notifyWindow)) PostMessageW(notifyWindow, WM_APP + 11, 0, 0);
    });
}
} // namespace serialctl
