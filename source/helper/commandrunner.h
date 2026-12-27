#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

namespace Resgate
{
struct CommandResult {
    bool ok = false; // started, ended by itself in time and returned 0
    bool finished = false; // the same, with any exit code
    int exitCode = -1;
    QByteArray output;
    QByteArray errors; // what it wrote to the standard error
    QString detail; // technical reason when !ok
};

// What the advanced mode and the report show of each command (specs.md, seções 4 e 8).
struct CommandEvent {
    enum Kind { Started, Output, Ended };

    Kind kind = Started;
    int number = 0; // the same in all the events of one command
    QString program;
    QStringList arguments;
    bool inside = false; // a program of the installed system
    QByteArray text;     // Output: a piece of it, as it comes
    int exitCode = 0;    // Ended
    QString failure;     // Ended: why it did not reach its end
};
// Only one, for the whole process, called in the thread that runs the command.
void setCommandListener(std::function<void(const CommandEvent &)> listener);
// As someone would write it in a terminal.
QString commandLine(const QString &program, const QStringList &arguments);

// Runs a system tool: absolute path, argument list, never a shell, LC_ALL=C.UTF-8 (specs.md, seção 7.1):
// the messages of C, without losing accents in labels and file names.
// When cancelled becomes true the tool is killed: only for tools that do not write to the target.
CommandResult runCommand(const QString &program, const QStringList &arguments, int timeoutMs = 30000, const std::atomic_bool *cancelled = nullptr);

// The same, for a program of the installed system, with rootFd as its root folder.
// Never cancelled: these programs change the disk and must reach their end.
// environment: more variables. LANG among them replaces the messages in English.
// secret: given in the standard input. It is not in the events nor in the result, even
// if the program repeats it.
CommandResult runInside(int rootFd, const QHash<QString, QString> &environment, const QString &program, const QStringList &arguments, int timeoutMs, const QByteArray &secret = {});

// The same as runCommand(), for a program of the live session that reads a password or a
// key. It is not in the events nor in the result, even if the program repeats it.
CommandResult runWithSecret(const QString &program, const QStringList &arguments, int timeoutMs, const QByteArray &secret);

// For the copy of files: no time limit, output delivered as it comes, and an
// orderly stop when cancelled. output of the result has the error messages.
CommandResult runCopyCommand(const QString &program, const QStringList &arguments, const std::atomic_bool &cancelled, const std::function<void(const QByteArray &)> &output);
}
