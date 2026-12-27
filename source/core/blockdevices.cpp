#include "blockdevices.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

#include <algorithm>
#include <array>
#include <tuple>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
bool isLiveMountPoint(const QString &path)
{
    return path == "/run/live"_L1 || path.startsWith("/run/live/"_L1) || path == "/usr/lib/live"_L1 || path.startsWith("/usr/lib/live/"_L1);
}

// The live medium, by any device of the disk: mounted by live-boot or, when it
// runs from RAM (toram), the ISO file system written to the USB drive.
bool belongsToLive(const QJsonObject &device)
{
    if (device.value("fstype"_L1).toString() == "iso9660"_L1) {
        return true;
    }
    const QJsonArray mountPoints = device.value("mountpoints"_L1).toArray();
    for (const QJsonValue &value : mountPoints) {
        if (isLiveMountPoint(value.toString())) {
            return true;
        }
    }
    const QJsonArray children = device.value("children"_L1).toArray();
    return std::any_of(children.begin(), children.end(), [](const QJsonValue &child) {
        return belongsToLive(child.toObject());
    });
}

void collectMountPoints(const QJsonObject &device, QStringList &found)
{
    const QJsonArray mountPoints = device.value("mountpoints"_L1).toArray();
    for (const QJsonValue &value : mountPoints) {
        // lsblk may list a null for "not mounted".
        if (!value.toString().isEmpty()) {
            found.append(value.toString());
        }
    }
    const QJsonArray children = device.value("children"_L1).toArray();
    for (const QJsonValue &child : children) {
        collectMountPoints(child.toObject(), found);
    }
}

VolumeKind kindOf(const QString &filesystem, const QString &partitionType)
{
    // First: an old signature may be left in it.
    if (partitionType.compare("21686148-6449-6e6f-744e-656564454649"_L1, Qt::CaseInsensitive) == 0) {
        return VolumeKind::BiosBoot;
    }
    if (filesystem == "vfat"_L1) {
        const bool esp = partitionType.compare("c12a7328-f81f-11d2-ba4b-00a0c93ec93b"_L1, Qt::CaseInsensitive) == 0
            || partitionType.compare("0xef"_L1, Qt::CaseInsensitive) == 0;
        return esp ? VolumeKind::Efi : VolumeKind::Other;
    }
    if (filesystem == "ext4"_L1) {
        return VolumeKind::Ext4;
    }
    if (filesystem == "swap"_L1) {
        return VolumeKind::Swap;
    }
    if (filesystem == "swsuspend"_L1) {
        return VolumeKind::Hibernated;
    }
    if (filesystem == "crypto_LUKS"_L1) {
        return VolumeKind::Luks;
    }
    if (filesystem == "LVM2_member"_L1) {
        return VolumeKind::Lvm;
    }
    if (filesystem.endsWith("_raid_member"_L1)) {
        return VolumeKind::Raid;
    }
    if (filesystem == "btrfs"_L1) {
        return VolumeKind::Btrfs;
    }
    if (filesystem == "xfs"_L1) {
        return VolumeKind::Xfs;
    }
    if (filesystem == "ntfs"_L1 || filesystem == "BitLocker"_L1) {
        return VolumeKind::Windows;
    }
    return VolumeKind::Other;
}

Volume readVolume(const QJsonObject &device, const QString &disk)
{
    Volume volume;
    volume.path = device.value("path"_L1).toString();
    volume.filesystem = device.value("fstype"_L1).toString();
    volume.uuid = device.value("uuid"_L1).toString();
    volume.label = device.value("label"_L1).toString();
    volume.size = device.value("size"_L1).toInteger();
    volume.kind = kindOf(volume.filesystem, device.value("parttype"_L1).toString());
    volume.partitionUuid = device.value("partuuid"_L1).toString();
    volume.partitionLabel = device.value("partlabel"_L1).toString();
    volume.disk = disk;
    collectMountPoints(device, volume.mountPoints);
    return volume;
}

// An encrypted partition comes with what is inside it, if it is open.
void appendVolumes(const QJsonObject &device, const QString &disk, QList<Volume> &volumes)
{
    volumes.append(readVolume(device, disk));
    if (volumes.constLast().kind != VolumeKind::Luks) {
        return;
    }
    const QJsonArray children = device.value("children"_L1).toArray();
    for (const QJsonValue &child : children) {
        if (child.toObject().value("type"_L1).toString() == "crypt"_L1) {
            Volume inner = readVolume(child.toObject(), disk);
            inner.container = volumes.constLast().path;
            volumes.last().opened = inner.path;
            volumes.append(inner);
            break;
        }
    }
}

bool isCandidateDisk(const QJsonObject &device)
{
    const QString name = device.value("kname"_L1).toString();
    return device.value("type"_L1).toString() == "disk"_L1 && device.value("size"_L1).toInteger() > 0
        && !name.startsWith("zram"_L1) && !name.startsWith("ram"_L1) && !name.startsWith("fd"_L1);
}
}

QStringList lsblkArguments()
{
    // NAME is not read, but without it lsblk gives a flat list, without "children".
    return {u"--json"_s, u"--bytes"_s, u"--output"_s, u"NAME,KNAME,PATH,TYPE,FSTYPE,UUID,LABEL,SIZE,MODEL,TRAN,RM,RO,PTTYPE,PARTTYPE,PARTUUID,PARTLABEL,MOUNTPOINTS"_s};
}

