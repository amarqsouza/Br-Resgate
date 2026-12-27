#include "report.h"

#include <QTest>

using namespace Qt::StringLiterals;
using namespace Resgate;

// The report leaves the computer: what it must never have, and what makes it useful.
class TestReport : public QObject
{
    Q_OBJECT

    static CommandEvent started(int number, const QString &program, const QStringList &arguments, bool inside = false)
    {
        return {.kind = CommandEvent::Started, .number = number, .program = program, .arguments = arguments, .inside = inside, .text = {}, .exitCode = 0, .failure = {}};
    }
    static CommandEvent output(int number, const QByteArray &text)
    {
        return {.kind = CommandEvent::Output, .number = number, .program = {}, .arguments = {}, .inside = false, .text = text, .exitCode = 0, .failure = {}};
    }
    static CommandEvent ended(int number, int exitCode)
    {
        return {.kind = CommandEvent::Ended, .number = number, .program = {}, .arguments = {}, .inside = false, .text = {}, .exitCode = exitCode, .failure = {}};
    }

private Q_SLOTS:
    void commandLines()
    {
        QCOMPARE(commandLine(u"/usr/bin/x"_s, {u"--a=b/c"_s, u"two words"_s, u"it's"_s, u""_s, u"\\EFI\\x"_s}), u"/usr/bin/x --a=b/c 'two words' 'it'\\''s' '' '\\EFI\\x'"_s);
    }

    void events()
    {
        QList<CommandEvent> events;
        setCommandListener([&events](const CommandEvent &event) {
            events.append(event);
        });
        QVERIFY(!runCommand(u"/bin/sh"_s, {u"-c"_s, u"echo out; echo err >&2; exit 3"_s}).ok);
        runCommand(u"/nonexistent"_s, {});
        setCommandListener({});
        runCommand(u"/bin/true"_s, {});
        QCOMPARE(events.size(), 6);
        QCOMPARE(events.at(0).kind, CommandEvent::Started);
        QCOMPARE(events.at(1).text + events.at(2).text, "out\nerr\n");
        QCOMPARE(events.at(3).exitCode, 3);
        QCOMPARE(events.at(3).number, events.at(0).number);
        QVERIFY(events.at(4).number > events.at(0).number && !events.at(5).failure.isEmpty());
    }

    void personalNames()
    {
        const QString e2fsck = u"/usr/sbin/e2fsck"_s;
        const QByteArray text = Report::withoutNames(e2fsck,
                                                     "/dev/sda2: Inode 13 ref count is 7, should be 2. FIXED.\n/dev/sda2: 13/16384 files (7.7% non-contiguous), 2098/16384 blocks\n"
                                                     "Entry 'carta para o juiz.odt' in /ana/Documentos (14) has deleted/unused inode 15.\nUnattached inode 16\nConnect to /lost+found? yes\n"
                                                     "Symlink /ana/segredo (inode #17) is invalid.\n/lost+found/ana.jpg\nPass 1: Checking inodes, blocks, and sizes\n/dev/mapper/br-resgate-1-2: clean, 1/2 files, 3/4 blocks\n");
        for (const char *name : {"carta", "Documentos", "segredo", "ana"}) {
            QVERIFY2(!text.contains(name), text.constData());
        }
        for (const char *useful : {"ref count is 7", "13/16384 files", "Unattached inode 16", "Connect to /lost+found?", "Pass 1:", "br-resgate-1-2: clean", "[3 lines not included"}) {
            QVERIFY2(text.contains(useful), useful);
        }
        QVERIFY(!Report::withoutNames(u"/usr/bin/du"_s, "10\t/run/x/home/ana/Fotos").contains("ana"));
        QCOMPARE(Report::withoutNames(u"/usr/bin/du"_s, {}), QByteArray());
        QVERIFY(!Report::withoutNames(u"/usr/sbin/chpasswd"_s, "chpasswd: (user ana maria) pam_chauthtok() failed\nchpasswd: (line 1, user ana) password not changed").contains("ana"));
        QCOMPARE(Report::withoutNames(u"/usr/bin/apt-get"_s, "Setting up 'x' (/usr)\n"), "Setting up 'x' (/usr)\n");
    }

    void identifiers()
    {
        const QByteArray text = Report::withoutIdentifiers("Boot0002* Samsung SSD S3ZHNF0K123\tPciRoot(0x0)/NVMe(0x1,00-25-38-5B-71-B0-12-34)/File(\\EFI\\x)\nMAC(001122334455,0)\n"
                                                           "\"serial_number\": \"WD-ABC\", \"wwn\": {\"naa\": 5, \"id\": 1}, \"label\":\"Fotos da Ana\", \"size\": 0 \"/media/ana/Fotos\"\n",
                                                           {u"s3zhnf0k123"_s, u"0"_s, QString()});
        for (const char *secret : {"S3ZHNF0K123", "00-25-38", "001122334455", "WD-ABC", "\"id\": 1", "Fotos", "ana"}) {
            QVERIFY2(!text.contains(secret), text.constData());
        }
        QVERIFY(text.contains("Samsung SSD") && text.contains("PciRoot(0x0)") && text.contains("\"size\": 0"));
    }

