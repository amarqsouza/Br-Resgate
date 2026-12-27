#include "session.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
constexpr qsizetype MaxLogText = 64 * 1024;

// One line, with nothing that a terminal could not type. PAM does not accept more.
bool isSecret(const QString &text)
{
    return !text.isEmpty() && text.toUtf8().size() <= 500 && std::none_of(text.begin(), text.end(), [](QChar character) {
        return character.category() == QChar::Other_Control;
    });
}
}

Session::Session(const QString &blocked, std::map<Protocol::Operation, Job> jobs, std::function<void(const QByteArray &)> output)
    : m_blocked(blocked)
    , m_jobs(std::move(jobs))
    , m_output(std::move(output))
{
}

Session::~Session()
{
    stop();
}

void Session::send(const QByteArray &line)
{
    const std::lock_guard lock(m_outputMutex);
    m_output(line);
}

void Session::handle(const QByteArray &line)
{
    const Protocol::ParsedRequest parsed = Protocol::parseRequest(line);
    if (!parsed.request) {
        send(Protocol::error(parsed.id, parsed.errorCode));
        return;
    }
    const qint64 id = parsed.id;
    // Checked here too: the helper does not trust the interface (specs.md, seção 7.1).
    if (!m_blocked.isEmpty()) {
        send(Protocol::error(id, m_blocked));
        return;
    }
    if (parsed.request->operation == Protocol::Operation::Cancel) {
        cancel();
        send(Protocol::result(id, {}));
        return;
    }
    if (parsed.request->operation == Protocol::Operation::Answer) {
        send(answer(parsed.request->data) ? Protocol::result(id, {}) : Protocol::error(id, Protocol::Error::NoQuestion));
        return;
    }
    const auto job = m_jobs.find(parsed.request->operation);
    if (job == m_jobs.end()) {
        send(Protocol::error(id, Protocol::Error::NotImplemented));
        return;
    }
    if (m_busy) {
        send(Protocol::error(id, Protocol::Error::Busy));
        return;
    }
    wait();
    m_busy = true;
    m_cancelled = false;
    m_job = id;
    m_thread = std::thread([this, id, run = job->second, data = parsed.request->data] {
        const JobContext context(m_cancelled, [this, id](const QString &step, const QJsonObject &progress) {
            send(Protocol::progress(id, step, progress));
        }, [this, id](const QString &code, const QJsonObject &question, const QStringList &options) {
            return ask(id, code, question, options);
        });
        const JobResult result = run(data, context);
        // Before answering: the interface may send the next request right away.
        m_busy = false;
        send(result.errorCode.isEmpty() ? Protocol::result(id, result.data) : Protocol::error(id, result.errorCode, result.detail, result.data));
    });
}

void Session::wait()
{
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void Session::stop()
{
    cancel();
    wait();
}

void Session::cancel()
{
    {
        // With the lock, a question about to wait cannot miss it.
        const std::lock_guard lock(m_questionMutex);
        m_cancelled = true;
    }
    m_answered.notify_all();
}

QString Session::ask(qint64 id, const QString &code, const QJsonObject &data, const QStringList &options)
{
    std::unique_lock lock(m_questionMutex);
    if (m_cancelled) {
        return {};
    }
    m_question = ++m_lastQuestion;
    m_options = options;
    m_answer.clear();
    send(Protocol::question(id, m_question, code, data, options));
    m_answered.wait(lock, [this] {
        return m_cancelled || !m_answer.isEmpty();
    });
    m_question = 0;
    const QString answer = m_cancelled ? QString() : m_answer;
    m_answer.fill(u'\0');
    m_answer.clear();
    return answer;
}

void Session::log(const CommandEvent &event)
{
    QJsonObject data{{u"number"_s, event.number}};
    switch (event.kind) {
    case CommandEvent::Started:
        data.insert(u"kind"_s, u"command"_s);
        data.insert(u"text"_s, commandLine(event.program, event.arguments));
        data.insert(u"inside"_s, event.inside);
        break;
    case CommandEvent::Output:
        data.insert(u"kind"_s, u"output"_s);
        // A list of thousands of files helps nobody on the screen.
        data.insert(u"text"_s, QString::fromUtf8(event.text.right(MaxLogText)).replace(QChar::Null, u'\n'));
        break;
    case CommandEvent::Ended:
        data.insert(u"kind"_s, u"end"_s);
        data.insert(u"exitCode"_s, event.exitCode);
        data.insert(u"failure"_s, event.failure);
        break;
    }
    send(Protocol::log(m_job, data));
}

bool Session::answer(const QJsonObject &data)
{
    {
        const std::lock_guard lock(m_questionMutex);
        const QString answer = data.value("answer"_L1).toString();
        const bool valid = m_options.isEmpty() ? isSecret(answer) : m_options.contains(answer);
        if (m_question == 0 || data.value("question"_L1).toInteger() != m_question || !valid || !m_answer.isEmpty()) {
            return false;
        }
        m_answer = answer;
        m_answer.detach();
    }
    m_answered.notify_all();
    return true;
}
}
