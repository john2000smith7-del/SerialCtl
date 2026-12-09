#pragma once
#include "AiProtocol.h"
#include <cwctype>

namespace serialctl::ai {
// V1.0.9 accidentally stored each record as three adjacent [key, value]
// arrays. Read both layouts without treating local storage errors as wire errors.
inline bool ValidHistoryRecord(const Json &record) {
    if (!record.is_object())
        return false;
    for (const auto *field : {"id", "title", "profile"})
        if (!record.contains(field) || !record[field].is_string())
            return false;
    return !record["id"].get_ref<const std::string &>().empty() &&
           !record["profile"].get_ref<const std::string &>().empty();
}
inline Json NormalizeHistory(const Json &stored, bool strict = false) {
    Json result = Json::array();
    if (!stored.is_array())
        return strict ? Json(nullptr) : result;
    const char *fields[] = {"id", "title", "profile"};
    for (size_t index = 0; index < stored.size(); ++index) {
        if (result.size() == 100) return strict ? Json(nullptr) : result;
        Json record;
        if (stored[index].is_object())
            record = stored[index];
        else if (index + 2 < stored.size()) {
            record = Json::object();
            bool complete = true;
            for (size_t field = 0; field < 3; ++field) {
                const auto &pair = stored[index + field];
                if (!pair.is_array() || pair.size() != 2 || pair[0] != fields[field] || !pair[1].is_string()) {
                    complete = false;
                    break;
                }
                record[fields[field]] = pair[1];
            }
            if (!complete && strict) return nullptr;
            if (!complete)
                continue;
            index += 2;
        }
        if (ValidHistoryRecord(record))
            result.push_back(std::move(record));
        else if (strict)
            return nullptr;
    }
    return result;
}
inline bool RenameHistory(Json &entries, const std::string &id, const std::string &profile,
                          const std::string &title) {
    if (!entries.is_array() || title.empty()) return false;
    Json *match = nullptr;
    for (auto &entry : entries) {
        if (entry.at("id") != id || entry.at("profile") != profile) continue;
        if (match) return false;
        match = &entry;
    }
    if (!match) return false;
    (*match)["title"] = title;
    return true;
}
inline bool HistoryTitleHasText(const std::wstring &title) {
    return std::any_of(title.begin(), title.end(), [](wchar_t ch) {
        // Unicode White_Space in addition to the C runtime's ASCII whitespace.
        return !std::iswspace(ch) && ch != 0x85 && ch != 0xa0 && ch != 0x1680 &&
               !(ch >= 0x2000 && ch <= 0x200a) && ch != 0x2028 && ch != 0x2029 &&
               ch != 0x202f && ch != 0x205f && ch != 0x3000;
    });
}
inline Json RememberHistory(const Json &stored, const std::string &id, const std::string &title,
                            const std::string &profile) {
    auto entries = NormalizeHistory(stored);
    Json record = {{"id", id}, {"title", title}, {"profile", profile}};
    if (!ValidHistoryRecord(record))
        return entries;
    for (auto it = entries.begin(); it != entries.end();)
        if (it->at("id") == id && it->at("profile") == profile)
            it = entries.erase(it);
        else
            ++it;
    // Pass a Json object explicitly: the initializer-list insert overload
    // would insert three pair arrays and corrupt the next conversation.
    entries.insert(entries.begin(), record);
    if (entries.size() > 100)
        entries.erase(entries.end() - 1);
    return entries;
}
} // namespace serialctl::ai
