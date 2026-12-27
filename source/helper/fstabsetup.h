#pragma once

#include "installedsystem.h"

#include <functional>

// What is wrong with the list of disks of the system, and which partitions may be
// the ones it looks for (specs.md, R3). Nothing here writes, and nothing is guessed:
// a partition is only certain when its contents say that it belongs to this system.
namespace Resgate
{
struct FstabCandidate {
    Volume volume;
    QStringList contents; // some names in it, for the person to recognize it
    bool matches = false; // its contents belong to this system
};

struct FstabDefect {
    enum Solution {
        Certain,  // one partition, without doubt: the first candidate
        Choose,   // the person has to say which one
        Optional, // a data disk that is not here: the system must not wait for it
        NotFound, // the system needs it, and nothing like it was found
    };

    int line = 0; // 0: the line itself is missing
    QString device; // as it is written
    QString mountPoint;
    QString type;
    Solution solution = NotFound;
    QList<FstabCandidate> candidates;

    // Names it in the requests of the interface.
    QString id() const
    {
        return line > 0 ? QString::number(line) : mountPoint;
    }
    bool isSwap() const
    {
        return type == QLatin1StringView("swap");
    }
};

struct FstabSetup {
    QList<FstabDefect> defects;
    bool obsoleteResume = false;
    QByteArray content; // of the file, as it is

    // The partition that certainly belongs to this folder, if fstab does not say it.
    std::optional<Volume> assumed(const QString &folder) const;
    // The first defect of a folder, or null.
    const FstabDefect *at(const QString &folder) const;
};

// This entry looks for a local disk that does not exist or, for the root, that is another one.
bool isMissing(const FstabEntry &entry, const InstalledSystem &system, const BlockDevices &devices);
// RESUME names a partition that does not exist.
bool isResumeObsolete(const InstalledSystem &system, const BlockDevices &devices);
// Folders of the system itself that fstab puts in their own ext4 partitions, outer ones first.
QStringList separateFolders(const Fstab &fstab);

// Opens a partition for reading; the result is invalid when it cannot be read.
using VolumeOpener = std::function<TargetRoot(const Volume &)>;
FstabSetup examineFstab(const BlockDevices &devices, const InstalledSystem &system, const VolumeOpener &open);
}