    void contents()
    {
        Report report;
        report.add(started(1, u"/usr/bin/lsblk"_s, {u"--json"_s}));
        report.add(output(1, "{}\n"));
        report.add(ended(1, 0));
        report.add(started(2, u"/usr/sbin/unix_chkpwd"_s, {u"maria"_s, u"nullok"_s}, true));
        report.add(ended(2, 7));
        report.add(started(3, u"/usr/bin/rsync"_s, {u"/run/x/home/maria/"_s}));
        report.add(u"diagnose"_s, {{u"system"_s, QJsonObject{{u"name"_s, u"Br OS"_s}, {u"device"_s, u"/dev/sda2"_s}, {u"users"_s, QJsonArray{u"maria"_s}}, {u"computer"_s, u"pc-da-maria"_s}}},
                                   {u"checks"_s, QJsonArray{QJsonObject{{u"id"_s, u"D8"_s}, {u"status"_s, u"problem"_s}, {u"code"_s, u"noLoader"_s}}}}});
        // The plan of R2 and R3 has names of folders, for the screen.
        report.add(u"plan"_s, {{u"steps"_s, QJsonArray{QJsonObject{{u"repair"_s, u"R2"_s}, {u"largest"_s, QJsonArray{QJsonObject{{u"path"_s, u"maria/Fotos"_s}}}}}}}, {u"refused"_s, QJsonArray{QJsonObject{{u"repair"_s, u"R5"_s}, {u"blockers"_s, QJsonArray{u"noSpace"_s}}}}}});
        report.add(u"execute"_s, {{u"steps"_s, QJsonArray{QJsonObject{{u"repair"_s, u"R4"_s}, {u"state"_s, u"failed"_s}, {u"code"_s, u"E_PACKAGES"_s}, {u"packages"_s, QJsonArray{u"vim"_s}}}}}});
        report.addFailure(u"undo"_s, u"E_UNDO_CHANGED"_s, {});
        BlockDevices devices;
        devices.disks.append(Disk{.path = u"/dev/sda"_s, .model = u"Modelo X"_s, .transport = {}, .partitionTable = u"gpt"_s, .size = 10, .removable = false, .readOnly = false, .volumes = {}});
        const QByteArray text = report.text(devices, {});
        QVERIFY2(!text.contains("maria"), text.constData());
        for (const char *useful : {"Br Resgate ", "/dev/sda: Modelo X", "$ /usr/bin/lsblk --json", "chroot$ /usr/sbin/unix_chkpwd […]", "-> exit 7", "/usr/bin/rsync […]", "Br OS", "D8  problem noLoader", "steps R2", "refused R5 noSpace",
                                   "R4 failed {\"code\":\"E_PACKAGES\",\"packages\":[\"vim\"]}", "E_UNDO_CHANGED"}) {
            QVERIFY2(text.contains(useful), useful);
        }
    }

    void repeatedOutput()
    {
        Report report;
        for (int number = 1; number <= 3; ++number) {
            report.add(started(number, u"/usr/bin/lsblk"_s, {}));
            report.add(output(number, QByteArray(300, number < 3 ? 'a' : 'b')));
        }
        const QByteArray text = report.text({}, {});
        QCOMPARE(text.count(QByteArray(300, 'a')), 1);
        QCOMPARE(text.count("[the same output as at "), 1);
        QVERIFY(text.contains(QByteArray(300, 'b')));
    }

    void size()
    {
        Report report;
        for (int number = 1; number <= 40; ++number) {
            report.add(started(number, u"/usr/bin/dpkg"_s, {QString::number(number)}));
            for (int piece = 0; piece < 5; ++piece) {
                report.add(output(number, QByteArray(40000, 'x') + '\n'));
            }
            report.add(output(number, "end of " + QByteArray::number(number) + '\n'));
        }
        const QByteArray text = report.text({}, {});
        QVERIFY(text.size() < 3 * 1024 * 1024);
        // All the commands stay, and the end of the last ones.
        QVERIFY(text.contains("$ /usr/bin/dpkg 1\n") && text.contains("$ /usr/bin/dpkg 40\n"));
        QVERIFY(text.contains("end of 40\n") && !text.contains("end of 1\n"));
        QVERIFY(text.contains("bytes before this are not included"));
    }
};

QTEST_GUILESS_MAIN(TestReport)
#include "tst_report.moc"
