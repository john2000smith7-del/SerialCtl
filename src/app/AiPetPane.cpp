#include "AiPetPane.h"
#include "UiDialogViewport.h"
#include "json.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <windowsx.h>

namespace serialctl {
namespace {
enum Command { Toggle = 1, Stop, Small, Medium, Large, Hide, Settings, DockMode, ShowMain, TapPet, FirstPose = 100 };
constexpr UINT_PTR PaintTimer = 1;
void Label(HDC dc, HFONT font, COLORREF ink, const std::wstring &text, RECT r,
           UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    const auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, ink);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &r, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}
Gdiplus::Bitmap *ResolveSpriteAtlas(unsigned pose, const UiResourceBitmap *base,
                                    const UiResourceBitmap *actions, const UiResourceBitmap *cat,
                                    unsigned &outCell) {
    if (pose >= pet::CatPoseBase && cat && cat->bitmap) {
        outCell = pose - pet::CatPoseBase;
        return cat->bitmap.get();
    }
    if (pose >= 36 && actions && actions->bitmap) {
        outCell = pose - 36;
        return actions->bitmap.get();
    }
    outCell = pose;
    return base ? base->bitmap.get() : nullptr;
}
std::filesystem::path FindPetPacksRoot() {
    wchar_t overrideDir[32768]{};
    const DWORD overrideLen = GetEnvironmentVariableW(L"SERIALCTL_PET_PACKS_DIR", overrideDir, 32768);
    if (overrideLen > 0 && overrideLen < 32768) {
        const std::filesystem::path p(overrideDir);
        std::error_code ec;
        if (std::filesystem::is_directory(p, ec)) return p;
        return {};
    }
    wchar_t exePath[32768]{};
    const DWORD exeLen = GetModuleFileNameW(nullptr, exePath, 32768);
    if (exeLen == 0 || exeLen >= 32768) return {};
    std::filesystem::path cur = std::filesystem::path(exePath).parent_path();
    for (int depth = 0; depth < 7 && !cur.empty(); ++depth) {
        std::error_code ec;
        const auto candidate = cur / L"local-pet-assets" / L"packs";
        if (std::filesystem::is_directory(candidate, ec)) return candidate;
        const auto parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    return {};
}
const char *ActionIdForStandardPose(pet::Character character, unsigned pose) {
    const auto actions = pet::ActionsFor(character);
    unsigned idx = 0;
    if (character == pet::Character::HelloKitty) {
        if (pose < pet::HelloKittyPoseBase) return "idle";
        idx = pose - pet::HelloKittyPoseBase;
    } else if (character == pet::Character::RedScarfCat) {
        if (pose < pet::RedScarfCatPoseBase) return "idle";
        idx = pose - pet::RedScarfCatPoseBase;
    } else {
        if (pose < 36 + actions.offset) return "idle";
        idx = pose - 36 - actions.offset;
    }
    if (idx >= actions.count) return "idle";
    switch (actions.items[idx].action) {
    case pet::Action::Idle: return "idle";
    case pet::Action::Wave: return character == pet::Character::HelloKitty ? "greet" : "wave";
    case pet::Action::Walk: return "walk";
    case pet::Action::Sleep: return "sleep";
    case pet::Action::Listen: return "listen";
    case pet::Action::Think: return "think";
    case pet::Action::Work: return "work";
    case pet::Action::Reply: return "reply";
    case pet::Action::Cheer: return "cheer";
    case pet::Action::Concern: return "concern";
    case pet::Action::Settle: return "settle";
    case pet::Action::Hop: return "hop";
    case pet::Action::Dance: return "dance";
    case pet::Action::Stretch: return "stretch";
    case pet::Action::Treat:
        if (character == pet::Character::HelloKitty) return "apple";
        if (character == pet::Character::RedScarfCat) return "gift";
        return "treat";
    default: return "idle";
    }
}
const char *ClipIdForWhale(unsigned pose, pet::Action currentAction, bool walking, bool punching) {
    if (punching || currentAction == pet::Action::Boxing) return nullptr;
    if (walking) return "walk";
    if (pose == 28) return "idle";
    if (pose == 29 || pose == 30 || pose == 31) return "wave";
    if (pose == 32) return "think";
    if (pose == 33) return "work";
    if (pose == 34) return "cheer";
    if (pose == 35) return "concern";
    if (pose >= 36) return ActionIdForStandardPose(pet::Character::Whale, pose);
    if (currentAction == pet::Action::Hop) return "hop";
    if (currentAction == pet::Action::Dance) return "dance";
    return "idle";
}
struct Popup {
    HWND window = nullptr, owner = nullptr;
    HFONT font = nullptr;
    pet::Settings prefs;
    bool dark = false, done = false, inSub = false;
    int dpi = 96, width = 220, row = 32, sub = 0, selected = 0, subSelected = 0, result = 0;
    POINT anchor{}, mainPos{};
    RECT work{}, mainRect{}, subRect{};
    int D(int n) const {
        return MulDiv(n, dpi, 96);
    }
    int MainHeight() const {
        return D(16 + 32 * 7 + 8);
    }
    int SubCount() const {
        return sub == 1 ? static_cast<int>(pet::ActionsFor(prefs.character).count) + 1 : 3;
    }
    int SubRow() const {
        const int maxSubH = std::max(D(64), static_cast<int>(work.bottom - work.top) - D(24));
        return std::clamp((maxSubH - D(16)) / SubCount(), D(20), row);
    }
    std::wstring MainText(int i) const {
        const wchar_t *rows[] = {L"跟随 AI 状态", L"播放动作", L"宠物大小", L"", L"打开主窗口", L"收起宠物", L"宠物设置…"};
        if (i == 3) return prefs.desktop ? L"返回窗口内" : L"桌面悬浮";
        return i == 0 && !prefs.enabled ? L"显示宠物" : rows[i];
    }
    std::wstring SubText(int i) const {
        const wchar_t *sizes[] = {L"小（96）", L"中（120）", L"大（144）"};
        if (sub != 1) return sizes[i];
        const auto actions = pet::ActionsFor(prefs.character);
        return static_cast<unsigned>(i) == actions.count ? L"停止演示" : actions.items[i].name;
    }
    RECT Row(int column, int index) const {
        const int left = column ? subRect.left : mainRect.left;
        const int top = column ? subRect.top : mainRect.top;
        const auto rowHeight = column ? SubRow() : row;
        const int y = top + D(8) + index * rowHeight + (!column && index == 6 ? D(8) : 0);
        return {left + D(4), y, left + width - D(4), y + rowHeight};
    }
    void Resize() {
        const int margin = D(12), gap = D(8);
        const RECT mainScreen{mainPos.x, mainPos.y, mainPos.x + width, mainPos.y + MainHeight()};
        int winX = mainScreen.left, winY = mainScreen.top, winW = width, winH = MainHeight();
        mainRect = {0, 0, width, MainHeight()};
        subRect = {};
        if (sub) {
            const bool subOnLeft =
                (mainScreen.right + gap + width > work.right - margin) &&
                (mainScreen.left - gap - width >= work.left + margin);
            const int subScreenX = subOnLeft ? (mainScreen.left - gap - width) : (mainScreen.right + gap);
            const int subHeight = D(16) + SubCount() * SubRow();
            const int idealSubY = mainScreen.top + D(32 * sub);
            const int subScreenY = std::clamp(
                idealSubY, static_cast<int>(work.top) + margin,
                std::max(static_cast<int>(work.top) + margin, static_cast<int>(work.bottom) - margin - subHeight));
            const RECT subScreen{subScreenX, subScreenY, subScreenX + width, subScreenY + subHeight};
            winX = std::min(mainScreen.left, subScreen.left);
            winY = std::min(mainScreen.top, subScreen.top);
            winW = std::max(mainScreen.right, subScreen.right) - winX;
            winH = std::max(mainScreen.bottom, subScreen.bottom) - winY;
            mainRect = {mainScreen.left - winX, mainScreen.top - winY, mainScreen.right - winX, mainScreen.bottom - winY};
            subRect = {subScreen.left - winX, subScreen.top - winY, subScreen.right - winX, subScreen.bottom - winY};
        }
        SetWindowPos(window, nullptr, winX, winY, winW, winH, SWP_NOZORDER | SWP_NOACTIVATE);
        HRGN region = CreateRoundRectRgn(mainRect.left, mainRect.top, mainRect.right, mainRect.bottom, D(24), D(24));
        if (sub) {
            HRGN other = CreateRoundRectRgn(subRect.left, subRect.top, subRect.right, subRect.bottom, D(24), D(24));
            CombineRgn(region, region, other, RGN_OR);
            DeleteObject(other);
        }
        SetWindowRgn(window, region, TRUE);
        InvalidateRect(window, nullptr, FALSE);
    }
    void Close(int choice = 0) {
        if (done)
            return;
        done = true;
        result = choice;
        if (GetCapture() == window)
            ReleaseCapture();
        DestroyWindow(window);
        window = nullptr;
    }
    void Pick(bool child, int index) {
        if (child) {
            const int action = index == SubCount() - 1 ? static_cast<int>(Stop) : FirstPose + index;
            Close(sub == 1 ? action : static_cast<int>(Small) + index);
            return;
        }
        if (index == 1 || index == 2) {
            sub = index;
            subSelected = 0;
            inSub = true;
            Resize();
            return;
        }
        Close(index == 0 ? Toggle : index == 3 ? DockMode : index == 4 ? ShowMain : index == 5 ? Hide : Settings);
    }
    void Paint(HDC target) {
        RECT bounds{};
        GetClientRect(window, &bounds);
        UiBufferedPaint paint(target, bounds);
        auto dc = paint.Dc();
        const auto c = UiTheme(dark);
        HBRUSH background = CreateSolidBrush(c.surface);
        FillRect(dc, &bounds, background);
        DeleteObject(background);
        UiBox(dc, mainRect, c.surface, c.border, D(12));
        if (sub)
            UiBox(dc, subRect, c.surface, c.border, D(12));
        for (int column = 0; column <= (sub ? 1 : 0); ++column)
            for (int i = 0; i < (column ? SubCount() : 7); ++i) {
                const auto r = Row(column, i);
                const bool active = column ? inSub && i == subSelected : !inSub && i == selected;
                if (active)
                    UiBox(dc, r, c.accent, c.accent, D(8));
                const COLORREF ink = active ? RGB(255, 255, 255) : c.text;
                RECT text = r;
                text.left += D(36);
                text.right -= D(28);
                Label(dc, font, ink, column ? SubText(i) : MainText(i), text);
                const int iconY = (r.top + r.bottom - D(16)) / 2;
                RECT icon{r.left + D(10), iconY, r.left + D(26), iconY + D(16)};
                if ((!column && i == 0 && prefs.enabled && prefs.follow) || (column && sub == 2 &&
                                                                             prefs.size == (i == 0   ? 96
                                                                                            : i == 1 ? 120
                                                                                                     : 144)))
                    UiDrawGlyph(dc, icon, ink, UiGlyph::Check);
                else if (column && sub == 1 && i == SubCount() - 1)
                    UiDrawGlyph(dc, icon, ink, UiGlyph::Stop);
                else if ((!column && i == 1) || (column && sub == 1))
                    UiDrawGlyph(dc, icon, ink, UiGlyph::Run);
                else if (!column && i == 6)
                    UiDrawGlyph(dc, icon, ink, UiGlyph::Pet);
                if (!column && (i == 1 || i == 2))
                    UiDrawGlyph(dc, {r.right - D(22), icon.top, r.right - D(6), icon.bottom}, ink,
                                UiGlyph::ChevronRight);
            }
        UiSeparator(dc, mainRect.left + D(12), mainRect.right - D(12), mainRect.top + D(8 + 32 * 6 + 4), c.border);
    }
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        auto p = reinterpret_cast<Popup *>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (m == WM_NCCREATE) {
            p = static_cast<Popup *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
            p->window = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p));
        }
        if (!p)
            return DefWindowProcW(h, m, w, l);
        if (m == WM_PAINT) {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(h, &ps);
            p->Paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        if (m == WM_ERASEBKGND)
            return 1;
        if (m == WM_MOUSEMOVE || m == WM_LBUTTONUP) {
            POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            bool found = false;
            if (p->sub)
                for (int i = 0; i < p->SubCount(); ++i)
                    if (PtInRect(&p->RowCache(1, i), point)) {
                        p->inSub = true;
                        p->subSelected = i;
                        found = true;
                        if (m == WM_LBUTTONUP)
                            p->Pick(true, i);
                        break;
                    }
            if (!found)
                for (int i = 0; i < 7; ++i) {
                    const auto r = p->Row(0, i);
                    if (PtInRect(&r, point)) {
                        p->selected = i;
                        p->inSub = false;
                        found = true;
                        const int next = i == 1 || i == 2 ? i : 0;
                        if (next != p->sub) {
                            p->sub = next;
                            p->subSelected = 0;
                            p->Resize();
                        }
                        if (m == WM_LBUTTONUP)
                            p->Pick(false, i);
                        break;
                    }
                }
            if (m == WM_LBUTTONUP && !found)
                p->Close();
            if (p->window)
                InvalidateRect(p->window, nullptr, FALSE);
            return 0;
        }
        if (m == WM_KEYDOWN) {
            auto &selected = p->inSub ? p->subSelected : p->selected;
            const int count = p->inSub ? p->SubCount() : 7;
            if (w == VK_ESCAPE) {
                p->Close();
                return 0;
            }
            if (w == VK_UP || w == VK_DOWN)
                selected = (selected + count + (w == VK_UP ? -1 : 1)) % count;
            else if (w == VK_LEFT) {
                p->inSub = false;
                p->sub = 0;
                p->Resize();
            } else if (w == VK_RIGHT && !p->inSub && (p->selected == 1 || p->selected == 2)) {
                p->sub = p->selected;
                p->subSelected = 0;
                p->inSub = true;
                p->Resize();
            } else if (w == VK_RETURN || w == VK_SPACE)
                p->Pick(p->inSub, selected);
            if (p->window) {
                SetWindowTextW(p->window, (p->inSub ? p->SubText(p->subSelected) : p->MainText(p->selected)).c_str());
                InvalidateRect(p->window, nullptr, FALSE);
            }
            return 0;
        }
        if ((m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE && IsWindowVisible(h)) || m == WM_CLOSE ||
            m == WM_CANCELMODE || m == WM_RBUTTONUP) {
            p->Close();
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }
    RECT rowCache{};
    const RECT &RowCache(int column, int index) {
        rowCache = Row(column, index);
        return rowCache;
    }
    int Show() {
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor);
        work = monitor.rcWork;
        width = std::min(D(220), std::max(D(96), (static_cast<int>(work.right - work.left) - D(36)) / 2));
        row = D(32);
        const int margin = D(12);
        mainPos.x = std::clamp(
            static_cast<int>(anchor.x), static_cast<int>(work.left) + margin,
            std::max(static_cast<int>(work.left) + margin, static_cast<int>(work.right) - margin - width));
        mainPos.y = std::clamp(
            static_cast<int>(anchor.y), static_cast<int>(work.top) + margin,
            std::max(static_cast<int>(work.top) + margin, static_cast<int>(work.bottom) - margin - MainHeight()));
        WNDCLASSW wc{};
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"SerialCtlPetMenu";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        const HWND previous = GetFocus();
        const HWND foreground = GetForegroundWindow();
        window = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"AI 宠物菜单", WS_POPUP, 0, 0, width,
                                 MainHeight(), owner, nullptr, wc.hInstance, this);
        if (!window)
            return 0;
        Resize();
        ShowWindow(window, SW_SHOW);
        SetForegroundWindow(window);
        SetFocus(window);
        SetCapture(window);
        MSG message{};
        while (!done) {
            const BOOL got = GetMessageW(&message, nullptr, 0, 0);
            if (got <= 0) {
                if (got == 0)
                    PostQuitMessage(static_cast<int>(message.wParam));
                Close();
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (IsWindow(owner)) {
            if (GetWindowLongPtrW(owner, GWL_EXSTYLE) & WS_EX_NOACTIVATE) {
                if (IsWindow(foreground)) SetForegroundWindow(foreground);
            } else {
                SetForegroundWindow(owner);
                if (IsWindow(previous) && IsWindowEnabled(previous)) SetFocus(previous);
            }
        }
        return result;
    }
};
struct PreferencesDialog {
    AiPetPane *self;
    pet::Settings draft;
    UiFieldStyle style{};
    HBRUSH surface = nullptr, field = nullptr;
};
} // namespace

