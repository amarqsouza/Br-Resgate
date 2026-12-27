#include "checks.h"

#include "fstabsetup.h"
#include "packages.h"
#include "spacesetup.h"

#include <QJsonArray>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
constexpr quint64 MiB = 1024 * 1024;

QString lastPart(const QString &path)
{
    return path.section(u'/', -1);
}

QStringList swapFiles(const SystemView &view)
{
    QStringList files{u"/swapfile"_s, u"/swap.img"_s, u"/swap/swapfile"_s};
    for (const FstabEntry &entry : view.system.fstab.entries) {
        if (entry.isSwap() && entry.device.startsWith(u'/') && !entry.device.startsWith("/dev/"_L1)) {
            files.append(entry.device);
        }
    }
    const QString units = u"/etc/systemd/system/"_s;
    const QStringList names = view.files.list(units);
    for (const QString &name : names) {
        if (name.endsWith(".swap"_L1)) {
            const QString device = swapUnitDevice(view.files.read(units + name, 65536).value_or(QByteArray()));
            if (device.startsWith(u'/') && !device.startsWith("/dev/"_L1)) {
                files.append(device);
            }
        }
    }
    files.removeDuplicates();
    return files;
}
}

QStringList grubFolders(const EfiPartition &partition, const QString &bootUuid)
{
    QStringList folders;
    const QStringList names = partition.files.list(u"/EFI"_s);
    for (const QString &name : names) {
        if (name.compare("Microsoft"_L1, Qt::CaseInsensitive) == 0 || name.compare("BOOT"_L1, Qt::CaseInsensitive) == 0) {
            continue;
        }
        const QString folder = "/EFI/"_L1 + name;
        if (partition.files.fileSize(folder + "/grubx64.efi"_L1) <= 0 && partition.files.fileSize(folder + "/shimx64.efi"_L1) <= 0) {
            continue;
        }
        // The signed GRUB finds its system through this file.
        const QStringList uuids = parseGrubConfig(partition.files.read(folder + "/grub.cfg"_L1, MiB).value_or(QByteArray())).uuids;
        if (uuids.isEmpty() || uuids.contains(bootUuid)) {
            folders.append(name);
        }
    }
    return folders;
}

QJsonObject Check::toJson() const
{
    static constexpr QLatin1StringView Names[] = {"ok"_L1, "problem"_L1, "unknown"_L1};
    return {{u"id"_s, id}, {u"status"_s, QString(Names[status])}, {u"code"_s, code}, {u"data"_s, data}};
}

bool EfiPartition::hasWindows() const
{
    return files.fileSize(u"/EFI/Microsoft/Boot/bootmgfw.efi"_s) > 0;
}

bool SystemView::isUefiSystem() const
{
    return system.fstab.at(u"/boot/efi"_s) || files.exists(u"/boot/grub/x86_64-efi"_s);
}

const EfiPartition *SystemView::efiPartition() const
{
    const auto partition = [this](const QString &path) -> const EfiPartition * {
        const auto found = std::find_if(efiPartitions.begin(), efiPartitions.end(), [&path](const EfiPartition &candidate) {
            return candidate.volume.path == path;
        });
        return found == efiPartitions.end() ? nullptr : &*found;
    };
    if (!assumedEfi.isEmpty()) {
        return partition(assumedEfi);
    }
    if (const FstabEntry *entry = system.fstab.at(u"/boot/efi"_s)) {
        const QList<Volume> volumes = devices.find(entry->device, system.root.disk);
        if (volumes.size() == 1) {
            return partition(volumes.constFirst().path);
        }
    }
    const EfiPartition *only = nullptr;
    for (const EfiPartition &candidate : efiPartitions) {
        if (candidate.volume.disk == system.root.disk) {
            if (only) {
                return nullptr;
            }
            only = &candidate;
        }
    }
    return only;
}

