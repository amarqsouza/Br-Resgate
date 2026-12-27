#include "installedsystem.h"

#include <QJsonArray>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
// specs.md, seção 2.1.
bool isSupportedRelease(const QString &id, const QString &version)
{
    const QString major = version.section(u'.', 0, 0);
    return (id == "bros"_L1 && (major == "13"_L1 || major == "14"_L1)) || (id == "debian"_L1 && major == "13"_L1);
}

QString unsupportedLayout(InstalledSystem &system)
{
    if (system.root.kind == VolumeKind::Btrfs || system.root.kind == VolumeKind::Xfs) {
        return u"filesystem"_s;
    }
    for (const QString &folder : {u"/"_s, u"/boot"_s, u"/home"_s, u"/var"_s, u"/usr"_s}) {
        const FstabEntry *entry = system.fstab.at(folder);
        if (!entry) {
            continue;
        }
        if (folder == "/usr"_L1) {
            return u"layout"_s;
        }
        if (entry->device.startsWith("/dev/mapper/"_L1)) {
            const QString name = entry->device.section(u'/', -1);
            const bool encrypted = std::any_of(system.crypttab.begin(), system.crypttab.end(), [&name](const CrypttabEntry &crypt) {
                return crypt.name == name;
            });
            if (folder == "/"_L1 && !system.root.container.isEmpty()) {
                // Open: what is wrong about its name, the examination says.
            } else if (!encrypted) {
                return u"lvm"_s;
            } else if (folder == "/"_L1 || folder == "/boot"_L1) {
                return u"layout"_s;
            } else {
                system.encryptedDevices.append(entry->device);
            }
        }
        if (entry->type != "ext4"_L1 && entry->type != "auto"_L1) {
            return u"filesystem"_s;
        }
    }
    return {};
}
}

void checkOpen(InstalledSystem &system, const BlockDevices &devices)
{
    const bool closed = std::any_of(system.encryptedDevices.begin(), system.encryptedDevices.end(), [&](const QString &device) {
        return devices.find(device, system.root.disk).isEmpty();
    });
    if (closed && system.unsupportedReason.isEmpty()) {
        system.unsupportedReason = u"encrypted"_s;
    }
}

std::optional<InstalledSystem> identifySystem(const TargetRoot &files, const Volume &root)
{
    std::optional<QByteArray> release = files.read(u"/etc/os-release"_s, 65536);
    if (!release) {
        release = files.read(u"/usr/lib/os-release"_s, 65536);
    }
    // A damaged system may have lost os-release, but not the package database.
    if (!release && !files.exists(u"/var/lib/dpkg/status"_s)) {
        return std::nullopt;
    }
    const QHash<QString, QString> values = parseKeyValues(release.value_or(QByteArray()));
    InstalledSystem system;
    system.root = root;
    system.id = values.value(u"ID"_s);
    system.name = values.value(u"NAME"_s, u"Linux"_s);
    system.version = values.value(u"VERSION"_s, values.value(u"VERSION_ID"_s));
    system.computer = QString::fromUtf8(files.read(u"/etc/hostname"_s, 4096).value_or(QByteArray())).trimmed();
    system.users = parseUsers(files.read(u"/etc/passwd"_s, 1024 * 1024).value_or(QByteArray()));
    const std::optional<QByteArray> fstab = files.read(u"/etc/fstab"_s, 1024 * 1024);
    system.hasFstab = fstab.has_value();
    system.fstabContent = fstab.value_or(QByteArray());
    system.fstab = parseFstab(system.fstabContent);
    system.crypttab = parseCrypttab(files.read(u"/etc/crypttab"_s, 1024 * 1024).value_or(QByteArray()));
    system.resume = parseKeyValues(files.read(u"/etc/initramfs-tools/conf.d/resume"_s, 65536).value_or(QByteArray())).value(u"RESUME"_s);
    system.hasEfiGrub = files.exists(u"/usr/lib/grub/x86_64-efi"_s);
    system.kernelModules = files.list(u"/usr/lib/modules"_s);
    for (const QString &folder : {u"/boot"_s, u"/var"_s, u"/home"_s}) {
        const QStringList names = files.list(folder);
        if (std::all_of(names.begin(), names.end(), [](const QString &name) {
                return name == "lost+found"_L1 || name == "efi"_L1;
            })) {
            system.emptyFolders.append(folder);
        }
    }
    system.unsupportedReason =
        isSupportedRelease(values.value(u"ID"_s), values.value(u"VERSION_ID"_s)) ? unsupportedLayout(system) : u"system"_s;
    return system;
}

QJsonObject InstalledSystem::toJson(const BlockDevices &devices) const
{
    const Disk *disk = devices.disk(root.disk);
    QJsonArray names;
    for (const User &user : users) {
        names.append(user.name);
    }
    return {
        {u"device"_s, root.path},
        {u"uuid"_s, root.uuid},
        {u"name"_s, name},
        {u"version"_s, version},
        {u"computer"_s, computer},
        {u"users"_s, names},
        {u"size"_s, root.size},
        {u"disk"_s, root.disk},
        {u"diskModel"_s, disk ? disk->model : QString()},
        {u"unsupported"_s, unsupportedReason},
        {u"unlocked"_s, !root.container.isEmpty()},
    };
}
}
