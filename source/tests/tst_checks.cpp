#include "checks.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace Resgate;

namespace
{
struct Session {
    bool uefi = true;
    QByteArray efibootmgr = "BootOrder: 0002,0001\nBoot0001* Br OS\tHD(1,GPT,aaaaaaaa-0000-0000-0000-000000000001,0x800,0x1)/File(\\EFI\\BR_OS\\SHIMX64.EFI)\n"
                            "Boot0002* USB\tUsb(1,2)\n";
    QByteArray firstSector = {};
    QStringList missingFolders = {};
};
}

// The verifications on plain folders, one defect at a time. The VM tests repeat
// the main ones with real disks.
class TestChecks : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_root;
    std::unique_ptr<QTemporaryDir> m_efi;
    BlockDevices m_devices;

    static void put(const QTemporaryDir &folder, const QString &path, const QByteArray &content)
    {
        const QString full = folder.path() + path;
        QVERIFY(QDir().mkpath(QFileInfo(full).path()));
        QFile file(full);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }
    void putRoot(const QString &path, const QByteArray &content)
    {
        put(*m_root, path, content);
    }

    // The code of a check, or "-" when it does not apply.
    QString run(const QString &id, const Session &session = {})
    {
        TargetRoot files(m_root->path());
        const std::optional<InstalledSystem> system = identifySystem(files, m_devices.disks.at(0).volumes.at(1));
        if (!system) {
            return u"no system"_s;
        }
        std::vector<EfiPartition> efi;
        efi.push_back({m_devices.disks.at(0).volumes.at(0), TargetRoot(m_efi->path())});
        const SystemView view{.devices = m_devices, .system = *system, .files = files, .missingFolders = session.missingFolders, .separateFolders = {}, .bootUuid = u"root-uuid"_s,
                              .uefiSession = session.uefi, .efiEntries = parseEfibootmgr(session.efibootmgr), .firstSector = session.firstSector, .efiPartitions = efi};
        const auto name = [](const std::optional<Check> &check) {
            return check ? check->code : u"-"_s;
        };
        return id == "D2"_L1 ? name(checkHibernation(view)) : id == "D5"_L1 ? name(checkFstab(view)) : id == "D6"_L1 ? name(checkPackages(view))
            : id == "D7"_L1 ? name(checkKernels(view)) : id == "D8"_L1 ? name(checkGrub(view)) : id == "D9"_L1 ? name(checkEfiEntry(view)) : name(checkWindows(view));
    }
    QString unsupported()
    {
        const std::optional<InstalledSystem> system = identifySystem(TargetRoot(m_root->path()), m_devices.disks.at(0).volumes.at(1));
        return system ? system->unsupportedReason : u"no system"_s;
    }

