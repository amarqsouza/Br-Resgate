#include "backupset.h"
#include "bootfiles.h"
#include "diagnosis.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace Resgate;

// The parts of repair R5 that need neither root nor a real disk. The rest is in tests/vm/repair.sh.
class TestRepair : public QObject
{
    Q_OBJECT

    static void put(const QString &path, const QByteArray &content)
    {
        QDir().mkpath(path.section(u'/', 0, -2));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }
    static QByteArray get(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("(absent)");
    }

private Q_SLOTS:
    void grubOption()
    {
        const QByteArray key = "GRUB_DISABLE_OS_PROBER";
        QCOMPARE(setGrubOption("A=1\n#GRUB_DISABLE_OS_PROBER=false\n", key, "false"), QByteArray("A=1\n#GRUB_DISABLE_OS_PROBER=false\nGRUB_DISABLE_OS_PROBER=false\n"));
        // The last assignment is the one that counts.
        QCOMPARE(setGrubOption("GRUB_DISABLE_OS_PROBER=false\n GRUB_DISABLE_OS_PROBER=true\nB=2", key, "false"), QByteArray("GRUB_DISABLE_OS_PROBER=false\nGRUB_DISABLE_OS_PROBER=false\nB=2"));
        QCOMPARE(setGrubOption("A=1", key, "false"), QByteArray("A=1\nGRUB_DISABLE_OS_PROBER=false\n"));
        QCOMPARE(setGrubOption({}, key, "false"), QByteArray("GRUB_DISABLE_OS_PROBER=false\n"));
    }

    void folder_data()
    {
        QTest::addColumn<QStringList>("ours");
        QTest::addColumn<QStringList>("folders");
        QTest::addColumn<QString>("loader");
        QTest::addColumn<QString>("expected");
        const QStringList none;
        QTest::newRow("usual") << QStringList{u"Br_OS"_s} << QStringList{u"Br_OS"_s, u"ubuntu"_s} << u"/EFI/BR_OS/SHIMX64.EFI"_s << u"Br_OS"_s;
        QTest::newRow("erased") << none << QStringList{u"Microsoft"_s} << u"/EFI/BR_OS/SHIMX64.EFI"_s << u"Br_OS"_s;
        QTest::newRow("erased, no entry") << none << none << QString() << u"Br_OS"_s;
        QTest::newRow("erased, custom name") << none << none << u"/EFI/trabalho/shimx64.efi"_s << u"trabalho"_s;
        QTest::newRow("custom name") << QStringList{u"trabalho"_s} << QStringList{u"trabalho"_s} << QString() << u"trabalho"_s;
        QTest::newRow("started one wins") << QStringList{u"Br_OS"_s, u"novo"_s} << QStringList{u"Br_OS"_s, u"novo"_s} << u"/EFI/novo/shimx64.efi"_s << u"novo"_s;
        QTest::newRow("belongs to another copy") << none << QStringList{u"Br_OS"_s} << QString() << u"Br_OS-1234abcd"_s;
        QTest::newRow("entry of Windows") << none << QStringList{u"Microsoft"_s} << u"/EFI/Microsoft/Boot/bootmgfw.efi"_s << u"Br_OS"_s;
        QTest::newRow("unsafe name") << QStringList{u"--x"_s} << QStringList{u"--x"_s} << QString() << u"Br_OS"_s;
    }
    void folder()
    {
        QFETCH(QStringList, ours);
        QFETCH(QStringList, folders);
        QFETCH(QString, loader);
        BootSetup setup;
        setup.defaultFolder = u"Br_OS"_s;
        setup.system = u"1234abcd"_s;
        EfiChoice choice;
        choice.volume.partitionUuid = u"aa"_s;
        choice.ours = ours;
        choice.folders = folders;
        if (!loader.isEmpty()) {
            setup.entries = EfiBootEntries{{u"0001"_s}, {{.number = u"0001"_s, .name = {}, .active = true, .partitionUuid = u"AA"_s, .loader = loader}}};
        }
        QTEST(setup.folderFor(choice), "expected");
    }

