#pragma once

#include "targetroot.h"

#include <QStringList>

namespace Resgate
{
// Everything the helper mounts, in a namespace that no other program sees, under
// /run/br-resgate. If the helper dies, the kernel undoes the mounts by itself.
class Workspace
{
public:
    // Once per process, before any thread exists. Refuses a second copy of the helper.
    enum class Preparation { Ready, OtherCopyRunning, Failed };
    static Preparation prepareProcess(QString *detail);
    // Removes what a killed helper may have left. After prepareProcess().
    static void removeLeftovers();
    // Ends the programs that have this folder as their root: they would hold the disk.
    static void endPrograms(const QString &root);

    Workspace() = default;
    ~Workspace();
    Q_DISABLE_COPY_MOVE(Workspace)

    // Mounts for reading (specs.md, seção 5.1). A real partition goes through a
    // read-only loop device, because "ro,noload" is not enough: ext4 still writes
    // to finish deleting files that were open when the computer was switched off.
    // The result is invalid on failure.
    TargetRoot mount(const QString &device, const QString &filesystem);
    // Reads a folder that the session has mounted, without updating access times.
    // On ext4 use a snapshot instead: the kernel records on the disk the first file
    // opened after each mount, even through a read-only view like this one.
    TargetRoot openMounted(const QString &mountPoint);
    // The same, on a folder of an already mounted system.
    bool mountInside(const TargetRoot &root, const QString &folder, const QString &device, const QString &filesystem);

    // A temporary copy-on-write view of the device: writes go to memory, never to
    // the device. Returns its path, or empty on failure.
    // inUse: the session has it mounted. Good enough to read a few files, not to
    // check the file system, because it may change meanwhile.
    QString createSnapshot(const QString &device, qint64 size, bool inUse = false);
    // False when the memory for the writes ran out: nothing read from it is valid.
    static bool isSnapshotValid(const QString &snapshot);

    // A path for a file in memory, removed by clear().
    QString temporaryFile();

    // Mounts the destination of a copy for writing. Never a disk under examination:
    // the caller checks. Returns the folder, or empty on failure. One per workspace.
    QString mountWritable(const QString &device, const QString &filesystem);
    // Waits until everything is on the disk; false if any write failed.
    bool syncWritable() const;
    // Writes everything out and unmounts. False if any of it failed.
    bool finishWritable();

    // Undoes everything. No TargetRoot of this workspace may be alive.
    void clear();

private:
    bool mountOn(const QByteArray &target, const QString &device, const QString &filesystem);

    QStringList m_folders;
    QStringList m_snapshots;
    QStringList m_files;
    QString m_writable;
    QList<std::pair<QString, QByteArray>> m_cacheSettings; // to be restored
};
}