Check checkDisk(const QList<DiskHealth> &disks)
{
    if (disks.contains(DiskHealth::Failing)) {
        return {u"D1"_s, Check::Problem, u"failing"_s, {}};
    }
    if (disks.contains(DiskHealth::Worn)) {
        return {u"D1"_s, Check::Problem, u"worn"_s, {}};
    }
    if (disks.isEmpty() || disks.contains(DiskHealth::Unavailable)) {
        return {u"D1"_s, Check::Unknown, u"unavailable"_s, {}};
    }
    return {u"D1"_s, Check::Ok, u"ok"_s, {}};
}

HibernatedSwap findHibernated(const SystemView &view)
{
    HibernatedSwap found;
    // Every swap partition of the disk, and those of fstab on other disks.
    QList<Volume> partitions;
    const QList<Volume> volumes = view.devices.volumes();
    for (const Volume &volume : volumes) {
        if (volume.disk == view.system.root.disk) {
            partitions.append(volume);
        }
    }
    for (const FstabEntry &entry : view.system.fstab.entries) {
        if (entry.isSwap()) {
            partitions.append(view.devices.find(entry.device, view.system.root.disk));
        }
    }
    QStringList paths;
    for (const Volume &volume : std::as_const(partitions)) {
        if (volume.kind == VolumeKind::Hibernated && !paths.contains(volume.path)) {
            paths.append(volume.path);
            found.partitions.append(volume);
        }
    }
    const QStringList files = swapFiles(view);
    for (const QString &file : files) {
        if (isHibernationSignature(view.files.readStart(file, 4096).value_or(QByteArray()))) {
            found.files.append(file);
        }
    }
    return found;
}

Check checkHibernation(const SystemView &view)
{
    const HibernatedSwap found = findHibernated(view);
    if (!found.partitions.isEmpty() || !found.files.isEmpty()) {
        return {u"D2"_s, Check::Problem, u"hibernated"_s, {}};
    }
    const bool encrypted = std::any_of(view.system.fstab.entries.begin(), view.system.fstab.entries.end(), [&view](const FstabEntry &entry) {
        const QString name = lastPart(entry.device);
        // Open together with the system, it was already looked at above.
        return entry.isSwap() && entry.device.startsWith("/dev/mapper/"_L1) && view.devices.find(entry.device, view.system.root.disk).isEmpty() && std::none_of(view.system.crypttab.begin(), view.system.crypttab.end(), [&name](const CrypttabEntry &crypt) {
                   return crypt.name == name && crypt.hasRandomKey();
               });
    });
    if (encrypted) {
        return {u"D2"_s, Check::Unknown, u"encryptedSwap"_s, {}};
    }
    return {u"D2"_s, Check::Ok, u"ok"_s, {}};
}

bool isFull(quint64 freeBytes, quint64 needed, quint64 totalInodes, quint64 freeInodes)
{
    // Some file systems, such as FAT, report no inodes.
    return freeBytes < needed || (totalInodes > 0 && freeInodes < totalInodes / 100);
}

Check checkSpace(const SystemView &view)
{
    QJsonArray places;
    const QList<SpacePlace> measured = measureSpace(view);
    for (const SpacePlace &place : measured) {
        if (place.full) {
            places.append(QJsonObject{{u"place"_s, place.folder}, {u"free"_s, qMax<qint64>(place.free, 0)}});
        }
    }
    if (!places.isEmpty()) {
        return {u"D4"_s, Check::Problem, u"full"_s, {{u"places"_s, places}}};
    }
    if (!view.missingFolders.isEmpty()) {
        return {u"D4"_s, Check::Unknown, u"notMounted"_s, {}};
    }
    return {u"D4"_s, Check::Ok, u"ok"_s, {}};
}

