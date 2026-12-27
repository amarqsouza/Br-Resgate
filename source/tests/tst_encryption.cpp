#include "encryption.h"
#include "encryptionrepair.h"
#include "encryptionsetup.h"
#include "repairs.h"
#include "secret.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace Resgate;

// How an encrypted system is examined and what is decided about it, on a plain folder.
class TestEncryption : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_root;
    // What the real tools would answer.
    QHash<QString, QByteArray> m_keys; // the key file that each partition accepts
    QString m_kdf;
    InitramfsContents m_initramfs;
    bool m_separateBoot = false;
    bool m_old = false; // the initramfs is older than crypttab
    EncryptionSetup m_setup;
    BlockDevices m_devices;
    Diagnosis m_diagnosis;

    void put(const QString &path, const QByteArray &content = "x")
    {
        const QString file = m_root->path() + path;
        QVERIFY(QDir().mkpath(QFileInfo(file).path()));
        QFile out(file);
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write(content);
    }
    void remove(const QString &path)
    {
        QVERIFY(QFile::remove(m_root->path() + path));
    }
    // Codes of the checks: "D12:keyscript D14:ok".
    QString examine(bool portable = true)
    {
        // Created after everything else, unless the test says otherwise.
        QFile image(m_root->path() + "/boot/initrd.img-6.1"_L1);
        image.open(QIODevice::ReadWrite);
        image.setFileTime(QDateTime::currentDateTime().addSecs(m_old ? -100 : 100), QFileDevice::FileModificationTime);
        image.close();
        const QByteArray boot = m_separateBoot ? R"(,{"path":"/dev/sda5","type":"part","fstype":"ext4","uuid":"BOOT"})" : "";
        m_devices = *parseLsblk(R"({"blockdevices":[{"path":"/dev/sda","kname":"sda","type":"disk","size":9,"children":[
            {"path":"/dev/sda1","type":"part","fstype":"vfat","parttype":"c12a7328-f81f-11d2-ba4b-00a0c93ec93b","uuid":"EF-1"},
            {"path":"/dev/sda2","type":"part","fstype":"crypto_LUKS","uuid":"AA","children":[{"path":"/dev/mapper/luks-AA","type":"crypt","fstype":"ext4","uuid":"ROOT"}]},
            {"path":"/dev/sda3","type":"part","fstype":"crypto_LUKS","uuid":"BB","children":[{"path":"/dev/mapper/luks-BB","type":"crypt","fstype":"swap","uuid":"SWAP"}]})"
                                + boot + R"(]},
            {"path":"/dev/sdb","kname":"sdb","type":"disk","tran":"usb","size":9,"children":[{"path":"/dev/sdb1","type":"part","fstype":"xfs-test","uuid":"PEN"}]}]})");
        const TargetRoot files(m_root->path());
        const QList<Volume> volumes = m_devices.volumes();
        const Volume &root = *std::find_if(volumes.begin(), volumes.end(), [](const Volume &volume) {
            return volume.uuid == "ROOT"_L1;
        });
        const InstalledSystem system = *identifySystem(files, root);
        const std::vector<EfiPartition> efi;
        const SystemView view{.devices = m_devices, .system = system, .files = files, .missingFolders = {}, .separateFolders = m_separateBoot ? QStringList{u"/boot"_s} : QStringList(), .bootUuid = u"ROOT"_s, .uefiSession = true, .efiEntries = {}, .firstSector = {}, .efiPartitions = efi};
        const EncryptionReader reader{.header = [this](const Volume &) {
                                          return LuksHeader{2, {LuksSlot{0, m_kdf}, LuksSlot{1, u"pbkdf2"_s}}};
                                      },
                                      .tryKey = [this](const Volume &volume, const QByteArray &key) {
                                          return m_keys.value(volume.path) == key ? KeyState::Works : KeyState::Refused;
                                      },
                                      .password = [](const Volume &) {
                                          return std::pair(0, true);
                                      },
                                      .initramfs = [this](const QString &) {
                                          return std::optional(m_initramfs);
                                      }};
        m_setup = examineEncryption(view, parsePackages(files.read(u"/var/lib/dpkg/status"_s).value_or(QByteArray())), reader);
        m_diagnosis = {};
        m_diagnosis.system = system;
        m_diagnosis.places = {{.folder = u"/"_s, .volume = root, .state = FilesystemState::Good}};
        m_diagnosis.encryption = m_setup;
        QStringList codes;
        const QList<Check> checks = checkEncryption(m_setup, portable);
        for (const Check &check : checks) {
            m_diagnosis.checks.insert(check.id, check);
            codes.append(check.id + u':' + check.code);
        }
        return codes.join(u' ');
    }
    struct Decision {
        EncryptionRepair::Plan plan;
        StepPlan step;
        QByteArray table; // how crypttab would be
    };
    Decision decide(const QJsonObject &wanted = {})
    {
        const QJsonObject request{{u"encryption"_s, wanted}};
        const PlanContext context{.request = request, .devices = m_devices, .diagnosis = m_diagnosis, .steps = {}, .items = {}};
        Decision decision;
        decision.step = EncryptionRepair::plan(context, decision.plan);
        decision.table = m_setup.crypttab;
        for (const CrypttabEntry &entry : std::as_const(decision.plan.lines)) {
            decision.table = setCrypttabEntry(decision.table, entry);
        }
        return decision;
    }

    // As the installer of Br OS leaves it.
    const QByteArray Table = "# comment\nluks-AA UUID=AA     /crypto_keyfile.bin luks,discard,keyscript=/bin/cat\nluks-BB UUID=BB /crypto_keyfile.bin luks,discard,keyscript=/bin/cat\n";

