#include "spacesetup.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
constexpr qint64 MiB = 1024 * 1024;
// journalctl keeps this much of the old logs (specs.md, R2).
constexpr qint64 KeptLogs = 100 * MiB;
const QString Archives = u"/var/cache/apt/archives/"_s;

qint64 usedBy(const TargetRoot &files, const QString &path)
{
    const std::optional<struct stat> info = files.info(path);
    return info && S_ISREG(info->st_mode) ? qint64(info->st_blocks) * 512 : 0;
}

// The partition that holds a path: the innermost of those that have their own.
QString placeOf(const QString &path, const QStringList &separateFolders)
{
    QString place = u"/"_s;
    for (const QString &folder : separateFolders) {
        if ((path == folder || path.startsWith(folder + u'/')) && folder.size() > place.size()) {
            place = folder;
        }
    }
    return place;
}

SpaceItem downloadedPackages(const SystemView &view, const PackageDatabase &database)
{
    SpaceItem item{.id = u"packages"_s};
    // An unfinished update still needs what it downloaded and did not unpack yet.
    const bool unfinished = !database.incomplete().isEmpty() || !view.files.list(u"/var/lib/dpkg/updates"_s).isEmpty();
    const auto add = [&](const QString &path) {
        const qint64 bytes = usedBy(view.files, path);
        if (bytes > 0) {
            item.files.append(path);
            item.bytes[placeOf(path, view.separateFolders)] += bytes;
        }
    };
    const QStringList names = view.files.list(Archives);
    for (const QString &name : names) {
        if (!name.endsWith(".deb"_L1)) {
            continue;
        }
        const PackageFile file = parsePackageFile(name);
        const Package *package = database.find(file.name);
        const bool unpacked = package && package->version == file.version && !package->flagged && package->state != "half-installed" && package->state != "config-files"
            && package->state != "not-installed";
        if (!unfinished || unpacked) {
            add(Archives + name);
        }
    }
    if (!unfinished) {
        const QString partial = Archives + "partial/"_L1;
        const QStringList parts = view.files.list(partial);
        for (const QString &name : parts) {
            add(partial + name);
        }
    }
    return item;
}

SpaceItem oldLogs(const SystemView &view)
{
    SpaceItem item{.id = u"logs"_s};
    const QString journal = u"/var/log/journal"_s;
    const QStringList machines = view.files.list(journal);
    for (const QString &machine : machines) {
        const QString folder = journal + u'/' + machine;
        // Only the closed ones: "system@…-….journal", oldest first, as journalctl does.
        QList<std::pair<QString, qint64>> closed;
        qint64 total = 0;
        const QStringList names = view.files.list(folder);
        for (const QString &name : names) {
            if ((name.endsWith(".journal"_L1) && name.contains(u'@')) || name.endsWith(".journal~"_L1)) {
                const qint64 bytes = usedBy(view.files, folder + u'/' + name);
                closed.append({name.section(u'-', -1), bytes});
                total += bytes;
            }
        }
        std::sort(closed.begin(), closed.end());
        qint64 freed = 0;
        for (const auto &[date, bytes] : std::as_const(closed)) {
            if (total - freed <= KeptLogs) {
                break;
            }
            freed += bytes;
        }
        if (freed > 0) {
            item.folders.append(folder);
            item.bytes[placeOf(folder, view.separateFolders)] += freed;
        }
    }
    return item;
}

