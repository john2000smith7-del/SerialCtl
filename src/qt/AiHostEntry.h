#pragma once

namespace serialctl::qt {
inline constexpr char AiWorkerArgument[] = "--serialctl-ai-worker";
int RunAiWorker(int modeCount, char** modes);
}
