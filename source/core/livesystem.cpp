#include "livesystem.h"

#include <QFile>
#include <QFileInfo>

namespace Resgate::LiveSystem
{
bool isLive(const QByteArray &kernelCommandLine, bool runLiveExists)
{
    return runLiveExists && kernelCommandLine.simplified().split(' ').contains("boot=live");
}

bool isCurrentSystemLive()
{
    QFile file(QStringLiteral("/proc/cmdline"));
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    return isLive(file.readAll(), QFileInfo(QStringLiteral("/run/live")).isDir());
}
}