AiPetPane::~AiPetPane() {
    Shutdown();
}
bool AiPetPane::Create(HWND parent, HFONT font, bool dark, pet::Settings settings) {
    parent_ = parent;
    font_ = font;
    dark_ = dark;
    HDC dc = GetDC(parent);
    dpi_ = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(parent, dc);
    LOGFONTW lf{};
    GetObjectW(font, sizeof(lf), &lf);
    lf.lfHeight = -D(12);
    small_ = CreateFontIndirectW(&lf);
    model_.Configure(settings, GetTickCount64());
    image_ = std::make_unique<UiResourceBitmap>(2013);
    actionImage_ = std::make_unique<UiResourceBitmap>(2014);
    catImage_ = std::make_unique<UiResourceBitmap>(2015);
    whaleV2Image_ = std::make_unique<UiResourceBitmap>(2016);
    luluV2Image_ = std::make_unique<UiResourceBitmap>(2017);
    kittyImage_ = std::make_unique<UiResourceBitmap>(2018);
    redCatImage_ = std::make_unique<UiResourceBitmap>(2019);
    if (!image_->bitmap || image_->bitmap->GetWidth() != 2048 || image_->bitmap->GetHeight() != 1280 ||
        !actionImage_->bitmap || actionImage_->bitmap->GetWidth() != 1280 || actionImage_->bitmap->GetHeight() != 800 ||
        !catImage_->bitmap || catImage_->bitmap->GetWidth() != 1536 || catImage_->bitmap->GetHeight() != 1152 ||
        !whaleV2Image_->bitmap || whaleV2Image_->bitmap->GetWidth() != 2048 || whaleV2Image_->bitmap->GetHeight() != 1792 ||
        !luluV2Image_->bitmap || luluV2Image_->bitmap->GetWidth() != 2048 || luluV2Image_->bitmap->GetHeight() != 1536 ||
        !kittyImage_->bitmap || kittyImage_->bitmap->GetWidth() != 2048 || kittyImage_->bitmap->GetHeight() != 1536 ||
        !redCatImage_->bitmap || redCatImage_->bitmap->GetWidth() != 2048 || redCatImage_->bitmap->GetHeight() != 1280) {
        image_.reset();
        actionImage_.reset();
        catImage_.reset();
        whaleV2Image_.reset();
        luluV2Image_.reset();
        kittyImage_.reset();
        redCatImage_.reset();
        return false;
    }
    LoadExternalPetPacks();
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = Proc;
    wc.lpszClassName = L"SerialCtlAiPetPane";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    window_ = CreateWindowExW(0, wc.lpszClassName, L"AI 宠物助手", WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS, 0, 0, 1, 1,
                              parent, nullptr, wc.hInstance, this);
    return window_ != nullptr;
}
int AiPetPane::DesiredHeight() const {
    if (!image_ || !Preferences().enabled)
        return 0;
    const int logical = Preferences().size + (Preferences().size * 40 + 99) / 100 + 28 + 24;
    return D((logical + 7) / 8 * 8);
}
void AiPetPane::Present(bool aiPage, bool available) {
    const auto now = GetTickCount64();
    seenAi_ = seenAi_ || aiPage;
    DesktopMode();
    model_.Persistent(Desktop() && seenAi_, now);
    model_.Page(aiPage, now);
    available_ = Desktop() ? seenAi_ && model_.Active() : aiPage && available && model_.Active();
    if (window_) {
        if (Desktop()) {
            if (available_) PlaceDesktop();
            ShowWindow(window_, available_ ? SW_SHOWNOACTIVATE : SW_HIDE);
        }
        if (available_)
            SetTimer(window_, PaintTimer, 40, nullptr);
        else
            KillTimer(window_, PaintTimer);
        Tick();
    }
}
void AiPetPane::StartChristmasOpening() {
    const auto &settings = Preferences();
    if (!window_ || !settings.desktop || !settings.enabled || !settings.opening ||
        settings.character != pet::Character::RedScarfCat)
        return;
    seenAi_ = true;
    Present(false, false);
    model_.Play(pet::Action::Treat, GetTickCount64(), true);
    Tick();
}

