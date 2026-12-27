#include "sleepinhibitor.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>

using namespace Qt::StringLiterals;

namespace Resgate
{
void SleepInhibitor::start(const QString &reason)
{
    if (m_wanted) {
        return;
    }
    m_wanted = true;
    // Without logind the work goes on all the same.
    QDBusMessage call = QDBusMessage::createMethodCall(u"org.freedesktop.login1"_s, u"/org/freedesktop/login1"_s, u"org.freedesktop.login1.Manager"_s, u"Inhibit"_s);
    call.setArguments({u"sleep:shutdown:idle"_s, u"Br Resgate"_s, reason, u"block"_s});
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        const QDBusPendingReply<QDBusUnixFileDescriptor> reply = *watcher;
        watcher->deleteLater();
        if (!reply.isError() && m_wanted) {
            m_descriptor = reply.value();
        }
    });
}

void SleepInhibitor::stop()
{
    m_wanted = false;
    m_descriptor = {};
}
}
