#include "helperclient.h"

#include "protocol.h"

#include <QJsonDocument>

using namespace Qt::StringLiterals;

namespace Resgate
{
HelperClient::HelperClient(QObject *parent)
    // The path must be the one in the polkit policy.
    : HelperClient(u"/usr/bin/pkexec"_s, {u"/opt/br-resgate/libexec/br-resgate-helper"_s}, parent)
{
}

HelperClient::HelperClient(const QString &program, const QStringList &arguments, QObject *parent)
    : QObject(parent)
    , m_program(program)
    , m_arguments(arguments)
{
    m_process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &HelperClient::readLines);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            fail(Failure::CouldNotStart);
        }
    });
    connect(&m_process, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        readLines();
        // pkexec(1): 126 when the dialog is dismissed, 127 when not authorized or on error.
        const bool refused = status == QProcess::NormalExit && (exitCode == 126 || exitCode == 127);
        fail(refused ? Failure::NotAuthorized : Failure::Ended);
    });
}

HelperClient::~HelperClient()
{
    m_process.disconnect(this);
    // End of input: the helper finishes the current step and leaves by itself.
    // It runs as root, so this process could not kill it anyway.
    m_process.closeWriteChannel();
    if (m_process.state() != QProcess::NotRunning) {
        m_process.waitForFinished(3000);
    }
}

qint64 HelperClient::request(const QString &operation, const QJsonObject &data)
{
    const qint64 id = ++m_lastId;
    m_pending.insert(id);
    if (m_process.state() == QProcess::NotRunning) {
        m_process.start(m_program, m_arguments);
    }
    m_process.write(Protocol::request(id, operation, data));
    return id;
}

void HelperClient::cancel()
{
    if (!m_pending.isEmpty() && m_process.state() != QProcess::NotRunning) {
        // Its own answer says nothing new: not registered as pending, it is ignored.
        m_process.write(Protocol::request(++m_lastId, u"cancel"_s));
    }
}

void HelperClient::answer(qint64 question, const QString &answer)
{
    if (m_process.state() != QProcess::NotRunning) {
        m_process.write(Protocol::request(++m_lastId, u"answer"_s, {{u"question"_s, question}, {u"answer"_s, answer}}));
    }
}

void HelperClient::readLines()
{
    while (m_process.canReadLine()) {
        const QJsonObject message = QJsonDocument::fromJson(m_process.readLine()).object();
        const qint64 id = message.value("id"_L1).toInteger();
        const QString type = message.value("type"_L1).toString();
        if (message.value("version"_L1).toInt() != Protocol::Version) {
            continue;
        }
        if (type == "log"_L1) {
            Q_EMIT logReceived(message.value("data"_L1).toObject());
            continue;
        }
        if (!m_pending.contains(id)) {
            continue;
        }
        if (type == "result"_L1) {
            m_pending.remove(id);
            Q_EMIT resultReceived(id, message.value("data"_L1).toObject());
        } else if (type == "error"_L1) {
            m_pending.remove(id);
            Q_EMIT errorReceived(id, message.value("code"_L1).toString(), message.value("detail"_L1).toString(), message.value("data"_L1).toObject());
        } else if (type == "progress"_L1) {
            Q_EMIT progressReceived(id, message.value("step"_L1).toString(), message.value("data"_L1).toObject());
        } else if (type == "question"_L1) {
            Q_EMIT questionReceived(id, message.value("question"_L1).toInteger(), message.value("code"_L1).toString(), message.value("data"_L1).toObject());
        }
    }
}

void HelperClient::fail(Failure failure)
{
    if (m_pending.isEmpty()) {
        return;
    }
    m_pending.clear();
    Q_EMIT failed(failure);
}
}