void AiPetPane::Theme(bool dark) {
    dark_ = dark;
    if (window_)
        InvalidateRect(window_, nullptr, FALSE);
    if (desktopMode_ && available_) PaintDesktop();
}
void AiPetPane::Activity(pet::Activity state) {
    model_.SetActivity(state, GetTickCount64());
    if (window_ && available_)
        Tick();
}
void AiPetPane::Shutdown() {
    if (window_ && IsWindow(window_)) {
        KillTimer(window_, PaintTimer);
        DestroyWindow(window_);
    }
    window_ = nullptr;
    ReleaseDesktopPaint();
    image_.reset();
    actionImage_.reset();
    catImage_.reset();
    whaleV2Image_.reset();
    luluV2Image_.reset();
    kittyImage_.reset();
    redCatImage_.reset();
    whalePack_ = {};
    luluPack_ = {};
    kittyPack_ = {};
    redCatPack_ = {};
    if (small_)
        DeleteObject(small_);
    small_ = nullptr;
}
void AiPetPane::Tick() {
    if (!window_)
        return;
    const bool present = available_ && IsWindowVisible(window_) &&
        (Desktop() ? IsWindowEnabled(window_) : IsWindowEnabled(parent_) && !IsIconic(parent_));
    const auto now = GetTickCount64();
    sample_ = model_.At(now, present);
    POINT pointer{};
    RECT ownerBounds{}, foregroundBounds{};
    const HWND owner = GetAncestor(parent_, GA_ROOTOWNER);
    const HWND foreground = GetForegroundWindow();
    const HWND foregroundOwner = GetAncestor(foreground, GA_ROOTOWNER);
    const bool ownerInUse = owner && owner == foregroundOwner && GetCursorPos(&pointer) &&
        ((GetWindowRect(owner, &ownerBounds) && PtInRect(&ownerBounds, pointer)) ||
         (GetWindowRect(foreground, &foregroundBounds) && PtInRect(&foregroundBounds, pointer)));
    if (!Preferences().roaming) roaming_ = {};
    const bool sleeping = Preferences().character != pet::Character::Cat &&
        sample_.pose == pet::PoseFor(Preferences().character, pet::Action::Sleep);
    const auto position = roaming_.Step(now, present && model_.CanRoam() && !sleeping &&
        !dragging_ && !hover_ && !interacting_ && !ownerInUse);
    walking_ = position.moving;
    if (walking_) {
        roamDirection_ = position.facingLeft ? -1 : 1;
        const auto character = Preferences().character;
        if (character == pet::Character::Cat) {
            sample_.pose = pet::CatPoseFrame(pet::Action::Walk, now);
            sample_.lift = 0;
        } else if (character == pet::Character::HelloKitty || character == pet::Character::RedScarfCat) {
            sample_.pose = pet::PoseFor(character, pet::Action::Walk);
            sample_.lift = 0;
        } else if ((character == pet::Character::Whale && (whalePack_.loaded || (whaleV2Image_ && whaleV2Image_->bitmap))) ||
                   (character == pet::Character::Lulu && (luluPack_.loaded || (luluV2Image_ && luluV2Image_->bitmap)))) {
            sample_.pose = pet::PoseFor(character, pet::Action::Walk);
            sample_.lift = 0;
        } else {
            sample_.pose = character == pet::Character::Whale ? roaming_.Pose() : pet::PoseFor(character, pet::Action::Walk);
            if (character != pet::Character::Whale)
                sample_.lift = .035 * std::abs(std::sin((now % 560) * 6.283185307179586 / 560));
        }
        sample_.label.clear();
    }
    const POINT offset{static_cast<LONG>(std::lround(position.x * dpi_ / 96.0)),
                       static_cast<LONG>(std::lround(position.y * dpi_ / 96.0))};
    if (offset.x != roamOffset_.x || offset.y != roamOffset_.y) {
        roamOffset_ = offset;
        PlaceDesktop();
    }
    if (present) {
        if (desktopMode_) PaintDesktop();
        else InvalidateRect(window_, nullptr, FALSE);
    }
    if (GetEnvironmentVariableW(L"SERIALCTL_UI_METRICS", nullptr, 0)) {
        SetPropW(window_, L"SerialCtl.PetPose", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(sample_.pose + 1)));
        SetPropW(window_, L"SerialCtl.PetAction",
                 reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(model_.CurrentAction()) + 1));
        SetPropW(window_, L"SerialCtl.PetHop", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(sample_.hop + 1)));
    }
}
namespace {
void LoadSinglePetPack(const std::filesystem::path &packDir, const wchar_t *manifestName,
                       AiPetPane::ExternalPetPack &out) {
    out = {};
    std::ifstream in(packDir / manifestName);
    if (!in) return;
    nlohmann::json manifest;
    try {
        in >> manifest;
    } catch (...) {
        return;
    }
    const auto anchorKey = manifest.contains("groundAnchor") ? "groundAnchor" : "anchor";
    if (manifest.contains(anchorKey) && manifest[anchorKey].is_array() && manifest[anchorKey].size() >= 2 &&
        manifest[anchorKey][1].is_number()) {
        out.anchorY = std::clamp(manifest[anchorKey][1].get<double>(), 64.0, 256.0);
    }
    const auto listKey = manifest.contains("actions") ? "actions" : "assets";
    if (!manifest.contains(listKey) || !manifest[listKey].is_array()) return;
    for (const auto &entry : manifest[listKey]) {
        if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string() ||
            !entry.contains("frames") || !entry["frames"].is_array())
            continue;
        AiPetPane::ExternalPetClip clip;
        clip.frameMs = std::max(20u, entry.value("frameMs", 200u));
        clip.loop = entry.value("loop", true);
        for (const auto &f : entry["frames"]) {
            if (!f.is_string()) continue;
            const auto framePath = packDir / std::filesystem::u8path(f.get<std::string>());
            auto bmp = std::unique_ptr<Gdiplus::Bitmap>(Gdiplus::Bitmap::FromFile(framePath.c_str(), FALSE));
            if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok || bmp->GetWidth() == 0 || bmp->GetHeight() == 0) {
                clip.frames.clear();
                break;
            }
            clip.frames.push_back(std::move(bmp));
        }
        if (!clip.frames.empty())
            out.clips.emplace(entry["id"].get<std::string>(), std::move(clip));
    }
    out.loaded = out.clips.count("idle") > 0;
    if (!out.loaded) out.clips.clear();
}
} // namespace
void AiPetPane::LoadExternalPetPacks() {
    whalePack_ = {};
    luluPack_ = {};
    kittyPack_ = {};
    redCatPack_ = {};
    activeClipKey_.clear();
    activeClipStart_ = 0;
    const auto root = FindPetPacksRoot();
    if (root.empty()) return;
    LoadSinglePetPack(root / L"whale", L"serialctl-whale-assets.json", whalePack_);
    LoadSinglePetPack(root / L"lulu", L"serialctl-lulu-assets.json", luluPack_);
    LoadSinglePetPack(root / L"hello-kitty", L"serialctl-kitty-classic-assets.json", kittyPack_);
    LoadSinglePetPack(root / L"red-scarf-cat", L"serialctl-pet-assets.json", redCatPack_);
}
struct EmbeddedPackAction {
    const char *id;
    unsigned startCell;
    unsigned count;
    unsigned frameMs;
    bool loop;
};
const EmbeddedPackAction *FindEmbeddedAction(pet::Character character, const char *clipId) {
    static constexpr EmbeddedPackAction whaleActions[] = {
        {"idle", 0, 4, 250, true}, {"wave", 4, 4, 170, false}, {"walk", 8, 4, 220, true},
        {"sleep", 12, 4, 450, true}, {"listen", 16, 4, 230, true}, {"think", 20, 4, 260, true},
        {"work", 24, 4, 160, true}, {"reply", 28, 4, 220, true}, {"cheer", 32, 4, 150, false},
        {"concern", 36, 4, 220, false}, {"settle", 40, 4, 190, false}, {"hop", 44, 4, 160, false},
        {"dance", 48, 4, 190, false}, {"stretch", 52, 4, 230, false},
    };
    static constexpr EmbeddedPackAction luluActions[] = {
        {"idle", 0, 4, 270, true}, {"wave", 4, 4, 150, false}, {"walk", 8, 4, 240, true},
        {"listen", 12, 4, 220, true}, {"think", 16, 4, 260, true}, {"work", 20, 4, 160, true},
        {"reply", 24, 4, 220, true}, {"cheer", 28, 4, 150, false}, {"concern", 32, 4, 240, false},
        {"settle", 36, 4, 190, false}, {"sleep", 40, 4, 460, true}, {"treat", 44, 4, 220, false},
    };
    static constexpr EmbeddedPackAction kittyActions[] = {
        {"idle", 0, 4, 270, true}, {"greet", 4, 4, 220, false}, {"walk", 8, 4, 240, true},
        {"sleep", 12, 4, 460, true}, {"listen", 16, 4, 230, true}, {"think", 20, 4, 260, true},
        {"work", 24, 4, 160, true}, {"reply", 28, 4, 220, true}, {"cheer", 32, 4, 160, false},
        {"concern", 36, 4, 240, false}, {"settle", 40, 4, 190, false}, {"apple", 44, 4, 220, false},
    };
    static constexpr EmbeddedPackAction redCatActions[] = {
        {"idle", 0, 4, 240, true}, {"walk", 4, 4, 240, true}, {"sleep", 8, 4, 440, true},
        {"listen", 12, 4, 240, true}, {"think", 16, 4, 240, true}, {"work", 20, 4, 160, true},
        {"reply", 24, 4, 240, true}, {"concern", 28, 4, 240, false}, {"gift", 32, 8, 160, false},
    };
    const EmbeddedPackAction *list = nullptr;
    size_t count = 0;
    if (character == pet::Character::Whale) { list = whaleActions; count = std::size(whaleActions); }
    else if (character == pet::Character::Lulu) { list = luluActions; count = std::size(luluActions); }
    else if (character == pet::Character::HelloKitty) { list = kittyActions; count = std::size(kittyActions); }
    else if (character == pet::Character::RedScarfCat) { list = redCatActions; count = std::size(redCatActions); }
    if (!list || count == 0) return nullptr;
    for (size_t i = 0; i < count; ++i)
        if (std::strcmp(list[i].id, clipId) == 0) return &list[i];
    return &list[0];
}
Gdiplus::Bitmap *AiPetPane::ResolvePackFrame(std::uint64_t now, double &outAnchorY, unsigned &outCell) {
    outCell = ~0u;
    const auto character = Preferences().character;
    const ExternalPetPack *pack = nullptr;
    Gdiplus::Bitmap *embeddedBmp = nullptr;
    const char *clipId = nullptr;
    if (character == pet::Character::Whale) {
        pack = &whalePack_;
        embeddedBmp = whaleV2Image_ ? whaleV2Image_->bitmap.get() : nullptr;
        clipId = ClipIdForWhale(sample_.pose, model_.CurrentAction(), walking_, sample_.punching);
    } else if (character == pet::Character::Lulu) {
        pack = &luluPack_;
        embeddedBmp = luluV2Image_ ? luluV2Image_->bitmap.get() : nullptr;
        clipId = walking_ ? "walk" : ActionIdForStandardPose(character, sample_.pose);
    } else if (character == pet::Character::HelloKitty) {
        pack = &kittyPack_;
        embeddedBmp = kittyImage_ ? kittyImage_->bitmap.get() : nullptr;
        clipId = walking_ ? "walk" : ActionIdForStandardPose(character, sample_.pose);
    } else if (character == pet::Character::RedScarfCat) {
        pack = &redCatPack_;
        embeddedBmp = redCatImage_ ? redCatImage_->bitmap.get() : nullptr;
        clipId = walking_ ? "walk" : ActionIdForStandardPose(character, sample_.pose);
    }
    if (!clipId) return nullptr;
    if (pack && pack->loaded) {
        auto it = pack->clips.find(clipId);
        if (it == pack->clips.end() || it->second.frames.empty()) {
            it = pack->clips.find("idle");
            if (it == pack->clips.end() || it->second.frames.empty()) return nullptr;
            clipId = "idle";
        }
        const std::string key = std::to_string(static_cast<unsigned>(character)) + ":" + clipId;
        if (activeClipKey_ != key) {
            activeClipKey_ = key;
            activeClipStart_ = now;
        }
        outAnchorY = pack->anchorY;
        const auto &clip = it->second;
        const std::uint64_t elapsed = now >= activeClipStart_ ? now - activeClipStart_ : 0;
        const size_t rawIndex = static_cast<size_t>(elapsed / clip.frameMs);
        const size_t index = clip.loop ? (rawIndex % clip.frames.size()) : std::min(rawIndex, clip.frames.size() - 1);
        return clip.frames[index].get();
    }
    if (!embeddedBmp) return nullptr;
    const auto *entry = FindEmbeddedAction(character, clipId);
    if (!entry || entry->count == 0) return nullptr;
    const std::string key = std::to_string(static_cast<unsigned>(character)) + ":" + entry->id;
    if (activeClipKey_ != key) {
        activeClipKey_ = key;
        activeClipStart_ = now;
    }
    outAnchorY = 231.0;
    const std::uint64_t elapsed = now >= activeClipStart_ ? now - activeClipStart_ : 0;
    const size_t rawIndex = static_cast<size_t>(elapsed / entry->frameMs);
    const size_t index = entry->loop ? (rawIndex % entry->count) : std::min<size_t>(rawIndex, entry->count - 1);
    outCell = entry->startCell + static_cast<unsigned>(index);
    return embeddedBmp;
}
void AiPetPane::ReleaseDesktopPaint() {
    if (desktopDc_ && desktopOld_) SelectObject(desktopDc_, desktopOld_);
    if (desktopBitmap_) DeleteObject(desktopBitmap_);
    if (desktopDc_) DeleteDC(desktopDc_);
    desktopDc_ = nullptr; desktopBitmap_ = desktopOld_ = nullptr;
    desktopPixels_ = nullptr; desktopCanvas_ = {};
}
void AiPetPane::DesktopMode() {
    if (!window_ || desktopMode_ == Desktop()) return;
    ShowWindow(window_, SW_HIDE);
    desktopMode_ = Desktop();
    if (desktopMode_) {
        SetParent(window_, nullptr);
        SetWindowLongPtrW(window_, GWLP_HWNDPARENT, 0); // Unowned: owner minimization must not hide it.
        SetWindowLongPtrW(window_, GWL_STYLE, WS_POPUP);
        SetWindowLongPtrW(window_, GWL_EXSTYLE, WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    } else {
        SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowLongPtrW(window_, GWL_EXSTYLE, 0);
        SetWindowLongPtrW(window_, GWL_STYLE, WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS);
        SetParent(window_, parent_);
        ReleaseDesktopPaint();
    }
    SetWindowPos(window_, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}
void AiPetPane::PlaceDesktop() {
    if (!window_ || !desktopMode_) return;
    auto prefs = Preferences();
    const int width = D(224), height = DesiredHeight() + D(24);
    POINT point{prefs.desktopX, prefs.desktopY};
    const bool initial = point.x == -2147483647 || point.y == -2147483647;
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(initial ? MonitorFromWindow(parent_, MONITOR_DEFAULTTONEAREST)
                           : MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &info);
    const int margin = D(12);
    if (initial) point = initialAnchor_.bottom > initialAnchor_.top
        ? POINT{initialAnchor_.left,initialAnchor_.top-height}
        : POINT{info.rcWork.left+margin,info.rcWork.bottom-height-margin};
    point.x = std::clamp(point.x, info.rcWork.left + margin, std::max(info.rcWork.left + margin, info.rcWork.right - width - margin));
    point.y = std::clamp(point.y, info.rcWork.top + margin, std::max(info.rcWork.top + margin, info.rcWork.bottom - height - margin));
    const POINT anchor = point;
    point.x = std::clamp(anchor.x + roamOffset_.x, info.rcWork.left + margin,
                        std::max(info.rcWork.left + margin, info.rcWork.right - width - margin));
    point.y = std::clamp(anchor.y + roamOffset_.y, info.rcWork.top + margin,
                        std::max(info.rcWork.top + margin, info.rcWork.bottom - height - margin));
    RECT current{}; GetWindowRect(window_, &current);
    const auto ex = GetWindowLongPtrW(window_, GWL_EXSTYLE);
    if (current.left != point.x || current.top != point.y || current.right - current.left != width ||
        current.bottom - current.top != height || ((ex & WS_EX_TOPMOST) != 0) != prefs.topmost)
        SetWindowPos(window_, prefs.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, point.x, point.y, width, height, SWP_NOACTIVATE);
    if (prefs.desktopX != anchor.x || prefs.desktopY != anchor.y) {
        prefs.desktopX = anchor.x; prefs.desktopY = anchor.y;
        model_.Configure(prefs, GetTickCount64());
        if (!dragging_) Changed();
    }
}
void AiPetPane::PaintDesktop() {
    if (!window_ || !image_ || !image_->bitmap) return;
    RECT bounds{}; GetWindowRect(window_, &bounds);
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    if (width <= 0 || height <= 0) return;
    if (desktopCanvas_.cx != width || desktopCanvas_.cy != height) {
        ReleaseDesktopPaint();
        BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
        desktopDc_ = CreateCompatibleDC(nullptr);
        desktopBitmap_ = CreateDIBSection(desktopDc_, &info, DIB_RGB_COLORS, &desktopPixels_, nullptr, 0);
        if (!desktopDc_ || !desktopBitmap_ || !desktopPixels_) { ReleaseDesktopPaint(); return; }
        desktopOld_ = reinterpret_cast<HBITMAP>(SelectObject(desktopDc_, desktopBitmap_));
        desktopCanvas_ = {width, height};
    }
    memset(desktopPixels_, 0, static_cast<size_t>(width) * height * 4);
    {
        Gdiplus::Bitmap bitmap(width, height, width * 4, PixelFormat32bppPARGB, static_cast<BYTE *>(desktopPixels_));
        Gdiplus::Graphics g(&bitmap);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        const auto c = UiTheme(dark_);
        auto color = [](COLORREF v) { return Gdiplus::Color(255, GetRValue(v), GetGValue(v), GetBValue(v)); };
        auto box = [&](RECT r, COLORREF fill, COLORREF stroke, int radius) {
            Gdiplus::GraphicsPath path;
            const float d = static_cast<float>(radius * 2), x = static_cast<float>(r.left), y = static_cast<float>(r.top);
            const float w = static_cast<float>(r.right - r.left), h = static_cast<float>(r.bottom - r.top);
            path.AddArc(x, y, d, d, 180, 90); path.AddArc(x + w - d, y, d, d, 270, 90);
            path.AddArc(x + w - d, y + h - d, d, d, 0, 90); path.AddArc(x, y + h - d, d, d, 90, 90);
            path.CloseFigure();
            Gdiplus::SolidBrush brush(color(fill)); Gdiplus::Pen pen(color(stroke), 1.f);
            g.FillPath(&brush, &path); g.DrawPath(&pen, &path);
        };
        const double body = D(Preferences().size), scale = body / 208.0, side = 256 * scale;
        const double travel = std::max(0.0, (width - side) / 2 - D(4));
        const double x = width / 2.0 + std::clamp(sample_.x * body, -travel, travel);
        const double base = height - D(8), lift = sample_.lift * body;
        const double top = base - 240 * scale * sample_.breath - lift;
        sprite_ = {static_cast<LONG>(x - side / 2), static_cast<LONG>(top),
                   static_cast<LONG>(x + side / 2), static_cast<LONG>(top + side)};
        Gdiplus::SolidBrush shadow(Gdiplus::Color(32, 80, 85, 100));
        g.FillEllipse(&shadow, static_cast<float>(x - body * .32), static_cast<float>(base - D(2)),
                      static_cast<float>(body * .64), static_cast<float>(D(6)));
        double packAnchorY = 231.0;
        unsigned packCell = ~0u;
        Gdiplus::Bitmap *packBmp = ResolvePackFrame(GetTickCount64(), packAnchorY, packCell);
        const auto spriteState = g.Save();
        const bool facesLeft = Preferences().character == pet::Character::Cat && !packBmp;
        if (walking_ && ((roamDirection_ < 0) != facesLeft)) {
            g.TranslateTransform(static_cast<float>(2 * x), 0);
            g.ScaleTransform(-1, 1);
        }
        if (packBmp) {
            const double packTop = base - packAnchorY * scale - lift;
            sprite_ = {static_cast<LONG>(x - side / 2), static_cast<LONG>(packTop),
                       static_cast<LONG>(x + side / 2), static_cast<LONG>(packTop + side)};
            if (packCell == ~0u) {
                g.DrawImage(packBmp, Gdiplus::RectF(static_cast<float>(x - side / 2), static_cast<float>(packTop),
                                                    static_cast<float>(side), static_cast<float>(side)));
            } else {
                const float cell = static_cast<float>(packBmp->GetWidth()) / 8.f;
                g.DrawImage(packBmp, Gdiplus::RectF(static_cast<float>(x - side / 2), static_cast<float>(packTop),
                                                    static_cast<float>(side), static_cast<float>(side)),
                            static_cast<float>((packCell % 8) * cell), static_cast<float>((packCell / 8) * cell),
                            cell, cell, Gdiplus::UnitPixel);
            }
        } else {
            unsigned pose = 0;
            const unsigned fallbackPose =
                (Preferences().character == pet::Character::HelloKitty ||
                 Preferences().character == pet::Character::RedScarfCat)
                    ? 28u
                    : sample_.pose;
            Gdiplus::Bitmap *atlasBmp = ResolveSpriteAtlas(fallbackPose, image_.get(), actionImage_.get(), catImage_.get(), pose);
            const float tile = atlasBmp ? static_cast<float>(atlasBmp->GetWidth() / 8) : 0.f;
            if (atlasBmp)
                g.DrawImage(atlasBmp, Gdiplus::RectF(static_cast<float>(x - side / 2), static_cast<float>(top),
                    static_cast<float>(side), static_cast<float>(side * sample_.breath)),
                    (pose % 8) * tile, (pose / 8) * tile, tile, tile, Gdiplus::UnitPixel);
        }
        g.Restore(spriteState);
        LOGFONTW lf{}; GetObjectW(small_, sizeof(lf), &lf);
        Gdiplus::Font font(desktopDc_, &lf);
        Gdiplus::SolidBrush ink(color(c.text));
        Gdiplus::StringFormat format; format.SetAlignment(Gdiplus::StringAlignmentCenter);
        format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        format.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        if (!sample_.label.empty()) {
            const int y = std::max(D(32), static_cast<int>(top) - D(36));
            box({D(4), y, width - D(4), y + D(28)}, c.surface, c.border, D(10));
            g.DrawString(sample_.label.c_str(), -1, &font,
                Gdiplus::RectF(static_cast<float>(D(12)), static_cast<float>(y), static_cast<float>(width - D(24)),
                               static_cast<float>(D(28))), &format, &ink);
        }
        menu_ = {};
    }
    POINT destination{bounds.left, bounds.top}, source{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(window_, nullptr, &destination, &desktopCanvas_, desktopDc_, &source, 0, &blend, ULW_ALPHA);
}
void AiPetPane::Paint(HDC target) {
    RECT r{};
    GetClientRect(window_, &r);
    UiBufferedPaint paint(target, r);
    auto dc = paint.Dc();
    const auto c = UiTheme(dark_);
    auto brush = CreateSolidBrush(c.surface);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
    if (!image_ || !image_->bitmap)
        return;
    const int width = r.right, height = r.bottom;
    const double body = std::min<double>(D(Preferences().size), std::max(1, width - D(16)) * 208.0 / 248);
    const double scale = body / 208.0;
    const double travel = std::max(0.0, (width - 248 * scale) / 2 - D(4));
    const double anchorOffset = (Preferences().x - 500) / 500.0 * travel;
    const double motion = std::clamp(sample_.x * body, -travel, travel);
    const double x = width / 2.0 + std::clamp(anchorOffset + motion, -travel, travel);
    const double spare = std::max(0.0, height - D(28 + 16) - body * 1.40 - D(8));
    const double base = height - D(8) - spare * (1000 - Preferences().y) / 1000;
    const double lift = sample_.lift * body;
    const double side = 256 * scale;
    const double top = base - 240 * scale * sample_.breath - lift;
    sprite_ = {static_cast<LONG>(x - side / 2), static_cast<LONG>(top), static_cast<LONG>(x + side / 2),
               static_cast<LONG>(top + side)};
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush shadow(Gdiplus::Color(static_cast<BYTE>(dark_ ? 22 : 18), 80, 85, 100));
    const float shadowWidth = static_cast<float>(body * .65 * (1 - std::min(.5, sample_.lift)));
    graphics.FillEllipse(&shadow, static_cast<float>(x - shadowWidth / 2), static_cast<float>(base - D(2)), shadowWidth,
                         static_cast<float>(D(6)));
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    double packAnchorY = 231.0;
    unsigned packCell = ~0u;
    Gdiplus::Bitmap *packBmp = ResolvePackFrame(GetTickCount64(), packAnchorY, packCell);
    const auto spriteState = graphics.Save();
    const bool facesLeft = Preferences().character == pet::Character::Cat && !packBmp;
    if (walking_ && ((roamDirection_ < 0) != facesLeft)) {
        graphics.TranslateTransform(static_cast<float>(2 * x), 0);
        graphics.ScaleTransform(-1, 1);
    }
    if (packBmp) {
        const double packTop = base - packAnchorY * scale - lift;
        sprite_ = {static_cast<LONG>(x - side / 2), static_cast<LONG>(packTop),
                   static_cast<LONG>(x + side / 2), static_cast<LONG>(packTop + side)};
        if (packCell == ~0u) {
            graphics.DrawImage(packBmp, Gdiplus::RectF(static_cast<float>(x - side / 2), static_cast<float>(packTop),
                                                      static_cast<float>(side), static_cast<float>(side)));
        } else {
            const float cell = static_cast<float>(packBmp->GetWidth()) / 8.f;
            graphics.DrawImage(packBmp, Gdiplus::RectF(static_cast<float>(x - side / 2), static_cast<float>(packTop),
                                                      static_cast<float>(side), static_cast<float>(side)),
                               static_cast<float>((packCell % 8) * cell), static_cast<float>((packCell / 8) * cell),
                               cell, cell, Gdiplus::UnitPixel);
        }
    } else {
        unsigned pose = 0;
        const unsigned fallbackPose =
            (Preferences().character == pet::Character::HelloKitty ||
             Preferences().character == pet::Character::RedScarfCat)
                ? 28u
                : sample_.pose;
        Gdiplus::Bitmap *atlasBmp = ResolveSpriteAtlas(fallbackPose, image_.get(), actionImage_.get(), catImage_.get(), pose);
        const float tile = atlasBmp ? static_cast<float>(atlasBmp->GetWidth() / 8) : 0.f;
        if (atlasBmp)
            graphics.DrawImage(atlasBmp,
                               Gdiplus::RectF(static_cast<float>(x - side / 2), static_cast<float>(top),
                                              static_cast<float>(side), static_cast<float>(side * sample_.breath)),
                               (pose % 8) * tile, (pose / 8) * tile, tile, tile, Gdiplus::UnitPixel);
    }
    graphics.Restore(spriteState);
    if (!sample_.label.empty()) {
        const int bubbleTop = std::max(D(4), static_cast<int>(base - body - lift) - D(36));
        RECT bubble{D(4), bubbleTop, width - D(4), bubbleTop + D(28)};
        UiBox(dc, bubble, c.surface, c.border, D(10));
        InflateRect(&bubble, -D(8), 0);
        Label(dc, small_, c.text, sample_.label, bubble, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    menu_ = {};
    if (GetFocus() == window_ && keyboardFocus_)
        UiFocusOutline(dc, {D(2), D(2), width - D(2), height - D(2)}, D(10), dpi_, UiFocusInk(dark_));
}
void AiPetPane::Changed() {
    if (window_)
        PostMessageW(parent_, AiPetPreferencesChanged, 0, 0);
}
void AiPetPane::ShowMenu(POINT point) {
    Popup popup;
    popup.owner = desktopMode_ ? window_ : parent_;
    popup.font = font_;
    popup.dark = dark_;
    popup.dpi = dpi_;
    popup.anchor = point;
    popup.prefs = Preferences();
    interacting_ = true;
    const int choice = popup.Show();
    interacting_ = false;
    if (choice)
        Action(choice);
}
void AiPetPane::Action(int action) {
    auto settings = Preferences();
    const auto now = GetTickCount64();
    if (action == Settings) {
        SettingsDialog();
        return;
    }
    if (action == ShowMain) {
        ShowWindowAsync(parent_, IsIconic(parent_) ? SW_RESTORE : SW_SHOW);
        const HWND modal = GetLastActivePopup(parent_);
        SetForegroundWindow(modal && IsWindowVisible(modal) ? modal : parent_);
        return;
    }
    if (action == Toggle) {
        if (!settings.enabled)
            settings.enabled = true;
        else
            settings.follow = !settings.follow;
    } else if (action == Hide)
        settings.enabled = false;
    else if (action == DockMode)
        settings.desktop = !settings.desktop;
    else if (action >= Small && action <= Large)
        settings.size = action == Small ? 96 : action == Medium ? 120 : 144;
    else if (action == Stop)
        model_.Stop(now);
    const auto actions = pet::ActionsFor(settings.character);
    const bool chosenPose = action >= FirstPose && static_cast<unsigned>(action - FirstPose) < actions.count;
    if (chosenPose || action == TapPet) settings.enabled = true;
    model_.Configure(settings, now);
    if (chosenPose) model_.Play(actions.items[action - FirstPose].action, now);
    else if (action == TapPet)
        model_.Play(settings.character == pet::Character::Cat ? pet::Action::Listen : pet::Action::Wave, now);
    Changed();
    DesktopMode();
    if (desktopMode_) PlaceDesktop();
    Tick();
}
LRESULT CALLBACK AiPetPane::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto self = reinterpret_cast<AiPetPane *>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCCREATE) {
        self = static_cast<AiPetPane *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
        self->window_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
        return DefWindowProcW(h, m, w, l);
    if (m == WM_PAINT) {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(h, &ps);
        if (!self->desktopMode_) self->Paint(dc);
        EndPaint(h, &ps);
        if (self->desktopMode_) self->PaintDesktop();
        return 0;
    }
    if (m == WM_ERASEBKGND)
        return 1;
    if (m == WM_MOUSEACTIVATE && self->desktopMode_) return MA_NOACTIVATE;
    if ((m == WM_DISPLAYCHANGE || m == WM_SETTINGCHANGE) && self->desktopMode_) {
        self->PlaceDesktop(); self->PaintDesktop();
    }
    if (m == WM_CLOSE) { self->Action(Hide); return 0; }
    if (m == WM_TIMER && w == PaintTimer) {
        self->Tick();
        return 0;
    }
    if (m == WM_SIZE || m == WM_SETFOCUS || m == WM_KILLFOCUS) {
        if (m == WM_SETFOCUS && (GetKeyState(VK_TAB) & 0x8000))
            self->keyboardFocus_ = true;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    if (m == WM_MOUSEMOVE) {
        if (!self->hover_) {
            self->hover_ = true;
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
            TrackMouseEvent(&track);
            InvalidateRect(h, nullptr, FALSE);
        }
        if (self->dragging_ && (w & MK_LBUTTON)) {
            if (self->desktopMode_) {
                POINT cursor{}; GetCursorPos(&cursor);
                const int dx = cursor.x - self->grab_.x, dy = cursor.y - self->grab_.y;
                if (abs(dx) > GetSystemMetrics(SM_CXDRAG) || abs(dy) > GetSystemMetrics(SM_CYDRAG)) self->moved_ = true;
                if (self->moved_) {
                    auto p = self->Preferences();
                    p.desktopX = self->dragWindow_.x + dx; p.desktopY = self->dragWindow_.y + dy;
                    self->model_.Configure(p, GetTickCount64());
                    self->PlaceDesktop();
                }
                return 0;
            }
            const int dx = GET_X_LPARAM(l) - self->grab_.x, dy = GET_Y_LPARAM(l) - self->grab_.y;
            if (abs(dx) > GetSystemMetrics(SM_CXDRAG) || abs(dy) > GetSystemMetrics(SM_CYDRAG))
                self->moved_ = true;
            if (self->moved_) {
                auto p = self->dragStart_;
                RECT bounds{};
                GetClientRect(h, &bounds);
                const double body =
                    std::min<double>(self->D(p.size), std::max(1L, bounds.right - self->D(16)) * 208.0 / 248);
                const double travel = std::max(0.0, (bounds.right - 248 * body / 208) / 2 - self->D(4));
                const double spare = std::max(0.0, bounds.bottom - self->D(52) - body * 1.40);
                if (travel > 0)
                    p.x += static_cast<int>(std::lround(dx * 500.0 / travel));
                if (spare > 0)
                    p.y += static_cast<int>(std::lround(dy * 1000.0 / spare));
                self->model_.Configure(p, GetTickCount64());
                InvalidateRect(h, nullptr, FALSE);
            }
        }
        return 0;
    }
    if (m == WM_MOUSELEAVE) {
        self->hover_ = false;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    if (m == WM_LBUTTONDOWN) {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        self->keyboardFocus_ = false;
        InvalidateRect(h, nullptr, FALSE);
        if (!self->desktopMode_) SetFocus(h);
        if (PtInRect(&self->menu_, p)) {
            ClientToScreen(h, &p);
            self->ShowMenu(p);
            return 0;
        }
        if (PtInRect(&self->sprite_, p)) {
            self->roaming_ = {};
            self->roamOffset_ = {};
            if (self->desktopMode_) {
                auto prefs=self->Preferences(); RECT actual{};GetWindowRect(h,&actual);
                prefs.desktopX=actual.left;prefs.desktopY=actual.top;self->model_.Configure(prefs,GetTickCount64());
            }
            self->dragging_ = true;
            self->moved_ = false;
            self->grab_ = p;
            self->dragStart_ = self->Preferences();
            if (self->desktopMode_) {
                GetCursorPos(&self->grab_);
                RECT bounds{}; GetWindowRect(h, &bounds);
                self->dragWindow_ = {bounds.left, bounds.top};
            }
            SetCapture(h);
        }
        return 0;
    }
    if (m == WM_LBUTTONUP && self->dragging_) {
        const bool moved = self->moved_;
        self->dragging_ = false;
        if (GetCapture() == h)
            ReleaseCapture();
        if (moved)
            self->Changed();
        else
            self->Action(TapPet);
        return 0;
    }
    if (m == WM_CAPTURECHANGED && self->dragging_) {
        self->dragging_ = false;
        self->model_.Configure(self->dragStart_, GetTickCount64());
        if (self->desktopMode_) self->PlaceDesktop();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    if (m == WM_CONTEXTMENU) {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (p.x == -1) {
            p = {self->menu_.left, self->menu_.top};
            ClientToScreen(h, &p);
        }
        self->ShowMenu(p);
        return 0;
    }
    if (m == WM_GETDLGCODE)
        return DLGC_WANTARROWS;
    if (m == WM_KEYDOWN) {
        self->keyboardFocus_ = true;
        InvalidateRect(h, nullptr, FALSE);
        if (w == VK_APPS || (w == VK_F10 && (GetKeyState(VK_SHIFT) & 0x8000))) {
            POINT p{self->menu_.left, self->menu_.top};
            ClientToScreen(h, &p);
            self->ShowMenu(p);
        } else if (w == VK_SPACE || w == VK_RETURN)
            self->Action(TapPet);
        else if (w == VK_ESCAPE) {
            if (self->dragging_) {
                self->model_.Configure(self->dragStart_, GetTickCount64());
                if (self->desktopMode_) self->PlaceDesktop();
                self->dragging_ = false;
                if (GetCapture() == h)
                    ReleaseCapture();
            }
            self->Action(Stop);
        } else if (w >= VK_LEFT && w <= VK_DOWN) {
            auto p = self->Preferences();
            if (w == VK_LEFT)
                p.x -= 50;
            if (w == VK_RIGHT)
                p.x += 50;
            if (w == VK_UP)
                p.y -= 50;
            if (w == VK_DOWN)
                p.y += 50;
            self->model_.Configure(p, GetTickCount64());
            self->Changed();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    if (m == WM_DESTROY) {
        KillTimer(h, PaintTimer);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void AiPetPane::SettingsDialog() {
    interacting_ = true;
    PreferencesDialog data{this, Preferences()};
    data.style = {&dark_, font_, dpi_};
    const auto c = UiTheme(dark_);
    data.surface = CreateSolidBrush(c.surface);
    data.field = CreateSolidBrush(c.field);
    struct Template {
        DLGTEMPLATE d{WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME, 0, 0, 0, 0, 238, 180};
        WORD menu = 0, cls = 0, title = 0;
    } dialog;
    if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &dialog.d, desktopMode_ ? window_ : parent_, SettingsProc,
                                reinterpret_cast<LPARAM>(&data)) == IDOK) {
        model_.Configure(data.draft, GetTickCount64());
        DesktopMode();
        if (desktopMode_) PlaceDesktop();
        Changed();
        Tick();
    }
    DeleteObject(data.surface);
    DeleteObject(data.field);
    interacting_ = false;
}
INT_PTR CALLBACK AiPetPane::SettingsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto data = reinterpret_cast<PreferencesDialog *>(GetWindowLongPtrW(h, DWLP_USER));
    if (m == WM_INITDIALOG) {
        data = reinterpret_cast<PreferencesDialog *>(l);
        SetWindowLongPtrW(h, DWLP_USER, reinterpret_cast<LONG_PTR>(data));
        auto self = data->self;
        SetWindowTextW(h, L"AI 宠物助手");
        auto child = [&](const wchar_t *cls, const wchar_t *text, int id, DWORD style, int x, int y, int width,
                         int height) {
            HWND c = CreateWindowExW(
                0, cls, text, WS_CHILD | WS_VISIBLE | style, self->D(x), self->D(y), self->D(width), self->D(height), h,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(self->font_), FALSE);
            if (wcscmp(cls, L"BUTTON") == 0) {
                if ((style & BS_TYPEMASK) == BS_AUTOCHECKBOX)
                    UiStyleCheckBox(c, &data->style, true);
                else
                    UiStyleButton(c);
            }
            return c;
        };
        child(L"BUTTON", L"显示 AI 宠物助手", 101, BS_AUTOCHECKBOX | WS_TABSTOP, 16, 16, 328, 28);
        child(L"BUTTON", L"跟随 AI 的任务状态", 102, BS_AUTOCHECKBOX | WS_TABSTOP, 16, 52, 328, 28);
        child(L"BUTTON", L"打开 AI 后自动演示（4 秒后）", 103, BS_AUTOCHECKBOX | WS_TABSTOP, 16, 88, 328, 28);
        child(L"BUTTON", L"桌面悬浮，最小化后继续显示", 106, BS_AUTOCHECKBOX | WS_TABSTOP, 16, 124, 328, 28);
        child(L"BUTTON", L"置于其他窗口之上", 107, BS_AUTOCHECKBOX | WS_TABSTOP, 16, 160, 328, 28);
        child(L"BUTTON",L"桌面漫游",108,BS_AUTOCHECKBOX|WS_TABSTOP,16,196,328,28);
        CheckDlgButton(h,108,data->draft.roaming?BST_CHECKED:BST_UNCHECKED);
        for (int id : {101, 102, 103, 106, 107})
            SendDlgItemMessageW(h, id, BM_SETCHECK,
                                (id == 101   ? data->draft.enabled
                                 : id == 102 ? data->draft.follow
                                 : id == 103 ? data->draft.opening
                                 : id == 106 ? data->draft.desktop : data->draft.topmost)
                                    ? BST_CHECKED
                                    : BST_UNCHECKED,
                                0);
        EnableWindow(GetDlgItem(h, 107), data->draft.desktop);
        child(L"STATIC", L"宠物角色", -1, SS_LEFT | SS_NOPREFIX, 16, 240, 156, 24);
        child(L"STATIC", L"宠物大小", -1, SS_LEFT | SS_NOPREFIX, 188, 240, 156, 24);
        constexpr DWORD comboStyle = CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_TABSTOP;
        HWND characters = child(L"COMBOBOX", L"", 109, comboStyle, 16, 264, 156, 180);
        UiStyleField(characters, &data->style);
        for (auto character : {pet::Character::Whale, pet::Character::Lulu, pet::Character::Cat, pet::Character::HelloKitty, pet::Character::RedScarfCat})
            SendMessageW(characters, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(pet::CharacterName(character)));
        SendMessageW(characters, CB_SETCURSEL, static_cast<WPARAM>(data->draft.character), 0);
        HWND combo = child(L"COMBOBOX", L"", 104, comboStyle, 188, 264, 156, 180);
        UiStyleField(combo, &data->style);
        for (const wchar_t *text : {L"小（96）", L"中（120）", L"大（144）"})
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
        SendMessageW(combo, CB_SETCURSEL, data->draft.size == 96 ? 0 : data->draft.size == 120 ? 1 : 2, 0);
        UiLayoutBatch comboLayout;
        comboLayout.ComboVisibleHeight(characters, self->D(28));
        comboLayout.ComboVisibleHeight(combo, self->D(28));
        comboLayout.Commit();
        child(L"BUTTON", L"恢复默认位置", 105, BS_OWNERDRAW | WS_TABSTOP, 16, 304, 140, 28);
        child(L"BUTTON", L"取消", IDCANCEL, BS_OWNERDRAW | WS_TABSTOP, 140, 356, 96, 36);
        child(L"BUTTON", L"保存", IDOK, BS_OWNERDRAW | WS_TABSTOP, 248, 356, 96, 36);
        RECT r{0, 0, self->D(360), self->D(408)};
        AdjustWindowRectEx(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME, FALSE, 0);
        RECT owner{};
        GetWindowRect(GetWindow(h, GW_OWNER), &owner);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(GetWindow(h, GW_OWNER), MONITOR_DEFAULTTONEAREST), &monitor);
        const int margin = self->D(12), width = r.right - r.left, height = r.bottom - r.top;
        const int x = std::clamp(static_cast<int>(owner.left + (owner.right - owner.left - width) / 2),
                                 static_cast<int>(monitor.rcWork.left) + margin,
                                 std::max(static_cast<int>(monitor.rcWork.left) + margin,
                                          static_cast<int>(monitor.rcWork.right) - width - margin));
        const int y = std::clamp(static_cast<int>(owner.top + (owner.bottom - owner.top - height) / 2),
                                 static_cast<int>(monitor.rcWork.top) + margin,
                                 std::max(static_cast<int>(monitor.rcWork.top) + margin,
                                          static_cast<int>(monitor.rcWork.bottom) - height - margin));
        SetWindowPos(h, nullptr, x, y, width, height, SWP_NOZORDER);
        UiDialogViewport::Fit(h, self->dpi_);
        return TRUE;
    }
    if (!data)
        return FALSE;
    auto self = data->self;
    const auto c = UiTheme(self->dark_);
    if (m == WM_COMMAND) {
        const int id = LOWORD(w);
        if (id == 105) {
            data->draft.x = data->draft.y = 500;
            data->draft.desktopX = data->draft.desktopY = -2147483647;
            return TRUE;
        }
        if (id == 106) {
            EnableWindow(GetDlgItem(h, 107), IsDlgButtonChecked(h, 106) == BST_CHECKED);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        if (id == IDOK) {
            data->draft.enabled = IsDlgButtonChecked(h, 101) == BST_CHECKED;
            data->draft.follow = IsDlgButtonChecked(h, 102) == BST_CHECKED;
            data->draft.opening = IsDlgButtonChecked(h, 103) == BST_CHECKED;
            data->draft.desktop = IsDlgButtonChecked(h, 106) == BST_CHECKED;
            data->draft.topmost = IsDlgButtonChecked(h, 107) == BST_CHECKED;
            data->draft.roaming = IsDlgButtonChecked(h,108) == BST_CHECKED;
            const auto selected = SendDlgItemMessageW(h, 104, CB_GETCURSEL, 0, 0);
            data->draft.size = selected == 1 ? 120 : selected == 2 ? 144 : 96;
            const auto character = SendDlgItemMessageW(h, 109, CB_GETCURSEL, 0, 0);
            data->draft.character = character == CB_ERR ? pet::Character::Whale : static_cast<pet::Character>(character);
            data->draft.Normalize();
            EndDialog(h, IDOK);
            return TRUE;
        }
    }
    if (m == WM_DRAWITEM) {
        auto &item = *reinterpret_cast<DRAWITEMSTRUCT *>(l);
        if (item.CtlType == ODT_COMBOBOX) {
            UiDrawComboItem(item, data->style);
            return TRUE;
        }
        UiBufferedPaint paint(item.hDC, item.rcItem);
        auto dc = paint.Dc();
        FillRect(dc, &item.rcItem, data->surface);
        const auto visual =
            UiButtonVisual(c, IsWindowEnabled(item.hwndItem) != FALSE, (item.itemState & ODS_SELECTED) != 0,
                           GetPropW(item.hwndItem, L"SerialCtl.PowerHover") != nullptr, item.CtlID == IDOK);
        UiBox(dc, item.rcItem, visual.fill, visual.border, UiCapsuleRadius(item.rcItem));
        wchar_t text[128]{};
        GetWindowTextW(item.hwndItem, text, 128);
        Label(dc, self->font_, visual.ink, text, UiCapsuleContentRect(item.rcItem, self->dpi_),
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        UiButtonKeyboardFocus(dc, item.rcItem, item.itemState, self->dpi_, UiFocusInk(self->dark_));
        return TRUE;
    }
    if (m == WM_MEASUREITEM) {
        auto &item = *reinterpret_cast<MEASUREITEMSTRUCT *>(l);
        if (item.CtlType == ODT_COMBOBOX) {
            item.itemHeight = self->D(28);
            return TRUE;
        }
    }
    if (m == WM_CTLCOLORDLG || m == WM_CTLCOLORSTATIC || m == WM_CTLCOLORBTN || m == WM_CTLCOLOREDIT ||
        m == WM_CTLCOLORLISTBOX) {
        auto dc = reinterpret_cast<HDC>(w);
        const bool field = m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, c.text);
        SetBkColor(dc, field ? c.field : c.surface);
        return reinterpret_cast<INT_PTR>(field ? data->field : data->surface);
    }
    if (m == WM_CLOSE) {
        EndDialog(h, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}
} // namespace serialctl
