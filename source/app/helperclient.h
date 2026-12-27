#pragma once

#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QSet>

namespace Resgate
{
// Talks to the privileged helper: one process per session, started on the first request.
class HelperClient : public QObject
{
    Q_OBJECT

public:
    enum class Failure {
        NotAuthorized, // the password dialog was cancelled or refused
        CouldNotStart,
        Ended, // ended or answered something invalid with a request pending
    };
    Q_ENUM(Failure)

    // The program and arguments are fixed, except in the tests.
    explicit HelperClient(QObject *parent = nullptr);
    HelperClient(const QString &program, const QStringList &arguments, QObject *parent = nullptr);
    ~HelperClient() override;

    // Returns the id that comes back in the signals.
    qint64 request(const QString &operation, const QJsonObject &data = {});
    // The request in progress ends with E_CANCELLED. Does nothing without one.
    void cancel();
    // To questionReceived(). The request that asked is still in progress.
    void answer(qint64 question, const QString &answer);

Q_SIGNALS:
    void resultReceived(qint64 id, const QJsonObject &data);
    void errorReceived(qint64 id, const QString &code, const QString &detail, const QJsonObject &data);
    void progressReceived(qint64 id, const QString &step, const QJsonObject &data);
    // What the helper is running, for the advanced mode.
    void logReceived(const QJsonObject &data);
    void questionReceived(qint64 id, qint64 question, const QString &code, const QJsonObject &data);
    void failed(Resgate::HelperClient::Failure failure);

private:
    void readLines();
    void fail(Failure failure);

    QProcess m_process;
    QString m_program;
    QStringList m_arguments;
    QSet<qint64> m_pending;
    qint64 m_lastId = 0;
};
}
