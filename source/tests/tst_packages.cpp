#include "packages.h"
#include "systemfiles.h"

#include <QTest>

using namespace Qt::StringLiterals;
using namespace Resgate;

// The pure part of repairs R2, R3 and R4: the package database, APT and fstab.
class TestPackages : public QObject
{
    Q_OBJECT

    static QByteArray package(const QByteArray &name, const QByteArray &version, const QByteArray &status = "install ok installed", const QByteArray &more = {})
    {
        return "Package: " + name + "\nStatus: " + status + "\nVersion: " + version + "\nArchitecture: amd64\nInstalled-Size: 10\nDescription: x\n Package: not this\n Status: nor this\n" + more + "\n";
    }

private Q_SLOTS:
    void database()
    {
        const PackageDatabase database = parsePackages(package("a", "1:2.0") + package("b", "1", "install ok half-configured") + package("c", "1", "install reinstreq half-installed")
                                                       + package("d", "1", "deinstall ok config-files") + package("e", "1", "install ok installed", "Essential: yes\n")
                                                       + "Package: noStatus\nVersion: 1\n\n" + "Package: last\nStatus: install ok unpacked");
        QCOMPARE(database.packages.size(), 6);
        QCOMPARE(database.incomplete(), (QStringList{u"b"_s, u"c"_s, u"last"_s}));
        QCOMPARE(database.find(u"a"_s)->version, u"1:2.0"_s);
        QCOMPARE(database.find(u"a"_s)->installedSize, 10240);
        QVERIFY(database.find(u"a"_s)->isInstalled() && !database.find(u"d"_s)->isInstalled() && !database.find(u"c"_s)->isInstalled());
        QVERIFY(database.find(u"e"_s)->essential && !database.find(u"a"_s)->essential);
        QVERIFY(!database.find(u"not this"_s) && !database.find(u"noStatus"_s));
        QVERIFY(parsePackages("garbage\n\0\n\n").packages.isEmpty());
        // Without the blank line between two packages.
        QCOMPARE(parsePackages("Package: a\nStatus: install ok installed\nPackage: b\nStatus: install ok installed\n").packages.size(), 2);

        QCOMPARE(parsePackageFile(u"vim_2%3a9.1-1+deb13u1_amd64.deb"_s).version, u"2:9.1-1+deb13u1"_s);
        QCOMPARE(parsePackageFile(u"vim_2%3a9.1-1+deb13u1_amd64.deb"_s).name, u"vim"_s);
        QVERIFY(parsePackageFile(u"lock"_s).name.isEmpty());
    }

    void apt()
    {
        const AptPlan plan = parseAptSimulation("NOTE: This is only a simulation!\nReading package lists...\n"
                                                "Remv plasma-desktop [4:6.3.6-1]\nPurg old:i386 [1]\nInst new (2 Debian:13 [amd64])\nInst a [1] (2 x [all]) []\nConf new (2 Debian:13 [amd64])\n");
        QCOMPARE(plan.removed, (QStringList{u"plasma-desktop"_s, u"old"_s}));
        QCOMPARE(plan.installed, (QStringList{u"new"_s, u"a"_s}));
        QVERIFY(parseAptSimulation("0 upgraded, 0 newly installed, 0 to remove and 0 not upgraded.\n").isEmpty());

        const AptDownloads downloads = parseAptUris("Need to get 53.2 kB of archives.\n'http://d/hello_2.10_amd64.deb' hello_2.10_amd64.deb 53228 SHA256:20\n'http://d/x.deb' x.deb 2 MD5Sum:1\n");
        QCOMPARE(downloads.count, 2);
        QCOMPARE(downloads.bytes, 53230);

        QVERIFY(isNetworkFailure("Err:1 http://deb.debian.org trixie InRelease\n  Temporary failure resolving 'deb.debian.org'\n"));
        QVERIFY(isNetworkFailure("E: Failed to fetch http://x  Could not connect to x:80 (127.0.0.1). - connect (111: Connection refused)"));
        QVERIFY(!isNetworkFailure("E: Failed to fetch http://x  404  Not Found [IP: 1.2.3.4 80]"));
        QVERIFY(!isNetworkFailure("dpkg: error processing package x (--configure)"));
    }

    void protection()
    {
        const PackageDatabase database = parsePackages(package("bash", "1", "install ok installed", "Essential: yes\n") + package("game", "1") + package("plasma-desktop", "1"));
        QCOMPARE(protectedPackages({u"game"_s, u"libgame1"_s, u"plasma-desktop-data"_s, u"shimmer"_s}, database), QStringList());
        const QStringList needed{u"bash"_s, u"linux-image-6.12.1-amd64"_s, u"linux-image-amd64"_s, u"grub-efi-amd64"_s, u"grub2-common"_s, u"shim-signed"_s, u"plasma-desktop"_s, u"sddm"_s, u"systemd"_s, u"network-manager"_s};
        QCOMPARE(protectedPackages(needed, database), needed);
    }

