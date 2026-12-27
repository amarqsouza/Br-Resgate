#pragma once

#include <QDBusUnixFileDescriptor>
#include <QObject>

namespace Resgate
{
// Keeps the computer from sleeping or being switched off while a disk is being written.
class SleepInhibitor : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    // reason: shown to someone who tries to switch it off.
    void start(const QString &reason);
    void stop();

private:
    bool m_wanted = false;
    QDBusUnixFileDescriptor m_descriptor;
};
}
