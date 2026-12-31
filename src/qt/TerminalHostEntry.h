#pragma once

namespace serialctl::qt {
inline constexpr wchar_t TerminalWorkerArgument[] = L"--serialctl-terminal-worker";
inline constexpr wchar_t CmdBridgeArgument[] = L"--serialctl-cmd-bridge";
int RunTerminalWorker(int count, wchar_t** args);
}
