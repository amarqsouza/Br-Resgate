#pragma once

#include "blockdevices.h"
#include "bootfiles.h"
#include "checks.h"
#include "encryptionsetup.h"
#include "fstabsetup.h"
#include "installedsystem.h"
#include "spacesetup.h"

#include <QHash>

namespace Resgate
{
// An EFI partition where the startup of the system may be installed.
struct EfiChoice {
    Volume volume;
    QStringList ours;    // folders with GRUB for this system
    QStringList folders; // all the folders in /EFI
    qint64 free = 0;
    bool windows = false;
};

// What repair R5 needs to know, read together with the diagnosis.
struct BootSetup {
    bool uefi = false;
    bool uefiSession = false;
    QString system; // start of the UUID of the root, to tell copies of the same system apart
    QString defaultFolder; // the one that the installer of the distribution uses in /EFI
    QList<EfiChoice> efiChoices;
    QString efiPath; // the one of this system; empty when it is not certain
    std::optional<EfiBootEntries> entries;
    bool hasTools = false; // GRUB for this firmware is installed in the system
    bool hasKernel = false;
    bool installed = false; // its files are already in /boot/grub
    Disk disk; // of the root

    // Name of the folder in /EFI to install into.
    QString folderFor(const EfiChoice &choice) const;
};
BootSetup examineBoot(const SystemView &view);

// What repair R4 needs to know.
struct PackageSetup {
    bool hasTools = false; // dpkg, APT and the creation of the initramfs
    QStringList incomplete;
    QStringList kernelsWithoutInitramfs;
    qint64 initramfsSize = 0; // of the largest one; 0 without any
};
PackageSetup examinePackages(const SystemView &view, const PackageDatabase &database);

// The result of e2fsck on one partition, on its snapshot.
enum class FilesystemState {
    Good,
    Fixable,        // the safe mode of repair R1 is enough
    NeedsAttention, // it is not
    NotChecked,
};

// The last examination, which the repairs are based on.
struct Diagnosis {
    struct Place {
        QString folder;
        Volume volume;
        FilesystemState state = FilesystemState::NotChecked;
        bool assumed = false; // found by its contents: fstab points somewhere else until repair R3
    };

    InstalledSystem system;
    QList<Place> places; // "/" and what else has its own partition, outer folders first
    QStringList missingFolders;
    QHash<QString, Check> checks;
    BootSetup boot;
    FstabSetup fstab;
    SpaceSetup space;
    PackageSetup packages;
    EncryptionSetup encryption;
    // Packages that repair R4 also has to install, decided by R8.
    QStringList packagesToInstall;
    HibernatedSwap hibernated;
    bool hasPasswordTools = false;
    // Of each partition: which disk it is and how many sectors were written since it was connected.
    QHash<QString, QByteArray> state;

    bool isFor(const QString &device, const QString &uuid) const
    {
        return !device.isEmpty() && system.root.path == device && system.root.uuid == uuid;
    }
    bool hasProblem(const QString &check) const
    {
        return checks.value(check).status == Check::Problem;
    }
    // Those that a repair other than R1 writes to: all but the personal files.
    QList<Place> systemPlaces() const;
    const Place *place(const QString &folder) const;
    void recordState();
    // The partitions are the same, and nobody wrote to them since recordState().
    bool isCurrent(const BlockDevices &devices) const;
    // Of those that a repair would write to, the ones that the session has open.
    static QStringList mounted(const BlockDevices &devices, const QStringList &paths);

private:
    QStringList paths() const;
};
}
