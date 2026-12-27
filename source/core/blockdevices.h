#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

// Reading of `lsblk -J` (specs.md, seções 2, 3 e 5).
namespace Resgate
{
enum class VolumeKind {
    Ext4, // may hold a system; M1 mounts it read-only to find out
    Efi,
    Swap,
    Hibernated,
    Luks,
    Lvm,
    Raid,
    Btrfs,
    Xfs,
    BiosBoot, // where GRUB for BIOS lives on a GPT disk
    Windows, // NTFS or BitLocker
    Other,
};

struct Volume {
    QString path;
    QString filesystem;
    QString uuid;
    QString label;
    qint64 size = 0;
    VolumeKind kind = VolumeKind::Other;
    QString partitionUuid;
    QString partitionLabel;
    QString disk; // path of the disk it is on
    // Of what is inside an open encrypted partition: the path of that partition.
    QString container;
    // Of an encrypted partition: the path of what is inside it, while it is open.
    QString opened;
    // Where it, or something inside it, is mounted now. "[SWAP]" is swap in use.
    QStringList mountPoints;

    // The partition of the disk where the data really are.
    const QString &partition() const
    {
        return container.isEmpty() ? path : container;
    }
    bool isMounted() const
    {
        return !mountPoints.isEmpty();
    }
};

struct Disk {
    QString path;
    QString model;
    QString transport;
    QString partitionTable;
    qint64 size = 0;
    bool removable = false;
    bool readOnly = false;
    QList<Volume> volumes;
};

struct BlockDevices {
    // Without the live medium, optical drives, loop and RAM devices.
    QList<Disk> disks;
    bool liveMediumFound = false;

    QList<Volume> volumes() const;
    const Disk *disk(const QString &path) const;
    // Volumes that a device field of fstab or crypttab names: UUID=, LABEL=,
    // PARTUUID=, PARTLABEL=, /dev/disk/by-*/ or a device path. With copies of the
    // same disk connected there may be more than one: those of preferredDisk win.
    QList<Volume> find(const QString &spec, const QString &preferredDisk = {}) const;

    QJsonObject toJson() const;
};

// Arguments for lsblk that produce what parseLsblk() reads.
QStringList lsblkArguments();

// Empty when the output is not what lsblk should produce.
std::optional<BlockDevices> parseLsblk(const QByteArray &json);

QString volumeKindName(VolumeKind kind);
}
