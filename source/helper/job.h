#pragma once

#include "commandrunner.h"

#include <QJsonObject>

#include <atomic>
#include <functional>

namespace Resgate
{
// The answer of one operation: a result with data, or an error with its code.
struct JobResult {
    QString errorCode; // empty on success
    QString detail;
    QJsonObject data;

    static JobResult success(const QJsonObject &data)
    {
        return {{}, {}, data};
    }
    static JobResult failure(const QString &code, const QString &detail = {}, const QJsonObject &data = {})
    {
        return {code, detail, data};
    }
};

// What an operation uses while it works, in its own thread.
class JobContext
{
public:
    using Asker = std::function<QString(const QString &, const QJsonObject &, const QStringList &)>;

    JobContext(const std::atomic_bool &cancelled, std::function<void(const QString &, const QJsonObject &)> progress, Asker ask = {})
        : m_cancelled(cancelled)
        , m_progress(std::move(progress))
        , m_ask(std::move(ask))
    {
    }

    bool isCancelled() const
    {
        return m_cancelled;
    }
    void progress(const QString &step, const QJsonObject &data = {}) const
    {
        m_progress(step, data);
    }
    // Asks the person and waits, without a time limit. Empty when cancelled, or when the
    // interface is gone: both mean not to go on (specs.md, seção 7.2).
    QString ask(const QString &code, const QJsonObject &data, const QStringList &options) const
    {
        return m_ask ? m_ask(code, data, options) : QString();
    }
    // The same, for a password. Whoever receives it erases it after using it.
    QString askSecret(const QString &code, const QJsonObject &data) const
    {
        return ask(code, data, {});
    }
    CommandResult run(const QString &program, const QStringList &arguments, int timeoutMs = 30000) const
    {
        return runCommand(program, arguments, timeoutMs, &m_cancelled);
    }
    CommandResult runCopy(const QString &program, const QStringList &arguments, const std::function<void(const QByteArray &)> &output) const
    {
        return runCopyCommand(program, arguments, m_cancelled, output);
    }

private:
    const std::atomic_bool &m_cancelled;
    std::function<void(const QString &, const QJsonObject &)> m_progress;
    Asker m_ask;
};

using Job = std::function<JobResult(const QJsonObject &, const JobContext &)>;
}
