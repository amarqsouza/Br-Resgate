#pragma once

#include "job.h"
#include "protocol.h"

#include <QStringList>

#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

namespace Resgate
{
// Answers the requests of one interface. One operation at a time, in its own
// thread, so that "cancel" and the end of the interface are noticed at once.
class Session
{
public:
    // blocked: error code for every request, when the helper cannot work here.
    // The installed helper has no option or variable that changes what it checks.
    Session(const QString &blocked, std::map<Protocol::Operation, Job> jobs, std::function<void(const QByteArray &)> output);
    ~Session();

    void handle(const QByteArray &line);
    // Tells the interface what the operation in progress is running. In its thread.
    void log(const CommandEvent &event);
    // Waits for the operation in progress.
    void wait();
    // Cancels the operation in progress and waits for its cleanup.
    void stop();

private:
    void send(const QByteArray &line);
    void cancel();
    QString ask(qint64 id, const QString &code, const QJsonObject &data, const QStringList &options);
    bool answer(const QJsonObject &data);

    QString m_blocked;
    std::map<Protocol::Operation, Job> m_jobs;
    std::function<void(const QByteArray &)> m_output;
    std::mutex m_outputMutex;
    std::thread m_thread;
    std::atomic_bool m_busy = false;
    std::atomic_bool m_cancelled = false;
    qint64 m_job = 0; // id of the last operation; changed only between two of them
    // The question that waits for an answer; 0 without one.
    std::mutex m_questionMutex;
    std::condition_variable m_answered;
    qint64 m_question = 0;
    qint64 m_lastQuestion = 0;
    QStringList m_options;
    QString m_answer;
};
}
