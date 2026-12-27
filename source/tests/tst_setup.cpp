#include "fstabrepair.h"
#include "fstabsetup.h"
#include "spacerepair.h"
#include "spacesetup.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <map>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace Resgate;

// What the repairs decide by looking at disks, on plain folders instead of partitions.
class TestSetup : public QObject
{
    Q_OBJECT

    std::map<QString, std::unique_ptr<QTemporaryDir>> m_partitions; // by device
    BlockDevices m_devices;

    static void put(const QString &path, const QByteArray &content = "x")
    {
        QVERIFY(QDir().mkpath(QFileInfo(path).path()));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }
    void put(const QString &device, const QString &path, const QByteArray &content = "x")
    {
        put(m_partitions.at(device)->path() + path, content);
    }
    TargetRoot open(const QString &device) const
    {
        return TargetRoot(m_partitions.at(device)->path());
    }
    InstalledSystem system() const
    {
        return *identifySystem(open(u"/dev/sda2"_s), m_devices.disks.at(0).volumes.at(1));
    }
    FstabSetup examine() const
    {
        return examineFstab(m_devices, system(), [this](const Volume &volume) {
            return m_partitions.contains(volume.path) ? open(volume.path) : TargetRoot();
        });
    }
    // "line device solution candidates", as the test expects it.
    static QStringList describe(const FstabSetup &setup)
    {
        static const QStringList Names{u"certain"_s, u"choose"_s, u"optional"_s, u"notFound"_s};
        QStringList found;
        for (const FstabDefect &defect : setup.defects) {
            QStringList devices;
            for (const FstabCandidate &candidate : defect.candidates) {
                devices.append(candidate.volume.path.section(u'/', -1));
            }
            found.append(u"%1 %2 %3 %4"_s.arg(defect.line).arg(defect.mountPoint, Names.at(defect.solution), devices.join(u',')).trimmed());
        }
        return found;
    }

private Q_SLOTS:
    void init()
    {
        m_partitions.clear();
        m_devices = *parseLsblk(R"({"blockdevices":[
            {"path":"/dev/sda","kname":"sda","type":"disk","size":9,"children":[
                {"path":"/dev/sda1","type":"part","fstype":"vfat","parttype":"c12a7328-f81f-11d2-ba4b-00a0c93ec93b","uuid":"EF-1"},
                {"path":"/dev/sda2","type":"part","fstype":"ext4","uuid":"root"},
                {"path":"/dev/sda3","type":"part","fstype":"ext4","uuid":"boot"},
                {"path":"/dev/sda4","type":"part","fstype":"ext4","uuid":"home"},
                {"path":"/dev/sda5","type":"part","fstype":"swap","uuid":"swap"}]},
            {"path":"/dev/sdb","kname":"sdb","type":"disk","size":9,"tran":"usb","children":[
                {"path":"/dev/sdb1","type":"part","fstype":"ext4","uuid":"copy"}]}]})");
        for (const QString &device : {u"/dev/sda1"_s, u"/dev/sda2"_s, u"/dev/sda3"_s, u"/dev/sda4"_s, u"/dev/sdb1"_s}) {
            m_partitions[device] = std::make_unique<QTemporaryDir>();
        }
        const QByteArray uid = QByteArray::number(::getuid());
        put(u"/dev/sda2"_s, u"/etc/os-release"_s, "ID=bros\nVERSION_ID=13\n");
        put(u"/dev/sda2"_s, u"/etc/passwd"_s, "ana:x:" + uid + ":1000::/home/ana:/bin/bash\n");
        put(u"/dev/sda2"_s, u"/usr/lib/modules/6.1/modules.dep"_s);
        put(u"/dev/sda2"_s, u"/usr/lib/grub/x86_64-efi/x"_s);
        put(u"/dev/sda1"_s, u"/EFI/Br_OS/grub.cfg"_s, "search.fs_uuid 0123abcd-1111 root\n");
        put(u"/dev/sda3"_s, u"/vmlinuz-6.1"_s);
        put(u"/dev/sda4"_s, u"/ana/Fotos/a"_s);
        put(u"/dev/sda4"_s, u"/.oculto"_s);
        if (::getuid() < 1000) {
            QSKIP("needs a common user");
        }
    }

    void nothingWrong()
    {
        put(u"/dev/sda2"_s, u"/etc/fstab"_s, "UUID=root / ext4 defaults 0 1\nUUID=home /home ext4 defaults 0 2\nUUID=gone /x ext4 nofail 0 2\n");
        QCOMPARE(describe(examine()), QStringList());
    }

    void certain()
    {
        put(u"/dev/sda2"_s, u"/etc/fstab"_s,
            "UUID=other / ext4 defaults 0 1\nUUID=1 /boot ext4 defaults 0 2\nUUID=2 /home ext4 defaults 0 2\nUUID=3 /boot/efi vfat defaults 0 2\nUUID=4 none swap sw 0 0\nUUID=5 /dados ext4 defaults 0 2\nUUID=6 /var ext4 defaults 0 2\n");
        const FstabSetup setup = examine();
        QCOMPARE(describe(setup),
                 (QStringList{u"1 / certain sda2"_s, u"2 /boot certain sda3"_s, u"3 /home certain sda4"_s, u"4 /boot/efi certain sda1"_s, u"5 none certain sda5"_s, u"6 /dados optional"_s, u"7 /var notFound"_s}));
        QCOMPARE(setup.defects.at(2).candidates.at(0).contents, QStringList{u"ana"_s});
        QCOMPARE(setup.assumed(u"/home"_s)->path, u"/dev/sda4"_s);
        QVERIFY(!setup.assumed(u"/var"_s));
    }

    void neverGuesses()
    {
        put(u"/dev/sda2"_s, u"/etc/fstab"_s, "UUID=root / ext4 defaults 0 1\nUUID=1 /home ext4 defaults 0 2\nUUID=2 /boot ext4 defaults 0 2\n");
        // A copy on an external disk does not make the internal one doubtful.
        put(u"/dev/sdb1"_s, u"/ana/Fotos/a"_s);
        QCOMPARE(describe(examine()).at(0), u"2 /home certain sda4,sdb1"_s);
        // Two internal ones do; and so does a folder of nobody that this system knows.
        m_devices.disks[1].removable = false;
        QCOMPARE(describe(examine()).at(0), u"2 /home choose sda4,sdb1"_s);
        QVERIFY(QDir(m_partitions.at(u"/dev/sdb1"_s)->filePath(u"ana"_s)).removeRecursively());
        QVERIFY(QDir(m_partitions.at(u"/dev/sda4"_s)->filePath(u"ana"_s)).removeRecursively());
        put(u"/dev/sda4"_s, u"/beto/a"_s);
        QCOMPARE(describe(examine()).at(0), u"2 /home choose sda4"_s);
        // The /boot of another system.
        QVERIFY(QFile::rename(m_partitions.at(u"/dev/sda3"_s)->filePath(u"vmlinuz-6.1"_s), m_partitions.at(u"/dev/sda3"_s)->filePath(u"vmlinuz-9.9"_s)));
        QCOMPARE(describe(examine()).at(1), u"3 /boot choose sda3"_s);
        // The root of a system is never a candidate.
        put(u"/dev/sda3"_s, u"/etc/os-release"_s);
        QCOMPARE(describe(examine()).at(1), u"3 /boot notFound"_s);
    }

    void clonedDisk()
    {
        // The same identification in both: whichever is chosen, the line is the same.
        put(u"/dev/sda2"_s, u"/etc/fstab"_s, "UUID=root / ext4 defaults 0 1\nUUID=1 /home ext4 defaults 0 2\n");
        put(u"/dev/sdb1"_s, u"/ana/Fotos/a"_s);
        m_devices.disks[1].removable = false;
        m_devices.disks[1].volumes[0].uuid = u"home"_s;
        QCOMPARE(describe(examine()), QStringList{u"2 /home certain sda4"_s});
    }

    void withoutList()
    {
        put(u"/dev/sda2"_s, u"/var/lib/dpkg/status"_s);
        QCOMPARE(describe(examine()), (QStringList{u"0 / certain sda2"_s, u"0 /boot certain sda3"_s, u"0 /home certain sda4"_s, u"0 /boot/efi certain sda1"_s, u"0 none certain sda5"_s}));
        // What is not empty is not separate, and nothing doubtful gets a line.
        put(u"/dev/sda2"_s, u"/boot/vmlinuz-6.1"_s);
        QVERIFY(QDir(m_partitions.at(u"/dev/sda4"_s)->filePath(u"ana"_s)).removeRecursively());
        put(u"/dev/sda4"_s, u"/beto/a"_s);
        QCOMPARE(describe(examine()), (QStringList{u"0 / certain sda2"_s, u"0 /boot/efi certain sda1"_s, u"0 none certain sda5"_s}));
        // With other lines, only the one of the root is missing.
        put(u"/dev/sda2"_s, u"/etc/fstab"_s, "proc /proc proc defaults 0 0\n");
        QCOMPARE(describe(examine()), QStringList{u"0 / certain sda2"_s});
    }

    void applied()
    {
        const QByteArray before = "# mine\nUUID=a /home ext4 defaults 0 2\nUUID=b /d ext4 defaults 0 2";
        QCOMPARE(FstabRepair::apply(before, {{2, u"/home"_s, u"ext4"_s, u"UUID=home"_s}, {3, u"/d"_s, u"ext4"_s, {}}, {0, u"/"_s, u"ext4"_s, u"UUID=root"_s}, {0, u"none"_s, u"swap"_s, u"UUID=s"_s}}),
                 "# mine\nUUID=home /home ext4 defaults 0 2\nUUID=b /d ext4 defaults,nofail 0 2\nUUID=root / ext4 errors=remount-ro 0 1\nUUID=s none swap sw 0 0\n");
    }

    void verification()
    {
        const QByteArray good = "\n0 parse errors, 2 errors, 1 warning\n/\n   [W] cannot detect on-disk filesystem type\n/x\n   [E] unreachable on boot required target: No such file or directory\n   [E] unreachable on boot required source: UUID=1\n";
        QCOMPARE(FstabRepair::newErrors(good, good), QStringList());
        // A disk that is not connected is not an error of the list.
        QCOMPARE(FstabRepair::newErrors("/y\n", "/y\n   [E] unreachable on boot required source: UUID=2\n"), QStringList());
        QCOMPARE(FstabRepair::newErrors(good, good + "/z\n   [E] unsupported source tag: UID\n").size(), 1);
        QCOMPARE(FstabRepair::newErrors("/x\n   [E] undefined target (fs_file)\n", "/y\n   [E] undefined target (fs_file)\n").size(), 1);
    }

    void space()
    {
        const auto status = [](const QByteArray &name, const QByteArray &version, const QByteArray &state) {
            return "Package: " + name + "\nStatus: install ok " + state + "\nVersion: " + version + "\nInstalled-Size: 1000\n\n";
        };
        const QString root = u"/dev/sda2"_s;
        put(root, u"/etc/fstab"_s, "UUID=root / ext4 defaults 0 1\n");
        const QByteArray big(3 * 1024 * 1024, 'x');
        for (const QString &version : {u"6.1"_s, u"6.2"_s, u"6.10"_s}) {
            put(root, "/boot/vmlinuz-"_L1 + version, big);
            put(root, "/boot/initrd.img-"_L1 + version, big);
            put(root, "/usr/lib/modules/"_L1 + version + "/x"_L1);
        }
        put(root, u"/boot/initrd.img-6.2.new"_s, big);
        put(root, u"/var/cache/apt/archives/a_1_amd64.deb"_s, big);
        put(root, u"/var/cache/apt/archives/a_2_amd64.deb"_s, big);
        put(root, u"/var/cache/apt/archives/lock"_s, big);
        const QByteArray finished = status("linux-image-6.1", "1", "installed") + status("linux-image-6.2", "1", "installed") + status("linux-image-6.10", "1", "installed") + status("a", "1", "installed");
        const auto items = [&](const QByteArray &database) {
            const TargetRoot files = open(root);
            const InstalledSystem installed = system();
            const std::vector<EfiPartition> efi;
            SystemView view{.devices = m_devices, .system = installed, .files = files, .missingFolders = {}, .separateFolders = {}, .bootUuid = {}, .uefiSession = false, .efiEntries = {}, .firstSector = {}, .efiPartitions = efi};
            QHash<QString, SpaceItem> found;
            for (const SpaceItem &item : deletableItems(view, parsePackages(database))) {
                found.insert(item.id, item);
            }
            return found;
        };
        QHash<QString, SpaceItem> found = items(finished);
        QCOMPARE(found[u"packages"_s].files, (QStringList{u"/var/cache/apt/archives/a_1_amd64.deb"_s, u"/var/cache/apt/archives/a_2_amd64.deb"_s}));
        QVERIFY(found[u"packages"_s].bytes[u"/"_s] >= 2 * big.size());
        QCOMPARE(found[u"unfinished"_s].files, QStringList{u"/boot/initrd.img-6.2.new"_s});
        QVERIFY(found[u"logs"_s].folders.isEmpty());
        // The two newest stay: 6.10 is newer than 6.2.
        QCOMPARE(found[u"kernels"_s].kernels, QStringList{u"6.1"_s});
        QCOMPARE(found[u"kernels"_s].packages, QStringList{u"linux-image-6.1"_s});
        // An unfinished update still needs what it did not unpack yet…
        found = items(finished + status("b", "1", "unpacked"));
        QCOMPARE(found[u"packages"_s].files, QStringList{u"/var/cache/apt/archives/a_1_amd64.deb"_s});
        // … and if it left the two newest kernels without starting, the one that works stays too.
        QVERIFY(QFile::remove(m_partitions.at(root)->filePath(u"boot/initrd.img-6.10"_s)));
        found = items(status("linux-image-6.1", "1", "installed") + status("linux-image-6.2", "1", "half-configured") + status("linux-image-6.10", "1", "installed"));
        QVERIFY(found[u"kernels"_s].kernels.isEmpty());
        // A kernel that did not come in a package is neither removed nor counted.
        QVERIFY(items(status("linux-image-6.1", "1", "installed") + status("linux-image-6.2", "1", "installed"))[u"kernels"_s].kernels.isEmpty());

        // The numbers of a full disk, with what each item would free.
        SpaceSetup setup{.places = {{.folder = u"/"_s, .free = -50, .reserved = 100, .needed = 500, .full = true}, {.folder = u"/boot"_s, .free = 10, .needed = 20, .full = true}},
                         .items = {{.id = u"logs"_s, .bytes = {{u"/"_s, 600}}}, {.id = u"kernels"_s, .bytes = {{u"/"_s, 5}, {u"/boot"_s, 30}}}}, .largest = {}};
        QCOMPARE(setup.freeFor(u"/etc"_s), 50);
        QCOMPARE(setup.freeFor(u"/var/backups"_s, {u"logs"_s}), 650);
        QCOMPARE(setup.freeFor(u"/boot/grub"_s, {u"logs"_s, u"kernels"_s}), 40);
        QCOMPARE(setup.freeAfter(setup.places.at(0), {u"logs"_s}), 550);
        Diagnosis diagnosis;
        diagnosis.space = setup;
        QCOMPARE(SpaceRepair::chosenItems({}, diagnosis), (QStringList{u"logs"_s, u"kernels"_s}));
        QCOMPARE(SpaceRepair::chosenItems({{u"items"_s, QJsonArray{u"kernels"_s, u"/etc/passwd"_s}}}, diagnosis), QStringList{u"kernels"_s});
        QCOMPARE(SpaceRepair::chosenItems({{u"items"_s, QJsonArray()}}, diagnosis), QStringList());
    }

    void initramfs()
    {
        const QString root = u"/dev/sda2"_s;
        for (const QString &version : {u"6.1"_s, u"6.10"_s, u"6.9"_s}) {
            put(root, "/boot/vmlinuz-"_L1 + version);
        }
        put(root, u"/boot/initrd.img-6.1"_s);
        const TargetRoot files = open(root);
        const QStringList kernels = kernelsOf(files);
        QCOMPARE(kernels, (QStringList{u"6.10"_s, u"6.9"_s, u"6.1"_s}));
        // Only 6.1 has its modules: the others are leftovers, and nothing can be created for them.
        QCOMPARE(kernelsWithoutInitramfs(files, kernels), QStringList());
        put(root, u"/usr/lib/modules/6.10/x"_s);
        QCOMPARE(kernelsWithoutInitramfs(files, kernels), QStringList{u"6.10"_s});
    }
};

QTEST_GUILESS_MAIN(TestSetup)
#include "tst_setup.moc"
