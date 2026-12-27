#include "blockdevices.h"
#include "filecopy.h"
#include "livesystem.h"
#include "protocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace Resgate;

class TestCore : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void live_data()
    {
        QTest::addColumn<QByteArray>("cmdline");
        QTest::addColumn<bool>("runLive");
        QTest::addColumn<bool>("expected");
        QTest::newRow("live") << QByteArray("BOOT_IMAGE=/live/vmlinuz boot=live components quiet\n") << true << true;
        QTest::newRow("installed") << QByteArray("BOOT_IMAGE=/boot/vmlinuz root=UUID=1 ro quiet\n") << false << false;
        QTest::newRow("no /run/live") << QByteArray("boot=live\n") << false << false;
        QTest::newRow("only /run/live") << QByteArray("root=/dev/sda1\n") << true << false;
        QTest::newRow("part of another word") << QByteArray("xboot=live boot=liveness\n") << true << false;
    }
    void live()
    {
        QFETCH(QByteArray, cmdline);
        QFETCH(bool, runLive);
        QTEST(LiveSystem::isLive(cmdline, runLive), "expected");
    }

    void requests_data()
    {
        QTest::addColumn<QByteArray>("line");
        QTest::addColumn<QString>("code");
        QTest::addColumn<qint64>("id");
        QTest::newRow("scan") << QByteArray(R"({"version":1,"id":3,"type":"scan"})") << QString() << qint64(3);
        QTest::newRow("not json") << QByteArray("scan") << u"E_BAD_REQUEST"_s << qint64(0);
        QTest::newRow("array") << QByteArray("[]") << u"E_BAD_REQUEST"_s << qint64(0);
        QTest::newRow("no id") << QByteArray(R"({"version":1,"type":"scan"})") << u"E_BAD_REQUEST"_s << qint64(0);
        QTest::newRow("version") << QByteArray(R"({"version":2,"id":3,"type":"scan"})") << u"E_VERSION"_s << qint64(3);
        QTest::newRow("unknown") << QByteArray(R"({"version":1,"id":3,"type":"run"})") << u"E_UNKNOWN_OPERATION"_s << qint64(3);
        QTest::newRow("data") << QByteArray(R"({"version":1,"id":3,"type":"scan","data":"x"})") << u"E_BAD_REQUEST"_s << qint64(3);
    }
    void requests()
    {
        QFETCH(QByteArray, line);
        const Protocol::ParsedRequest parsed = Protocol::parseRequest(line);
        QTEST(parsed.errorCode, "code");
        QTEST(parsed.id, "id");
        QCOMPARE(parsed.request.has_value(), parsed.errorCode.isEmpty());
    }

    void portableNames()
    {
        for (const char *name : {"foto.jpg", "Área de Trabalho", "a[1]", ".config", "#x;"}) {
            QVERIFY2(FileCopy::isPortableName(name), name);
        }
        for (const char *name : {"a:b", "a*b", "a?b", "a\\b", "a|b", "a\nb", "fim.", "fim ", "inv\351lido"}) {
            QVERIFY2(!FileCopy::isPortableName(name), name);
        }
        QVERIFY(FileCopy::isPortableName(QByteArray("ã").repeated(127)));
        QCOMPARE(FileCopy::caseKey("ÁREA"), FileCopy::caseKey("área"));
        QCOMPARE(FileCopy::limitsOf(u"vfat"_s).maximumSize, 4294967295);
        QVERIFY(!FileCopy::limitsOf(u"ntfs"_s).linuxNames);
        QVERIFY(!FileCopy::isDestination(u"iso9660"_s));
        QCOMPARE(FileCopy::folderName(u"pc/da: ana"_s, QDate(2026, 1, 2)), u"Resgate pc-da- ana 2026-01-02"_s);
        QCOMPARE(FileCopy::folderName({}, QDate(2026, 1, 2)), u"Resgate 2026-01-02"_s);
    }

    void rsyncTexts()
    {
        QCOMPARE(FileCopy::excludePattern("/a\\b"), QByteArray("/a\\b"));
        QCOMPARE(FileCopy::excludePattern("/a[1]\\*"), QByteArray("/a\\[1\\]\\\\\\*"));
        QCOMPARE(FileCopy::parseProgress("\r  2   0%    0.00kB/s    0:00:00  \r 20971524  99%  800.00MB/s 0:00:00\r  2097"), 20971524);
        QCOMPARE(FileCopy::parseProgress("nothing"), -1);
        const QList<QByteArray> expected{"/a/\"b\""};
        QCOMPARE(FileCopy::parseErrors("rsync: [sender] send_files failed to open \"/a/\"b\"\": Permission denied (13)\n"
                                       "rsync: read errors mapping \"/a/\"b\"\": Input/output error (5)\nrsync error: some files (code 23)\n"),
                 expected);
    }

    void messagesAreOneLine()
    {
        const QByteArray line = Protocol::error(1, u"E_X"_s, u"a\nb"_s);
        QCOMPARE(line.count('\n'), 1);
        QVERIFY(line.endsWith('\n'));
    }

    void lsblk()
    {
        const QByteArray json = R"({"blockdevices":[
          {"kname":"loop0","path":"/dev/loop0","type":"loop","fstype":"squashfs","size":3000,"mountpoints":["/run/live/rootfs/filesystem.squashfs"]},
          {"kname":"sda","path":"/dev/sda","type":"disk","fstype":null,"size":1000,"model":"SSD ","tran":"sata","rm":false,"ro":false,"pttype":"gpt","mountpoints":[null],"children":[
            {"kname":"sda1","path":"/dev/sda1","type":"part","fstype":"vfat","size":100,"uuid":"AA-BB","parttype":"C12A7328-F81F-11D2-BA4B-00A0C93EC93B","mountpoints":[null]},
            {"kname":"sda2","path":"/dev/sda2","type":"part","fstype":"ext4","size":700,"uuid":"u2","label":"raiz","mountpoints":["/media/user/raiz"]},
            {"kname":"sda3","path":"/dev/sda3","type":"part","fstype":"crypto_LUKS","size":100,"mountpoints":[],"children":[
              {"kname":"dm-0","path":"/dev/mapper/x","type":"crypt","fstype":"ext4","size":90,"mountpoints":["/mnt"]}]},
            {"kname":"sda4","path":"/dev/sda4","type":"part","fstype":"swsuspend","size":100,"mountpoints":[null]}]},
          {"kname":"sdb","path":"/dev/sdb","type":"disk","fstype":null,"size":500,"tran":"usb","rm":true,"mountpoints":[null],"children":[
            {"kname":"sdb1","path":"/dev/sdb1","type":"part","fstype":"ext4","size":400,"mountpoints":["/run/live/medium"]},
            {"kname":"sdb2","path":"/dev/sdb2","type":"part","fstype":"ext4","size":50,"label":"persistence","mountpoints":[null]}]},
          {"kname":"sdc","path":"/dev/sdc","type":"disk","fstype":"iso9660","size":500,"tran":"usb","rm":true,"mountpoints":[null]},
          {"kname":"sdd","path":"/dev/sdd","type":"disk","fstype":null,"size":0,"mountpoints":[null]},
          {"kname":"sr0","path":"/dev/sr0","type":"rom","fstype":null,"size":500,"mountpoints":[null]},
          {"kname":"zram0","path":"/dev/zram0","type":"disk","fstype":"swap","size":500,"mountpoints":["[SWAP]"]},
          {"kname":"sde","path":"/dev/sde","type":"disk","fstype":"ext4","size":50,"mountpoints":[null]}
        ]})";
        const auto devices = parseLsblk(json);
        QVERIFY(devices);
        QVERIFY(devices->liveMediumFound);
        QCOMPARE(devices->disks.size(), 2);

        const Disk &sda = devices->disks.at(0);
        QCOMPARE(sda.path, u"/dev/sda"_s);
        QCOMPARE(sda.model, u"SSD"_s);
        QCOMPARE(sda.volumes.size(), 5);
        QCOMPARE(sda.volumes.at(0).kind, VolumeKind::Efi);
        QCOMPARE(sda.volumes.at(1).kind, VolumeKind::Ext4);
        QCOMPARE(sda.volumes.at(1).label, u"raiz"_s);
        QVERIFY(sda.volumes.at(1).isMounted());
        QCOMPARE(sda.volumes.at(2).kind, VolumeKind::Luks);
        QVERIFY(sda.volumes.at(2).isMounted());
        // Open: what is inside comes next, and says where it is.
        QCOMPARE(sda.volumes.at(2).opened, u"/dev/mapper/x"_s);
        QCOMPARE(sda.volumes.at(3).kind, VolumeKind::Ext4);
        QCOMPARE(sda.volumes.at(3).path, u"/dev/mapper/x"_s);
        QCOMPARE(sda.volumes.at(3).partition(), u"/dev/sda3"_s);
        QCOMPARE(sda.volumes.at(4).kind, VolumeKind::Hibernated);
        QVERIFY(!sda.volumes.at(4).isMounted());

        // A file system without a partition table.
        QCOMPARE(devices->disks.at(1).path, u"/dev/sde"_s);
        QCOMPARE(devices->disks.at(1).volumes.size(), 1);
    }

    // The real lsblk of this computer, read-only: partitions must come inside their disks.
    void realLsblkIsATree()
    {
        QProcess process;
        process.start(u"/usr/bin/lsblk"_s, lsblkArguments());
        QVERIFY(process.waitForFinished());
        QCOMPARE(process.exitCode(), 0);
        const QJsonArray devices = QJsonDocument::fromJson(process.readAllStandardOutput()).object().value("blockdevices"_L1).toArray();
        for (const QJsonValue &device : devices) {
            QVERIFY(device.toObject().value("type"_L1).toString() != "part"_L1);
        }
    }

    void malformedLsblk()
    {
        QVERIFY(!parseLsblk({}));
        QVERIFY(!parseLsblk("{\"blockdevices\":"));
        QVERIFY(!parseLsblk("{\"blockdevices\":{}}"));
        const auto odd = parseLsblk("{\"blockdevices\":[null,1,{}]}");
        QVERIFY(odd);
        QVERIFY(odd->disks.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "tst_core.moc"
