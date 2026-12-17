#pragma once

namespace serialctl::qt {
inline constexpr wchar_t PowerWorkerArgument[] = L"--serialctl-power-worker";
int RunPowerWorker();
int ResolveWorkerHost(const wchar_t* host);
}
