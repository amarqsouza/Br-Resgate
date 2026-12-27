#include "session.h"
#include "targetroot.h"

#include <QDir>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <sys/stat.h>

using namespace Qt::StringLiterals;
using namespace Resgate;

namespace
{
QString code(const QByteArray &line)
{
    return QJsonDocument::fromJson(line).object().value("code"_L1).toString();
}
QString type(const QByteArray &line)
{
    return QJsonDocument::fromJson(line).object().value("type"_L1).toString();
}
void write(const QString &path, const QByteArray &content)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(content);
}
}

class TestHelper : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void session()
    {
        QList<QByteArray> lines;
        std::mutex mutex;
        const auto output = [&](const QByteArray &line) {
            const std::lock_guard lock(mutex);
            lines.append(line);
        };
        const Job untilCancelled = [](const QJsonObject &, const JobContext &context) {
            context.progress(u"disk"_s);
            while (!context.isCancelled()) {
                QThread::msleep(5);
            }
            return JobResult::failure(Protocol::Error::Cancelled);
        };
        const Job quick = [](const QJsonObject &data, const JobContext &) {
            return JobResult::success(data);
        };
        {
            Session session({}, {{Protocol::Operation::Scan, quick}, {Protocol::Operation::Diagnose, untilCancelled}}, output);
            session.handle(Protocol::request(1, u"scan"_s, {{u"a"_s, 1}}));
            session.wait();
            QCOMPARE(lines.takeFirst(), Protocol::result(1, {{u"a"_s, 1}}));

            session.handle(Protocol::request(2, u"execute"_s));
            QCOMPARE(code(lines.takeFirst()), u"E_NOT_IMPLEMENTED"_s);
            session.handle("garbage");
            QCOMPARE(code(lines.takeFirst()), u"E_BAD_REQUEST"_s);

            session.handle(Protocol::request(3, u"diagnose"_s));
            session.handle(Protocol::request(4, u"scan"_s));
            session.handle(Protocol::request(5, u"cancel"_s));
            session.wait();
            QCOMPARE(lines.size(), 4); // progress, busy, answer to cancel, cancelled
            QCOMPARE(code(lines.constLast()), u"E_CANCELLED"_s);
            QStringList others;
            for (const QByteArray &line : std::as_const(lines)) {
                others.append(type(line) + code(line));
            }
            QVERIFY(others.contains(u"progress"_s));
            QVERIFY(others.contains(u"errorE_BUSY"_s));
            lines.clear();

            // A cancel does not affect the next request, and the end cancels what is running.
            session.handle(Protocol::request(6, u"scan"_s));
            session.wait();
            QCOMPARE(type(lines.takeFirst()), u"result"_s);
            session.handle(Protocol::request(7, u"diagnose"_s));
        }
        QCOMPARE(code(lines.constLast()), u"E_CANCELLED"_s);
        lines.clear();

        Session blocked(Protocol::Error::NotLive, {{Protocol::Operation::Scan, quick}}, output);
        blocked.handle(Protocol::request(1, u"scan"_s));
        QCOMPARE(code(lines.takeFirst()), u"E_NOT_LIVE"_s);
    }

    void questions()
    {
        QList<QByteArray> lines;
        std::mutex mutex;
        const auto output = [&](const QByteArray &line) {
            const std::lock_guard lock(mutex);
            lines.append(line);
        };
        const auto count = [&] {
            const std::lock_guard lock(mutex);
            return lines.size();
        };
        const Job asks = [](const QJsonObject &, const JobContext &context) {
            const QString first = context.ask(u"network"_s, {{u"count"_s, 2}}, {u"retry"_s, u"stop"_s});
            const QString second = first == "retry"_L1 ? context.ask(u"removePackages"_s, {}, {u"remove"_s, u"stop"_s}) : QString();
            return JobResult::success({{u"answers"_s, QString(first + u',' + second)}});
        };
        const auto answer = [](qint64 id, qint64 question, const QString &text) {
            return Protocol::request(id, u"answer"_s, {{u"question"_s, question}, {u"answer"_s, text}});
        };
        {
            Session session({}, {{Protocol::Operation::Execute, asks}}, output);
            // Nothing was asked yet.
            session.handle(answer(1, 1, u"retry"_s));
            QCOMPARE(code(lines.takeFirst()), u"E_NO_QUESTION"_s);

            session.handle(Protocol::request(2, u"execute"_s));
            QTRY_COMPARE(count(), 1);
            QCOMPARE(lines.takeFirst(), Protocol::question(2, 1, u"network"_s, {{u"count"_s, 2}}, {u"retry"_s, u"stop"_s}));
            // Another option, another number and an incomplete answer change nothing.
            session.handle(answer(3, 1, u"maybe"_s));
            session.handle(answer(4, 7, u"retry"_s));
            session.handle(Protocol::request(5, u"answer"_s));
            QCOMPARE(count(), 3);
            for (int index = 0; index < 3; ++index) {
                QCOMPARE(code(lines.takeFirst()), u"E_NO_QUESTION"_s);
            }
            session.handle(answer(6, 1, u"retry"_s));
            QTRY_COMPARE(count(), 2);
            lines.clear();
            // The first question is closed, and its answer does not serve the second one.
            session.handle(answer(7, 1, u"stop"_s));
            QCOMPARE(code(lines.takeFirst()), u"E_NO_QUESTION"_s);
            session.handle(answer(8, 2, u"remove"_s));
            session.wait();
            QCOMPARE(lines.size(), 2);
            QVERIFY(lines.contains(Protocol::result(2, {{u"answers"_s, u"retry,remove"_s}})));
            lines.clear();

            // Cancelling is the same as refusing.
            session.handle(Protocol::request(9, u"execute"_s));
            QTRY_COMPARE(count(), 1);
            session.handle(Protocol::request(10, u"cancel"_s));
            session.wait();
            QVERIFY(lines.contains(Protocol::result(9, {{u"answers"_s, u","_s}})));
            lines.clear();
            session.handle(Protocol::request(11, u"execute"_s));
            QTRY_COMPARE(count(), 1);
        }
        // And so is the end of the interface with the question open.
        QCOMPARE(lines.constLast(), Protocol::result(11, {{u"answers"_s, u","_s}}));
    }

    void secretQuestion()
    {
        QList<QByteArray> lines;
        std::mutex mutex;
        const auto output = [&](const QByteArray &line) {
            const std::lock_guard lock(mutex);
            lines.append(line);
        };
        const auto count = [&] {
            const std::lock_guard lock(mutex);
            return lines.size();
        };
        QString received;
        Session session({}, {{Protocol::Operation::Execute, [&received](const QJsonObject &, const JobContext &context) {
                                  received = context.askSecret(u"newPassword"_s, {});
                                  return JobResult::success({});
                              }}}, output);
        const auto answer = [](qint64 id, const QString &text) {
            return Protocol::request(id, u"answer"_s, {{u"question"_s, 1}, {u"answer"_s, text}});
        };
        session.handle(Protocol::request(1, u"execute"_s));
        QTRY_COMPARE(count(), 1);
        QVERIFY(QJsonDocument::fromJson(lines.takeFirst()).object().value("secret"_L1).toBool());
        // What could not be typed as one line is refused, and the question stays open.
        for (const QString &bad : {QString(), u"a\nroot:x"_s, u"a\tb"_s, QString(501, u'x')}) {
            session.handle(answer(2, bad));
            QCOMPARE(code(lines.takeFirst()), u"E_NO_QUESTION"_s);
        }
        session.handle(answer(3, u"não: é “fácil” ' \\ "_s));
        session.wait();
        QCOMPARE(received, u"não: é “fácil” ' \\ "_s);
        for (const QByteArray &line : std::as_const(lines)) {
            QVERIFY(!line.contains("cil"));
        }
    }

    void commandRunner()
    {
        const CommandResult environment = runCommand(u"/usr/bin/env"_s, {});
        QVERIFY(environment.ok);
        QVERIFY(environment.output.contains("LC_ALL=C.UTF-8\n"));
        QVERIFY(!environment.output.contains("HOME="));
        // Arguments are not interpreted by a shell.
        QCOMPARE(runCommand(u"/usr/bin/echo"_s, {u"$(id); x"_s}).output, "$(id); x\n");
        QVERIFY(!runCommand(u"echo"_s, {}).ok);
        const CommandResult failed = runCommand(u"/usr/bin/false"_s, {});
        QVERIFY(!failed.ok && failed.finished);
        QCOMPARE(failed.exitCode, 1);
        const CommandResult slow = runCommand(u"/usr/bin/sleep"_s, {u"5"_s}, 100);
        QVERIFY(!slow.ok && !slow.finished);
        QVERIFY(!runCommand(u"/nonexistent"_s, {}).ok);
        const std::atomic_bool cancelled = true;
        QVERIFY(!runCommand(u"/usr/bin/sleep"_s, {u"5"_s}, 30000, &cancelled).finished);
    }

    void targetRootDoesNotEscape()
    {
        QTemporaryDir outside;
        QTemporaryDir inside;
        write(outside.filePath(u"secret"_s), "secret");
        write(inside.filePath(u"plain"_s), "plain");
        QVERIFY(QFile::link(outside.filePath(u"secret"_s), inside.filePath(u"absolute"_s)));
        QVERIFY(QFile::link(u"../../../../../../etc/passwd"_s, inside.filePath(u"relative"_s)));
        QVERIFY(QFile::link(u"/plain"_s, inside.filePath(u"good"_s)));
        QVERIFY(QFile::link(outside.path(), inside.filePath(u"folder"_s)));
        QCOMPARE(::mkfifo(QFile::encodeName(inside.filePath(u"pipe"_s)).constData(), 0600), 0);

        const TargetRoot root(inside.path());
        QVERIFY(root.isValid());
        QCOMPARE(root.read(u"/plain"_s).value_or("x"), "plain");
        QCOMPARE(root.read(u"/good"_s).value_or("x"), "plain");
        QVERIFY(!root.read(u"/absolute"_s));
        QVERIFY(!root.read(u"/relative"_s));
        QVERIFY(!root.read(u"/../../etc/passwd"_s));
        QVERIFY(!root.exists(u"/absolute"_s));
        QVERIFY(root.list(u"/folder"_s).isEmpty());
        QVERIFY(root.openFolder(u"/folder"_s) < 0);
        QVERIFY(!root.read(u"/pipe"_s)); // and does not hang
        QVERIFY(!root.read(u"/plain"_s, 2));
        QCOMPARE(root.readStart(u"/plain"_s, 2).value_or("x"), "pl");
        QCOMPARE(root.fileSize(u"/plain"_s), 5);
        QCOMPARE(root.fileSize(u"/nothing"_s), -1);
        QCOMPARE(root.list(u"/"_s).size(), 6);
        QVERIFY(!TargetRoot(u"/nonexistent"_s).read(u"/x"_s));
    }

    // The real program, as installed: outside the live session it does nothing.
    void realProcess()
    {
        QProcess process;
        process.start(QStringLiteral(HELPER_PATH), QStringList());
        QVERIFY(process.waitForStarted());
        process.write("garbage\n" + Protocol::request(2, u"scan"_s) + Protocol::request(3, u"diagnose"_s) + "{\"unfinished\":");
        process.closeWriteChannel();
        QVERIFY(process.waitForFinished(5000));
        QCOMPARE(process.exitCode(), 0);
        const QList<QByteArray> lines = process.readAllStandardOutput().split('\n');
        QCOMPARE(lines.size(), 4); // three answers and the empty end
        QCOMPARE(code(lines.at(0)), u"E_BAD_REQUEST"_s);
        QCOMPARE(code(lines.at(1)), u"E_NOT_LIVE"_s);
        QCOMPARE(code(lines.at(2)), u"E_NOT_LIVE"_s);
    }

    void tooLongLine()
    {
        QProcess process;
        process.start(QStringLiteral(HELPER_PATH), QStringList());
        QVERIFY(process.waitForStarted());
        process.write(QByteArray(Protocol::MaxRequestSize + 5000, 'a'));
        QVERIFY(process.waitForFinished(5000));
        QCOMPARE(process.exitCode(), 1);
    }
};

QTEST_GUILESS_MAIN(TestHelper)
#include "tst_helper.moc"