std::optional<BlockDevices> parseLsblk(const QByteArray &json)
{
    const QJsonValue list = QJsonDocument::fromJson(json).object().value("blockdevices"_L1);
    if (!list.isArray()) {
        return std::nullopt;
    }
    BlockDevices devices;
    const QJsonArray array = list.toArray();
    for (const QJsonValue &value : array) {
        const QJsonObject device = value.toObject();
        if (belongsToLive(device)) {
            devices.liveMediumFound = true;
            continue;
        }
        if (!isCandidateDisk(device)) {
            continue;
        }
        Disk disk;
        disk.path = device.value("path"_L1).toString();
        disk.model = device.value("model"_L1).toString().trimmed();
        disk.transport = device.value("tran"_L1).toString();
        disk.partitionTable = device.value("pttype"_L1).toString();
        disk.size = device.value("size"_L1).toInteger();
        disk.removable = device.value("rm"_L1).toBool() || disk.transport == "usb"_L1;
        disk.readOnly = device.value("ro"_L1).toBool();
        // A file system directly on the disk, without partitions.
        if (!device.value("fstype"_L1).toString().isEmpty()) {
            appendVolumes(device, disk.path, disk.volumes);
        }
        const QJsonArray children = device.value("children"_L1).toArray();
        for (const QJsonValue &child : children) {
            if (child.toObject().value("type"_L1).toString() == "part"_L1) {
                appendVolumes(child.toObject(), disk.path, disk.volumes);
            }
        }
        devices.disks.append(disk);
    }
    return devices;
}

QList<Volume> BlockDevices::volumes() const
{
    QList<Volume> all;
    for (const Disk &disk : disks) {
        all.append(disk.volumes);
    }
    return all;
}

const Disk *BlockDevices::disk(const QString &path) const
{
    const auto found = std::find_if(disks.begin(), disks.end(), [&path](const Disk &disk) {
        return disk.path == path;
    });
    return found == disks.end() ? nullptr : &*found;
}

QList<Volume> BlockDevices::find(const QString &spec, const QString &preferredDisk) const
{
    static constexpr std::array<std::tuple<QLatin1StringView, QLatin1StringView, QString Volume::*>, 4> Keys{{
        {"UUID="_L1, "/dev/disk/by-uuid/"_L1, &Volume::uuid},
        {"LABEL="_L1, "/dev/disk/by-label/"_L1, &Volume::label},
        {"PARTUUID="_L1, "/dev/disk/by-partuuid/"_L1, &Volume::partitionUuid},
        {"PARTLABEL="_L1, "/dev/disk/by-partlabel/"_L1, &Volume::partitionLabel},
    }};
    QString Volume::*field = &Volume::path;
    QString wanted = spec;
    for (const auto &[tag, folder, member] : Keys) {
        if (spec.startsWith(tag)) {
            field = member;
            wanted = spec.sliced(tag.size());
            if (wanted.size() >= 2 && wanted.startsWith(u'"') && wanted.endsWith(u'"')) {
                wanted = wanted.sliced(1, wanted.size() - 2);
            }
        } else if (spec.startsWith(folder)) {
            field = member;
            wanted = spec.sliced(folder.size());
        }
    }
    if (wanted.isEmpty()) {
        return {};
    }
    QList<Volume> found;
    QList<Volume> preferred;
    const QList<Volume> all = volumes();
    for (const Volume &volume : all) {
        if ((volume.*field).compare(wanted, field == &Volume::uuid || field == &Volume::partitionUuid ? Qt::CaseInsensitive : Qt::CaseSensitive) == 0) {
            found.append(volume);
            if (volume.disk == preferredDisk) {
                preferred.append(volume);
            }
        }
    }
    return preferred.isEmpty() ? found : preferred;
}

QString volumeKindName(VolumeKind kind)
{
    switch (kind) {
    case VolumeKind::Ext4:
        return u"ext4"_s;
    case VolumeKind::Efi:
        return u"efi"_s;
    case VolumeKind::Swap:
        return u"swap"_s;
    case VolumeKind::Hibernated:
        return u"hibernated"_s;
    case VolumeKind::Luks:
        return u"luks"_s;
    case VolumeKind::Lvm:
        return u"lvm"_s;
    case VolumeKind::Raid:
        return u"raid"_s;
    case VolumeKind::Btrfs:
        return u"btrfs"_s;
    case VolumeKind::Xfs:
        return u"xfs"_s;
    case VolumeKind::BiosBoot:
        return u"biosBoot"_s;
    case VolumeKind::Windows:
        return u"windows"_s;
    case VolumeKind::Other:
        break;
    }
    return u"other"_s;
}

QJsonObject BlockDevices::toJson() const
{
    QJsonArray diskArray;
    for (const Disk &disk : disks) {
        QJsonArray volumeArray;
        for (const Volume &volume : disk.volumes) {
            volumeArray.append(QJsonObject{
                {u"path"_s, volume.path},
                {u"filesystem"_s, volume.filesystem},
                {u"uuid"_s, volume.uuid},
                {u"label"_s, volume.label},
                {u"size"_s, volume.size},
                {u"kind"_s, volumeKindName(volume.kind)},
                {u"mounted"_s, volume.isMounted()},
            });
        }
        diskArray.append(QJsonObject{
            {u"path"_s, disk.path},
            {u"model"_s, disk.model},
            {u"transport"_s, disk.transport},
            {u"partitionTable"_s, disk.partitionTable},
            {u"size"_s, disk.size},
            {u"removable"_s, disk.removable},
            {u"readOnly"_s, disk.readOnly},
            {u"volumes"_s, volumeArray},
        });
    }
    return {{u"disks"_s, diskArray}, {u"liveMediumFound"_s, liveMediumFound}};
}
}
