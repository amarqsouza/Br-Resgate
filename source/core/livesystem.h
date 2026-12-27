#pragma once

#include <QByteArray>
#include <QString>

// The program only works in the live session (specs.md, seção 3).
namespace Resgate::LiveSystem
{
// Both are required: boot=live in the kernel command line and the /run/live folder.
bool isLive(const QByteArray &kernelCommandLine, bool runLiveExists);

// Reads /proc/cmdline and /run/live. There is deliberately no override.
bool isCurrentSystemLive();
}
