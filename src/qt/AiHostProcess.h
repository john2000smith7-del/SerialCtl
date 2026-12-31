#pragma once

#include "AiHostEntry.h"
#include <QCoreApplication>
#include <QProcess>

namespace serialctl::qt {
inline void startAiHost(QProcess& process, QStringList arguments = {}) {
#ifdef SERIALCTL_QT_EMBEDDED_AI_HOST
    arguments.prepend(QString::fromLatin1(AiWorkerArgument));
    process.start(QCoreApplication::applicationFilePath(), arguments);
#else
    const auto helper = QCoreApplication::applicationDirPath()+"/serialctl-ai.exe";
#ifdef Q_OS_WIN
    process.start(helper, arguments);
#else
    arguments.prepend(helper);
    process.start(qEnvironmentVariable("SERIALCTL_WINE"), arguments);
#endif
#endif
}
}
