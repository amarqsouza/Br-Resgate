#include "operations.h"

#include "backupset.h"
#include "blockdevices.h"
#include "checks.h"
#include "installedsystem.h"
#include "protocol.h"
#include "repairs.h"
#include "unlockeddisks.h"
#include "volumes.h"
#include "workspace.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
constexpr int HoursMs = 60 * 60 * 1000;
const QString E2fsck = u"/usr/sbin/e2fsck"_s;
const QString Cryptsetup = u"/usr/sbin/cryptsetup"_s;

bool isUefiSession()
{
    return QFileInfo::exists(u"/sys/firmware/efi"_s);
}

// A partition whose contents cannot be seen: shown as a system that is not supported yet.
QString closedReason(VolumeKind kind)
{
    switch (kind) {
    case VolumeKind::Luks:
        return u"encrypted"_s;
    case VolumeKind::Lvm:
        return u"lvm"_s;
    case VolumeKind::Raid:
        return u"raid"_s;
    default:
        return {};
    }
}

FilesystemState checkFilesystem(const QString &snapshot, const JobContext &context)
{
    // The same that happens in a normal start: replays the journal and removes
    // files that were already deleted. Without it, a computer that was just
    // switched off would seem damaged.
    const CommandResult start = context.run(E2fsck, {u"-p"_s, snapshot}, 6 * HoursMs);
    if (!start.finished || start.exitCode >= 8) {
        return FilesystemState::NotChecked;
    }
    if (start.exitCode >= 4) {
        return FilesystemState::NeedsAttention;
    }
    const CommandResult full = context.run(E2fsck, {u"-f"_s, u"-n"_s, snapshot}, 6 * HoursMs);
    if (!full.finished || full.exitCode >= 8) {
        return FilesystemState::NotChecked;
    }
    if (full.exitCode < 4) {
        return FilesystemState::Good;
    }
    // Would the safe mode of repair R1 be enough?
    const CommandResult repair = context.run(E2fsck, {u"-f"_s, u"-p"_s, snapshot}, 6 * HoursMs);
    if (!repair.finished || repair.exitCode >= 8) {
        return FilesystemState::NotChecked;
    }
    return repair.exitCode >= 4 ? FilesystemState::NeedsAttention : FilesystemState::Fixable;
}

Check filesystemCheck(const QList<Diagnosis::Place> &places)
{
    QJsonArray fixable;
    QJsonArray attention;
    bool notChecked = false;
    for (const Diagnosis::Place &place : places) {
        switch (place.state) {
        case FilesystemState::Good:
            break;
        case FilesystemState::Fixable:
            fixable.append(place.folder);
            break;
        case FilesystemState::NeedsAttention:
            attention.append(place.folder);
            break;
        case FilesystemState::NotChecked:
            notChecked = true;
            break;
        }
    }
    if (!attention.isEmpty()) {
        return {u"D3"_s, Check::Problem, u"needsAttention"_s, {{u"folders"_s, attention}}};
    }
    if (!fixable.isEmpty()) {
        return {u"D3"_s, Check::Problem, u"fixable"_s, {{u"folders"_s, fixable}}};
    }
    if (notChecked) {
        return {u"D3"_s, Check::Unknown, u"notChecked"_s, {}};
    }
    return {u"D3"_s, Check::Ok, u"ok"_s, {}};
}

QByteArray readFirstSector(const QString &disk)
{
    QFile file(disk);
    return file.open(QIODevice::ReadOnly | QIODevice::Unbuffered) ? file.read(512) : QByteArray();
}

KeyState tryKey(const Volume &partition, const QByteArray &key)
{
    const CommandResult result = runWithSecret(Cryptsetup, {u"open"_s, u"--test-passphrase"_s, u"--type"_s, u"luks"_s, u"--key-file"_s, u"-"_s, partition.path}, 10 * 60 * 1000, key);
    return result.ok ? KeyState::Works : result.finished && result.exitCode == 2 ? KeyState::Refused : KeyState::Unknown;
}

