#include "commandrunner.h"

#include <QDeadlineTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>

#include <csignal>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
CommandResult runProcess(const QString &program,
                         const QStringList &arguments,
                         int timeoutMs,
                         const std::atomic_bool *cancelled,
                         const std::function<void(QProcess &)> &adjust,
                         bool inside = false,
                         const QByteArray &secret = {});

std::function<void(const CommandEvent &)> &listener()
{
    static std::function<void(const CommandEvent &)> current;
    return current;
}

// One command, told to the listener.
class Announcement
{
public:
    Announcement(const QString &program, const QStringList &arguments, bool inside)
    {
        static int last = 0;
        m_number = ++last;
        tell({.kind = CommandEvent::Started, .number = m_number, .program = program, .arguments = arguments, .inside = inside, .text = {}, .exitCode = 0, .failure = {}});
    }
    void output(const QByteArray &text) const
    {
        if (!text.isEmpty()) {
            tell({.kind = CommandEvent::Output, .number = m_number, .program = {}, .arguments = {}, .inside = false, .text = text, .exitCode = 0, .failure = {}});
        }
    }
    void end(int exitCode, const QString &failure = {}) const
    {
        tell({.kind = CommandEvent::Ended, .number = m_number, .program = {}, .arguments = {}, .inside = false, .text = {}, .exitCode = exitCode, .failure = failure});
    }

private:
    static void tell(const CommandEvent &event)
    {
        if (listener()) {
            listener()(event);
        }
    }

    int m_number = 0;
};

void prepare(QProcess &process)
{
    QProcessEnvironment environment;
    environment.insert(u"LC_ALL"_s, u"C.UTF-8"_s);
    environment.insert(u"PATH"_s, u"/usr/sbin:/usr/bin:/sbin:/bin"_s);
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(u"/"_s);
    // The helper's stdin carries the protocol: no tool may read from it.
    process.setStandardInputFile(QProcess::nullDevice());
}
}

void setCommandListener(std::function<void(const CommandEvent &)> next)
{
    listener() = std::move(next);
}

QString commandLine(const QString &program, const QStringList &arguments)
{
    static const QRegularExpression plain(u"^[A-Za-z0-9_@%+=:,./-]+$"_s);
    QStringList words{program};
    for (const QString &argument : arguments) {
        words.append(plain.match(argument).hasMatch() ? argument : u'\'' + QString(argument).replace(u'\'', "'\\''"_L1) + u'\'');
    }
    return words.join(u' ');
}

CommandResult runCommand(const QString &program, const QStringList &arguments, int timeoutMs, const std::atomic_bool *cancelled)
{
    return runProcess(program, arguments, timeoutMs, cancelled, [](QProcess &) { });
}

CommandResult runWithSecret(const QString &program, const QStringList &arguments, int timeoutMs, const QByteArray &secret)
{
    return runProcess(program, arguments, timeoutMs, nullptr, [](QProcess &) { }, false, secret);
}

CommandResult runInside(int rootFd, const QHash<QString, QString> &variables, const QString &program, const QStringList &arguments, int timeoutMs, const QByteArray &secret)
{
    return runProcess(program, arguments, timeoutMs, nullptr, [&](QProcess &process) {
        QProcessEnvironment environment = process.processEnvironment();
        if (variables.contains(u"LANG"_s)) {
            environment.remove(u"LC_ALL"_s);
        }
        for (const auto &[name, value] : variables.asKeyValueRange()) {
            environment.insert(name, value);
        }
        process.setProcessEnvironment(environment);
        // Only calls that are allowed between fork() and exec().
        process.setChildProcessModifier([rootFd] {
            if (::fchdir(rootFd) != 0 || ::chroot(".") != 0 || ::chdir("/") != 0) {
                ::_exit(127);
            }
            ::umask(022);
            // If the helper is killed, its program does not go on alone, holding the disk.
            ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        });
    }, true, secret);
}

