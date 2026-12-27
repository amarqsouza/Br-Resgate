#include "volumes.h"

#include "filecopy.h"

#include <unistd.h>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
const QString E2fsck = u"/usr/sbin/e2fsck"_s;

// Where a mounted volume can already be read, without mounting it again.
QString readableMountPoint(const Volume &volume)
{
    for (const QString &mountPoint : volume.mountPoints) {
        if (mountPoint.startsWith(u'/')) {
            return mountPoint;
        }
    }
    return {};
}

}

std::optional<BlockDevices> readDevices(const JobContext &context, QString *detail)
{
    const CommandResult lsblk = context.run(u"/usr/bin/lsblk"_s, lsblkArguments());
    if (!lsblk.ok) {
        *detail = lsblk.detail;
        return std::nullopt;
    }
    std::optional<BlockDevices> devices = parseLsblk(lsblk.output);
    if (!devices) {
        *detail = u"lsblk: unexpected output"_s;
    }
    return devices;
}

QStringList readIdentifiers()
{
    QStringList identifiers;
    const CommandResult lsblk = runCommand(u"/usr/bin/lsblk"_s, {u"--nodeps"_s, u"--noheadings"_s, u"--raw"_s, u"--output"_s, u"SERIAL,WWN"_s});
    const QStringList lines = QString::fromUtf8(lsblk.output).split(u'\n', Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QStringList words = line.split(u' ', Qt::SkipEmptyParts);
        for (QString word : words) {
            // --raw writes the spaces inside a serial number as "\x20".
            word.replace("\\x20"_L1, " "_L1);
            identifiers.append(word.trimmed());
        }
    }
    identifiers.removeDuplicates();
    return identifiers;
}

bool isExternalDestination(const BlockDevices &devices, const Volume &volume, const QStringList &usedDisks)
{
    const Disk *disk = devices.disk(volume.disk);
    return disk && disk->removable && !disk->readOnly && !usedDisks.contains(volume.disk) && volume.container.isEmpty() && volume.kind != VolumeKind::Efi
        && FileCopy::isDestination(volume.filesystem);
}

TargetRoot openVolume(Workspace &workspace, const Volume &volume)
{
    const QString mountPoint = readableMountPoint(volume);
    if (volume.kind == VolumeKind::Ext4) {
        const QString snapshot = workspace.createSnapshot(volume.path, volume.size, volume.isMounted());
        if (!snapshot.isEmpty()) {
            // After a sudden power off, recent files are only in the journal.
            runCommand(E2fsck, {u"-E"_s, u"journal_only"_s, u"-p"_s, snapshot}, 10 * 60 * 1000);
            TargetRoot files = workspace.mount(snapshot, volume.filesystem);
            if (files.isValid()) {
                return files;
            }
        }
    }
    return mountPoint.isEmpty() ? workspace.mount(volume.path, volume.filesystem) : workspace.openMounted(mountPoint);
}

std::optional<InstalledSystem> identify(const Volume &volume)
{
    // Before the files, so that it is undone after they are closed.
    Workspace workspace;
    const TargetRoot files = openVolume(workspace, volume);
    if (!files.isValid()) {
        return std::nullopt;
    }
    if (std::optional<InstalledSystem> system = identifySystem(files, volume)) {
        return system;
    }
    if (volume.kind == VolumeKind::Btrfs) {
        // The system is in a subvolume; it is not supported yet, only recognized.
        for (const QString &subvolume : {u"/@"_s, u"/@rootfs"_s}) {
            const int fd = files.openFolder(subvolume);
            if (fd < 0) {
                continue;
            }
            const TargetRoot inner(u"/proc/self/fd/%1"_s.arg(fd));
            ::close(fd);
            if (std::optional<InstalledSystem> system = identifySystem(inner, volume)) {
                return system;
            }
        }
    }
    return std::nullopt;
}
}