// Reads only: the partitions are closed to writing by the kernel.
EncryptionReader encryptionReader(const UnlockedDisks &disks, const TargetRoot &files, const JobContext &context)
{
    return {.header = [&context](const Volume &partition) {
                return parseLuksDump(context.run(Cryptsetup, {u"luksDump"_s, partition.path}).output);
            },
            .tryKey = tryKey,
            .password = [&disks](const Volume &partition) {
                const UnlockedDisks::Disk *disk = disks.find(partition.path);
                return disk && disk->isPassword ? std::pair(disk->slot, disk->portable) : std::pair(-1, true);
            },
            .initramfs = [&files, &context](const QString &path) -> std::optional<InitramfsContents> {
                const CommandResult list = context.run(u"/usr/bin/lsinitramfs"_s, {u"-l"_s, files.realPath(path)}, 5 * 60 * 1000);
                return list.ok ? std::optional(parseInitramfsList(list.output)) : std::nullopt;
            }};
}

JobResult cancelled()
{
    return JobResult::failure(Protocol::Error::Cancelled);
}
}

JobResult scan(const JobContext &context)
{
    QString detail;
    const std::optional<BlockDevices> devices = readDevices(context, &detail);
    if (!devices) {
        return JobResult::failure(Protocol::Error::ToolFailed, detail);
    }
    QList<InstalledSystem> systems;
    QStringList usedByCrypttab;
    {
        const QList<Volume> volumes = devices->volumes();
        for (const Volume &volume : volumes) {
            if (context.isCancelled()) {
                return cancelled();
            }
            if (volume.kind != VolumeKind::Ext4 && volume.kind != VolumeKind::Btrfs && volume.kind != VolumeKind::Xfs) {
                continue;
            }
            if (std::optional<InstalledSystem> system = identify(volume)) {
                checkOpen(*system, *devices);
                for (const CrypttabEntry &entry : std::as_const(system->crypttab)) {
                    const QList<Volume> found = devices->find(entry.device, volume.disk);
                    for (const Volume &encrypted : found) {
                        usedByCrypttab.append(encrypted.path);
                    }
                }
                systems.append(*system);
            }
        }
        // Encrypted partitions that no system found claims, such as swap, may hold a system.
        for (const Volume &volume : volumes) {
            const QString reason = closedReason(volume.kind);
            if (!reason.isEmpty() && volume.opened.isEmpty() && !usedByCrypttab.contains(volume.path)) {
                InstalledSystem closed;
                closed.root = volume;
                closed.unsupportedReason = reason;
                systems.append(closed);
            }
        }
    }
    QJsonArray array;
    for (const InstalledSystem &system : std::as_const(systems)) {
        array.append(system.toJson(*devices));
    }
    QJsonObject data = devices->toJson();
    data.insert(u"systems"_s, array);
    data.insert(u"firmware"_s, isUefiSession() ? u"uefi"_s : u"bios"_s);
    return JobResult::success(data);
}

