#pragma once
#include <array>
#include <cstdint>
#include <cwchar>
#include <windows.h>
namespace serialctl {
inline constexpr std::array<std::uint8_t, 8> SerialF2Payload() {
    return {{'2', '3', '2', 's', 't', 'a', 'r', 't'}};
}
inline constexpr std::uint32_t FlipRegisterBit(std::uint32_t value, unsigned bit) {
    return bit < 32 ? value ^ (std::uint32_t{1} << bit) : value;
}
} // namespace serialctl

namespace serialctl::shortcuts {
enum Action : size_t { Save, ClearScreen, Timestamp, OpenLastLog, Import, SelectAll, Run,
    Find, SendToAi, Copy, PasteEditor, PasteTerminal, PasteAlternate, NextPane, PreviousPane,
    SftpPath, SftpDelete, Cut, Undo, Redo, Count };
enum Modifier : unsigned { Ctrl = 1, Shift = 2, Alt = 4 };
using Bindings = std::array<unsigned, Count>;
constexpr unsigned Chord(unsigned key, unsigned modifiers = 0) { return key | (modifiers << 8); }
inline constexpr Bindings Defaults{Chord('S', Ctrl), Chord('C', Ctrl | Shift), Chord('T', Ctrl | Shift), Chord('O', Ctrl),
    Chord('O', Ctrl), Chord('A', Ctrl), Chord(VK_RETURN, Ctrl), Chord('F', Ctrl), Chord('A', Ctrl | Shift),
    Chord('C', Ctrl), Chord('V', Ctrl), Chord('V', Ctrl | Shift), Chord(VK_INSERT, Shift),
    Chord(VK_F6, Ctrl), Chord(VK_F6, Ctrl | Shift), Chord('L', Ctrl), Chord(VK_DELETE),
    Chord('X', Ctrl), Chord('Z', Ctrl), Chord('Y', Ctrl)};
inline constexpr const wchar_t* Names[] = {L"保存", L"清屏", L"毫秒时间戳", L"打开上次保存位置",
    L"导入命令笔记", L"全选（编辑区）", L"执行命令（编辑区）", L"查找终端", L"发送选区到 AI",
    L"复制 / 终端中断", L"粘贴（编辑区）", L"粘贴（终端）", L"粘贴（终端备用）", L"下一窗格", L"上一窗格",
    L"编辑 SFTP 路径", L"删除 SFTP 项", L"剪切（编辑区）", L"撤销（编辑区）", L"重做（编辑区）"};
inline constexpr const wchar_t* IniKeys[] = {L"Save", L"ClearScreen", L"Timestamp", L"OpenLastLog", L"Import",
    L"SelectAll", L"Run", L"Find", L"SendToAi", L"Copy", L"PasteEditor", L"PasteTerminal", L"PasteAlternate",
    L"NextPane", L"PreviousPane", L"SftpPath", L"SftpDelete", L"Cut", L"Undo", L"Redo"};
enum Scope : unsigned { Editor = 1, Terminal = 2, Sftp = 4, Other = 8 };
inline constexpr unsigned Scopes[] = {Editor | Terminal, Terminal, Terminal, Terminal, Editor, Editor, Editor,
    Terminal, Terminal, Editor | Terminal, Editor, Terminal, Terminal, 15, 15, Sftp, Sftp, Editor, Editor, Editor};
static_assert(std::size(Names) == Count && std::size(IniKeys) == Count && std::size(Scopes) == Count);
inline unsigned Current(unsigned key) {
    return Chord(key, ((GetKeyState(VK_CONTROL) & 0x8000) ? Ctrl : 0u) |
                      ((GetKeyState(VK_SHIFT) & 0x8000) ? Shift : 0u) |
                      ((GetKeyState(VK_MENU) & 0x8000) ? Alt : 0u));
}
inline bool KeyDown(UINT message) { return message == WM_KEYDOWN || message == WM_SYSKEYDOWN; }
inline bool FirstPress(LPARAM flags) { return !(flags & (1LL << 30)); }
inline const wchar_t* Reserved(unsigned chord, Action = Count) {
    const unsigned key = chord & 0xff, mods = chord >> 8;
    if (key == VK_F2) return L"原有 F2 行为";
    if (key == VK_APPS || (key == VK_F10 && (mods & Shift))) return L"上下文菜单 / 设置";
    if ((mods & Ctrl) && (key == VK_INSERT || key == 'B' ||
        key == 'I' || key == 'U' || key == VK_BACK || key == VK_DELETE)) return L"命令编辑";
    if ((mods & Shift) && (key == VK_LEFT || key == VK_RIGHT || key == VK_UP ||
        key == VK_DOWN || key == VK_HOME || key == VK_END || key == VK_PRIOR ||
        key == VK_NEXT || key == VK_DELETE)) return L"选区 / 历史滚动 / 剪切";
    if (key == VK_TAB || key == VK_ESCAPE || (key == VK_F4 && (mods & Alt))) return L"窗口或焦点导航";
    return nullptr;
}
inline bool Recordable(unsigned chord) {
    const unsigned key = chord & 0xff, mods = chord >> 8;
    if (mods > (Ctrl | Shift | Alt)) return false;
    if (key >= VK_F1 && key <= VK_F24) return (mods & Alt) == 0;
    if (chord == Chord(VK_DELETE) || chord == Chord(VK_INSERT, Shift)) return true;
    // Preserve ordinary text, IME input, and AltGr combinations.
    return (mods & (Ctrl | Alt)) == Ctrl &&
        ((key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z') ||
         key == VK_RETURN || key == VK_BACK || key == VK_DELETE || key == VK_INSERT);
}
inline bool Valid(const Bindings& bindings) {
    for (size_t i = 0; i < Count; ++i) {
        const auto chord = bindings[i];
        if (!chord) continue;
        if (!Recordable(chord) || Reserved(chord, static_cast<Action>(i))) return false;
        for (size_t j = 0; j < i; ++j)
            if (bindings[j] == chord && (Scopes[j] & Scopes[i])) return false;
    }
    return true;
}
inline Bindings Read(const wchar_t* path) {
    auto bindings = Defaults;
    for (size_t i = 0; i < Count; ++i) {
        wchar_t value[16]{};
        if (!GetPrivateProfileStringW(L"Shortcuts", IniKeys[i], L"", value, 16, path)) continue;
        wchar_t* tail = nullptr;
        const auto parsed = std::wcstoul(value, &tail, 10);
        if (tail != value && !*tail && parsed < 0x800) bindings[i] = parsed;
    }
    return Valid(bindings) ? bindings : Defaults;
}
} // namespace serialctl::shortcuts