Check checkFstab(const SystemView &view)
{
    const Fstab &fstab = view.system.fstab;
    if (!view.system.hasFstab) {
        return {u"D5"_s, Check::Problem, u"noFile"_s, {}};
    }
    if (!fstab.at(u"/"_s)) {
        return {u"D5"_s, Check::Problem, u"noRoot"_s, {}};
    }

    QJsonArray missing;
    QJsonArray ambiguous;
    for (const FstabEntry &entry : fstab.entries) {
        const QJsonObject item{{u"line"_s, entry.line}, {u"device"_s, entry.device}, {u"mountPoint"_s, entry.mountPoint}, {u"swap"_s, entry.isSwap()}};
        if (isMissing(entry, view.system, view.devices)) {
            missing.append(item);
        } else if (entry.isBlockDevice() && !entry.isOptional() && view.devices.find(entry.device, view.system.root.disk).size() > 1) {
            ambiguous.append(item);
        }
    }
    // An obsolete value makes the start wait for a disk that does not exist.
    if (isResumeObsolete(view.system, view.devices)) {
        missing.append(QJsonObject{{u"device"_s, view.system.resume}, {u"resume"_s, true}});
    }
    if (!missing.isEmpty()) {
        return {u"D5"_s, Check::Problem, u"missing"_s, {{u"entries"_s, missing}}};
    }
    if (!fstab.invalidLines.isEmpty()) {
        QJsonArray lines;
        for (const int line : fstab.invalidLines) {
            lines.append(line);
        }
        return {u"D5"_s, Check::Problem, u"invalidLines"_s, {{u"lines"_s, lines}}};
    }
    if (!ambiguous.isEmpty()) {
        return {u"D5"_s, Check::Unknown, u"ambiguous"_s, {{u"entries"_s, ambiguous}}};
    }
    return {u"D5"_s, Check::Ok, u"ok"_s, {}};
}

Check checkPackages(const SystemView &view)
{
    if (view.missingFolders.contains("/var"_L1)) {
        return {u"D6"_s, Check::Unknown, u"notMounted"_s, {}};
    }
    const PackageDatabase database = parsePackages(view.files.read(u"/var/lib/dpkg/status"_s).value_or(QByteArray()));
    if (database.packages.isEmpty()) {
        return {u"D6"_s, Check::Unknown, u"unreadable"_s, {}};
    }
    // dpkg leaves numbered files here only when it was interrupted.
    const bool pending = !view.files.list(u"/var/lib/dpkg/updates"_s).isEmpty();
    const QStringList incomplete = database.incomplete();
    if (pending || !incomplete.isEmpty()) {
        return {u"D6"_s, Check::Problem, u"incomplete"_s, {{u"packages"_s, QJsonArray::fromStringList(incomplete)}}};
    }
    return {u"D6"_s, Check::Ok, u"ok"_s, {}};
}

Check checkKernels(const SystemView &view)
{
    if (view.missingFolders.contains("/boot"_L1)) {
        return {u"D7"_s, Check::Unknown, u"notMounted"_s, {}};
    }
    const QStringList kernels = kernelsOf(view.files);
    if (kernels.isEmpty()) {
        return {u"D7"_s, Check::Problem, u"noKernel"_s, {}};
    }
    const QStringList missing = kernelsWithoutInitramfs(view.files, kernels);
    if (!missing.isEmpty()) {
        return {u"D7"_s, Check::Problem, u"noInitramfs"_s, {{u"kernels"_s, QJsonArray::fromStringList(missing)}}};
    }
    return {u"D7"_s, Check::Ok, u"ok"_s, {}};
}

Check checkGrub(const SystemView &view)
{
    const auto problem = [](const QString &code) {
        return Check{u"D8"_s, Check::Problem, code, {}};
    };
    if (view.missingFolders.contains("/boot"_L1)) {
        return {u"D8"_s, Check::Unknown, u"notMounted"_s, {}};
    }
    const GrubConfig config = parseGrubConfig(view.files.read(u"/boot/grub/grub.cfg"_s, 4 * qint64(MiB)).value_or(QByteArray()));
    if (config.kernels.isEmpty()) {
        return problem(u"noMenu"_s);
    }
    if (!config.uuids.isEmpty() && !config.uuids.contains(view.bootUuid)) {
        return problem(u"otherDisk"_s);
    }
    const bool anyKernel = std::any_of(config.kernels.begin(), config.kernels.end(), [&view](const QString &kernel) {
        return view.files.exists("/boot/"_L1 + kernel);
    });
    if (!anyKernel) {
        return problem(u"noMenu"_s);
    }
    if (view.isUefiSystem()) {
        const EfiPartition *efi = view.efiPartition();
        if (!efi) {
            return {u"D8"_s, Check::Unknown, u"noEfiPartition"_s, {}};
        }
        if (grubFolders(*efi, view.bootUuid).isEmpty()) {
            return problem(u"noLoader"_s);
        }
        return {u"D8"_s, Check::Ok, u"ok"_s, {}};
    }
    if (view.files.fileSize(u"/boot/grub/i386-pc/core.img"_s) <= 0) {
        return problem(u"noLoader"_s);
    }
    if (view.firstSector.size() < 512) {
        return {u"D8"_s, Check::Unknown, u"unreadable"_s, {}};
    }
    return hasGrubBootCode(view.firstSector) ? Check{u"D8"_s, Check::Ok, u"ok"_s, {}} : problem(u"noLoader"_s);
}

