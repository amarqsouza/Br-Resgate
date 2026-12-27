#include "blockdevices.h"
#include "bootfiles.h"
#include "smart.h"
#include "systemfiles.h"

#include <QTest>

using namespace Qt::StringLiterals;
using namespace Resgate;

class TestParsers : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void fstab()
    {
        const Fstab fstab = parseFstab(
            "# comment\n\nUUID=1  / ext4 defaults,noatime 0 1\nUUID=2\t/boot/efi/\tvfat\tdefaults 0 2\n"
            "/dev/sdb1 /media/Meus\\040dados ext4 nofail\nbroken line\n/swapfile none swap sw 0 0\n/dev/sr0 /media/cdrom udf,iso9660 user,noauto 0 0\ntmpfs /tmp tmpfs\n");
        QCOMPARE(fstab.entries.size(), 6);
        QCOMPARE(fstab.invalidLines, QList<int>{6});
        QCOMPARE(fstab.at(u"/"_s)->line, 3);
        QVERIFY(!fstab.at(u"/"_s)->isOptional());
        QCOMPARE(fstab.at(u"/boot/efi"_s)->device, u"UUID=2"_s);
        QVERIFY(fstab.at(u"/media/Meus dados"_s)->isOptional());
        QVERIFY(fstab.entries.at(3).isSwap());
        QVERIFY(!fstab.entries.at(3).isBlockDevice());
        QVERIFY(!fstab.entries.at(4).isBlockDevice());
        QVERIFY(!fstab.at(u"/tmp"_s)->isBlockDevice());
        QVERIFY(!fstab.at(u"/home"_s));
        QVERIFY(parseFstab({}).entries.isEmpty());
    }

    void otherSystemFiles()
    {
        const auto crypttab = parseCrypttab("# c\nluks-1 UUID=1 /crypto_keyfile.bin luks,discard\nswap /dev/sda3 /dev/urandom swap\nx\n");
        QCOMPARE(crypttab.size(), 2);
        QVERIFY(!crypttab.at(0).hasRandomKey());
        QVERIFY(crypttab.at(1).hasRandomKey());

        const auto release = parseKeyValues("PRETTY_NAME=\"Br OS\"\nID=bros\nVERSION_ID='13'\n#X=1\n=2\n");
        QCOMPARE(release.value(u"PRETTY_NAME"_s), u"Br OS"_s);
        QCOMPARE(release.value(u"VERSION_ID"_s), u"13"_s);
        QCOMPARE(release.size(), 3);

        QCOMPARE(parseUsers("nobody:x:65534:1::/:/bin/sh\nbad:x\n").size(), 0);
        QCOMPARE(swapUnitDevice("[Swap]\nWhat=/swap/file\n"), u"/swap/file"_s);
    }

    void grub()
    {
        const GrubConfig config = parseGrubConfig(
            "  search --no-floppy --fs-uuid --set=root --hint-bios=hd0,gpt2  2aab1037-9a84-4f27-a56c-75ccaf022513\n"
            "  search --no-floppy --fs-uuid --set=root 2aab1037-9a84-4f27-a56c-75ccaf022513\n"
            "\tlinux\t/boot/vmlinuz-6.12.122+deb13-amd64 root=UUID=2aab1037-9a84-4f27-a56c-75ccaf022513 ro quiet\n"
            "# chainloader /efi/Microsoft/Boot/bootmgfw.efi\n");
        QCOMPARE(config.uuids, QStringList{u"2aab1037-9a84-4f27-a56c-75ccaf022513"_s});
        QCOMPARE(config.kernels, QStringList{u"vmlinuz-6.12.122+deb13-amd64"_s});
        QVERIFY(!config.startsWindows);
        QVERIFY(parseGrubConfig("\tchainloader /efi/Microsoft/Boot/bootmgfw.efi\n").startsWindows);
        QCOMPARE(parseGrubConfig("search.fs_uuid 11111111-2222 root \nset prefix=($root)'/boot/grub'\n").uuids, QStringList{u"11111111-2222"_s});
    }

    void swapIdentity()
    {
        QByteArray page(4096, '\0');
        QVERIFY(parseSwapIdentity(page).uuid.isEmpty() && parseSwapIdentity(page).label.isEmpty());
        page.replace(1036, 16, QByteArray::fromHex("0123456789abcdef0123456789abcdef"));
        page.replace(1052, 5, "troca");
        page.replace(4086, 9, "S1SUSPEND");
        QCOMPARE(parseSwapIdentity(page).uuid, u"01234567-89ab-cdef-0123-456789abcdef"_s);
        QCOMPARE(parseSwapIdentity(page).label, u"troca"_s);
        QVERIFY(parseSwapIdentity("short").uuid.isEmpty());
    }

    void efibootmgr()
    {
        const EfiBootEntries boot = parseEfibootmgr(
            "BootCurrent: 0001\nTimeout: 2 seconds\nBootOrder: 0001,0000,0002\n"
            "Boot0000* Windows Boot Manager\tHD(1,GPT,C7AB0F6E-8102-4e6b-98df-9bde20385168,0x800,0x32000)/File(\\EFI\\MICROSOFT\\BOOT\\BOOTMGFW.EFI)57494e44\n"
            "Boot0001  Br_OS\tHD(1,GPT,ddf73346-9857-4f78-b9c7-e1475c72d75f,0x800,0x200000)/\\EFI\\Br_OS\\shimx64.efi\n"
            "Boot0002* Hard Drive\tBBS(HD,,0x0)0000474f\nBoot0003* no path\n");
        QCOMPARE(boot.order, (QStringList{u"0001"_s, u"0000"_s, u"0002"_s}));
        QCOMPARE(boot.entries.size(), 4);
        const EfiEntry *windows = boot.entry(u"0000"_s);
        QVERIFY(windows && windows->active);
        QCOMPARE(windows->partitionUuid, u"c7ab0f6e-8102-4e6b-98df-9bde20385168"_s);
        QCOMPARE(windows->loader, u"/EFI/MICROSOFT/BOOT/BOOTMGFW.EFI"_s);
        QVERIFY(!boot.entry(u"0001"_s)->active);
        QCOMPARE(boot.entry(u"0001"_s)->loader, u"/EFI/Br_OS/shimx64.efi"_s);
        QVERIFY(boot.entry(u"0002"_s)->loader.isEmpty());
    }

    void signatures()
    {
        QByteArray sector(512, '\0');
        QVERIFY(!hasGrubBootCode(sector));
        sector.replace(0x180, 4, "GRUB");
        QVERIFY(hasGrubBootCode(sector));
        QByteArray page(4096, '\0');
        page.replace(4086, 10, "SWAPSPACE2");
        QVERIFY(!isHibernationSignature(page));
        page.replace(4086, 10, QByteArray("S1SUSPEND\0", 10));
        QVERIFY(isHibernationSignature(page));
        QVERIFY(!isHibernationSignature("S1SUSPEND"));
    }

    void smart()
    {
        QCOMPARE(parseSmart("{}"), DiskHealth::Unavailable);
        QCOMPARE(parseSmart(R"({"smart_status":{"passed":true}})"), DiskHealth::Good);
        QCOMPARE(parseSmart(R"({"smart_status":{"passed":false}})"), DiskHealth::Failing);
        QCOMPARE(parseSmart(R"({"smart_status":{"passed":true},"ata_smart_attributes":{"table":[{"id":5,"raw":{"value":3}},{"id":197,"raw":{"value":2}}]}})"), DiskHealth::Worn);
        QCOMPARE(parseSmart(R"({"smart_status":{"passed":true},"nvme_smart_health_information_log":{"critical_warning":0,"media_errors":1}})"), DiskHealth::Worn);
    }

    void findDevice()
    {
        const auto devices = parseLsblk(R"({"blockdevices":[
          {"path":"/dev/sda","kname":"sda","type":"disk","size":9,"children":[{"path":"/dev/sda1","type":"part","uuid":"AB-1","label":"x","partuuid":"P1"}]},
          {"path":"/dev/sdb","kname":"sdb","type":"disk","size":9,"children":[{"path":"/dev/sdb1","type":"part","uuid":"AB-1","partlabel":"L"}]}]})");
        QVERIFY(devices);
        QCOMPARE(devices->find(u"UUID=ab-1"_s).size(), 2);
        QCOMPARE(devices->find(u"UUID=\"AB-1\""_s, u"/dev/sdb"_s).size(), 1);
        QCOMPARE(devices->find(u"UUID=AB-1"_s, u"/dev/sdb"_s).constFirst().path, u"/dev/sdb1"_s);
        QCOMPARE(devices->find(u"/dev/disk/by-label/x"_s).size(), 1);
        QCOMPARE(devices->find(u"PARTUUID=p1"_s).size(), 1);
        QCOMPARE(devices->find(u"PARTLABEL=L"_s).size(), 1);
        QCOMPARE(devices->find(u"/dev/sda1"_s).size(), 1);
        QVERIFY(devices->find(u"UUID="_s).isEmpty());
        QVERIFY(devices->find(u"UUID=zz"_s).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestParsers)
#include "tst_parsers.moc"
