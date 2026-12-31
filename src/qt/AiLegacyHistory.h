#pragma once
#include "AiHistory.h"
#include "Workspace.h"
#include "Win32Helpers.h"
#include <array>

namespace serialctl::qt {
// Use the Win32 history layout without importing target bindings, filesystem
// permissions, local paths from a gateway, or other servers' conversation IDs.
inline ai::Json legacyHistory(const std::string& profile, const std::string& cwd,
                              bool local, bool gateway, HKEY root=HKEY_CURRENT_USER) {
    std::array<char,65536> buffer{};
    DWORD length=static_cast<DWORD>(buffer.size());
    const auto result=RegGetValueW(root,L"Software\\SerialCtl\\AI",L"Threads",RRF_RT_REG_BINARY,
                                    nullptr,buffer.data(),&length);
    auto out=ai::Json::array();
    if (result==ERROR_FILE_NOT_FOUND || result==ERROR_PATH_NOT_FOUND) return out;
    if (result!=ERROR_SUCCESS || profile.empty()) return nullptr;
    const auto records=ai::NormalizeHistory(
        ai::Json::parse(buffer.data(),buffer.data()+length,nullptr,false),true);
    if (!records.is_array()) return nullptr;
    for (const auto& record: records) {
        const auto stored=record.at("profile").get<std::string>();
        if (gateway ? stored!=profile : !ai::WorkspaceProfileMatches(stored,profile)) continue;
        if (!gateway) {
            if (record.contains("cwd") && !record["cwd"].is_string()) continue;
            const auto path=ai::StoredWorkspace(record);
            if (record.contains("cwd") && record["cwd"]!=path) continue;
            if (!path.empty() && !ai::ValidWorkspacePath(path,local)) continue;
            if (local && !path.empty()) {
                if (ai::NormalizeLocalWorkspacePathUtf8(path)!=ai::NormalizeLocalWorkspacePathUtf8(cwd)) continue;
            } else if (path!=cwd) continue;
        }
        out.push_back({{"id",record["id"]},{"title",record["title"]}});
    }
    return out;
}
}
