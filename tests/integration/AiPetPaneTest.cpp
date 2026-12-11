#include "AiPetPane.h"
#include "UiTestEvidence.h"
#include <commctrl.h>
#include <iostream>
#include <stdexcept>
using namespace serialctl;
namespace {
void Check(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}
std::wstring evidenceName;
bool menuTest = false, cornerMenuTest = false, saveDialog = false, modalObserved = false, modalFits = true;
struct OwnerClickProbe {
    unsigned downs = 0, ups = 0;
    static LRESULT CALLBACK Observe(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& probe = *reinterpret_cast<OwnerClickProbe*>(data);
        if (message == WM_LBUTTONDOWN) ++probe.downs;
        if (message == WM_LBUTTONUP) ++probe.ups;
        return DefSubclassProc(window,message,w,l);
    }
};
HWND FindNative(const wchar_t *cls) {
    struct Search {
        const wchar_t *cls;
        HWND found = nullptr;
    } search{cls};
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND h, LPARAM l) -> BOOL {
            auto &q = *reinterpret_cast<Search *>(l);
            wchar_t cls[64]{};
            GetClassNameW(h, cls, 64);
            if (wcscmp(cls, q.cls) == 0 && IsWindowVisible(h)) {
                q.found = h;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}
void CALLBACK ModalTimer(HWND, UINT, UINT_PTR timer, DWORD) {
    HWND h = FindNative(menuTest ? L"SerialCtlPetMenu" : L"#32770");
    if (!h)
        return;
    modalObserved = true;
    if (!menuTest) {
        RECT r{};
        GetWindowRect(h, &r);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &monitor);
        modalFits = r.left >= monitor.rcWork.left && r.top >= monitor.rcWork.top && r.right <= monitor.rcWork.right &&
                    r.bottom <= monitor.rcWork.bottom;
    }
    KillTimer(nullptr, timer);
    if (cornerMenuTest) {
        RECT r0{};
        GetWindowRect(h, &r0);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
        SendMessageW(h, WM_MOUSEMOVE, 0, MAKELPARAM(60, 56));
        RECT r1{};
        GetWindowRect(h, &r1);
        Check(r1.right == r0.right && r1.left < r0.left,
              "Opening submenu near right screen edge must keep main menu pinned");
        Check(r1.left >= mi.rcWork.left && r1.top >= mi.rcWork.top &&
                  r1.right <= mi.rcWork.right && r1.bottom <= mi.rcWork.bottom,
              "Submenu escaped monitor work area");
        SendMessageW(h, WM_MOUSEMOVE, 0, MAKELPARAM(r0.left + 60 - r1.left, r0.top + 24 - r1.top));
        RECT r2{};
        GetWindowRect(h, &r2);
        Check(EqualRect(&r0, &r2), "Closing submenu must keep main menu at its exact anchor");
        PostMessageW(h, WM_KEYDOWN, VK_ESCAPE, 0);
        return;
    }
    if (menuTest) {
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 0);
        SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 0);
    }
    ui_test::SaveUiEvidence(h, evidenceName);
    if (menuTest)
        PostMessageW(h, WM_KEYDOWN, VK_ESCAPE, 0);
    else {
        if (saveDialog)
            SendDlgItemMessageW(h, 103, BM_SETCHECK, BST_UNCHECKED, 0);
        PostMessageW(h, WM_COMMAND, saveDialog ? IDOK : IDCANCEL, 0);
    }
}
} // namespace
namespace serialctl {
struct AiPetPaneTestAccess {
    static void RenderCharacters(AiPetPane &pane) {
        for (const auto character : {pet::Character::Whale, pet::Character::Lulu, pet::Character::Cat}) {
            auto prefs = pane.Preferences();
            prefs.character = character;
            prefs.opening = false;
            pane.model_.Configure(prefs, 100);
            pane.Present(true, true);
            SetWindowPos(pane.Handle(), nullptr, 0, 0, 220, pane.DesiredHeight(), SWP_NOZORDER | SWP_SHOWWINDOW);
            for (const bool dark : {false, true}) {
                pane.Theme(dark);
                const auto actions = pet::ActionsFor(character);
                for (unsigned i = 0; i < actions.count; ++i) {
                    pane.model_.Play(actions.items[i].action, 100);
                    pane.sample_ = pane.model_.At(400);
                    if (character == pet::Character::Cat) {
                        const unsigned basePose = pet::PoseFor(character, actions.items[i].action);
                        const unsigned tile = pane.catImage_->bitmap->GetWidth() / 8;
                        for (unsigned f = 0; f < pet::CatFramesPerAction; ++f) {
                            const unsigned cell = (basePose - pet::CatPoseBase) + f;
                            Gdiplus::Color pixel;
                            unsigned opaque = 0;
                            for (unsigned y = 0; y < tile; y += 5)
                                for (unsigned x = 0; x < tile; x += 5) {
                                    pane.catImage_->bitmap->GetPixel((cell % 8) * tile + x, (cell / 8) * tile + y, &pixel);
                                    if (pixel.GetAlpha() > 128) ++opaque;
                                }
                            Check(opaque > 50, "Animated cat action frame is missing embedded sprite pixels");
                        }
                    } else {
                        const unsigned pose = pane.sample_.pose;
                        const auto &atlas = pose < 36 ? pane.image_ : pane.actionImage_;
                        const unsigned cell = pose < 36 ? pose : pose - 36;
                        Gdiplus::Color pixel;
                        const unsigned tile = atlas->bitmap->GetWidth() / 8;
                        unsigned opaque = 0;
                        for (unsigned y = 0; y < tile; y += 5)
                            for (unsigned x = 0; x < tile; x += 5) {
                                atlas->bitmap->GetPixel((cell % 8) * tile + x, (cell / 8) * tile + y, &pixel);
                                if (pixel.GetAlpha() > 128) ++opaque;
                            }
                        Check(opaque > 50, "Selected action is missing embedded sprite pixels");
                    }
                    const auto dc = GetDC(pane.Handle());
                    pane.Paint(dc);
                    ReleaseDC(pane.Handle(), dc);
                    Check(pane.sprite_.top > 0 && pane.sprite_.left >= 0 && pane.sprite_.right <= 220,
                          "Selected companion exceeded the dock");
                }
                pane.model_.Stop(500);
                pane.model_.SetActivity(pet::Activity::Working, 500);
                pane.sample_ = pane.model_.At(600);
                const std::wstring name = L"v223-companion-" + std::to_wstring(static_cast<int>(character)) +
                                          (dark ? L"-dark.png" : L"-light.png");
                ui_test::SaveUiEvidence(pane.Handle(), name, [&](HDC dc) { pane.Paint(dc); });
            }
        }
        const unsigned actionTile = pane.actionImage_->bitmap->GetWidth() / 8;
        for (unsigned oldSlot = 27; oldSlot < 39; ++oldSlot) {
            unsigned opaqueOld = 0;
            for (unsigned y = 0; y < actionTile; y += 2)
                for (unsigned x = 0; x < actionTile; x += 2) {
                    Gdiplus::Color pixel;
                    pane.actionImage_->bitmap->GetPixel((oldSlot % 8) * actionTile + x, (oldSlot / 8) * actionTile + y, &pixel);
                    if (pixel.GetAlpha() > 0) ++opaqueOld;
                }
            Check(opaqueOld == 0, "Legacy cat sprite must be deleted from ai-pet-actions.png");
        }
        {
            Check(pane.whalePack_.loaded && pane.luluPack_.loaded &&
                  pane.kittyPack_.loaded && pane.redCatPack_.loaded,
                  "Expected all 4 external pet asset packs to load from local-pet-assets/packs");
            for (const auto ch : {pet::Character::Whale, pet::Character::Lulu,
                                  pet::Character::HelloKitty, pet::Character::RedScarfCat}) {
                auto prefs = pane.Preferences();
                prefs.character = ch;
                prefs.opening = false;
                for (const int sz : {96, 120, 144}) {
                    prefs.size = sz;
                    pane.model_.Configure(prefs, 700);
                    pane.model_.Stop(700);
                    pane.model_.SetActivity(pet::Activity::Working, 700);
                    pane.sample_ = pane.model_.At(860);
                    pane.walking_ = false;
                    pane.Theme(false);
                    SetWindowPos(pane.Handle(), nullptr, 0, 0, 220, pane.DesiredHeight(), SWP_NOZORDER | SWP_SHOWWINDOW);
                    const std::wstring prefix = L"pack-" + std::to_wstring(static_cast<int>(ch)) + L"-" + std::to_wstring(sz);
                    ui_test::SaveUiEvidence(pane.Handle(), prefix + L"-light.png", [&](HDC dc) { pane.Paint(dc); });
                    if (sz == 144) {
                        pane.Theme(true);
                        ui_test::SaveUiEvidence(pane.Handle(), prefix + L"-dark.png", [&](HDC dc) { pane.Paint(dc); });
                    }
                }
            }
            // Whale retains original Boxing from built-in spritesheet
            {
                auto prefs = pane.Preferences();
                prefs.character = pet::Character::Whale;
                prefs.opening = false;
                pane.model_.Configure(prefs, 900);
                pane.model_.Play(pet::Action::Boxing, 900);
                pane.sample_ = pane.model_.At(5200);
                double anchor = 0;
                Check(pane.ResolvePackFrame(5200, anchor) == nullptr, "Whale Boxing must retain built-in spritesheet");
            }
            // Hello Kitty greet bow & Red Scarf Cat gift
            {
                auto prefs = pane.Preferences();
                prefs.character = pet::Character::HelloKitty;
                prefs.opening = false;
                pane.model_.Configure(prefs, 900);
                pane.model_.Play(pet::Action::Wave, 900);
                pane.sample_ = pane.model_.At(1350);
                pane.Theme(false);
                ui_test::SaveUiEvidence(pane.Handle(), L"pack-kitty-greet.png", [&](HDC dc) { pane.Paint(dc); });
                prefs.character = pet::Character::RedScarfCat;
                pane.model_.Configure(prefs, 900);
                pane.model_.Play(pet::Action::Treat, 900);
                pane.sample_ = pane.model_.At(1350);
                ui_test::SaveUiEvidence(pane.Handle(), L"pack-redcat-gift.png", [&](HDC dc) { pane.Paint(dc); });
            }
            SetEnvironmentVariableW(L"SERIALCTL_PET_PACKS_DIR", L"C:\\serialctl-missing-pet-packs");
            pane.LoadExternalPetPacks();
            Check(!pane.whalePack_.loaded && !pane.luluPack_.loaded &&
                  !pane.kittyPack_.loaded && !pane.redCatPack_.loaded,
                  "Missing external pet packs must fall back cleanly");
            SetEnvironmentVariableW(L"SERIALCTL_PET_PACKS_DIR", nullptr);
            pane.LoadExternalPetPacks();
            Check(pane.whalePack_.loaded && pane.luluPack_.loaded &&
                  pane.kittyPack_.loaded && pane.redCatPack_.loaded,
                  "Restoring external pet packs must reload all 4 packs");
        }
    }
    static void Run(AiPetPane &pane, HWND parent) {
        const auto original = pane.Preferences();
        for (int dpi : {96, 120, 144, 192})
            for (bool dark : {false, true})
                for (int size : {96, 120, 144}) {
                    pane.dpi_ = dpi;
                    pane.dark_ = dark;
                    auto p = original;
                    p.size = size;
                    p.opening = false;
                    pane.model_.Configure(p, 100);
                    pane.model_.Page(true, 100);
                    const int width = MulDiv(148, dpi, 96), height = pane.DesiredHeight();
                    SetWindowPos(pane.Handle(), nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_SHOWWINDOW);
                    pane.Present(true, true);
                    for (auto activity : {pet::Activity::Idle, pet::Activity::Thinking, pet::Activity::Working,
                                          pet::Activity::Done, pet::Activity::Failed}) {
                        pane.model_.SetActivity(activity, 100);
                        pane.sample_ = pane.model_.At(101);
                        HDC dc = GetDC(pane.Handle());
                        pane.Paint(dc);
                        ReleaseDC(pane.Handle(), dc);
                        Check(pane.sprite_.top >= MulDiv(28, dpi, 96), "Pet overlaps its status bubble");
                        Check(pane.sprite_.left >= -2 && pane.sprite_.right <= width + 2,
                              "Pet exceeds the connection lane");
                    }
                    if (size == 96) {
                        ui_test::SaveUiEvidence(
                            pane.Handle(), L"v208-pet-" + std::to_wstring(dpi) + (dark ? L"-dark.png" : L"-light.png"),
                            [&](HDC dc) { pane.Paint(dc); });
                        pane.hover_ = true;
                        ui_test::SaveUiEvidence(pane.Handle(),
                                                L"v208-pet-hover-" + std::to_wstring(dpi) +
                                                    (dark ? L"-dark.png" : L"-light.png"),
                                                [&](HDC dc) { pane.Paint(dc); });
                        Check(IsRectEmpty(&pane.menu_), "Removed ellipsis menu still has a hit target");
                        pane.hover_ = false;
                    }
                }
        for (int dpi : {96, 120, 144, 192})
            for (bool dark : {false, true}) {
                pane.model_.Configure(original, GetTickCount64());
                pane.dpi_ = dpi;
                pane.Theme(dark);
                const auto old = pane.font_;
                pane.font_ =
                    CreateFontW(-MulDiv(15, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
                evidenceName = L"v208-pet-settings-" + std::to_wstring(dpi) + (dark ? L"-dark.png" : L"-light.png");
                menuTest = false;
                saveDialog = false;
                SetTimer(nullptr, 0, 50, ModalTimer);
                pane.SettingsDialog();
                Check(modalFits, "Pet settings escaped the monitor work area at high DPI");
                Check(pane.Preferences().opening == original.opening, "Cancel modified pet settings");
                DeleteObject(pane.font_);
                pane.font_ = old;
            }
        pane.dpi_ = 96;
        pane.Theme(false);
        pane.model_.Configure(original, 100);
        for (bool dark : {false, true}) {
            pane.Theme(dark);
            menuTest = true;
            cornerMenuTest = false;
            evidenceName = dark ? L"v208-pet-menu-dark.png" : L"v208-pet-menu-light.png";
            SetTimer(nullptr, 0, 50, ModalTimer);
            modalObserved = false;
            SetForegroundWindow(parent);
            SetActiveWindow(parent);
            SetFocus(pane.Handle());
            pane.ShowMenu({60, 80});
            Check(modalObserved, "Pet action menu did not remain open for interaction");
        }
        {
            MONITORINFO mi{sizeof(mi)};
            GetMonitorInfoW(MonitorFromWindow(parent, MONITOR_DEFAULTTONEAREST), &mi);
            menuTest = true;
            cornerMenuTest = true;
            SetTimer(nullptr, 0, 50, ModalTimer);
            modalObserved = false;
            SetForegroundWindow(parent);
            SetActiveWindow(parent);
            SetFocus(pane.Handle());
            pane.ShowMenu({mi.rcWork.right - 16, mi.rcWork.bottom - 16});
            Check(modalObserved, "Corner pet menu regression did not execute");
            cornerMenuTest = false;
        }
        menuTest = false;
        saveDialog = true;
        evidenceName = L"v208-pet-settings-save.png";
        SetTimer(nullptr, 0, 50, ModalTimer);
        pane.SettingsDialog();
        Check(!pane.Preferences().opening, "Save did not persist opening preference");
        pane.model_.Configure(original, 100);
        pane.model_.Page(false, 100);
        pane.model_.Page(true, 200);
        Check(pane.model_.OpeningDue() == 4200, "Opening was not scheduled four seconds after entry");
        pane.model_.Page(true, 300);
        Check(pane.model_.OpeningDue() == 4200, "Layout reset opening delay");
        pane.sample_ = pane.model_.At(4200);
        Check(pane.sample_.opening, "Opening did not start");
        for (unsigned elapsed = 0; elapsed < 8000; elapsed += 40) {
            pane.sample_ = pane.model_.At(4200 + elapsed);
            Check(pane.sample_.pose != 16, "Rejected double-punch pose returned");
        }
        pane.model_.At(12200);
        Check(pane.model_.CurrentAction() == pet::Action::None, "Opening did not finish");
        pane.model_.Page(false, 12300);
        pane.model_.Page(true, 12400);
        pane.model_.Page(false, 12500);
        Check(!pane.model_.At(17000).manual, "Leaving AI did not cancel opening");
        pane.model_.Page(true, 18000);
        pane.model_.Play(pet::Action::Wave, 18001);
        pane.model_.SetActivity(pet::Activity::Working, 18100);
        Check(pane.model_.At(20000).pose == pet::PoseFor(pet::Character::Whale, pet::Action::Work), "Latest AI state was not restored");
        pane.model_.Configure(original, GetTickCount64());
        pane.model_.Stop(GetTickCount64());
        // The new 144px default needs room for the unchanged 8px drag assertion.
        SetWindowPos(pane.Handle(), nullptr, 0, 0, 200, pane.DesiredHeight(), SWP_NOZORDER | SWP_SHOWWINDOW);
        pane.sample_ = pane.model_.At(GetTickCount64());
        {
            HDC dc = GetDC(pane.Handle());
            pane.Paint(dc);
            ReleaseDC(pane.Handle(), dc);
        }
        const POINT grab{(pane.sprite_.left + pane.sprite_.right) / 2, (pane.sprite_.top + pane.sprite_.bottom) / 2};
        SendMessageW(pane.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(grab.x, grab.y));
        auto focusPixel = [&] {
            HDC dc = GetDC(pane.Handle());
            pane.Paint(dc);
            const auto pixel = GetPixel(dc, 2, pane.DesiredHeight() / 2);
            ReleaseDC(pane.Handle(), dc);
            return pixel;
        };
        const auto mousePixel = focusPixel();
        Check(mousePixel == UiTheme(pane.dark_).surface, "Mouse activation left a keyboard focus outline");
        SendMessageW(pane.Handle(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(grab.x + 8, grab.y));
        {
            HDC dc = GetDC(pane.Handle());
            pane.Paint(dc);
            ReleaseDC(pane.Handle(), dc);
        }
        Check((pane.sprite_.left + pane.sprite_.right) / 2 >= grab.x + 6, "Pet dragging did not follow the mouse");
        SendMessageW(pane.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(grab.x + 8, grab.y));
        Check(pane.model_.CurrentAction() == pet::Action::None, "Dragging unexpectedly started an action");
        SendMessageW(pane.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
        Check(focusPixel() != mousePixel, "Keyboard activation lost its focus cue");
        pane.Present(false, false);
        Check(!pane.available_, "Hidden component retained active timer state");
        pane.Present(true, true);
        EnableWindow(parent, FALSE);
        pane.Tick();
        Check(!pane.sample_.opening, "Modal dialog started opening");
        EnableWindow(parent, TRUE);
        pane.Present(false, false);
        pane.model_.Configure(original, GetTickCount64());
        SetWindowPos(pane.Handle(), nullptr, 0, 0, 148, pane.DesiredHeight(), SWP_NOZORDER | SWP_SHOWWINDOW);
        pane.Present(true, true);
        const auto entry = GetTickCount64();
        bool observedOpening = false;
        while (GetTickCount64() - entry < 4400) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (pane.sample_.opening) {
                Check(GetTickCount64() - entry >= 3900, "Native timer opened too early");
                observedOpening = true;
                break;
            }
            Sleep(5);
        }
        Check(observedOpening, "Native timer failed to play opening after four seconds");
        pane.Present(false, false);
        auto desktop = original;
        desktop.desktop = true; desktop.opening = false;
        pane.model_.Configure(desktop, GetTickCount64());
        pane.Present(true, true); pane.Tick();
        Check(!(GetWindowLongPtrW(pane.Handle(), GWL_STYLE) & WS_CHILD) && GetWindow(pane.Handle(), GW_OWNER) == nullptr,
              "Desktop pet retained a minimizing owner or child style");
        Check((GetWindowLongPtrW(pane.Handle(), GWL_EXSTYLE) & (WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) ==
              (WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE), "Desktop presentation lost transparency/no-activation styles");
        Check(pane.desktopPixels_ && static_cast<unsigned char *>(pane.desktopPixels_)[3] == 0,
              "Transparent desktop corner has an opaque rectangular background");
        {
            const auto pixels = static_cast<unsigned char *>(pane.desktopPixels_);
            bool visible = false;
            for (LONG i = 0; i < pane.desktopCanvas_.cx * pane.desktopCanvas_.cy; ++i) if (pixels[i * 4 + 3]) { visible = true; break; }
            Check(visible, "Layered pet rendered a completely transparent frame");
        }
        const auto foreground = GetForegroundWindow();
        ShowWindow(parent, SW_MINIMIZE); pane.Tick();
        Check(IsWindowVisible(pane.Handle()), "Main-window minimization hid the unowned desktop pet");
        pane.Present(false, false); pane.Tick();
        Check(IsWindowVisible(pane.Handle()) && pane.model_.Active(), "Leaving AI hid the desktop pet");
        Check(GetForegroundWindow() != pane.Handle(), "Background pet animation stole activation");
        ShowWindow(parent, SW_RESTORE);
        if (foreground && IsWindow(foreground)) SetForegroundWindow(foreground);
        POINT roamingCursor{};
        GetCursorPos(&roamingCursor);
        MONITORINFO roamingMonitor{sizeof(roamingMonitor)};
        GetMonitorInfoW(MonitorFromWindow(parent, MONITOR_DEFAULTTONEAREST), &roamingMonitor);
        const POINT outsideOwner{roamingMonitor.rcWork.right - 2, roamingMonitor.rcWork.top + 2};
        SetCursorPos(outsideOwner.x, outsideOwner.y);
        auto roaming = pane.Preferences();
        roaming.desktopX=240;roaming.desktopY=240;roaming.roaming=true;
        pane.model_.Configure(roaming,GetTickCount64());pane.model_.Stop(GetTickCount64());
        pane.model_.SetActivity(pet::Activity::Idle,GetTickCount64());
        pane.hover_=false;pane.roamOffset_={};pane.roaming_={};pane.PlaceDesktop();pane.Tick();
        RECT roamBefore{},roamAfter{};GetWindowRect(pane.Handle(),&roamBefore);
        for(int step=0;step<5;++step){Sleep(80);pane.Tick();}
        GetWindowRect(pane.Handle(),&roamAfter);
        Check(roamAfter.left > roamBefore.left && roamAfter.top != roamBefore.top,
              "Desktop idle roaming must move the real layered window on both axes");
        const HWND previousForeground = GetForegroundWindow();
        const auto activateOwner = [](HWND target, POINT point) {
            EnableWindow(target, TRUE);
            SetWindowPos(target, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            Check(WindowFromPoint(point) == target, "Native owner click is covered by another window");
            Check(SetCursorPos(point.x, point.y) != FALSE, "Cannot position the real owner click");
            OwnerClickProbe probe;
            Check(SetWindowSubclass(target,OwnerClickProbe::Observe,0x219d,reinterpret_cast<DWORD_PTR>(&probe))!=FALSE,
                  "Cannot observe real owner mouse input");
            mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
            mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
            const auto deadline = GetTickCount64() + 2000;
            // Already being foreground does not mean the injected mouse pair
            // has been dispatched. Always observe the actual button release.
            while ((GetForegroundWindow() != target || !probe.ups) && GetTickCount64() < deadline) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                Sleep(5);
            }
            RemoveWindowSubclass(target,OwnerClickProbe::Observe,0x219d);
            Check(probe.downs==1 && probe.ups==1, "Real owner interaction was not processed exactly once");
            Check(GetForegroundWindow() == target, "Real mouse did not activate the native owner fixture");
        };
        POINT ownerPoint{24, 24};
        ClientToScreen(parent, &ownerPoint);
        activateOwner(parent, ownerPoint);
        pane.Tick();
        RECT ownerInteractionBefore{}, ownerInteractionPosition{};
        GetWindowRect(pane.Handle(), &ownerInteractionBefore);
        for (int step = 0; step < 3; ++step) { Sleep(80); pane.Tick(); }
        GetWindowRect(pane.Handle(), &ownerInteractionPosition);
        if (!EqualRect(&ownerInteractionPosition, &ownerInteractionBefore)) {
            POINT actualPointer{};GetCursorPos(&actualPointer);
            RECT actualOwner{};GetWindowRect(parent,&actualOwner);
            std::cerr << "Owner pause observed: foreground=" << GetForegroundWindow()
                      << " owner=" << parent << " cursor=" << actualPointer.x << ',' << actualPointer.y
                      << " owner_bounds=" << actualOwner.left << ',' << actualOwner.top << ',' << actualOwner.right << ',' << actualOwner.bottom
                      << " pet_before=" << ownerInteractionBefore.left << ',' << ownerInteractionBefore.top
                      << " pet_after=" << ownerInteractionPosition.left << ',' << ownerInteractionPosition.top
                      << " roam_offset=" << pane.roamOffset_.x << " walking=" << pane.walking_ << '\n';
        }
        Check(EqualRect(&ownerInteractionPosition, &ownerInteractionBefore),
              "Active owner interaction did not pause the real desktop pet");
        roamAfter = ownerInteractionPosition;

        HWND ownedPopup = CreateWindowExW(WS_EX_TOOLWINDOW, L"SerialCtlPetNativeTestOwner",
            L"Owned pet pause fixture", WS_POPUP | WS_CAPTION | WS_VISIBLE,
            roamingMonitor.rcWork.right - 180, roamingMonitor.rcWork.top + 40, 160, 120,
            parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(ownedPopup != nullptr, "Cannot create the owned dialog interaction fixture");
        POINT popupPoint{24, 24};
        ClientToScreen(ownedPopup, &popupPoint);
        RECT mainBounds{};
        GetWindowRect(parent, &mainBounds);
        Check(!PtInRect(&mainBounds, popupPoint), "Owned dialog fixture did not extend beyond the main window");
        activateOwner(ownedPopup, popupPoint);
        pane.Tick();
        RECT popupBefore{}, popupAfter{};
        GetWindowRect(pane.Handle(), &popupBefore);
        for (int step = 0; step < 3; ++step) { Sleep(80); pane.Tick(); }
        GetWindowRect(pane.Handle(), &popupAfter);
        Check(EqualRect(&popupBefore, &popupAfter),
              "Owned dialog interaction outside the main window did not pause desktop roaming");
        roamAfter = popupAfter;
        DestroyWindow(ownedPopup);
        SetWindowPos(parent, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetCursorPos(outsideOwner.x, outsideOwner.y);
        if (previousForeground && IsWindow(previousForeground)) SetForegroundWindow(previousForeground);
        pane.model_.SetActivity(pet::Activity::Working,GetTickCount64());Sleep(80);pane.Tick();
        RECT workingPosition{};GetWindowRect(pane.Handle(),&workingPosition);
        Check(EqualRect(&workingPosition,&roamAfter),"AI work did not pause desktop roaming");
        roaming.roaming=false;roaming.desktopX=roamAfter.left;roaming.desktopY=roamAfter.top;
        pane.roamOffset_={};pane.model_.Configure(roaming,GetTickCount64());
        pane.model_.SetActivity(pet::Activity::Idle,GetTickCount64());Sleep(80);pane.Tick();
        GetWindowRect(pane.Handle(),&workingPosition);
        Check(EqualRect(&workingPosition,&roamAfter),"Disabling roaming moved the pet");
        SetCursorPos(roamingCursor.x, roamingCursor.y);
        POINT oldCursor{}; GetCursorPos(&oldCursor);
        const POINT grabDesktop{(pane.sprite_.left + pane.sprite_.right) / 2, (pane.sprite_.top + pane.sprite_.bottom) / 2};
        POINT screenPoint = grabDesktop; ClientToScreen(pane.Handle(), &screenPoint); SetCursorPos(screenPoint.x, screenPoint.y);
        const auto beforeDrag = pane.Preferences();
        SendMessageW(pane.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(grabDesktop.x, grabDesktop.y));
        SetCursorPos(screenPoint.x - 40, screenPoint.y - 30);
        SendMessageW(pane.Handle(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(grabDesktop.x - 40, grabDesktop.y - 30));
        SendMessageW(pane.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(grabDesktop.x - 40, grabDesktop.y - 30));
        Check(pane.Preferences().desktopX < beforeDrag.desktopX && pane.Preferences().desktopY < beforeDrag.desktopY,
              "Desktop dragging did not follow global mouse coordinates");
        SetCursorPos(oldCursor.x, oldCursor.y);
        for (bool dark : {false, true}) {
            pane.Theme(dark); pane.Tick();
            ui_test::SaveUiEvidence(pane.Handle(), dark ? L"v209-desktop-pet-dark.png" : L"v209-desktop-pet-light.png", [&](HDC dc) {
                RECT area{}; GetClientRect(pane.Handle(), &area);
                auto brush = CreateSolidBrush(UiTheme(dark).window); FillRect(dc, &area, brush); DeleteObject(brush);
                BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                AlphaBlend(dc, 0, 0, pane.desktopCanvas_.cx, pane.desktopCanvas_.cy, pane.desktopDc_,
                    0, 0, pane.desktopCanvas_.cx, pane.desktopCanvas_.cy, blend);
            });
        }
        desktop.desktopX = -100000; desktop.desktopY = 100000;
        pane.model_.Configure(desktop, GetTickCount64()); pane.PlaceDesktop();
        RECT positioned{}; GetWindowRect(pane.Handle(), &positioned);
        MONITORINFO mi{sizeof(mi)}; GetMonitorInfoW(MonitorFromWindow(pane.Handle(), MONITOR_DEFAULTTONEAREST), &mi);
        Check(positioned.left >= mi.rcWork.left && positioned.top >= mi.rcWork.top &&
              positioned.right <= mi.rcWork.right && positioned.bottom <= mi.rcWork.bottom,
              "Restored desktop position escaped a changed monitor work area");
        pane.model_.Configure(original, GetTickCount64()); pane.Present(true, true);
        Check((GetWindowLongPtrW(pane.Handle(), GWL_STYLE) & WS_CHILD) && GetParent(pane.Handle()) == parent,
              "Returning the desktop pet to its dock failed");
    }
};
} // namespace serialctl
int main(int argc, char **argv) {
    SetProcessDPIAware();
    INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&cc);
    Gdiplus::GdiplusStartupInput startup;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &startup, nullptr);
    HFONT font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    WNDCLASSW ownerClass{};
    ownerClass.lpfnWndProc = DefWindowProcW;
    ownerClass.hInstance = GetModuleHandleW(nullptr);
    ownerClass.lpszClassName = L"SerialCtlPetNativeTestOwner";
    ownerClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    ownerClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassW(&ownerClass)) return 1;
    HWND parent = CreateWindowExW(0, ownerClass.lpszClassName, L"Pet native fixture",
                                  WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 600, 700,
                                  nullptr, nullptr, ownerClass.hInstance, nullptr);
    int result = 0;
    {
        AiPetPane pane;
        try {
            pet::Settings docked; docked.desktop = false;
            Check(pane.Create(parent, font, false, docked), "Cannot decode embedded native pet asset");
            if (argc > 1 && std::string(argv[1]) == "--render-only") {
                AiPetPaneTestAccess::RenderCharacters(pane);
                std::cout << "AI pet: all 33 actions (48 animated cat frames) rendered in both themes PASS\n";
            } else {
                AiPetPaneTestAccess::Run(pane, parent);
                AiPetPaneTestAccess::RenderCharacters(pane);
                std::cout << "AI pet: native assets, both themes/four DPI scales, dock and state restoration PASS\n";
            }
        } catch (const std::exception &e) {
            std::cerr << e.what() << '\n';
            result = 1;
        }
        pane.Shutdown();
    }
    DestroyWindow(parent);
    DeleteObject(font);
    Gdiplus::GdiplusShutdown(token);
    return result;
}