private Q_SLOTS:
    void init()
    {
        m_root = std::make_unique<QTemporaryDir>();
        m_keys = {{u"/dev/sda2"_s, "key"}, {u"/dev/sda3"_s, "key"}};
        m_kdf = u"pbkdf2"_s;
        m_separateBoot = false;
        m_old = false;
        m_initramfs = {.cryptsetup = true, .tableSize = 90, .keys = {u"crypto_keyfile.bin"_s}};
        put(u"/etc/os-release"_s, "ID=bros\nNAME=\"Br OS\"\nVERSION_ID=13\n");
        put(u"/etc/fstab"_s, "/dev/mapper/luks-AA / ext4 defaults 0 1\n/dev/mapper/luks-BB swap swap defaults 0 0\n");
        put(u"/etc/crypttab"_s, Table);
        put(u"/crypto_keyfile.bin"_s, "key");
        put(u"/etc/default/grub"_s, "GRUB_ENABLE_CRYPTODISK=y\n");
        put(u"/var/lib/dpkg/status"_s, "Package: cryptsetup-initramfs\nStatus: install ok installed\nVersion: 2\nArchitecture: all\n");
        put(u"/usr/share/initramfs-tools/hooks/cryptroot"_s);
        put(u"/usr/share/initramfs-tools/hooks/encrypt_hook"_s, "cp /crypto_keyfile.bin ${DESTDIR}\n");
        put(u"/usr/lib/systemd/system-generators/systemd-cryptsetup-generator"_s);
        put(u"/boot/vmlinuz-6.1"_s);
        put(u"/boot/initrd.img-6.1"_s);
        put(u"/usr/lib/modules/6.1/modules.dep"_s);
    }

    void luksDump()
    {
        const LuksHeader one = parseLuksDump("LUKS header information for /dev/sda2\n\nVersion:       \t1\nCipher name:   \taes\n\nKey Slot 0: ENABLED\n\tIterations: 1000\nKey Slot 1: DISABLED\nKey Slot 7: ENABLED\n");
        QCOMPARE(one.version, 1);
        QCOMPARE(one.keySlots.size(), 2);
        QCOMPARE(one.slot(7)->kdf, u"pbkdf2"_s);
        QVERIFY(!one.slot(1) && !one.isFull());
        const LuksHeader two = parseLuksDump("LUKS header information\nVersion:       \t2\nKeyslots area: \t16744448 [bytes]\nData segments:\n  0: crypt\n\nKeyslots:\n  0: luks2\n\tPBKDF:      argon2id\n  3: luks2\n\tPBKDF:      pbkdf2\nTokens:\nDigests:\n  0: pbkdf2\n");
        QCOMPARE(two.version, 2);
        QCOMPARE(two.keySlots.size(), 2);
        QCOMPARE(two.slot(0)->kdf, u"argon2id"_s);
        QCOMPARE(two.slot(3)->kdf, u"pbkdf2"_s);
        QCOMPARE(parseLuksDump("Device /dev/sda2 is not a valid LUKS device.\n").version, 0);
        QCOMPARE(parseUnlockedSlot("No usable token is available.\nKey slot 3 unlocked.\nCommand successful.\n"), 3);
        QCOMPARE(parseUnlockedSlot("No key available with this passphrase.\n"), -1);
    }

    void initramfsList()
    {
        const InitramfsContents contents = parseInitramfsList("drwxr-xr-x   2 root     root            0 Dec 25 10:00 cryptroot\n"
                                                              "-rw-r--r--   1 root     root           90 Dec 25 10:00 cryptroot/crypttab\n"
                                                              "-r--------   1 root     root         2048 Dec 25  2026 crypto_keyfile.bin\n"
                                                              "-rwxr-xr-x   1 root     root         5686 Dec 25 10:00 bin/cryptroot-unlock\n"
                                                              "-rwxr-xr-x   1 root     root       300000 Dec 25 10:00 usr/sbin/cryptsetup\n"
                                                              "-rw-r--r--   1 root     root         9999 Dec 25 10:00 usr/lib/x86_64-linux-gnu/libcryptsetup.so.12\n");
        QVERIFY(contents.opensDisk());
        QCOMPARE(contents.keys, QStringList{u"crypto_keyfile.bin"_s});
        QVERIFY(contents.hasKey(u"/crypto_keyfile.bin"_s, u"x"_s) && !contents.hasKey(u"/other"_s, u"x"_s));
        // The hook finds nothing to open: an empty table.
        QVERIFY(!parseInitramfsList("-rw-r--r-- 1 root root 0 Dec 25 10:00 cryptroot/crypttab\n-rwxr-xr-x 1 root root 3 Dec 25 10:00 sbin/cryptsetup\n").opensDisk());
        QVERIFY(parseInitramfsList("-rw------- 1 root root 5 Dec 25 10:00 cryptroot/keyfiles/luks-1.key\n").hasKey(u"/etc/k"_s, u"luks-1"_s));
        QVERIFY(!parseInitramfsList("").opensDisk());
    }

    void names()
    {
        QVERIFY(isMappingName(u"luks-0a1b-22"_s) && isMappingName(u"sda3_crypt"_s));
        for (const QString &bad : {u""_s, u"control"_s, u"../x"_s, u"a b"_s, u"-x"_s, u"br-resgate-1"_s, u"a\\x20b"_s}) {
            QVERIFY2(!isMappingName(bad), qPrintable(bad));
        }
        QVERIFY(isPortablePassword("Senha123!") && !isPortablePassword("senha;") && !isPortablePassword("ação"));
        QVERIFY(matchesPattern(u"/etc/keys/*.key"_s, u"/etc/keys/root.key"_s) && !matchesPattern({}, u"/a"_s));
    }

    void editing()
    {
        QCOMPARE(setCrypttabEntry("# a\nx   UUID=1\tnone\n", {u"x"_s, u"UUID=2"_s, u"/k"_s, {u"luks"_s, u"discard"_s}, 2}), "# a\nx   UUID=2\t/k luks,discard\n");
        QCOMPARE(setCrypttabEntry("a UUID=1 none luks,keyscript=/bin/cat\n", {u"a"_s, u"UUID=1"_s, u"none"_s, {u"luks"_s}, 1}), "a UUID=1 none luks\n");
        QCOMPARE(setCrypttabEntry("# a", {u"x"_s, u"UUID=2"_s, {}, {u"luks"_s}, 0}), "# a\nx UUID=2 none luks\n");
        QCOMPARE(setShellVariable("#KEYFILE_PATTERN=\nA=1\n", "KEYFILE_PATTERN", "/k"), "#KEYFILE_PATTERN=\nA=1\nKEYFILE_PATTERN=\"/k\"\n");
        QCOMPARE(setShellVariable("KEYFILE_PATTERN=/x\nA=1\n", "KEYFILE_PATTERN", "/k"), "KEYFILE_PATTERN=\"/k\"\nA=1\n");
    }

    void secret()
    {
        QByteArray text("senha");
        Secret one(text);
        QVERIFY(text.isEmpty());
        Secret two(std::move(one));
        QVERIFY(one.isEmpty());
        QCOMPARE(two.copy(), "senha");
        QByteArray none;
        QVERIFY(Secret(none).isEmpty());
    }

    // An installation without defects says so, and gives nothing to do.
    void healthy()
    {
        QCOMPARE(examine(), u"D11:ok D12:ok D13:ok D14:ok D15:ok"_s);
        QCOMPARE(examine(false), u"D11:ok D12:ok D13:ok D14:ok D15:keyboard"_s);
        QVERIFY(!EncryptionRepair::isNeeded(m_diagnosis));
        QVERIFY(Repairs::recommended(m_diagnosis).isEmpty());
        const Decision decision = decide();
        QCOMPARE(decision.step.blockers, QStringList{u"nothingToDo"_s});
        QCOMPARE(decision.table, Table);
    }

    // The person may prefer to type the password twice instead of having a key.
    void withoutKeyByChoice()
    {
        put(u"/etc/crypttab"_s, "luks-AA UUID=AA none luks\n");
        QCOMPARE(examine(), u"D11:ok D12:ok D13:ok D15:ok"_s);
        QVERIFY(!EncryptionRepair::isNeeded(m_diagnosis));
    }

    // T15
    void keyscriptWithoutKey()
    {
        put(u"/etc/crypttab"_s, "luks-AA UUID=AA none luks,discard,keyscript=/bin/cat\n");
        QCOMPARE(examine(), u"D11:ok D12:noKeyInLine D13:ok D15:ok"_s);
        QCOMPARE(Repairs::recommended(m_diagnosis), QStringList{u"R8"_s});
        Decision decision = decide();
        QVERIFY(decision.step.blockers.isEmpty() && !decision.plan.changesHeader());
        QCOMPARE(decision.step.needs, QStringList{u"R4"_s});
        QCOMPARE(decision.table, "luks-AA UUID=AA /crypto_keyfile.bin luks,discard,keyscript=/bin/cat\n");
        // Without the hook of the installer, the way of Debian.
        remove(u"/usr/share/initramfs-tools/hooks/encrypt_hook"_s);
        examine();
        decision = decide();
        QCOMPARE(decision.table, "luks-AA UUID=AA /crypto_keyfile.bin luks,discard\n");
        QCOMPARE(decision.plan.pattern, u"/crypto_keyfile.bin"_s);
        QVERIFY(decision.plan.privateInitramfs);
    }

    // T16
    void wrongDevice()
    {
        put(u"/etc/crypttab"_s, QByteArray(Table).replace("UUID=AA", "UUID=CC"));
        QCOMPARE(examine(), u"D11:ok D12:wrongDevice D13:ok D14:ok D15:ok"_s);
        const Decision decision = decide();
        QVERIFY(decision.step.blockers.isEmpty());
        QCOMPARE(decision.table, Table);
        // The one of the swap, which can only be the partition that is left.
        put(u"/etc/crypttab"_s, QByteArray(Table).replace("UUID=BB", "UUID=CC"));
        QCOMPARE(examine(), u"D11:ok D12:wrongDevice D13:ok D14:ok D15:ok"_s);
        QCOMPARE(decide().table, Table);
    }

    void noLine()
    {
        remove(u"/etc/crypttab"_s);
        QCOMPARE(examine(), u"D11:ok D12:noEntry D13:ok D15:ok"_s);
        QCOMPARE(decide().table, "luks-AA UUID=AA /crypto_keyfile.bin luks\n");
        // The rest of the system uses another name.
        put(u"/etc/crypttab"_s, "raiz UUID=AA none luks\n");
        QCOMPARE(examine(), u"D11:ok D12:wrongName D13:ok D15:ok"_s);
        QCOMPARE(decide().table, "luks-AA UUID=AA none luks\n");
    }

    // T17
    void noPackage()
    {
        put(u"/var/lib/dpkg/status"_s, "Package: cryptsetup-initramfs\nStatus: deinstall ok config-files\nVersion: 2\nArchitecture: all\n");
        m_initramfs = {};
        QCOMPARE(examine(), u"D11:ok D12:ok D13:noPackage D14:ok D15:ok"_s);
        const Decision decision = decide();
        QCOMPARE(decision.plan.packages, QStringList{u"cryptsetup-initramfs"_s});
        QVERIFY(!decision.plan.changesFiles());
        QCOMPARE(decision.step.needs, QStringList{u"R4"_s});
        remove(u"/usr/lib/systemd/system-generators/systemd-cryptsetup-generator"_s);
        QCOMPARE(examine(), u"D11:ok D12:ok D13:noPackage D14:ok D15:ok"_s);
        QCOMPARE(decide().plan.packages, (QStringList{u"cryptsetup-initramfs"_s, u"systemd-cryptsetup"_s}));
    }

    // Found in a real installation: without the Internet, R4 did not install the package,
    // and R8 said that the disk was repaired.
    void onlyDoneWithTheOthers()
    {
        const auto results = [](const QStringList &list) {
            QJsonArray array;
            for (const QString &item : list) {
                array.append(QJsonObject{{u"repair"_s, item.section(u':', 0, 0)}, {u"state"_s, item.section(u':', 1)}});
            }
            return array;
        };
        const auto states = [](const QJsonArray &array) {
            QStringList list;
            for (const QJsonValue &value : array) {
                list.append(value["repair"_L1].toString() + u':' + value["state"_L1].toString());
            }
            return list.join(u' ');
        };
        const QStringList needs{u"R4"_s, u"R5"_s};
        QCOMPARE(states(Repairs::settled(results({u"R8:done"_s, u"R4:done"_s, u"R5:done"_s}), needs)), u"R8:done R4:done R5:done"_s);
        const QJsonArray offline = Repairs::settled(results({u"R8:done"_s, u"R4:failed"_s, u"R5:done"_s}), needs);
        QCOMPARE(states(offline), u"R8:failed R4:failed R5:done"_s);
        QCOMPARE(offline.at(0)["code"_L1].toString(), u"E_BLOCKED"_s);
        QCOMPARE(offline.at(0)["blocker"_L1].toString(), u"depends"_s);
        // Stopped between the two.
        QCOMPARE(states(Repairs::settled(results({u"R8:done"_s, u"R4:notDone"_s}), needs)), u"R8:failed R4:notDone"_s);
        // Its own failure stays as it was, and what it does not need does not matter.
        QVERIFY(!Repairs::settled(results({u"R8:failed"_s, u"R4:failed"_s}), needs).at(0).toObject().contains("code"_L1));
        QCOMPARE(states(Repairs::settled(results({u"R2:done"_s, u"R8:done"_s, u"R5:failed"_s}), {})), u"R2:done R8:done R5:failed"_s);
    }

    void oldInitramfs()
    {
        m_initramfs.keys.clear();
        QCOMPARE(examine(), u"D11:ok D12:ok D13:noKey D14:ok D15:ok"_s);
        const Decision decision = decide();
        QVERIFY(decision.step.blockers.isEmpty() && !decision.plan.changesFiles());
        QCOMPARE(decision.step.needs, QStringList{u"R4"_s});
        m_initramfs.tableSize = 0;
        QCOMPARE(examine(), u"D11:ok D12:ok D13:noSupport D14:ok D15:ok"_s);
        // Someone corrected crypttab and did not create it again.
        m_initramfs = {.cryptsetup = true, .tableSize = 90, .keys = {u"crypto_keyfile.bin"_s}};
        m_old = true;
        QCOMPARE(examine(), u"D11:ok D12:ok D13:outdated D14:ok D15:ok"_s);
        QCOMPARE(decide().step.needs, QStringList{u"R4"_s});
    }

    // T18
    void lostKey()
    {
        remove(u"/crypto_keyfile.bin"_s);
        QCOMPARE(examine(), u"D11:ok D12:ok D13:ok D14:missing D15:ok"_s);
        Decision decision = decide();
        QVERIFY(decision.plan.newKey);
        QCOMPARE(decision.plan.keyFor, (QStringList{u"/dev/sda2"_s, u"/dev/sda3"_s}));
        QCOMPARE(decision.step.blockers, QStringList{u"connectBackupDisk"_s});
        QCOMPARE(decision.table, Table);
        QVERIFY(decision.step.data.value("keyOptional"_L1).toBool());
        // The way out without a USB drive: the header is not touched.
        decision = decide({{u"withoutKey"_s, true}});
        QVERIFY(decision.step.blockers.isEmpty() && !decision.plan.changesHeader() && !decision.plan.newKey);
        QCOMPARE(decision.table, "# comment\nluks-AA UUID=AA     none luks,discard\nluks-BB UUID=BB none luks,discard\n");
        QVERIFY(decision.step.data.value("asksTwice"_L1).toBool() && decision.step.data.value("keyOptional"_L1).toBool());
    }

    void keyOfAnotherDisk()
    {
        // It still opens the swap: replacing it would close it.
        m_keys.insert(u"/dev/sda2"_s, "other");
        QCOMPARE(examine(), u"D11:ok D12:ok D13:ok D14:refused D15:ok"_s);
        const Decision decision = decide();
        QVERIFY(!decision.plan.newKey);
        QCOMPARE(decision.plan.keyFor, QStringList{u"/dev/sda2"_s});
    }

    // T19
    void argon2()
    {
        m_kdf = u"argon2id"_s;
        QCOMPARE(examine(), u"D11:ok D12:ok D13:ok D14:ok D15:argon2"_s);
        const Decision decision = decide();
        QCOMPARE(decision.plan.convert, u"/dev/sda2"_s);
        QCOMPARE(decision.plan.slot, 0);
        QVERIFY(decision.plan.lines.isEmpty() && decision.step.needs.isEmpty());
        QCOMPARE(decision.step.blockers, QStringList{u"connectBackupDisk"_s});
        // GRUB 2.14 opens it.
        put(u"/usr/lib/grub/i386-pc/argon2.mod"_s);
        QCOMPARE(examine(), u"D11:ok D12:ok D13:ok D14:ok D15:ok"_s);
    }

    void cryptodisk()
    {
        put(u"/etc/default/grub"_s, "GRUB_TIMEOUT=5\n");
        QCOMPARE(examine(), u"D11:ok D12:ok D13:ok D14:ok D15:disabled"_s);
        QCOMPARE(decide().step.needs, QStringList{u"R5"_s});
        put(u"/etc/default/grub.d/crypt.cfg"_s, "GRUB_ENABLE_CRYPTODISK=\"y\"\n");
        QCOMPARE(examine(), u"D11:ok D12:ok D13:ok D14:ok D15:ok"_s);
    }

    // T20: in a /boot that is not encrypted, anyone would find the key.
    void separateBoot()
    {
        m_separateBoot = true;
        put(u"/etc/fstab"_s, "/dev/mapper/luks-AA / ext4 defaults 0 1\nUUID=BOOT /boot ext4 defaults 0 2\n");
        put(u"/etc/crypttab"_s, "luks-AA UUID=AA none luks\n");
        // What Calamares uses in this case: the same name, without the key.
        put(u"/usr/share/initramfs-tools/hooks/encrypt_hook"_s, "cp /etc/crypttab ${DESTDIR}/etc/\n");
        m_initramfs.keys.clear();
        QCOMPARE(examine(), u"D11:ok D12:ok D13:ok"_s);
        QVERIFY(!EncryptionRepair::isNeeded(m_diagnosis));
        put(u"/usr/share/initramfs-tools/hooks/encrypt_hook"_s, "cp /crypto_keyfile.bin ${DESTDIR}\n");
        m_initramfs.keys = {u"crypto_keyfile.bin"_s};
        QCOMPARE(examine(), u"D11:ok D12:exposedKey D13:ok"_s);
        QCOMPARE(decide().plan.removeHook, u"/usr/share/initramfs-tools/hooks/encrypt_hook"_s);
        put(u"/etc/crypttab"_s, "luks-AA UUID=AA /crypto_keyfile.bin luks,keyscript=/bin/cat\n");
        QCOMPARE(examine(), u"D11:ok D12:exposedKey D13:ok D14:ok"_s);
        const Decision decision = decide();
        QCOMPARE(decision.table, "luks-AA UUID=AA none luks\n");
        QVERIFY(!decision.plan.changesHeader() && decision.plan.pattern.isEmpty() && !decision.plan.cryptodisk);
    }

    void notEncrypted()
    {
        put(u"/etc/crypttab"_s, "luks-BB /dev/sda9 /dev/urandom swap\n");
        const QList<EncryptedPart> parts = encryptedParts(m_devices, {});
        QVERIFY(parts.isEmpty());
        QVERIFY(checkEncryption({}, true).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestEncryption)
#include "tst_encryption.moc"
