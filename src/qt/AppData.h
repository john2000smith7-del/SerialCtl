#pragma once

#include <QCoreApplication>
#include <QStandardPaths>

namespace serialctl::qt {
inline QString appDataDirectory() {
    const auto selected=qApp ? qApp->property("serialctlAppData").toString() : QString{};
    return selected.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : selected;
}
}