std::optional<Check> checkEfiEntry(const SystemView &view)
{
    if (!view.isUefiSystem()) {
        return std::nullopt;
    }
    if (!view.uefiSession) {
        return Check{u"D9"_s, Check::Unknown, u"biosSession"_s, {}};
    }
    const EfiPartition *efi = view.efiPartition();
    if (!efi || !view.efiEntries || efi->volume.partitionUuid.isEmpty()) {
        return Check{u"D9"_s, Check::Unknown, u"unreadable"_s, {}};
    }
    // With the files gone, any entry of this partition that is not Windows or the fallback counts.
    const QStringList folders = grubFolders(*efi, view.bootUuid);
    const auto folderOf = [](const EfiEntry &entry) {
        return entry.loader.section(u'/', 2, 2);
    };
    const auto isOurs = [&](const EfiEntry &entry) {
        const QString folder = folderOf(entry);
        if (entry.partitionUuid.compare(efi->volume.partitionUuid, Qt::CaseInsensitive) != 0 || folder.isEmpty()) {
            return false;
        }
        if (folders.isEmpty()) {
            return folder.compare("Microsoft"_L1, Qt::CaseInsensitive) != 0 && folder.compare("BOOT"_L1, Qt::CaseInsensitive) != 0;
        }
        return folders.contains(folder, Qt::CaseInsensitive);
    };
    if (std::none_of(view.efiEntries->entries.begin(), view.efiEntries->entries.end(), isOurs)) {
        return Check{u"D9"_s, Check::Problem, u"noEntry"_s, {}};
    }
    bool windowsBefore = false;
    for (const QString &number : view.efiEntries->order) {
        const EfiEntry *entry = view.efiEntries->entry(number);
        if (!entry || !entry->active) {
            continue;
        }
        if (isOurs(*entry)) {
            return windowsBefore ? Check{u"D9"_s, Check::Problem, u"windowsFirst"_s, {}} : Check{u"D9"_s, Check::Ok, u"ok"_s, {}};
        }
        // Another Linux before it is a choice of the user, and its menu may list this system.
        windowsBefore |= folderOf(*entry).compare("Microsoft"_L1, Qt::CaseInsensitive) == 0;
    }
    return Check{u"D9"_s, Check::Problem, u"inactive"_s, {}};
}

std::optional<Check> checkWindows(const SystemView &view)
{
    const bool windows = std::any_of(view.efiPartitions.begin(), view.efiPartitions.end(), [](const EfiPartition &partition) {
        return partition.hasWindows();
    });
    if (!windows || !view.isUefiSystem()) {
        return std::nullopt;
    }
    if (view.missingFolders.contains("/boot"_L1)) {
        return Check{u"D10"_s, Check::Unknown, u"notMounted"_s, {}};
    }
    if (parseGrubConfig(view.files.read(u"/boot/grub/grub.cfg"_s, 4 * qint64(MiB)).value_or(QByteArray())).startsWindows) {
        return Check{u"D10"_s, Check::Ok, u"ok"_s, {}};
    }
    return Check{u"D10"_s, Check::Problem, u"notInMenu"_s, {}};
}
}
