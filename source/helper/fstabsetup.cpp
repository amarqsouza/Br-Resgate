#include "fstabsetup.h"

#include "bootfiles.h"
#include "packages.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
constexpr qint64 MiB = 1024 * 1024;

QStringList kernelsIn(const QStringList &names)
{
    QStringList versions;
    for (const QString &name : names) {
        if (name.startsWith("vmlinuz-"_L1)) {
            versions.append(name.sliced(8));
        }
    }
    return versions;
}

bool isAnyOf(const QStringList &names, const QStringList &others)
{
    return std::any_of(names.begin(), names.end(), [&others](const QString &name) {
        return others.contains(name);
    });
}

// Names to show. Nothing hidden: they say little to the person.
QStringList visibleNames(QStringList names)
{
    names.removeIf([](const QString &name) {
        return name.startsWith(u'.') || name == "lost+found"_L1;
    });
    return names.first(qMin<qsizetype>(names.size(), 6));
}

// Whether a partition may be the one of a folder of this system: empty when it cannot.
std::optional<FstabCandidate> examineCandidate(const QString &folder, const Volume &volume, const TargetRoot &files, const InstalledSystem &system)
{
    const QStringList names = files.list(u"/"_s);
    FstabCandidate candidate{volume, visibleNames(names), false};
    if (files.exists(u"/etc/os-release"_s) || files.exists(u"/usr/lib/os-release"_s)) {
        return std::nullopt; // the root of a system
    }
    if (folder == "/boot"_L1) {
        const QStringList kernels = kernelsIn(names);
        if (kernels.isEmpty() && !names.contains("grub"_L1)) {
            return std::nullopt;
        }
        candidate.matches = isAnyOf(kernels, system.kernelModules)
            || files.read(u"/grub/grub.cfg"_s, 4 * MiB).value_or(QByteArray()).contains(system.root.uuid.toUtf8());
        return candidate;
    }
    if (folder == "/var"_L1) {
        const std::optional<QByteArray> status = files.read(u"/lib/dpkg/status"_s);
        if (!status) {
            return std::nullopt;
        }
        // The programs that it lists are the ones of this root.
        const PackageDatabase database = parsePackages(*status);
        candidate.matches = std::any_of(system.kernelModules.begin(), system.kernelModules.end(), [&database](const QString &version) {
            return database.find("linux-image-"_L1 + version) != nullptr;
        });
        return candidate;
    }
    if (candidate.contents.isEmpty() || names.contains("grub"_L1) || !kernelsIn(names).isEmpty() || files.exists(u"/lib/dpkg"_s)) {
        return std::nullopt; // empty, or a /boot or /var
    }
    candidate.matches = std::any_of(system.users.begin(), system.users.end(), [&files](const User &user) {
        if (!user.home.startsWith("/home/"_L1)) {
            return false;
        }
        const std::optional<struct stat> info = files.info(user.home.sliced(5));
        return info && S_ISDIR(info->st_mode) && info->st_uid == user.id;
    });
    return candidate;
}

// The EFI partition: certain with the startup files of this system, or alone on its disk.
FstabDefect findEfi(const QList<Volume> &volumes, const InstalledSystem &system, const QString &bootUuid, const VolumeOpener &open)
{
    FstabDefect defect;
    int matches = 0;
    int onDisk = 0;
    for (const Volume &volume : volumes) {
        if (volume.kind != VolumeKind::Efi) {
            continue;
        }
        const TargetRoot files = open(volume);
        const QStringList folders = files.list(u"/EFI"_s);
        FstabCandidate candidate{volume, visibleNames(folders), false};
        candidate.matches = std::any_of(folders.begin(), folders.end(), [&](const QString &folder) {
            return parseGrubConfig(files.read("/EFI/"_L1 + folder + "/grub.cfg"_L1, MiB).value_or(QByteArray())).uuids.contains(bootUuid);
        });
        matches += candidate.matches;
        const bool sameDisk = volume.disk == system.root.disk;
        onDisk += sameDisk;
        // The most probable first.
        if (candidate.matches || (sameDisk && matches == 0)) {
            defect.candidates.prepend(candidate);
        } else {
            defect.candidates.append(candidate);
        }
    }
    defect.solution = defect.candidates.isEmpty()                                              ? FstabDefect::NotFound
        : matches == 1 || (matches == 0 && onDisk == 1) || defect.candidates.size() == 1 ? FstabDefect::Certain
                                                                                               : FstabDefect::Choose;
    return defect;
}
}

