#pragma once

#include <QDir>
#include <QVariantMap>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace serialctl::qt {
inline QVariantMap legacyUiPreferences(const QString& directory) {
    QVariantMap defaults;
#ifdef Q_OS_WIN
    const auto path=QDir::toNativeSeparators(QDir(directory).absoluteFilePath("settings.ini")).toStdWString();
    const auto read=[&](const wchar_t* section,const wchar_t* key,int fallback) {
        return int(GetPrivateProfileIntW(section,key,fallback,path.c_str()));
    };
    const int theme=read(L"Theme",L"Mode",2);
    defaults.insert("themeMode",theme==0 ? 2 : theme==1 ? 1 : 0);
    defaults.insert("timestamps",read(L"Terminal",L"Timestamp",1)!=0);
    defaults.insert("leftCollapsed",read(L"Layout",L"LeftPanelCollapsed",0)!=0);
    defaults.insert("collapsed",read(L"Layout",L"RightPanelCollapsed",0)!=0);
    defaults.insert("preferredLeft",read(L"Layout",L"LeftPanelWidth96",178));
    const int dpi=qBound(48,read(L"Layout",L"SavedDpi",96),768);
    const bool logical=read(L"Layout",L"LayoutVersion",0)>=2;
    const int right=read(L"Layout",logical ? L"RightPanelWidth96" : L"RightPanelWidth",0);
    if (right>0) defaults.insert("preferredWidth",logical ? right : MulDiv(right,96,dpi));
    const int aiRatio=read(L"Layout",L"AiMonitorRatio",0);
    defaults.insert("aiRatio",aiRatio>0 ? aiRatio/1000.0 : 0.5);
    defaults.insert("aiCollapsed",aiRatio>0 && read(L"Layout",L"AiMonitorCollapsed",0)!=0);
    defaults.insert("powerRatio",read(L"Layout",L"PowerMonitorRatio",500)/1000.0);
    defaults.insert("powerCollapsed",read(L"Layout",L"PowerMonitorCollapsed",0)!=0);
#else
    Q_UNUSED(directory);
#endif
    return defaults;
}
}