private Q_SLOTS:
    void init()
    {
        m_root = std::make_unique<QTemporaryDir>();
        m_efi = std::make_unique<QTemporaryDir>();
        m_devices = *parseLsblk(R"({"blockdevices":[{"path":"/dev/sda","kname":"sda","type":"disk","size":9,"children":[
            {"path":"/dev/sda1","type":"part","fstype":"vfat","parttype":"c12a7328-f81f-11d2-ba4b-00a0c93ec93b","uuid":"EF-1","partuuid":"aaaaaaaa-0000-0000-0000-000000000001"},
            {"path":"/dev/sda2","type":"part","fstype":"ext4","uuid":"root-uuid"},
            {"path":"/dev/sda3","type":"part","fstype":"swap","uuid":"swap-uuid"}]}]})");
        putRoot(u"/etc/os-release"_s, "NAME=\"Br OS\"\nID=bros\nVERSION_ID=\"13\"\nVERSION=\"13 (dira)\"\n");
        putRoot(u"/etc/fstab"_s, "UUID=EF-1 /boot/efi vfat defaults 0 2\nUUID=root-uuid / ext4 defaults 0 1\nUUID=swap-uuid none swap sw 0 0\n");
        putRoot(u"/var/lib/dpkg/status"_s, "Package: a\nStatus: install ok installed\n");
        putRoot(u"/boot/vmlinuz-6"_s, "k");
        putRoot(u"/boot/initrd.img-6"_s, "i");
        putRoot(u"/boot/grub/grub.cfg"_s, "search.fs_uuid root-uuid root\n linux /boot/vmlinuz-6 root=UUID=x\n");
        put(*m_efi, u"/EFI/Br_OS/shimx64.efi"_s, "s");
        put(*m_efi, u"/EFI/Br_OS/grub.cfg"_s, "search.fs_uuid root-uuid root\n");
        put(*m_efi, u"/EFI/BOOT/BOOTX64.EFI"_s, "s");
    }

    void healthy()
    {
        for (const QString &id : {u"D2"_s, u"D5"_s, u"D6"_s, u"D7"_s, u"D8"_s, u"D9"_s}) {
            QCOMPARE(run(id), u"ok"_s);
        }
        QCOMPARE(run(u"D10"_s), u"-"_s);
        QCOMPARE(unsupported(), QString());
    }

    void support()
    {
        putRoot(u"/etc/os-release"_s, "ID=bros\nVERSION_ID=14\n");
        QCOMPARE(unsupported(), QString());
        putRoot(u"/etc/os-release"_s, "ID=ubuntu\nVERSION_ID=\"24.04\"\n");
        QCOMPARE(unsupported(), u"system"_s);
        putRoot(u"/etc/os-release"_s, "ID=debian\nVERSION_ID=\"13\"\n");
        putRoot(u"/etc/fstab"_s, "/dev/mapper/luks-1 / ext4 defaults 0 1\n");
        QCOMPARE(unsupported(), u"lvm"_s);
        putRoot(u"/etc/crypttab"_s, "luks-1 UUID=1 none luks\n");
        // This one is not encrypted: the list is of another disk.
        QCOMPARE(unsupported(), u"layout"_s);
        putRoot(u"/etc/fstab"_s, "UUID=root-uuid / ext4 defaults 0 1\n/dev/mapper/luks-1 /home ext4 defaults 0 2\n");
        QCOMPARE(unsupported(), QString());
        putRoot(u"/etc/fstab"_s, "UUID=root-uuid / ext4 defaults 0 1\nUUID=h /home xfs defaults 0 1\n");
        QCOMPARE(unsupported(), u"filesystem"_s);
        m_root = std::make_unique<QTemporaryDir>();
        QCOMPARE(unsupported(), u"no system"_s);
    }

    void hibernation()
    {
        QByteArray page(4096, '\0');
        page.replace(4086, 9, "S1SUSPEND");
        putRoot(u"/other/swap"_s, page);
        QCOMPARE(run(u"D2"_s), u"ok"_s);
        putRoot(u"/etc/fstab"_s, "UUID=root-uuid / ext4 defaults 0 1\n/other/swap none swap sw 0 0\n");
        QCOMPARE(run(u"D2"_s), u"hibernated"_s);
        putRoot(u"/etc/fstab"_s, "UUID=root-uuid / ext4 defaults 0 1\n");
        putRoot(u"/etc/systemd/system/other-swap.swap"_s, "[Swap]\nWhat=/other/swap\n");
        QCOMPARE(run(u"D2"_s), u"hibernated"_s);
        QVERIFY(QFile::remove(m_root->filePath(u"other/swap"_s)));
        QCOMPARE(run(u"D2"_s), u"ok"_s);
        m_devices.disks[0].volumes[2].kind = VolumeKind::Hibernated;
        QCOMPARE(run(u"D2"_s), u"hibernated"_s);
        m_devices.disks[0].volumes.removeLast();
        putRoot(u"/etc/fstab"_s, "UUID=root-uuid / ext4 defaults 0 1\n/dev/mapper/s none swap sw 0 0\n");
        putRoot(u"/etc/crypttab"_s, "s /dev/sda3 none luks\n");
        QCOMPARE(run(u"D2"_s), u"encryptedSwap"_s);
        putRoot(u"/etc/crypttab"_s, "s /dev/sda3 /dev/urandom swap\n");
        QCOMPARE(run(u"D2"_s), u"ok"_s);
    }

    void fstab()
    {
        putRoot(u"/etc/fstab"_s, "UUID=gone / ext4 defaults 0 1\n");
        QCOMPARE(run(u"D5"_s), u"missing"_s);
        putRoot(u"/etc/fstab"_s, "UUID=swap-uuid / ext4 defaults 0 1\n"); // exists, but is not the root
        QCOMPARE(run(u"D5"_s), u"missing"_s);
        putRoot(u"/etc/fstab"_s, "UUID=root-uuid / ext4 defaults 0 1\nUUID=gone /data ext4 defaults 0 2\n");
        QCOMPARE(run(u"D5"_s), u"missing"_s);
        putRoot(u"/etc/fstab"_s, "UUID=root-uuid / ext4 defaults 0 1\nUUID=gone /data ext4 nofail 0 2\nhost:/x /n nfs defaults 0 0\n");
        QCOMPARE(run(u"D5"_s), u"ok"_s);
        putRoot(u"/etc/initramfs-tools/conf.d/resume"_s, "RESUME=UUID=gone\n");
        QCOMPARE(run(u"D5"_s), u"missing"_s);
        putRoot(u"/etc/initramfs-tools/conf.d/resume"_s, "RESUME=none\n");
        QCOMPARE(run(u"D5"_s), u"ok"_s);
        putRoot(u"/etc/fstab"_s, "UUID=root-uuid / ext4 defaults 0 1\nbroken\n");
        QCOMPARE(run(u"D5"_s), u"invalidLines"_s);
        putRoot(u"/etc/fstab"_s, "");
        QCOMPARE(run(u"D5"_s), u"noRoot"_s);
        QVERIFY(QFile::remove(m_root->filePath(u"etc/fstab"_s)));
        QCOMPARE(run(u"D5"_s), u"noFile"_s);
    }

    void packagesAndKernels()
    {
        putRoot(u"/var/lib/dpkg/updates/0001"_s, "x");
        QCOMPARE(run(u"D6"_s), u"incomplete"_s);
        QVERIFY(QFile::remove(m_root->filePath(u"var/lib/dpkg/updates/0001"_s)));
        putRoot(u"/var/lib/dpkg/status"_s, "Package: a\nStatus: install ok unpacked\n");
        QCOMPARE(run(u"D6"_s), u"incomplete"_s);
        putRoot(u"/var/lib/dpkg/status"_s, "");
        QCOMPARE(run(u"D6"_s), u"unreadable"_s);
        QCOMPARE(run(u"D6"_s, {.missingFolders = {u"/var"_s}}), u"notMounted"_s);

        putRoot(u"/boot/initrd.img-6"_s, "");
        QCOMPARE(run(u"D7"_s), u"noInitramfs"_s);
        QVERIFY(QFile::remove(m_root->filePath(u"boot/vmlinuz-6"_s)));
        QCOMPARE(run(u"D7"_s), u"noKernel"_s);
        QCOMPARE(run(u"D8"_s), u"noMenu"_s);
        QCOMPARE(run(u"D7"_s, {.missingFolders = {u"/boot"_s}}), u"notMounted"_s);
    }

    void grubUefi()
    {
        // Another system's loader and the fallback do not count.
        put(*m_efi, u"/EFI/Br_OS/grub.cfg"_s, "search.fs_uuid other root\n");
        QCOMPARE(run(u"D8"_s), u"noLoader"_s);
        QVERIFY(QDir(m_efi->filePath(u"EFI/Br_OS"_s)).removeRecursively());
        QCOMPARE(run(u"D8"_s), u"noLoader"_s);
        putRoot(u"/boot/grub/grub.cfg"_s, "search.fs_uuid other root\n linux /boot/vmlinuz-6\n");
        QCOMPARE(run(u"D8"_s), u"otherDisk"_s);
        putRoot(u"/boot/grub/grub.cfg"_s, "");
        QCOMPARE(run(u"D8"_s), u"noMenu"_s);
    }

    void grubBios()
    {
        putRoot(u"/etc/fstab"_s, "UUID=root-uuid / ext4 defaults 0 1\n");
        QByteArray sector(512, '\0');
        QCOMPARE(run(u"D8"_s, {.firstSector = sector}), u"noLoader"_s);
        putRoot(u"/boot/grub/i386-pc/core.img"_s, "c");
        QCOMPARE(run(u"D8"_s, {.firstSector = sector}), u"noLoader"_s);
        QCOMPARE(run(u"D8"_s), u"unreadable"_s);
        sector.replace(100, 4, "GRUB");
        QCOMPARE(run(u"D8"_s, {.firstSector = sector}), u"ok"_s);
        QCOMPARE(run(u"D9"_s), u"-"_s);
    }

    void efiEntry()
    {
        const QByteArray partition = "HD(1,GPT,aaaaaaaa-0000-0000-0000-000000000001,0x800,0x1)";
        const QByteArray ours = "Boot0001* Br OS\t" + partition + "/File(\\EFI\\Br_OS\\shimx64.efi)\n";
        const QByteArray windows = "Boot0002* Windows\t" + partition + "/File(\\EFI\\Microsoft\\Boot\\bootmgfw.efi)\n";
        const QByteArray fallback = "Boot0003* UEFI OS\t" + partition + "/File(\\EFI\\BOOT\\BOOTX64.EFI)\n";
        const QByteArray other = "Boot0004* ubuntu\t" + partition + "/File(\\EFI\\ubuntu\\shimx64.efi)\n";
        QCOMPARE(run(u"D9"_s, {.uefi = false}), u"biosSession"_s);
        QCOMPARE(run(u"D9"_s, {.efibootmgr = "BootOrder: 0002,0003,0004\n" + windows + fallback + other}), u"noEntry"_s);
        QCOMPARE(run(u"D9"_s, {.efibootmgr = "BootOrder: 0002,0001\n" + windows + ours}), u"windowsFirst"_s);
        QCOMPARE(run(u"D9"_s, {.efibootmgr = "BootOrder: 0004,0001,0002\n" + windows + ours + other}), u"ok"_s);
        QCOMPARE(run(u"D9"_s, {.efibootmgr = "BootOrder: 0002\n" + windows + ours}), u"inactive"_s);
    }

    void windowsMenu()
    {
        put(*m_efi, u"/EFI/Microsoft/Boot/bootmgfw.efi"_s, "w");
        QCOMPARE(run(u"D10"_s), u"notInMenu"_s);
        putRoot(u"/boot/grub/grub.cfg"_s, "chainloader /EFI/Microsoft/Boot/bootmgfw.efi\n");
        QCOMPARE(run(u"D10"_s), u"ok"_s);
    }

    void diskAndSpace()
    {
        QCOMPARE(checkDisk({DiskHealth::Good, DiskHealth::Good}).code, u"ok"_s);
        QCOMPARE(checkDisk({DiskHealth::Good, DiskHealth::Unavailable}).code, u"unavailable"_s);
        QCOMPARE(checkDisk({DiskHealth::Unavailable, DiskHealth::Failing}).code, u"failing"_s);
        QCOMPARE(checkDisk({DiskHealth::Worn}).code, u"worn"_s);
        QCOMPARE(checkDisk({}).code, u"unavailable"_s);
        QVERIFY(isFull(10, 20, 0, 0));
        QVERIFY(!isFull(30, 20, 0, 0));
        QVERIFY(isFull(30, 20, 1000, 5));
        QVERIFY(!isFull(30, 20, 1000, 500));
    }
};

QTEST_GUILESS_MAIN(TestChecks)
#include "tst_checks.moc"
