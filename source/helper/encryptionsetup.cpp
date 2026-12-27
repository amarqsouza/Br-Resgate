#include "encryptionsetup.h"

#include "spacesetup.h"

#include <QJsonArray>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
const QString Mapper = u"/dev/mapper/"_s;
const QString EncryptHook = u"/usr/share/initramfs-tools/hooks/encrypt_hook"_s;

QString mappingOf(const FstabEntry *entry)
{
    return entry && entry->device.startsWith(Mapper) ? entry->device.sliced(Mapper.size()) : QString();
}

QList<Volume> encryptedVolumes(const BlockDevices &devices, const QString &spec, const QString &preferredDisk)
{
    QList<Volume> found = devices.find(spec, preferredDisk);
    found.removeIf([](const Volume &volume) {
        return volume.kind != VolumeKind::Luks;
    });
    return found;
}

QString folderOf(const QString &name, const Fstab &fstab)
{
    for (const FstabEntry &entry : fstab.entries) {
        if (entry.device == Mapper + name) {
            return entry.isSwap() ? u"swap"_s : entry.mountPoint;
        }
    }
    return {};
}

// GRUB only opens a disk whose password is kept with Argon2 since version 2.14. The
// signed one, of Secure Boot, has its modules inside.
bool opensArgon2(const SystemView &view)
{
    return view.files.exists(view.isUefiSystem() ? u"/usr/lib/grub/x86_64-efi/argon2.mod"_s : u"/usr/lib/grub/i386-pc/argon2.mod"_s);
}
}

QList<EncryptedPart> encryptedParts(const BlockDevices &devices, const InstalledSystem &system)
{
    QList<EncryptedPart> parts;
    const QList<Volume> volumes = devices.volumes();
    const QString disk = system.root.disk;
    QStringList claimed;
    int rootLine = 0;
    if (!system.root.container.isEmpty()) {
        EncryptedPart root;
        root.folder = u"/"_s;
        for (const Volume &volume : volumes) {
            if (volume.path == system.root.container) {
                root.partition = volume;
            }
        }
        claimed.append(root.partition.path);
        const QString expected = mappingOf(system.fstab.at(u"/"_s));
        // Its line: by the name that fstab uses, by the partition or, if nothing else
        // is left, the only one that points nowhere.
        const CrypttabEntry *line = nullptr;
        QList<const CrypttabEntry *> lost;
        for (const CrypttabEntry &entry : system.crypttab) {
            if (!expected.isEmpty() && entry.name == expected) {
                line = &entry;
                break;
            }
        }
        for (const CrypttabEntry &entry : system.crypttab) {
            const QList<Volume> found = encryptedVolumes(devices, entry.device, disk);
            if (!line && std::any_of(found.begin(), found.end(), [&root](const Volume &volume) {
                    return volume.path == root.partition.path;
                })) {
                line = &entry;
            }
            if (found.isEmpty() && !entry.hasRandomKey() && folderOf(entry.name, system.fstab).isEmpty()) {
                lost.append(&entry);
            }
        }
        if (!line && lost.size() == 1) {
            line = lost.constFirst();
        }
        if (line) {
            root.entry = *line;
            rootLine = line->line;
            const QList<Volume> found = encryptedVolumes(devices, line->device, disk);
            root.assumed = found.size() != 1 || found.constFirst().path != root.partition.path;
        }
        root.name = isMappingName(expected) ? expected : isMappingName(root.entry.name) ? root.entry.name : "luks-"_L1 + root.partition.uuid;
        parts.append(root);
    }
    QList<qsizetype> lost;
    for (const CrypttabEntry &entry : system.crypttab) {
        if (entry.hasRandomKey() || (rootLine > 0 && entry.line == rootLine) || !isMappingName(entry.name)) {
            continue;
        }
        EncryptedPart part{.entry = entry, .partition = {}, .name = entry.name, .folder = folderOf(entry.name, system.fstab)};
        const QList<Volume> found = encryptedVolumes(devices, entry.device, disk);
        if (found.size() == 1 && !claimed.contains(found.constFirst().path)) {
            part.partition = found.constFirst();
            claimed.append(part.partition.path);
        } else if (!part.folder.isEmpty()) {
            lost.append(parts.size());
        }
        parts.append(part);
    }
    // One line without a partition and one partition without a line: they are the same.
    if (lost.size() == 1) {
        QList<Volume> candidates = volumes;
        candidates.removeIf([&](const Volume &volume) {
            return volume.kind != VolumeKind::Luks || volume.disk != disk || claimed.contains(volume.path);
        });
        if (candidates.size() == 1) {
            parts[lost.constFirst()].partition = candidates.constFirst();
            parts[lost.constFirst()].assumed = true;
        }
    }
    return parts;
}