std::optional<Volume> FstabSetup::assumed(const QString &folder) const
{
    const FstabDefect *defect = at(folder);
    return defect && defect->solution == FstabDefect::Certain ? std::optional(defect->candidates.constFirst().volume) : std::nullopt;
}

const FstabDefect *FstabSetup::at(const QString &folder) const
{
    const auto found = std::find_if(defects.begin(), defects.end(), [&folder](const FstabDefect &defect) {
        return defect.mountPoint == folder;
    });
    return found == defects.end() ? nullptr : &*found;
}

bool isMissing(const FstabEntry &entry, const InstalledSystem &system, const BlockDevices &devices)
{
    // /dev/mapper: created from crypttab when the system starts.
    if (!entry.isBlockDevice() || entry.isOptional() || entry.device.startsWith("/dev/mapper/"_L1)) {
        return false;
    }
    const QList<Volume> found = devices.find(entry.device, system.root.disk);
    if (found.isEmpty()) {
        return true;
    }
    // Points to another partition. Names such as /dev/sda2 may differ in the live session.
    return &entry == system.fstab.at(u"/"_s) && found.size() == 1 && found.constFirst().path != system.root.path && !entry.device.startsWith("/dev/sd"_L1)
        && !entry.device.startsWith("/dev/nvme"_L1) && !entry.device.startsWith("/dev/vd"_L1);
}

bool isResumeObsolete(const InstalledSystem &system, const BlockDevices &devices)
{
    return system.resume.startsWith("UUID="_L1) && devices.find(system.resume).isEmpty();
}

QStringList separateFolders(const Fstab &fstab)
{
    QStringList folders;
    for (const FstabEntry &entry : fstab.entries) {
        const QString &folder = entry.mountPoint;
        const bool ofTheSystem = folder == "/boot"_L1 || folder == "/home"_L1 || folder == "/var"_L1 || folder == "/opt"_L1 || folder == "/usr/local"_L1
            || folder.startsWith("/var/"_L1);
        if (ofTheSystem && entry.isBlockDevice() && (entry.type == "ext4"_L1 || entry.type == "auto"_L1) && !folders.contains(folder)) {
            folders.append(folder);
        }
    }
    // "/var" before "/var/log".
    folders.sort();
    return folders;
}

