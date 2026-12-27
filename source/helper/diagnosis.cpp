#include "diagnosis.h"

#include <QFile>
#include <QRegularExpression>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
QByteArray readLine(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().simplified() : QByteArray();
}

// Empty when the partition does not exist.
QByteArray stateOf(const QString &path)
{
    const QString folder = "/sys/class/block/"_L1 + path.section(u'/', -1);
    const QByteArray sectorsWritten = readLine(folder + "/stat"_L1).split(' ').value(6);
    // Another number each time that a disk is connected.
    const QByteArray disk = readLine(folder + "/../diskseq"_L1);
    return sectorsWritten.isEmpty() ? QByteArray() : disk + ':' + sectorsWritten;
}

qint64 freeSpace(const TargetRoot &files, const QString &folder)
{
    const std::optional<struct statvfs> space = files.space(folder);
    return space ? qint64(space->f_bavail * space->f_frsize) : 0;
}

bool sameName(const QString &left, const QString &right)
{
    // FAT does not distinguish capital letters.
    return left.compare(right, Qt::CaseInsensitive) == 0;
}

bool isReserved(const QString &folder)
{
    return sameName(folder, u"Microsoft"_s) || sameName(folder, u"BOOT"_s);
}
}

QString BootSetup::folderFor(const EfiChoice &choice) const
{
    // Given to grub-install and to the firmware: only names that nobody misreads.
    static const QRegularExpression safe(u"^[A-Za-z0-9][A-Za-z0-9._ -]{0,40}$"_s);
    const auto isUsable = [](const QString &folder) {
        return safe.match(folder).hasMatch() && !isReserved(folder);
    };
    // The order of preference: the folder the firmware starts now, the usual one, any other of ours.
    QStringList started;
    if (entries) {
        for (const QString &number : entries->order) {
            const EfiEntry *entry = entries->entry(number);
            if (entry && entry->partitionUuid.compare(choice.volume.partitionUuid, Qt::CaseInsensitive) == 0) {
                started.append(entry->loader.section(u'/', 2, 2));
            }
        }
    }
    for (const QString &folder : started) {
        for (const QString &ours : choice.ours) {
            if (sameName(folder, ours) && isUsable(ours)) {
                return ours;
            }
        }
    }
    if (choice.ours.contains(defaultFolder, Qt::CaseInsensitive)) {
        return defaultFolder;
    }
    for (const QString &ours : choice.ours) {
        if (isUsable(ours)) {
            return ours;
        }
    }
    // Erased: the firmware may still know what its name was.
    QStringList lost;
    for (const QString &folder : std::as_const(started)) {
        if (isUsable(folder) && !choice.folders.contains(folder, Qt::CaseInsensitive) && !lost.contains(folder, Qt::CaseInsensitive)) {
            lost.append(folder);
        }
    }
    if (lost.size() == 1 && !sameName(lost.constFirst(), defaultFolder)) {
        return lost.constFirst();
    }
    // In use, and not by this system: another copy of the same distribution.
    return choice.folders.contains(defaultFolder, Qt::CaseInsensitive) ? defaultFolder + u'-' + system : defaultFolder;
}

BootSetup examineBoot(const SystemView &view)
{
    BootSetup setup;
    setup.uefi = view.isUefiSystem();
    setup.uefiSession = view.uefiSession;
    setup.system = view.system.root.uuid.left(8);
    setup.defaultFolder = view.system.id == "bros"_L1 ? u"Br_OS"_s : u"debian"_s;
    setup.entries = view.efiEntries;
    for (const EfiPartition &partition : view.efiPartitions) {
        setup.efiChoices.append({.volume = partition.volume,
                                 .ours = grubFolders(partition, view.bootUuid),
                                 .folders = partition.files.list(u"/EFI"_s),
                                 .free = freeSpace(partition.files, u"/"_s),
                                 .windows = partition.hasWindows()});
    }
    if (const EfiPartition *efi = view.efiPartition()) {
        setup.efiPath = efi->volume.path;
    }
    setup.hasTools = view.files.exists(u"/usr/sbin/grub-install"_s) && view.files.exists(u"/usr/sbin/update-grub"_s)
        && view.files.exists(setup.uefi ? u"/usr/lib/grub/x86_64-efi/modinfo.sh"_s : u"/usr/lib/grub/i386-pc/modinfo.sh"_s);
    const QStringList boot = view.files.list(u"/boot"_s);
    setup.hasKernel = std::any_of(boot.begin(), boot.end(), [](const QString &name) {
        return name.startsWith("vmlinuz-"_L1);
    });
    setup.installed = view.files.exists(setup.uefi ? u"/boot/grub/x86_64-efi/core.efi"_s : u"/boot/grub/i386-pc/core.img"_s);
    if (const Disk *disk = view.devices.disk(view.system.root.disk)) {
        setup.disk = *disk;
    }
    return setup;
}

PackageSetup examinePackages(const SystemView &view, const PackageDatabase &database)
{
    PackageSetup setup;
    setup.hasTools = view.files.exists(u"/usr/bin/dpkg"_s) && view.files.exists(u"/usr/bin/apt-get"_s) && view.files.exists(u"/usr/sbin/update-initramfs"_s);
    setup.incomplete = database.incomplete();
    setup.kernelsWithoutInitramfs = kernelsWithoutInitramfs(view.files, kernelsOf(view.files));
    setup.initramfsSize = largestInitramfs(view.files);
    return setup;
}

QList<Diagnosis::Place> Diagnosis::systemPlaces() const
{
    QList<Place> list = places;
    list.removeIf([](const Place &place) {
        return place.folder == "/home"_L1;
    });
    return list;
}

const Diagnosis::Place *Diagnosis::place(const QString &folder) const
{
    const auto found = std::find_if(places.begin(), places.end(), [&folder](const Place &place) {
        return place.folder == folder;
    });
    return found == places.end() ? nullptr : &*found;
}

QStringList Diagnosis::paths() const
{
    QStringList list;
    for (const Place &place : places) {
        // Open again, an encrypted partition is another device: the one of the disk is the same.
        list.append(place.volume.partition());
    }
    for (const EfiChoice &choice : boot.efiChoices) {
        list.append(choice.volume.path);
    }
    return list;
}

void Diagnosis::recordState()
{
    state.clear();
    const QStringList list = paths();
    for (const QString &path : list) {
        state.insert(path, stateOf(path));
    }
}

bool Diagnosis::isCurrent(const BlockDevices &devices) const
{
    const QList<Volume> volumes = devices.volumes();
    const auto exists = [&volumes](const Volume &known) {
        return std::any_of(volumes.begin(), volumes.end(), [&known](const Volume &volume) {
            return volume.path == known.path && volume.uuid == known.uuid && volume.size == known.size;
        });
    };
    for (const Place &place : places) {
        if (!exists(place.volume)) {
            return false;
        }
    }
    for (const EfiChoice &choice : boot.efiChoices) {
        if (!exists(choice.volume)) {
            return false;
        }
    }
    const QStringList list = paths();
    return !list.isEmpty() && std::all_of(list.begin(), list.end(), [this](const QString &path) {
        const QByteArray now = stateOf(path);
        return !now.isEmpty() && now == state.value(path);
    });
}

QStringList Diagnosis::mounted(const BlockDevices &devices, const QStringList &paths)
{
    QStringList open;
    const QList<Volume> volumes = devices.volumes();
    for (const Volume &volume : volumes) {
        if (paths.contains(volume.path) && volume.isMounted()) {
            open.append(volume.path);
        }
    }
    return open;
}
}