SpaceItem oldKernels(const SystemView &view, const PackageDatabase &database)
{
    SpaceItem item{.id = u"kernels"_s};
    if (view.missingFolders.contains("/boot"_L1) || view.missingFolders.contains("/var"_L1)) {
        return item;
    }
    QStringList kernels = kernelsOf(view.files);
    // Only those that came in packages can be removed; the others are not touched, nor counted.
    kernels.removeIf([&database](const QString &version) {
        const Package *package = database.find("linux-image-"_L1 + version);
        return !package || package->state == "config-files" || package->state == "not-installed";
    });
    const QStringList missing = kernelsWithoutInitramfs(view.files, kernels);
    const auto works = [&](const QString &version) {
        return database.find("linux-image-"_L1 + version)->isInstalled() && !missing.contains(version) && view.system.kernelModules.contains(version);
    };
    // Always the two newest and, if an update left them unfinished, the newest that works.
    QStringList kept = kernels.first(qMin<qsizetype>(kernels.size(), 2));
    if (std::none_of(kept.begin(), kept.end(), works)) {
        const auto working = std::find_if(kernels.begin(), kernels.end(), works);
        if (working == kernels.end()) {
            return item;
        }
        kept.append(*working);
    }
    const QStringList bootFiles = view.files.list(u"/boot"_s);
    const QString bootPlace = placeOf(u"/boot"_s, view.separateFolders);
    for (const QString &version : std::as_const(kernels)) {
        if (kept.contains(version) || !database.find("linux-image-"_L1 + version)->isInstalled()) {
            continue;
        }
        const QStringList packages = kernelPackages(version, kept, database);
        qint64 inPackages = 0;
        for (const QString &name : packages) {
            inPackages += database.find(name)->installedSize;
        }
        qint64 inBoot = 0;
        for (const QString &name : bootFiles) {
            if (name.endsWith(u'-' + version)) {
                const qint64 bytes = usedBy(view.files, "/boot/"_L1 + name);
                inBoot += bytes;
                // The initramfs is not in the package.
                inPackages -= name.startsWith("initrd.img-"_L1) ? 0 : bytes;
            }
        }
        item.kernels.append(version);
        item.packages.append(packages);
        item.bytes[bootPlace] += inBoot;
        item.bytes[u"/"_s] += qMax<qint64>(inPackages, 0);
    }
    item.packages.removeDuplicates();
    return item;
}

// What stays when the computer is switched off while an initramfs is created.
SpaceItem unfinishedFiles(const SystemView &view)
{
    SpaceItem item{.id = u"unfinished"_s};
    const QStringList names = view.files.list(u"/boot"_s);
    for (const QString &name : names) {
        const QString path = "/boot/"_L1 + name;
        if (name.startsWith("initrd.img-"_L1) && name.endsWith(".new"_L1) && usedBy(view.files, path) > 0) {
            item.files.append(path);
            item.bytes[placeOf(path, view.separateFolders)] += usedBy(view.files, path);
        }
    }
    return item;
}

QList<std::pair<QString, qint64>> largestPersonal(const SystemView &view, const JobContext &context)
{
    QList<std::pair<QString, qint64>> found;
    const QString homes = view.files.realPath(u"/home"_s);
    if (homes.isEmpty()) {
        return found;
    }
    context.progress(u"measure"_s);
    // Reads the size of every file: on a slow disk it takes minutes, and it can be cancelled.
    const CommandResult du = context.run(u"/usr/bin/du"_s, {u"--all"_s, u"--one-file-system"_s, u"--block-size=1"_s, u"--max-depth=2"_s, u"--null"_s, homes}, 60 * 60 * 1000);
    const QList<QByteArray> lines = du.finished ? du.output.split('\0') : QList<QByteArray>();
    for (const QByteArray &line : lines) {
        const qsizetype tab = line.indexOf('\t');
        const QString path = QString::fromUtf8(line.sliced(tab + 1));
        const qint64 bytes = line.first(qMax<qsizetype>(tab, 0)).toLongLong();
        // Only what is directly inside a home folder.
        if (tab > 0 && bytes >= 100 * MiB && path.startsWith(homes + u'/') && path.sliced(homes.size() + 1).count(u'/') == 1) {
            found.append({path.sliced(homes.size() + 1), bytes});
        }
    }
    std::sort(found.begin(), found.end(), [](const auto &left, const auto &right) {
        return left.second > right.second;
    });
    return found.first(qMin<qsizetype>(found.size(), 5));
}
}

QStringList kernelsOf(const TargetRoot &files)
{
    QStringList versions;
    const QStringList names = files.list(u"/boot"_s);
    for (const QString &name : names) {
        if (name.startsWith("vmlinuz-"_L1)) {
            versions.append(name.sliced(8));
        }
    }
    std::sort(versions.begin(), versions.end(), [](const QString &left, const QString &right) {
        return compareKernels(left, right) > 0;
    });
    return versions;
}

qint64 largestInitramfs(const TargetRoot &files)
{
    qint64 largest = 0;
    const QStringList names = files.list(u"/boot"_s);
    for (const QString &name : names) {
        if (name.startsWith("initrd.img-"_L1) && !name.endsWith(".new"_L1)) {
            largest = qMax(largest, files.fileSize("/boot/"_L1 + name));
        }
    }
    return largest;
}