FstabSetup examineFstab(const BlockDevices &devices, const InstalledSystem &system, const VolumeOpener &open)
{
    FstabSetup setup;
    // What the lines that are right already use is not a candidate for the others.
    QStringList claimed{system.root.path};
    for (const FstabEntry &entry : system.fstab.entries) {
        if (isMissing(entry, system, devices)) {
            setup.defects.append({.line = entry.line, .device = entry.device, .mountPoint = entry.mountPoint, .type = entry.type, .solution = FstabDefect::NotFound, .candidates = {}});
        } else {
            const QList<Volume> found = devices.find(entry.device, system.root.disk);
            for (const Volume &volume : found) {
                claimed.append(volume.path);
            }
        }
    }
    const auto addLine = [&setup](const QString &mountPoint, const QString &type) {
        setup.defects.append({.line = 0, .device = {}, .mountPoint = mountPoint, .type = type, .solution = FstabDefect::NotFound, .candidates = {}});
    };
    if (!system.fstab.at(u"/"_s)) {
        addLine(u"/"_s, u"ext4"_s);
        if (system.fstab.entries.isEmpty()) {
            // Without the list, what is known about the system says what was in it.
            for (const QString &folder : system.emptyFolders) {
                addLine(folder, u"ext4"_s);
            }
            addLine(u"/boot/efi"_s, u"vfat"_s);
            addLine(u"none"_s, u"swap"_s);
        }
    }
    setup.obsoleteResume = isResumeObsolete(system, devices);
    setup.content = system.fstabContent;
    if (setup.defects.isEmpty()) {
        return setup;
    }

    const auto isSearched = [&setup](const QString &folder) {
        return setup.at(folder) != nullptr;
    };
    // A copy of the whole disk may be connected. The same identification in both would
    // lead to the same line, and the one next to the system is the one that it will find.
    QList<Volume> volumes = devices.volumes();
    std::stable_partition(volumes.begin(), volumes.end(), [&system](const Volume &volume) {
        return volume.disk == system.root.disk;
    });
    QStringList identifications;
    volumes.removeIf([&identifications](const Volume &volume) {
        const bool repeated = !volume.uuid.isEmpty() && identifications.contains(volume.uuid);
        identifications.append(volume.uuid);
        return repeated;
    });
    QHash<QString, QList<FstabCandidate>> found;
    if (isSearched(u"/boot"_s) || isSearched(u"/var"_s) || isSearched(u"/home"_s)) {
        for (const Volume &volume : volumes) {
            if (volume.kind != VolumeKind::Ext4 || claimed.contains(volume.path)) {
                continue;
            }
            const TargetRoot files = open(volume);
            for (const QString &folder : {u"/boot"_s, u"/var"_s, u"/home"_s}) {
                if (files.isValid() && isSearched(folder)) {
                    if (const std::optional<FstabCandidate> candidate = examineCandidate(folder, volume, files, system)) {
                        found[folder].append(*candidate);
                    }
                }
            }
        }
    }

    QString bootUuid = system.root.uuid;
    if (const FstabEntry *entry = system.fstab.at(u"/boot"_s)) {
        const QList<Volume> boot = devices.find(entry->device, system.root.disk);
        bootUuid = boot.size() == 1 ? boot.constFirst().uuid : bootUuid;
    }
    for (FstabDefect &defect : setup.defects) {
        if (defect.mountPoint == "/"_L1) {
            // The partition under examination: there is nothing to look for.
            defect.candidates = {{system.root, {}, true}};
            defect.solution = FstabDefect::Certain;
        } else if (defect.isSwap()) {
            // Swap has no contents to recognize; each disk usually has its own.
            for (const Volume &volume : volumes) {
                if (volume.kind == VolumeKind::Swap && volume.disk == system.root.disk && !claimed.contains(volume.path)) {
                    defect.candidates.append({volume, {}, false});
                }
            }
            defect.solution = defect.candidates.size() == 1 ? FstabDefect::Certain : defect.candidates.isEmpty() ? FstabDefect::Optional : FstabDefect::Choose;
            if (defect.solution == FstabDefect::Certain) {
                claimed.append(defect.candidates.constFirst().volume.path);
            }
        } else if (defect.mountPoint == "/boot"_L1 || defect.mountPoint == "/var"_L1 || defect.mountPoint == "/home"_L1) {
            QList<FstabCandidate> &candidates = found[defect.mountPoint];
            // A copy on an external disk does not make the internal one doubtful.
            const auto isInternalMatch = [&devices](const FstabCandidate &candidate) {
                const Disk *disk = devices.disk(candidate.volume.disk);
                return candidate.matches && disk && !disk->removable;
            };
            std::stable_partition(candidates.begin(), candidates.end(), isInternalMatch);
            const auto matches = std::count_if(candidates.begin(), candidates.end(), isInternalMatch);
            defect.candidates = candidates;
            defect.solution = matches == 1 ? FstabDefect::Certain : candidates.isEmpty() ? FstabDefect::NotFound : FstabDefect::Choose;
            if (defect.solution == FstabDefect::Certain && defect.mountPoint == "/boot"_L1) {
                bootUuid = candidates.constFirst().volume.uuid;
            }
        } else if (defect.mountPoint != "/boot/efi"_L1) {
            defect.solution = FstabDefect::Optional;
        }
    }
    for (FstabDefect &defect : setup.defects) {
        if (defect.mountPoint == "/boot/efi"_L1) {
            const FstabDefect efi = findEfi(volumes, system, bootUuid, open);
            defect.candidates = efi.candidates;
            defect.solution = efi.solution;
        }
    }
    // Lines that nobody wrote: the folder may be empty for another reason, and the
    // system works without swap. Only what surely belongs to it is worth a line.
    setup.defects.removeIf([&system](const FstabDefect &defect) {
        if (defect.line > 0 || defect.mountPoint == "/"_L1) {
            return false;
        }
        const bool belongs = defect.isSwap() || (defect.mountPoint == "/boot/efi"_L1 && system.hasEfiGrub);
        return defect.solution != FstabDefect::Certain || !(belongs || defect.candidates.constFirst().matches);
    });
    return setup;
}
}