bool EncryptionSetup::takesKey(const CrypttabEntry &entry) const
{
    // With a "keyscript", the hook of Debian does not copy the file: it only knows the program.
    return entry.keyScript().isEmpty() ? matchesPattern(keyPattern, entry.key) : !keyHook.isEmpty() && entry.key == StandardKey;
}

EncryptionSetup examineEncryption(const SystemView &view, const PackageDatabase &database, const EncryptionReader &reader)
{
    EncryptionSetup setup;
    const QList<EncryptedPart> parts = encryptedParts(view.devices, view.system);
    if (parts.isEmpty()) {
        return setup;
    }
    setup.rootInside = !view.system.root.container.isEmpty();
    setup.bootInside = setup.rootInside && !view.separateFolders.contains("/boot"_L1) && !view.missingFolders.contains("/boot"_L1);
    setup.crypttab = view.files.read(u"/etc/crypttab"_s, 1024 * 1024).value_or(QByteArray());
    for (const EncryptedPart &part : parts) {
        EncryptedVolume volume{.part = part, .header = {}};
        if (!part.partition.path.isEmpty()) {
            volume.header = reader.header(part.partition);
            volume.passwordSlot = reader.password(part.partition).first;
        }
        if (part.entry.usesKeyFile()) {
            const std::optional<QByteArray> key = view.files.read(part.entry.key, 1024 * 1024);
            volume.key = !key || key->isEmpty() ? KeyState::Missing : part.partition.path.isEmpty() ? KeyState::Unknown : reader.tryKey(part.partition, *key);
        }
        setup.volumes.append(volume);
    }

    // Since Debian 13 this is a package apart, and an update may leave it out. It opens
    // what the initramfs does not: the personal files and the swap.
    const bool others = std::any_of(setup.volumes.begin(), setup.volumes.end(), [](const EncryptedVolume &volume) {
        return !volume.part.folder.isEmpty() && volume.part.folder != "/"_L1;
    });
    if (others && !view.files.exists(u"/usr/lib/systemd/system-generators/systemd-cryptsetup-generator"_s)) {
        setup.missingPackages.append(u"systemd-cryptsetup"_s);
    }

    const EncryptedVolume *root = setup.root();
    if (!root) {
        return setup;
    }
    if (root->part.entry.key == StandardKey) {
        setup.standardKeyWorks = root->key == KeyState::Works;
    } else if (const std::optional<QByteArray> key = view.files.read(StandardKey, 1024 * 1024); key && !key->isEmpty()) {
        setup.standardKeyWorks = reader.tryKey(root->part.partition, *key) == KeyState::Works;
    }
    const Package *package = database.find(u"cryptsetup-initramfs"_s);
    if (!package || package->state == "config-files" || package->state == "not-installed" || !view.files.exists(u"/usr/share/initramfs-tools/hooks/cryptroot"_s)) {
        setup.missingPackages.prepend(u"cryptsetup-initramfs"_s);
    }
    // With a /boot that is not encrypted, Calamares gives this name to another one, without the key.
    if (view.files.read(EncryptHook, 65536).value_or(QByteArray()).contains("crypto_keyfile.bin")) {
        setup.keyHook = EncryptHook;
    }
    setup.keyPattern = parseKeyValues(view.files.read(u"/etc/cryptsetup-initramfs/conf-hook"_s, 65536).value_or(QByteArray())).value(u"KEYFILE_PATTERN"_s);
    QStringList settings{u"/etc/initramfs-tools/initramfs.conf"_s};
    const QStringList more = view.files.list(u"/etc/initramfs-tools/conf.d"_s);
    for (const QString &name : more) {
        settings.append("/etc/initramfs-tools/conf.d/"_L1 + name);
    }
    for (const QString &path : std::as_const(settings)) {
        const QString mask = parseKeyValues(view.files.read(path, 65536).value_or(QByteArray())).value(u"UMASK"_s);
        setup.privateInitramfs = mask.isEmpty() ? setup.privateInitramfs : mask.endsWith("77"_L1);
    }

    if (!view.missingFolders.contains("/boot"_L1)) {
        const QStringList kernels = kernelsOf(view.files);
        const QStringList without = kernelsWithoutInitramfs(view.files, kernels);
        const std::optional<struct stat> table = view.files.info(u"/etc/crypttab"_s);
        for (const QString &version : kernels) {
            if (without.contains(version)) {
                continue; // D7
            }
            const std::optional<InitramfsContents> contents = reader.initramfs("/boot/initrd.img-"_L1 + version);
            if (!contents) {
                setup.kernelsNotRead.append(version);
            } else if (!contents->opensDisk()) {
                setup.kernelsWithoutSupport.append(version);
            } else if (root->part.entry.usesKeyFile() && !contents->hasKey(root->part.entry.key, root->part.name)) {
                setup.kernelsWithoutKey.append(version);
            } else if (const std::optional<struct stat> image = view.files.info("/boot/initrd.img-"_L1 + version); image && table && image->st_mtim.tv_sec < table->st_mtim.tv_sec) {
                setup.kernelsOutdated.append(version);
            }
            setup.keyExposed = setup.keyExposed || (!setup.bootInside && contents && !contents->keys.isEmpty());
        }
    }

    QByteArray defaults = view.files.read(u"/etc/default/grub"_s, 1024 * 1024).value_or(QByteArray());
    const QStringList names = view.files.list(u"/etc/default/grub.d"_s);
    for (const QString &name : names) {
        if (name.endsWith(".cfg"_L1)) {
            defaults += '\n' + view.files.read("/etc/default/grub.d/"_L1 + name, 1024 * 1024).value_or(QByteArray());
        }
    }
    setup.cryptodisk = parseKeyValues(defaults).value(u"GRUB_ENABLE_CRYPTODISK"_s).startsWith(u'y');
    const LuksSlot *slot = root->header.slot(root->passwordSlot);
    setup.passwordForGrub = !slot || slot->kdf == "pbkdf2"_L1 || opensArgon2(view);
    return setup;
}