QStringList kernelsWithoutInitramfs(const TargetRoot &files, const QStringList &kernels)
{
    const QStringList modules = files.list(u"/usr/lib/modules"_s);
    const bool anyUsable = std::any_of(kernels.begin(), kernels.end(), [&modules](const QString &version) {
        return modules.contains(version);
    });
    QStringList missing;
    for (const QString &version : kernels) {
        if (files.fileSize("/boot/initrd.img-"_L1 + version) <= 0 && (modules.contains(version) || !anyUsable)) {
            missing.append(version);
        }
    }
    return missing;
}

QList<SpacePlace> measureSpace(const SystemView &view)
{
    // A new initramfs is written next to the old one before replacing it.
    const qint64 initramfs = qMax(100 * MiB, largestInitramfs(view.files)) * 6 / 5;

    QList<SpacePlace> places;
    const auto measure = [&places](const QString &folder, const std::optional<struct statvfs> &space, qint64 needed) {
        if (space) {
            SpacePlace place{.folder = folder, .needed = needed};
            place.read(*space);
            places.append(place);
        }
    };
    measure(u"/"_s, view.files.space(), 500 * MiB);
    for (const QString &folder : view.separateFolders) {
        measure(folder, view.files.space(folder), folder == "/boot"_L1 ? initramfs : folder == "/var"_L1 ? 500 * MiB : 10 * MiB);
    }
    if (const EfiPartition *efi = view.isUefiSystem() ? view.efiPartition() : nullptr) {
        measure(u"/boot/efi"_s, efi->files.space(), 5 * MiB);
    }
    return places;
}

void SpacePlace::read(const struct statvfs &space)
{
    const qint64 block = qint64(space.f_frsize);
    free = qint64(space.f_bavail) * block;
    // With nothing left for everyone, the system only says that it is not known how
    // much is missing. mkfs reserves 5 % unless told otherwise.
    reserved = qint64(space.f_bfree) * block - free;
    if (free == 0) {
        reserved = qMax(reserved, qint64(space.f_blocks) * block / 20);
        free = qint64(space.f_bfree) * block - reserved;
    }
    full = isFull(quint64(qMax<qint64>(free, 0)), quint64(needed), space.f_files, space.f_favail);
}

qint64 SpaceSetup::freeFor(const QString &folder, const QStringList &selectedItems) const
{
    QStringList folders;
    for (const SpacePlace &place : places) {
        folders.append(place.folder);
    }
    const QString wanted = placeOf(folder, folders);
    for (const SpacePlace &place : places) {
        if (place.folder == wanted) {
            return place.reserved + freeAfter(place, selectedItems);
        }
    }
    return 0;
}

qint64 SpaceSetup::freeAfter(const SpacePlace &place, const QStringList &selectedItems) const
{
    qint64 free = place.free;
    for (const SpaceItem &item : items) {
        if (selectedItems.contains(item.id)) {
            free += item.bytes.value(place.folder);
        }
    }
    return free;
}

QList<SpaceItem> deletableItems(const SystemView &view, const PackageDatabase &packages)
{
    return {downloadedPackages(view, packages), oldLogs(view), oldKernels(view, packages), unfinishedFiles(view)};
}

SpaceSetup examineSpace(const SystemView &view, const PackageDatabase &packages, const JobContext &context)
{
    SpaceSetup setup;
    setup.places = measureSpace(view);
    QStringList full;
    for (const SpacePlace &place : std::as_const(setup.places)) {
        if (place.full) {
            full.append(place.folder);
        }
    }
    if (full.isEmpty()) {
        return setup;
    }
    const QList<SpaceItem> items = deletableItems(view, packages);
    for (const SpaceItem &item : items) {
        const bool helps = std::any_of(full.begin(), full.end(), [&item](const QString &folder) {
            return item.bytes.value(folder) >= MiB;
        });
        if (helps) {
            setup.items.append(item);
        }
    }
    if (full.contains(placeOf(u"/home"_s, view.separateFolders))) {
        setup.largest = largestPersonal(view, context);
    }
    return setup;
}
}
