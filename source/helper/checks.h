#pragma once

#include "bootfiles.h"
#include "installedsystem.h"
#include "smart.h"

#include <QJsonObject>
#include <QList>

#include <optional>
#include <vector>

// The verifications of specs.md, seção 5.2. They only read what was already
// mounted or collected, so the tests run them on plain folders.
namespace Resgate
{
struct Check {
    enum Status { Ok, Problem, Unknown };

    QString id;
    Status status = Ok;
    QString code; // stable; the interface translates it
    QJsonObject data;

    QJsonObject toJson() const;
};

// A mounted EFI partition.
struct EfiPartition {
    Volume volume;
    TargetRoot files;

    bool hasWindows() const;
};

struct SystemView {
    const BlockDevices &devices;
    const InstalledSystem &system;
    const TargetRoot &files; // with /boot and /var in place
    // Folders with their own partition in fstab that could not be mounted.
    QStringList missingFolders;
    // Folders with their own partition, mounted.
    QStringList separateFolders;
    // File system that holds /boot.
    QString bootUuid;
    bool uefiSession = false;
    std::optional<EfiBootEntries> efiEntries;
    QByteArray firstSector; // of the root's disk
    const std::vector<EfiPartition> &efiPartitions;
    // Path of the one that repair R3 would put in fstab, when what is there is wrong.
    QString assumedEfi = {};

    bool isUefiSystem() const;
    // The EFI partition of this system, by fstab or, if fstab does not help, the only one on the disk.
    const EfiPartition *efiPartition() const;
};

// Folders of an EFI partition with GRUB for the system whose /boot is in bootUuid:
// neither Windows nor the fallback folder, which any system may own, nor another Linux.
QStringList grubFolders(const EfiPartition &partition, const QString &bootUuid);

// Swap areas with a hibernated session.
struct HibernatedSwap {
    QList<Volume> partitions;
    QStringList files; // of the system
};
HibernatedSwap findHibernated(const SystemView &view);

Check checkDisk(const QList<DiskHealth> &disks);
Check checkHibernation(const SystemView &view);
Check checkSpace(const SystemView &view);
Check checkFstab(const SystemView &view);
Check checkPackages(const SystemView &view);
Check checkKernels(const SystemView &view);
Check checkGrub(const SystemView &view);
// Empty when it does not apply: BIOS systems, and computers without Windows.
std::optional<Check> checkEfiEntry(const SystemView &view);
std::optional<Check> checkWindows(const SystemView &view);

// The part of checkSpace() without a disk. needed: bytes that repairs and updates use.
bool isFull(quint64 freeBytes, quint64 needed, quint64 totalInodes, quint64 freeInodes);
}