    void backup()
    {
        QTemporaryDir folder;
        const QString root = folder.path();
        put(root + "/etc/default/grub"_L1, "A=1\n");
        put(root + "/boot/grub/grub.cfg"_L1, "old");
        put(root + "/boot/grub/x86_64-efi/a.mod"_L1, "a");
        put(root + "/boot/grub/grubenv"_L1, "env");
        put(root + "/disk"_L1, "0123456789");
        const TargetRoot files(root);
        const QList<BackupSet::Area> areas{{u"bootCode"_s, root + "/disk"_L1, 2, 4}};

        std::optional<BackupSet> set = BackupSet::create(files, u"R5"_s);
        QVERIFY(set);
        QVERIFY(set->addFile(u"/etc/default/grub"_s) && set->addTree(u"/boot/grub"_s) && set->addTree(u"/boot/efi/EFI/Br_OS"_s) && set->addArea(areas.constFirst()));
        QVERIFY(!set->addFile(u"/etc/passwd"_s));
        QVERIFY(set->save(BackupSet::Started));
        QCOMPARE(BackupSet::latest(files).value("state"_L1).toString(), u"started"_s);

        put(root + "/etc/default/grub"_L1, "A=2\n");
        put(root + "/boot/grub/grub.cfg"_L1, "new");
        QFile::remove(root + "/boot/grub/x86_64-efi/a.mod"_L1);
        put(root + "/boot/grub/fonts/f"_L1, "f");
        put(root + "/boot/efi/EFI/Br_OS/grubx64.efi"_L1, "g");
        put(root + "/disk"_L1, "01abcd6789");
        QVERIFY(set->finish(areas));

        const QString name = BackupSet::latest(files).value("name"_L1).toString();
        std::optional<BackupSet> loaded = BackupSet::load(files, name);
        QVERIFY(loaded && loaded->isUnchanged(areas));
        put(root + "/boot/grub/grubenv"_L1, "started"); // GRUB does it on every start
        QVERIFY(loaded->isUnchanged(areas));
        put(root + "/boot/grub/grub.cfg"_L1, "newer");
        QVERIFY(!loaded->isUnchanged(areas));

        QString detail;
        QVERIFY2(loaded->restore(areas, &detail), qPrintable(detail));
        QCOMPARE(get(root + "/etc/default/grub"_L1), "A=1\n");
        QCOMPARE(get(root + "/boot/grub/grub.cfg"_L1), "old");
        QCOMPARE(get(root + "/boot/grub/x86_64-efi/a.mod"_L1), "a");
        QCOMPARE(get(root + "/disk"_L1), "0123456789");
        QVERIFY(!QFile::exists(root + "/boot/grub/fonts"_L1));
        QVERIFY(!QFile::exists(root + "/boot/efi/EFI/Br_OS"_L1));
        QVERIFY(loaded->save(BackupSet::Undone));
        QVERIFY(BackupSet::latest(files).isEmpty());
    }

    void damagedBackupChangesNothing()
    {
        QTemporaryDir folder;
        const QString root = folder.path();
        put(root + "/boot/grub/a"_L1, "a");
        put(root + "/boot/grub/b"_L1, "b");
        const TargetRoot files(root);
        std::optional<BackupSet> set = BackupSet::create(files, u"R5"_s);
        QVERIFY(set && set->addTree(u"/boot/grub"_s) && set->save(BackupSet::Started));
        const QString copies = root + "/var/backups/br-resgate/"_L1 + BackupSet::latest(files).value("name"_L1).toString();
        put(copies + "/0002.bak"_L1, "x");
        put(root + "/boot/grub/a"_L1, "changed");
        QString detail;
        QVERIFY(!set->restore({}, &detail));
        QCOMPARE(get(root + "/boot/grub/a"_L1), "changed");
        // A manifest that points elsewhere, or a name that is a path.
        QFile manifest(copies + "/manifest.json"_L1);
        QVERIFY(manifest.open(QIODevice::ReadWrite));
        const QByteArray hostile = manifest.readAll().replace("/boot/grub/a", "/etc/shadow");
        manifest.resize(0);
        manifest.seek(0);
        manifest.write(hostile);
        manifest.close();
        put(copies + "/0002.bak"_L1, "b");
        std::optional<BackupSet> loaded = BackupSet::load(files, copies.section(u'/', -1));
        QVERIFY(loaded && !loaded->restore({}, &detail));
        QVERIFY(!QFile::exists(root + "/etc/shadow"_L1));
        QVERIFY(!BackupSet::load(files, u"../../../etc"_s));
    }

    void writingStaysInside()
    {
        QTemporaryDir outside;
        QTemporaryDir folder;
        put(outside.path() + "/f"_L1, "intact");
        QVERIFY(QFile::link(outside.path(), folder.path() + "/link"_L1));
        QVERIFY(QFile::link(outside.path() + "/f"_L1, folder.path() + "/file"_L1));
        const TargetRoot files(folder.path());
        QVERIFY(!files.write(u"/link/f"_s, "x"));
        QVERIFY(!files.write(u"/file"_s, "x"));
        files.remove(u"/link/f"_s);
        QCOMPARE(get(outside.path() + "/f"_L1), "intact");
        QVERIFY(files.createFolder(u"/a/b/c"_s) && files.write(u"/a/b/c/d"_s, "ok"));
        QCOMPARE(get(folder.path() + "/a/b/c/d"_L1), "ok");
        QCOMPARE(QDir(folder.path() + "/a/b/c"_L1).entryList(QDir::Files | QDir::Hidden), QStringList{u"d"_s});
    }
};

QTEST_GUILESS_MAIN(TestRepair)
#include "tst_repair.moc"