JobResult diagnose(const QJsonObject &data, const JobContext &context, const UnlockedDisks &disks, std::optional<Diagnosis> &diagnosis)
{
    diagnosis.reset();
    context.progress(u"disk"_s);
    QString detail;
    const std::optional<BlockDevices> devices = readDevices(context, &detail);
    if (!devices) {
        return JobResult::failure(Protocol::Error::ToolFailed, detail);
    }

    // Never trusts the request: the device must be one that the helper itself finds now.
    const QString path = data.value("device"_L1).toString();
    std::optional<InstalledSystem> system;
    const QList<Volume> volumes = devices->volumes();
    for (const Volume &volume : volumes) {
        if (!path.isEmpty() && volume.path == path && volume.uuid == data.value("uuid"_L1).toString()) {
            system = identify(volume);
        }
    }
    if (!system) {
        return JobResult::failure(Protocol::Error::NotFound);
    }
    checkOpen(*system, *devices);
    if (!system->unsupportedReason.isEmpty()) {
        return JobResult::failure(Protocol::Error::Unsupported, system->unsupportedReason);
    }

    // The partitions of the system. Those that fstab does not find, but that surely
    // belong to it, count as they will be after repair R3.
    Diagnosis found{.system = *system, .places = {}, .missingFolders = {}, .checks = {}, .boot = {}, .fstab = {}, .space = {}, .packages = {}, .encryption = {}, .packagesToInstall = {}, .hibernated = {}, .hasPasswordTools = false, .state = {}};
    {
        Workspace candidates;
        found.fstab = examineFstab(*devices, *system, [&candidates](const Volume &volume) {
            return openVolume(candidates, volume);
        });
    }
    found.places.append({.folder = u"/"_s, .volume = system->root});
    QStringList folders = separateFolders(system->fstab);
    for (const FstabDefect &defect : std::as_const(found.fstab.defects)) {
        if (defect.line == 0 && defect.type == "ext4"_L1 && defect.mountPoint != "/"_L1) {
            folders.append(defect.mountPoint);
        }
    }
    folders.sort();
    for (const QString &folder : std::as_const(folders)) {
        const FstabEntry *entry = system->fstab.at(folder);
        const QList<Volume> volumesOfEntry = entry ? devices->find(entry->device, system->root.disk) : QList<Volume>();
        const std::optional<Volume> assumed = found.fstab.assumed(folder);
        if (volumesOfEntry.size() == 1 && volumesOfEntry.constFirst().kind == VolumeKind::Ext4) {
            found.places.append({.folder = folder, .volume = volumesOfEntry.constFirst()});
        } else if (assumed) {
            found.places.append({.folder = folder, .volume = *assumed, .assumed = true});
        } else {
            found.missingFolders.append(folder);
        }
    }
    QList<Volume> efiVolumes;
    QJsonArray mounted;
    for (const Diagnosis::Place &place : std::as_const(found.places)) {
        if (place.volume.isMounted()) {
            mounted.append(place.volume.path);
        }
    }
    for (const Volume &volume : volumes) {
        if (volume.kind == VolumeKind::Efi) {
            efiVolumes.append(volume);
            if (volume.isMounted()) {
                mounted.append(volume.path);
            }
        }
    }
    if (!mounted.isEmpty()) {
        return JobResult::failure(Protocol::Error::Mounted, {}, {{u"devices"_s, mounted}});
    }

    QStringList physicalDisks;
    for (const Diagnosis::Place &place : std::as_const(found.places)) {
        if (!physicalDisks.contains(place.volume.disk)) {
            physicalDisks.append(place.volume.disk);
        }
    }
    QList<DiskHealth> health;
    for (const QString &disk : std::as_const(physicalDisks)) {
        // The exit code is a set of flags about the disk: the JSON says what matters.
        health.append(parseSmart(context.run(u"/usr/sbin/smartctl"_s, {u"-H"_s, u"-A"_s, u"-j"_s, disk}).output));
    }
    QList<Check> checks{checkDisk(health)};

    QJsonObject undo;
    Workspace workspace;
    {
        context.progress(u"filesystem"_s);
        QStringList sources; // of each place: its snapshot or, without one, the partition itself
        for (Diagnosis::Place &place : found.places) {
            const QString snapshot = workspace.createSnapshot(place.volume.path, place.volume.size);
            sources.append(place.volume.path);
            if (!snapshot.isEmpty()) {
                place.state = checkFilesystem(snapshot, context);
                if (Workspace::isSnapshotValid(snapshot)) {
                    // What a normal start would see, with the journal already replayed.
                    sources.last() = snapshot;
                } else {
                    place.state = FilesystemState::NotChecked;
                }
            }
            if (context.isCancelled()) {
                return cancelled();
            }
        }

        context.progress(u"files"_s);
        const TargetRoot files = workspace.mount(sources.constFirst(), u"ext4"_s);
        QStringList mountedFolders;
        QString bootUuid = system->root.uuid;
        for (qsizetype index = 1; index < found.places.size(); ++index) {
            const Diagnosis::Place &place = found.places.at(index);
            if (files.isValid() && workspace.mountInside(files, place.folder, sources.at(index), u"ext4"_s)) {
                mountedFolders.append(place.folder);
                if (place.folder == "/boot"_L1) {
                    bootUuid = place.volume.uuid;
                }
            } else {
                found.missingFolders.append(place.folder);
            }
        }
        std::vector<EfiPartition> efiPartitions;
        for (const Volume &volume : std::as_const(efiVolumes)) {
            TargetRoot efiFiles = workspace.mount(volume.path, u"vfat"_s);
            if (efiFiles.isValid()) {
                efiPartitions.push_back({volume, std::move(efiFiles)});
            }
        }
        std::optional<EfiBootEntries> efiEntries;
        if (isUefiSession()) {
            const CommandResult efibootmgr = context.run(u"/usr/bin/efibootmgr"_s, {u"-v"_s});
            if (efibootmgr.ok) {
                efiEntries = parseEfibootmgr(efibootmgr.output);
            }
        }

        if (files.isValid()) {
            const SystemView view{.devices = *devices,
                                  .system = *system,
                                  .files = files,
                                  .missingFolders = found.missingFolders,
                                  .separateFolders = mountedFolders,
                                  .bootUuid = bootUuid,
                                  .uefiSession = isUefiSession(),
                                  .efiEntries = efiEntries,
                                  .firstSector = readFirstSector(system->root.disk),
                                  .efiPartitions = efiPartitions,
                                  .assumedEfi = found.fstab.assumed(u"/boot/efi"_s).value_or(Volume()).path};
            const PackageDatabase database = parsePackages(files.read(u"/var/lib/dpkg/status"_s).value_or(QByteArray()));
            found.boot = examineBoot(view);
            found.space = examineSpace(view, database, context);
            found.packages = examinePackages(view, database);
            found.hibernated = findHibernated(view);
            const EncryptionReader reader = encryptionReader(disks, files, context);
            found.encryption = examineEncryption(view, database, reader);
            found.hasPasswordTools = files.exists(u"/usr/sbin/chpasswd"_s);
            undo = BackupSet::latest(files);
            checks.append(checkHibernation(view));
            checks.append(filesystemCheck(found.places));
            checks.append(checkSpace(view));
            checks.append(checkFstab(view));
            checks.append(checkPackages(view));
            checks.append(checkKernels(view));
            checks.append(checkGrub(view));
            if (const std::optional<Check> check = checkEfiEntry(view)) {
                checks.append(*check);
            }
            if (const std::optional<Check> check = checkWindows(view)) {
                checks.append(*check);
            }
            const EncryptedVolume *encryptedRoot = found.encryption.root();
            checks.append(checkEncryption(found.encryption, !encryptedRoot || reader.password(encryptedRoot->part.partition).second));
        } else {
            checks.append(filesystemCheck(found.places));
            for (const QString &id : {u"D2"_s, u"D4"_s, u"D5"_s, u"D6"_s, u"D7"_s, u"D8"_s}) {
                checks.append(Check{id, Check::Unknown, u"notMounted"_s, {}});
            }
        }
    }
    workspace.clear();
    if (context.isCancelled()) {
        return cancelled();
    }

    QJsonArray array;
    bool hibernated = false;
    for (const Check &check : std::as_const(checks)) {
        QJsonObject item = check.toJson();
        if (const QString repair = Repairs::repairFor(check, found); !repair.isEmpty()) {
            item.insert(u"repair"_s, repair);
        }
        if (const QString repair = Repairs::advancedRepairFor(check); !repair.isEmpty()) {
            item.insert(u"advancedRepair"_s, repair);
        }
        array.append(item);
        hibernated |= check.id == "D2"_L1 && check.status == Check::Problem;
    }
    for (const Check &check : std::as_const(checks)) {
        found.checks.insert(check.id, check);
    }
    found.recordState();
    diagnosis = found;
    return JobResult::success({{u"system"_s, system->toJson(*devices)},
                               {u"checks"_s, array},
                               {u"repairsBlocked"_s, hibernated},
                               {u"recommended"_s, hibernated ? QJsonArray() : QJsonArray::fromStringList(Repairs::recommended(found))},
                               {u"undo"_s, undo}});
}
}
