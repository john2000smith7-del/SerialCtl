#pragma once
#include "PowerService.h"
#include "RemotePowerClient.h"
#include "UiStyle.h"
#include "ToolbarIcons.h"
#include "BackgroundCleanup.h"
#include <array>
#include <deque>
#include <functional>
#include <map>
namespace serialctl {
inline constexpr UINT PowerStateChanged = WM_APP + 9;
class PowerPane {
  public:
    ~PowerPane();
    bool Create(HWND parent, HFONT font, bool dark, PowerService *service);
    HWND Handle() const {
        return window_;
    }
    void Theme(bool dark);
    void ShowConnection();
    void RefreshAvailability() {refreshRequired_=true;Refresh();}
    void BeginShutdown();
    void WaitForBackground();
    using LogExportHandler = std::function<void(bool, const std::wstring &, SessionLogger::ExportPoint)>;
    void SetLogExportHandler(LogExportHandler handler) { logExportHandler_ = std::move(handler); }
    void SetLogExportBusy(bool busy);
    bool HasConnection();
    bool CardConnectionBusy();
    std::string CardConnectionIdentity();
    Json ViewState();
    Json DisconnectConnection(bool preserveOutputs);
    Json SelectedChannels() {
        return remote_.Active() ? Json::array() : Selection();
    }
    void SetRecoveryTarget(const std::string&, const std::wstring&, bool eligible);
    Json RecoveryBinding();
    using KeywordTarget = std::function<std::shared_ptr<PowerKeywordRun>(const PowerKeywordConfig &)>;
    void SetKeywordTarget(KeywordTarget target) { keywordTarget_ = std::move(target); }
    void ObserveKeywords(std::uint64_t session, const Bytes &bytes);
    void KeywordTargetDisconnected(std::uint64_t session);
    bool KeywordListening(std::uint64_t session) const;
    static Json EncodeKeywords(const PowerKeywordConfig &config);
    static PowerKeywordConfig DecodeKeywords(const Json &config);

  private:
#ifdef SERIALCTL_AI_TESTING
    friend struct AiDeviceTestAccess;
    std::wstring fixtureTaskPath_;
#endif
    bool closing_ = false; // UI thread only.
    BackgroundCleanup resourceScanWorkers_[3]; // Keep VISA, RS232 and network discovery independent.
    BackgroundCleanup selfTestWorker_;
    RemotePowerClient remote_;
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK BodyProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static INT_PTR CALLBACK ConnectProc(HWND, UINT, WPARAM, LPARAM);
    HWND Child(const wchar_t *type, const wchar_t *text, int id, DWORD style = 0);
    void Scroll(int position);
    RECT ScrollThumb() const;
    void Layout();
    void Paint(HDC);
    void PaintBody(HDC);
    void Action(int id);
    void Refresh();
    HWND Combo(int id, const std::vector<std::wstring> &items, int selected = 0);
    HWND Control(int id) {
        const auto found = controls_.find(id);
        return found == controls_.end() ? nullptr : found->second;
    }
    void CreateControls();
    void DetailsLayout(int width, int top);
    void PaintDetails(HDC dc, int width, int top);
    void SelectMode();
    void SyncParamEdits(bool forceValues = false);
    void EnterParamEdit();
    void SaveParamEdits();
    void Export(bool csv);
    std::wstring ChooseFile(bool save, const wchar_t *filter, const wchar_t *extension);
    std::string Mode() const;
    Json Selection();
    std::string Submit(Json command);
    static std::wstring Text(HWND);
    void LoadTask();
    void SaveTask();
    std::wstring TaskPath();
    void TaskFile(bool save);
    void LoadKeywords();
    void ConfigureKeywords();
    void SaveKeywords(PowerKeywordConfig config);
    std::wstring KeywordConfigPath();
    void RefreshKeywords();
    void LayoutKeywords(int width);
    void ThemeKeywords();
    void RunSelfTest();
    static INT_PTR CALLBACK KeywordConfigProc(HWND, UINT, WPARAM, LPARAM);
    static INT_PTR CALLBACK KeywordRuleProc(HWND, UINT, WPARAM, LPARAM);
    static INT_PTR CALLBACK KeywordCommandProc(HWND, UINT, WPARAM, LPARAM);
    static constexpr int KeywordConfigId = 138, KeywordStatsId = 139, KeywordStatusId = 140,
                         KeywordEnableId = 141, KeywordResumeId = 142,
                         SelfTestId = 250;
    HWND window_ = nullptr;
    HWND body_ = nullptr;
    HWND lastFocus_ = nullptr;
    int bodyTop_ = 0, bodyHeight_ = 0, footerTop_ = 0, bodyWidth_ = 0, detailsInset_ = 0, detailStatusTop_ = 0;
    std::array<RECT, 3> channelRects_{};
    std::vector<std::pair<std::wstring, RECT>> detailLabels_;
    std::string recoveryTarget_;
    std::wstring recoveryLabel_;
    bool recoveryEligible_ = false;
    Json recoveryBinding_;
    HFONT font_ = nullptr, titleFont_ = nullptr, valueFont_ = nullptr, smallFont_ = nullptr;
    bool dark_ = true;
    int dpi_ = 96;
    UiFieldStyle fieldStyle_{&dark_, nullptr, 96};
    ToolbarIcons icons_;
    int scroll_ = 0;
    int contentHeight_ = 0;
    int cardTop_ = 0, cardWidth_ = 0, cardHeight_ = 0, cardColumns_ = 1, taskTop_ = 0;
    bool scrolling_ = false;
    int scrollGrab_ = 0;
    int tab_ = 0, draftMode_ = 0, independentSelection_ = 1;
    int detailsTop_ = 0;
    RECT keywordCard_{}, taskCard_{};
    UiLayoutBatch* currentLayout_ = nullptr;
    bool refreshRequired_ = true;
    bool paused_ = false, reporting_ = false, wasLost_ = false;
    std::string sampleStamp_;
    std::deque<Json> history_;
    std::map<int, HWND> controls_;
    PowerService *service_ = nullptr;
    LogExportHandler logExportHandler_;
    bool logExportBusy_ = false;
    std::atomic_bool selfTestRunning_{false};
    std::atomic_bool selfTestCancel_{false};
    bool selfTestPassed_ = false;
    std::wstring selfTestSummary_;
    std::array<HWND, 3> check_{};
    std::array<HWND, 3> editVoltage_{};
    std::array<HWND, 3> editCurrent_{};
    std::array<HWND, 2> buttons_{};
    HWND onTime_ = nullptr, offTime_ = nullptr, count_ = nullptr, start_ = nullptr, stop_ = nullptr, save_ = nullptr;
    HBRUSH brush_ = nullptr, fieldBrush_ = nullptr, surfaceBrush_ = nullptr, panelBrush_ = nullptr;
    bool editingParams_ = false;
    std::string saveParamsActionId_;
    std::string action_;
    std::deque<std::string> pendingActions_;
    Json state_ = Json::object();
    PowerKeywordConfig keywordConfig_;
    std::wstring keywordConfigError_;
    bool keywordEnabled_ = false;
    KeywordTarget keywordTarget_;
    std::shared_ptr<PowerKeywordRun> keywordRun_; // Atomic access from terminal receive workers.
    std::atomic<std::uint64_t> keywordSession_{0};
};
} // namespace serialctl
