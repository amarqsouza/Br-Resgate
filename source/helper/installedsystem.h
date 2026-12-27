#pragma once

#include "blockdevices.h"
#include "systemfiles.h"
#include "targetroot.h"

#include <QJsonObject>

#include <optional>

namespace Resgate
{
// A system found on a disk (specs.md, seções 2 e 4).
struct InstalledSystem {
    Volume root;
    QString id;      // "bros"
    QString name;    // "Br OS"
    QString version; // "13 (dira)"
    QString computer;
    QList<User> users;
    // Empty when supported: "system", "encrypted", "lvm", "raid", "filesystem" or "layout".
    QString unsupportedReason;
    bool hasFstab = false;
    QByteArray fstabContent;
    Fstab fstab;
    QList<CrypttabEntry> crypttab;
    QStringList encryptedDevices; // of its folders, other than the root: "/dev/mapper/…"
    QString resume;            // RESUME of initramfs-tools: where hibernation is looked for
    bool hasEfiGrub = false; // the programs that start it in UEFI are installed
    QStringList kernelModules; // versions of the kernel with their modules in the system
    // Of the root itself, with nothing mounted on them: "/boot", "/var" and "/home".
    QStringList emptyFolders;

    QJsonObject toJson(const BlockDevices &devices) const;
};

// Says that it is encrypted while something that it needs is not open.
void checkOpen(InstalledSystem &system, const BlockDevices &devices);

// Empty when the folder does not hold a system.
std::optional<InstalledSystem> identifySystem(const TargetRoot &files, const Volume &root);
}
