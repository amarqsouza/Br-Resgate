#include "livesystem.h"
#include "operations.h"
#include "personalfiles.h"
#include "repairs.h"
#include "report.h"
#include "session.h"
#include "unlockeddisks.h"
#include "volumes.h"
#include "workspace.h"

#include <QCoreApplication>
#include <QScopeGuard>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
bool writeAll(const QByteArray &bytes)
{
    qsizetype written = 0;
    while (written < bytes.size()) {
        const ssize_t count = ::write(STDOUT_FILENO, bytes.constData() + written, size_t(bytes.size() - written));
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        written += count;
    }
    return true;
}
}

// Started by pkexec, one process per session. Reads requests from stdin until
// the interface closes it or ends (specs.md, seção 7.1).
int main(int argc, char *argv[])
{
    // pkexec does not guarantee a locale, and Qt requires UTF-8.
    qputenv("LC_ALL", "C.UTF-8");
    std::signal(SIGPIPE, SIG_IGN);
    ::umask(0077);
    // No memory of this process, which may have a password, goes to a file if it crashes.
    ::prctl(PR_SET_DUMPABLE, 0);
    if (::chdir("/") != 0) {
        return 1;
    }

    // Before Qt creates any thread: the namespace and the signal mask are per thread.
    QString blocked;
    QString detail;
    if (!Resgate::LiveSystem::isCurrentSystemLive()) {
        blocked = Resgate::Protocol::Error::NotLive;
    } else if (::geteuid() != 0) {
        blocked = Resgate::Protocol::Error::NotRoot;
    } else {
        switch (Resgate::Workspace::prepareProcess(&detail)) {
        case Resgate::Workspace::Preparation::Ready:
            break;
        case Resgate::Workspace::Preparation::OtherCopyRunning:
            blocked = Resgate::Protocol::Error::Busy;
            break;
        case Resgate::Workspace::Preparation::Failed:
            blocked = Resgate::Protocol::Error::ToolFailed;
            qWarning("br-resgate-helper: %s", qUtf8Printable(detail));
            break;
        }
    }
    sigset_t signals;
    sigemptyset(&signals);
    for (const int number : {SIGTERM, SIGINT, SIGHUP}) {
        sigaddset(&signals, number);
    }
    pthread_sigmask(SIG_BLOCK, &signals, nullptr);
    const int signalFd = ::signalfd(-1, &signals, SFD_CLOEXEC);

    QCoreApplication app(argc, argv);
    if (blocked.isEmpty()) {
        Resgate::Workspace::removeLeftovers();
        Resgate::UnlockedDisks::removeLeftovers();
    }

    // Declared before the session, whose end waits for the work that uses them.
    Resgate::UnlockedDisks disks;
    Resgate::PersonalFiles personalFiles;
    Resgate::Report report;
    // Kept in the system after each repair, and given to the interface when it asks.
    const auto reportText = [&report] {
        const std::atomic_bool never = false;
        QString detail;
        const std::optional<Resgate::BlockDevices> devices = Resgate::readDevices(Resgate::JobContext(never, {}), &detail);
        return report.text(devices.value_or(Resgate::BlockDevices()), Resgate::readIdentifiers());
    };
    Resgate::Repairs repairs([&](const QString &operation, const QJsonObject &data) {
        report.add(operation, data);
        return reportText();
    }, &disks);
    // What the operations answer, for the report.
    const auto recorded = [&report](const QString &operation, const Resgate::JobResult &result) {
        if (!result.errorCode.isEmpty()) {
            report.addFailure(operation, result.errorCode, result.detail);
        } else if (operation == QLatin1StringView("diagnose") || operation == QLatin1StringView("plan")) {
            report.add(operation, result.data);
        }
        return result;
    };
    std::optional<Resgate::Diagnosis> diagnosis;
    Resgate::Session session(blocked,
                             {{Resgate::Protocol::Operation::Scan,
                               [](const QJsonObject &, const Resgate::JobContext &context) {
                                   return Resgate::scan(context);
                               }},
                              {Resgate::Protocol::Operation::Unlock,
                               [&](const QJsonObject &data, const Resgate::JobContext &context) {
                                   diagnosis.reset();
                                   return recorded(QStringLiteral("unlock"), disks.unlock(data, context));
                               }},
                              {Resgate::Protocol::Operation::Lock,
                               [&](const QJsonObject &, const Resgate::JobContext &context) {
                                   diagnosis.reset();
                                   return disks.lock(context);
                               }},
                              {Resgate::Protocol::Operation::Diagnose,
                               [&](const QJsonObject &data, const Resgate::JobContext &context) {
                                   return recorded(QStringLiteral("diagnose"), Resgate::diagnose(data, context, disks, diagnosis));
                               }},
                              {Resgate::Protocol::Operation::Folders,
                               [&](const QJsonObject &data, const Resgate::JobContext &context) {
                                   return personalFiles.folders(data, context);
                               }},
                              {Resgate::Protocol::Operation::Plan,
                               [&](const QJsonObject &data, const Resgate::JobContext &context) {
                                   return data.contains(QLatin1StringView("repairs")) ? recorded(QStringLiteral("plan"), repairs.plan(data, context, diagnosis)) : personalFiles.plan(data, context);
                               }},
                              {Resgate::Protocol::Operation::Execute,
                               [&](const QJsonObject &data, const Resgate::JobContext &context) {
                                   const QString plan = data.value(QLatin1StringView("plan")).toString();
                                   return repairs.hasPlan(plan) ? recorded(QStringLiteral("execute"), repairs.execute(context, diagnosis)) : personalFiles.execute(data, context);
                               }},
                              {Resgate::Protocol::Operation::Undo,
                               [&](const QJsonObject &data, const Resgate::JobContext &context) {
                                   return recorded(QStringLiteral("undo"), repairs.undo(data, context, diagnosis));
                               }},
                              {Resgate::Protocol::Operation::Report,
                               [&](const QJsonObject &, const Resgate::JobContext &) {
                                   return Resgate::JobResult::success({{QStringLiteral("text"), QString::fromUtf8(reportText())}});
                               }}},
                             [](const QByteArray &line) {
                                 // If the interface is gone, the end of stdin says so.
                                 writeAll(line);
                             });
    Resgate::setCommandListener([&](const Resgate::CommandEvent &event) {
        report.add(event);
        session.log(event);
    });
    // What closes the disks at the end still runs commands, when there is no session nor
    // report any more to be told about them.
    const auto quiet = qScopeGuard([&session] {
        session.stop();
        Resgate::setCommandListener({});
    });
    QByteArray pending;
    char buffer[4096];
    while (true) {
        pollfd events[2] = {{STDIN_FILENO, POLLIN, 0}, {signalFd, POLLIN, 0}};
        if (::poll(events, 2, -1) < 0) {
            continue;
        }
        if (events[1].revents) {
            // The session's destructor cancels the work and undoes the mounts.
            return 0;
        }
        const ssize_t count = ::read(STDIN_FILENO, buffer, sizeof buffer);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            // An unfinished line is never executed.
            return count == 0 ? 0 : 1;
        }
        pending.append(buffer, count);
        qsizetype end = 0;
        while ((end = pending.indexOf('\n')) >= 0) {
            QByteArray line = pending.first(end);
            // It may be the answer with a password: nothing of it stays here.
            std::fill_n(pending.begin(), end, '\0');
            pending.remove(0, end + 1);
            if (!line.trimmed().isEmpty()) {
                session.handle(line);
            }
            line.fill('\0');
        }
        ::explicit_bzero(buffer, sizeof buffer);
        if (pending.size() > Resgate::Protocol::MaxRequestSize) {
            writeAll(Resgate::Protocol::error(0, Resgate::Protocol::Error::BadRequest));
            return 1;
        }
    }
}
