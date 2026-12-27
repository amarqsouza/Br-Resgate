#pragma once

#include "checks.h"
#include "job.h"
#include "packages.h"

#include <QHash>

// Where space is missing, and what can be deleted without losing anything of the
// person (specs.md, R2). Only reads.
namespace Resgate
{
struct SpacePlace {
    QString folder; // "/", "/boot", "/var", "/boot/efi"…
    qint64 free = 0;     // for everyone
    qint64 reserved = 0; // more, that only the administrator can use, as the repairs do
    qint64 needed = 0;   // with less than this for everyone, updates fail
    bool full = false;

    void read(const struct statvfs &space);
};
QList<SpacePlace> measureSpace(const SystemView &view);

struct SpaceItem {
    QString id; // "packages", "logs", "kernels" or "unfinished"
    QHash<QString, qint64> bytes = {}; // how much it frees, by place
    QStringList files = {};    // to delete
    QStringList packages = {}; // to remove: old kernels
    QStringList kernels = {};  // their versions
    QStringList folders = {};  // of logs
};

struct SpaceSetup {
    QList<SpacePlace> places;
    QList<SpaceItem> items; // only those that help in a place that is full
    // Personal folders and files that take the most, only to be shown. Name inside /home and bytes.
    QList<std::pair<QString, qint64>> largest;

    // What a repair can use of the partition that holds a folder, after deleting some items.
    qint64 freeFor(const QString &folder, const QStringList &selectedItems = {}) const;
    // What stays for everyone in a place.
    qint64 freeAfter(const SpacePlace &place, const QStringList &selectedItems) const;
};
// Everything that could be deleted, wherever it is.
QList<SpaceItem> deletableItems(const SystemView &view, const PackageDatabase &packages);
SpaceSetup examineSpace(const SystemView &view, const PackageDatabase &packages, const JobContext &context);

// Size of the largest file that starts a kernel; 0 without any.
qint64 largestInitramfs(const TargetRoot &files);
// The versions of the kernel in the system, newest first.
QStringList kernelsOf(const TargetRoot &files);
// Of those, the ones without the initramfs that starts them. A kernel without its
// modules does not count: it is a leftover, and nothing can be created for it.
QStringList kernelsWithoutInitramfs(const TargetRoot &files, const QStringList &kernels);
}