QList<Check> checkEncryption(const EncryptionSetup &setup, bool portable)
{
    if (setup.volumes.isEmpty()) {
        return {};
    }
    QList<Check> checks;
    const EncryptedVolume *root = setup.root();
    const auto folders = [&setup](const std::function<bool(const EncryptedVolume &)> &matches) {
        QJsonArray list;
        for (const EncryptedVolume &volume : setup.volumes) {
            if (matches(volume)) {
                list.append(volume.part.folder);
            }
        }
        return list;
    };

    if (root) {
        const LuksHeader &header = root->header;
        QStringList kdfs;
        for (const LuksSlot &slot : header.keySlots) {
            kdfs.append(slot.kdf);
        }
        kdfs.removeDuplicates();
        checks.append(header.version == 0 ? Check{u"D11"_s, Check::Unknown, u"unreadable"_s, {}}
                                          : Check{u"D11"_s, Check::Ok, u"ok"_s, {{u"version"_s, header.version}, {u"slots"_s, int(header.keySlots.size())}, {u"kdf"_s, kdfs.join(u", "_s)}}});
    }

    const auto table = [&]() -> Check {
        const auto problem = [](const QString &code, const QJsonObject &data = {}) {
            return Check{u"D12"_s, Check::Problem, code, data};
        };
        if (root) {
            const CrypttabEntry &entry = root->part.entry;
            if (entry.line == 0) {
                return problem(u"noEntry"_s);
            }
            if (root->part.assumed) {
                return problem(u"wrongDevice"_s, {{u"folders"_s, QJsonArray{u"/"_s}}});
            }
            if (entry.name != root->part.name) {
                return problem(u"wrongName"_s);
            }
            // The program would look for a file with the name "none".
            if (!entry.keyScript().isEmpty() && !entry.usesKeyFile()) {
                return problem(u"noKeyInLine"_s);
            }
            if (!setup.bootInside && (entry.usesKeyFile() || setup.keyExposed)) {
                return problem(u"exposedKey"_s);
            }
        }
        const QJsonArray wrong = folders([](const EncryptedVolume &volume) {
            return volume.part.assumed || (volume.part.partition.path.isEmpty() && volume.part.folder.startsWith(u'/'));
        });
        return wrong.isEmpty() ? Check{u"D12"_s, Check::Ok, u"ok"_s, {}} : problem(u"wrongDevice"_s, {{u"folders"_s, wrong}});
    };
    checks.append(table());

    if (root || !setup.missingPackages.isEmpty()) {
        const auto kernels = [](const QStringList &list) {
            return QJsonObject{{u"kernels"_s, QJsonArray::fromStringList(list)}};
        };
        checks.append(!setup.missingPackages.isEmpty()             ? Check{u"D13"_s, Check::Problem, u"noPackage"_s, {{u"packages"_s, QJsonArray::fromStringList(setup.missingPackages)}}}
                          : !setup.kernelsWithoutSupport.isEmpty() ? Check{u"D13"_s, Check::Problem, u"noSupport"_s, kernels(setup.kernelsWithoutSupport)}
                          : !setup.kernelsWithoutKey.isEmpty()     ? Check{u"D13"_s, Check::Problem, u"noKey"_s, kernels(setup.kernelsWithoutKey)}
                          : !setup.kernelsOutdated.isEmpty()       ? Check{u"D13"_s, Check::Problem, u"outdated"_s, kernels(setup.kernelsOutdated)}
                          : !setup.kernelsNotRead.isEmpty()        ? Check{u"D13"_s, Check::Unknown, u"unreadable"_s, kernels(setup.kernelsNotRead)}
                                                                   : Check{u"D13"_s, Check::Ok, u"ok"_s, {}});
    }

    const auto inState = [&folders](KeyState state) {
        return folders([state](const EncryptedVolume &volume) {
            return volume.key == state;
        });
    };
    if (const QJsonArray missing = inState(KeyState::Missing); !missing.isEmpty()) {
        checks.append(Check{u"D14"_s, Check::Problem, u"missing"_s, {{u"folders"_s, missing}}});
    } else if (const QJsonArray refused = inState(KeyState::Refused); !refused.isEmpty()) {
        checks.append(Check{u"D14"_s, Check::Problem, u"refused"_s, {{u"folders"_s, refused}}});
    } else if (!inState(KeyState::Unknown).isEmpty()) {
        checks.append(Check{u"D14"_s, Check::Unknown, u"unreadable"_s, {}});
    } else if (!inState(KeyState::Works).isEmpty()) {
        checks.append(Check{u"D14"_s, Check::Ok, u"ok"_s, {}});
    }

    if (setup.bootInside) {
        checks.append(!setup.cryptodisk       ? Check{u"D15"_s, Check::Problem, u"disabled"_s, {}}
                          : !setup.passwordForGrub ? Check{u"D15"_s, Check::Problem, u"argon2"_s, {}}
                                                   // Only the orientation about the keyboard (specs.md, R8).
                                                   : Check{u"D15"_s, Check::Ok, portable ? u"ok"_s : u"keyboard"_s, {}});
    }
    return checks;
}
}