    void kernels()
    {
        QStringList versions{u"6.12.121+deb13-amd64"_s, u"6.1.0-30-amd64"_s, u"6.12.9+deb13-amd64"_s, u"7.0.1+deb14-amd64"_s, u"6.12.121+deb13-rt-amd64"_s, u"7.0-rc3-amd64"_s};
        std::sort(versions.begin(), versions.end(), [](const QString &left, const QString &right) {
            return compareKernels(left, right) > 0;
        });
        QCOMPARE(versions, (QStringList{u"7.0.1+deb14-amd64"_s, u"7.0-rc3-amd64"_s, u"6.12.121+deb13-rt-amd64"_s, u"6.12.121+deb13-amd64"_s, u"6.12.9+deb13-amd64"_s, u"6.1.0-30-amd64"_s}));
        QCOMPARE(compareKernels(u"6.1"_s, u"6.1"_s), 0);
        QVERIFY(compareKernels(u"7.0-rc3"_s, u"7.0"_s) < 0);

        const PackageDatabase database = parsePackages(package("linux-image-6.1+deb-amd64", "1") + package("linux-headers-6.1+deb-amd64", "1") + package("linux-headers-6.1+deb-common", "1")
                                                       + package("linux-kbuild-6.1+deb", "1") + package("linux-image-6.10+deb-amd64", "1") + package("linux-image-6.1+deb-amd64-unsigned", "", "unknown ok not-installed"));
        QCOMPARE(kernelPackages(u"6.1+deb-amd64"_s, {u"6.10+deb-amd64"_s}, database),
                 (QStringList{u"linux-image-6.1+deb-amd64"_s, u"linux-headers-6.1+deb-amd64"_s, u"linux-headers-6.1+deb-common"_s, u"linux-kbuild-6.1+deb"_s}));
        // Another kernel of the same build stays: what they share stays too.
        QCOMPARE(kernelPackages(u"6.1+deb-amd64"_s, {u"6.1+deb-rt-amd64"_s, u"6.1+deb-cloud"_s}, database), (QStringList{u"linux-image-6.1+deb-amd64"_s, u"linux-headers-6.1+deb-amd64"_s}));
    }

    void fstabLines()
    {
        // As libmount: numbers in the last two fields, and nothing after them is read.
        const Fstab fstab = parseFstab("UUID=a / ext4 defaults 0 1 # comment\nUUID=b /b ext4\nUUID=c /c ext4 defaults # comment\nUUID=d /my disk ext4 defaults 0 0\nUUID=e /e\n");
        QCOMPARE(fstab.entries.size(), 2);
        QCOMPARE(fstab.invalidLines, (QList<int>{3, 4, 5}));
        QCOMPARE(fstab.entries.at(0).options, QStringList{u"defaults"_s});
    }

    void fstabChanges()
    {
        const QByteArray before = "# comment\n\n  UUID=old\t/home   ext4\tdefaults,noatime 0 2 # mine\nUUID=x none swap\nLABEL=\"y\" /d ext4 rw";
        QCOMPARE(setFstabDevice(before, 3, u"UUID=new"_s), "# comment\n\n  UUID=new\t/home   ext4\tdefaults,noatime 0 2 # mine\nUUID=x none swap\nLABEL=\"y\" /d ext4 rw");
        QCOMPARE(addFstabOption(before, 3, u"nofail"_s), "# comment\n\n  UUID=old\t/home   ext4\tdefaults,noatime,nofail 0 2 # mine\nUUID=x none swap\nLABEL=\"y\" /d ext4 rw");
        QCOMPARE(addFstabOption(before, 4, u"nofail"_s), "# comment\n\n  UUID=old\t/home   ext4\tdefaults,noatime 0 2 # mine\nUUID=x none swap defaults,nofail\nLABEL=\"y\" /d ext4 rw");
        QCOMPARE(addFstabOption(before, 5, u"nofail"_s), before + ",nofail");
        QCOMPARE(setFstabDevice(before, 99, u"UUID=new"_s), before);
        QCOMPARE(appendFstabLine("a", u"b"_s), "a\nb\n");
        QCOMPARE(appendFstabLine("", u"b"_s), "b\n");
        QCOMPARE(withoutLines("a\nb\nc\n", {2}), "a\nc\n");
    }

    void users()
    {
        const QList<User> users = parseUsers("root:x:0:0:r:/root:/bin/bash\nana:x:1000:1000::/home/ana:/bin/bash\nsvc:x:1001:1001::/:/usr/sbin/nologin\n");
        QCOMPARE(users.size(), 1);
        QCOMPARE(users.at(0).name, u"ana"_s);
        QCOMPARE(users.at(0).id, 1000u);
        QCOMPARE(users.at(0).home, u"/home/ana"_s);
    }
};

QTEST_GUILESS_MAIN(TestPackages)
#include "tst_packages.moc"