namespace
{
CommandResult runProcess(const QString &program,
                         const QStringList &arguments,
                         int timeoutMs,
                         const std::atomic_bool *cancelled,
                         const std::function<void(QProcess &)> &adjust,
                         bool inside,
                         const QByteArray &secret)
{
    // dpkg may write thousands of lines; the reason is in the last ones.
    constexpr qsizetype MaxDetail = 4000;
    CommandResult result;
    if (!program.startsWith(u'/')) {
        result.detail = u"not an absolute path: %1"_s.arg(program);
        return result;
    }
    const Announcement announcement(program, arguments, inside);
    const auto fail = [&](const QString &reason) {
        result.detail = u"%1: %2"_s.arg(program, reason);
        announcement.end(-1, reason);
        return result;
    };
    QProcess process;
    prepare(process);
    adjust(process);
    if (!secret.isEmpty()) {
        process.setStandardInputFile({});
    }
    process.start(program, arguments, secret.isEmpty() ? QIODevice::ReadOnly : QIODevice::ReadWrite);
    if (!process.waitForStarted(timeoutMs)) {
        return fail(process.errorString());
    }
    if (!secret.isEmpty()) {
        process.write(secret);
        process.closeWriteChannel();
    }
    // With a secret, only at the end: a piece could have half of it.
    const auto collect = [&](bool ended) {
        if (!secret.isEmpty() && !ended) {
            return;
        }
        QByteArray output = process.readAllStandardOutput();
        QByteArray errors = process.readAllStandardError();
        if (!secret.isEmpty()) {
            for (QByteArray *text : {&output, &errors}) {
                // The whole line that was given, and what comes after the name of the user.
                QByteArray line = secret;
                while (line.endsWith('\n') || line.endsWith('\0')) {
                    line.chop(1);
                }
                for (const QByteArray &hidden : {line, line.sliced(line.indexOf(':') + 1)}) {
                    if (!hidden.isEmpty()) {
                        text->replace(hidden, "***");
                    }
                }
            }
        }
        result.output.append(output);
        result.errors.append(errors);
        announcement.output(output);
        announcement.output(errors);
    };
    const QDeadlineTimer deadline(timeoutMs);
    while (!process.waitForFinished(100) && process.state() != QProcess::NotRunning) {
        collect(false);
        const bool stop = cancelled && *cancelled;
        if (stop || deadline.hasExpired()) {
            process.kill();
            process.waitForFinished(5000);
            return fail(stop ? u"cancelled"_s : u"timeout"_s);
        }
    }
    collect(true);
    result.finished = process.exitStatus() == QProcess::NormalExit;
    result.exitCode = process.exitCode();
    if (!result.finished || result.exitCode != 0) {
        result.detail = u"%1: exit %2: %3"_s.arg(program).arg(process.exitCode()).arg(QString::fromUtf8(result.errors.right(MaxDetail)).trimmed());
        announcement.end(result.exitCode, result.finished ? QString() : u"crashed"_s);
        return result;
    }
    announcement.end(0);
    result.ok = true;
    return result;
}
}

CommandResult runCopyCommand(const QString &program, const QStringList &arguments, const std::atomic_bool &cancelled, const std::function<void(const QByteArray &)> &output)
{
    // A failing disk may produce millions of messages.
    constexpr qsizetype MaxErrors = 8 * 1024 * 1024;
    CommandResult result;
    const Announcement announcement(program, arguments, false);
    QProcess process;
    prepare(process);
    process.start(program, arguments, QIODevice::ReadOnly);
    if (!process.waitForStarted()) {
        result.detail = u"%1: %2"_s.arg(program, process.errorString());
        announcement.end(-1, process.errorString());
        return result;
    }
    bool stopping = false;
    QDeadlineTimer patience(QDeadlineTimer::Forever);
    const auto collect = [&] {
        const QByteArray text = process.readAllStandardOutput();
        if (!text.isEmpty()) {
            output(text);
        }
        const QByteArray errors = process.readAllStandardError();
        if (result.output.size() < MaxErrors) {
            result.output.append(errors);
            announcement.output(errors);
        }
    };
    while (process.state() != QProcess::NotRunning) {
        process.waitForFinished(200);
        collect();
        if (cancelled && !stopping) {
            // rsync keeps the unfinished file, to continue from it later.
            stopping = true;
            process.terminate();
            patience.setRemainingTime(10000);
        } else if (stopping && patience.hasExpired()) {
            process.kill();
            patience = QDeadlineTimer(QDeadlineTimer::Forever);
        }
    }
    collect();
    result.finished = process.exitStatus() == QProcess::NormalExit && !stopping;
    result.exitCode = process.exitCode();
    result.ok = result.finished && result.exitCode == 0;
    announcement.end(result.exitCode, stopping ? u"stopped"_s : QString());
    if (!result.ok) {
        result.detail = u"%1: exit %2"_s.arg(program).arg(result.exitCode);
    }
    return result;
}
}
