#include "personalfiles.h"

#include "filecopy.h"
#include "protocol.h"
#include "volumes.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
// Marks a copy that did not reach its end, to be continued. Holds the UUID of the
// system and, if everything copied until then is known to be on the disk, MarkerSynced.
constexpr QLatin1StringView Marker{".br-resgate-copy"};
constexpr const char *MarkerSynced = "synced";
// Files being received, so that none is left among the personal ones if the disk is unplugged.
constexpr QLatin1StringView TemporaryFolder{".br-resgate-temp"};
// Lists sent to the interface stop here; the counts are always complete.
constexpr int MaxListed = 2000;

// Temporary files and trash, inside a home folder.
constexpr const char *Caches[] = {"/.cache", "/.thumbnails", "/.local/share/Trash"};
constexpr const char *CachePattern = "/.var/app/*/cache";

bool isCache(const QByteArray &path)
{
    if (std::any_of(std::begin(Caches), std::end(Caches), [&path](const char *cache) {
            return path == cache;
        })) {
        return true;
    }
    return path.startsWith("/.var/app/") && path.endsWith("/cache") && path.count('/') == 4;
}

enum class EntryType { Folder, File, Link, Other, Unreadable };

struct Entry {
    QByteArray name;
    EntryType type = EntryType::Other;
    qint64 size = 0;
};

// Sorted, so that every run decides the same. Empty and false when it cannot be read.
bool listFolder(const QByteArray &path, QList<Entry> &entries)
{
    const int fd = ::open(path.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    DIR *folder = fd < 0 ? nullptr : ::fdopendir(fd);
    if (!folder) {
        if (fd >= 0) {
            ::close(fd);
        }
        return false;
    }
    errno = 0;
    while (const dirent *item = ::readdir(folder)) {
        Entry entry;
        entry.name = item->d_name;
        if (entry.name == "." || entry.name == "..") {
            continue;
        }
        struct stat info;
        if (::fstatat(fd, item->d_name, &info, AT_SYMLINK_NOFOLLOW) != 0) {
            entry.type = EntryType::Unreadable;
        } else if (S_ISDIR(info.st_mode)) {
            entry.type = EntryType::Folder;
        } else if (S_ISREG(info.st_mode)) {
            entry.type = EntryType::File;
            entry.size = info.st_size;
        } else if (S_ISLNK(info.st_mode)) {
            entry.type = EntryType::Link;
        }
        entries.append(entry);
        errno = 0;
    }
    const bool ok = errno == 0;
    ::closedir(folder);
    std::sort(entries.begin(), entries.end(), [](const Entry &left, const Entry &right) {
        return left.name < right.name;
    });
    return ok;
}

QString shown(const QByteArray &path)
{
    return QString::fromUtf8(path);
}

// Files that will not be in the copy, for the person to know.
class Report
{
public:
    void add(const QString &path, const QString &reason)
    {
        ++m_count;
        if (m_items.size() < MaxListed) {
            m_items.append(QJsonObject{{u"path"_s, path}, {u"reason"_s, reason}});
        }
    }
    QJsonObject toJson() const
    {
        return {{u"count"_s, m_count}, {u"items"_s, m_items}};
    }

private:
    qint64 m_count = 0;
    QJsonArray m_items;
};

struct Measure {
    qint64 files = 0;
    qint64 bytes = 0;
    qint64 space = 0; // bytes, with each file rounded to the blocks of the destination
    qint64 links = 0;
    Report skipped;
};

// Walks one home folder. Symbolic links are never followed.
// Returns the paths that rsync must leave out.
QList<QByteArray> measureHome(const QByteArray &root,
                              const QByteArray &home,
                              const QList<QByteArray> &items,
                              bool caches,
                              const FileCopy::Limits &limits,
                              qint64 blockSize,
                              Measure &measure,
                              const JobContext &context)
{
    QList<QByteArray> excluded;
    QList<QByteArray> folders{QByteArray()};
    while (!folders.isEmpty() && !context.isCancelled()) {
        const QByteArray folder = folders.takeLast();
        QList<Entry> entries;
        if (!listFolder(root + folder, entries)) {
            measure.skipped.add(shown(home + folder), u"unreadable"_s);
        }
        QSet<QString> names;
        for (const Entry &entry : std::as_const(entries)) {
            const QByteArray path = folder + '/' + entry.name;
            if ((folder.isEmpty() && !items.contains(entry.name)) || (!caches && isCache(path))) {
                continue;
            }
            const auto leaveOut = [&](const QString &reason) {
                excluded.append(path);
                measure.skipped.add(shown(home + path), reason);
            };
            if (entry.type == EntryType::Unreadable) {
                measure.skipped.add(shown(home + path), u"unreadable"_s);
                continue;
            }
            if (entry.type == EntryType::Link) {
                ++measure.links;
                if (!limits.linuxNames) {
                    continue;
                }
            }
            if (entry.type == EntryType::Other) {
                continue; // sockets and pipes hold no data
            }
            if (!limits.linuxNames) {
                if (!FileCopy::isPortableName(entry.name)) {
                    leaveOut(u"name"_s);
                    continue;
                }
                const QString key = FileCopy::caseKey(entry.name);
                if (names.contains(key)) {
                    // Copying both would silently keep only one.
                    leaveOut(u"sameName"_s);
                    continue;
                }
                names.insert(key);
            }
            if (entry.type == EntryType::Folder) {
                folders.append(path);
                measure.space += blockSize;
            } else if (entry.type == EntryType::File) {
                if (limits.maximumSize > 0 && entry.size > limits.maximumSize) {
                    leaveOut(u"tooLarge"_s);
                    continue;
                }
                ++measure.files;
                measure.bytes += entry.size;
                measure.space += (entry.size + blockSize - 1) / blockSize * blockSize;
            }
        }
    }
    return excluded;
}

// Space already used by an unfinished copy that will be continued.
qint64 usedSpace(const QByteArray &root, qint64 blockSize, const JobContext &context)
{
    qint64 space = 0;
    QList<QByteArray> folders{root};
    while (!folders.isEmpty() && !context.isCancelled()) {
        const QByteArray folder = folders.takeLast();
        QList<Entry> entries;
        listFolder(folder, entries);
        for (const Entry &entry : std::as_const(entries)) {
            if (entry.type == EntryType::Folder) {
                folders.append(folder + '/' + entry.name);
            } else {
                space += (entry.size + blockSize - 1) / blockSize * blockSize;
            }
        }
    }
    return space;
}

// The system and its folder of personal folders, open for reading.
struct Source {
    QString errorCode;
    QString detail;
    QJsonObject data;

    BlockDevices devices;
    InstalledSystem system;
    QStringList disks;
    QString homes; // real path, inside the mounts of the workspace

    JobResult failure() const
    {
        return JobResult::failure(errorCode, detail, data);
    }
};

std::optional<Volume> findVolume(const BlockDevices &devices, const QString &path, const QString &uuid)
{
    const QList<Volume> volumes = devices.volumes();
    for (const Volume &volume : volumes) {
        if (!path.isEmpty() && volume.path == path && volume.uuid == uuid) {
            return volume;
        }
    }
    return std::nullopt;
}

// requireClosed: for a copy, nobody may be changing the files meanwhile.
Source openSource(Workspace &workspace, const QString &device, const QString &uuid, bool requireClosed, const JobContext &context)
{
    Source source;
    const std::optional<BlockDevices> devices = readDevices(context, &source.detail);
    if (!devices) {
        source.errorCode = Protocol::Error::ToolFailed;
        return source;
    }
    source.devices = *devices;
    const std::optional<Volume> root = findVolume(*devices, device, uuid);
    const std::optional<InstalledSystem> system = root ? identify(*root) : std::nullopt;
    if (!system) {
        source.errorCode = Protocol::Error::NotFound;
        return source;
    }
    source.system = *system;

    // Unlike the repairs, the copy also serves systems that are not supported (specs.md, seção 2.2).
    Volume homeVolume = *root;
    bool separate = false;
    if (const FstabEntry *entry = system->fstab.at(u"/home"_s)) {
        const QList<Volume> found = devices->find(entry->device, root->disk);
        if (found.size() == 1 && found.constFirst().path != root->path) {
            homeVolume = found.constFirst();
            separate = true;
        }
    }
    source.disks = {root->disk, homeVolume.disk};
    if (requireClosed && homeVolume.isMounted()) {
        source.errorCode = Protocol::Error::Mounted;
        source.data = {{u"devices"_s, QJsonArray{homeVolume.path}}};
        return source;
    }
    const TargetRoot files = openVolume(workspace, homeVolume);
    // In Btrfs, the personal folders are usually in a subvolume.
    const QStringList places = separate ? QStringList{u"/"_s, u"/@home"_s} : QStringList{u"/home"_s, u"/@home"_s, u"/@/home"_s, u"/@rootfs/home"_s};
    for (const QString &place : places) {
        const QStringList names = files.list(place);
        const bool any = std::any_of(names.begin(), names.end(), [&](const QString &name) {
            return name != "lost+found"_L1 && !name.startsWith(u'@') && !name.startsWith(u'.');
        });
        if (any) {
            source.homes = files.realPath(place);
            break;
        }
    }
    if (source.homes.isEmpty()) {
        source.errorCode = Protocol::Error::NoFiles;
    }
    return source;
}

bool isPossibleDestination(const Volume &volume, const Source &source)
{
    return isExternalDestination(source.devices, volume, source.disks);
}

struct Space {
    qint64 free = -1;
    qint64 block = 4096;
};

Space spaceOf(const TargetRoot &files)
{
    const std::optional<struct statvfs> info = files.space();
    return info ? Space{qint64(info->f_bavail * info->f_frsize), qMax<qint64>(info->f_frsize, 512)} : Space{};
}

// Continues the unfinished copy of the same system; otherwise a name not in use.
QString chooseFolder(const TargetRoot &destination, const InstalledSystem &system, bool *resuming, bool *synced)
{
    const QStringList names = destination.list(u"/"_s);
    for (const QString &name : names) {
        if (!name.startsWith("Resgate "_L1)) {
            continue;
        }
        const QList<QByteArray> marker = destination.read(u'/' + name + u'/' + Marker, 4096).value_or(QByteArray()).split('\n');
        if (marker.constFirst() == system.root.uuid.toUtf8()) {
            *resuming = true;
            *synced = marker.value(1) == MarkerSynced;
            return name;
        }
    }
    *resuming = false;
    const QString base = FileCopy::folderName(system.computer, QDate::currentDate());
    QString name = base;
    for (int number = 2; names.contains(name, Qt::CaseInsensitive); ++number) {
        name = u"%1 (%2)"_s.arg(base).arg(number);
    }
    return name;
}

bool writeFile(const QString &path, const QByteArray &content)
{
    const int fd = ::open(QFile::encodeName(path).constData(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    const bool ok = ::write(fd, content.constData(), size_t(content.size())) == content.size();
    return ::close(fd) == 0 && ok;
}

// A folder that already exists is accepted, a link in its place is not.
bool makeFolder(const QString &path, uint owner, uint group, mode_t mode)
{
    const QByteArray name = QFile::encodeName(path);
    if (::mkdir(name.constData(), 0700) != 0 && errno != EEXIST) {
        return false;
    }
    const int fd = ::open(name.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    // FAT and others have no owners: failure there means nothing.
    const bool ignored = ::fchown(fd, owner, group) != 0 || ::fchmod(fd, mode) != 0;
    Q_UNUSED(ignored)
    ::close(fd);
    return true;
}

QByteArray joined(const QList<QByteArray> &names)
{
    QByteArray list;
    for (const QByteArray &name : names) {
        list.append(name).append('\0');
    }
    return list;
}
}

JobResult PersonalFiles::folders(const QJsonObject &data, const JobContext &context) const
{
    context.progress(u"folders"_s);
    Workspace workspace;
    const Source source = openSource(workspace, data.value("device"_L1).toString(), data.value("uuid"_L1).toString(), false, context);
    if (!source.errorCode.isEmpty()) {
        return source.failure();
    }
    QJsonArray homes;
    QList<Entry> homeEntries;
    const QByteArray root = QFile::encodeName(source.homes);
    listFolder(root, homeEntries);
    for (const Entry &home : std::as_const(homeEntries)) {
        if (home.type != EntryType::Folder || home.name == "lost+found" || home.name.startsWith('.') || home.name.startsWith('@')) {
            continue;
        }
        QJsonArray names;
        bool looseFiles = false;
        bool hidden = false;
        QList<Entry> entries;
        const bool readable = listFolder(root + '/' + home.name, entries);
        for (const Entry &entry : std::as_const(entries)) {
            if (entry.name.startsWith('.')) {
                hidden = true;
            } else if (entry.type == EntryType::Folder) {
                names.append(shown(entry.name));
            } else if (entry.type == EntryType::File) {
                looseFiles = true;
            }
        }
        homes.append(QJsonObject{{u"name"_s, shown(home.name)}, {u"folders"_s, names}, {u"looseFiles"_s, looseFiles}, {u"hidden"_s, hidden}, {u"readable"_s, readable}});
    }
    QJsonArray destinations;
    const QList<Volume> volumes = source.devices.volumes();
    for (const Volume &volume : volumes) {
        if (context.isCancelled()) {
            return JobResult::failure(Protocol::Error::Cancelled);
        }
        // Not on a disk that holds another system, even an external one.
        if (!isPossibleDestination(volume, source) || identify(volume)) {
            continue;
        }
        Workspace reading;
        const Space space = spaceOf(openVolume(reading, volume));
        destinations.append(QJsonObject{
            {u"device"_s, volume.path},
            {u"uuid"_s, volume.uuid},
            {u"label"_s, volume.label},
            {u"model"_s, source.devices.disk(volume.disk)->model},
            {u"filesystem"_s, volume.filesystem},
            {u"size"_s, volume.size},
            {u"free"_s, space.free},
        });
    }
    return JobResult::success({{u"homes"_s, homes}, {u"destinations"_s, destinations}});
}

JobResult PersonalFiles::plan(const QJsonObject &data, const JobContext &context)
{
    m_plan = {};
    if (data.value("repair"_L1).toString() != "R7"_L1) {
        return JobResult::failure(Protocol::Error::NotImplemented);
    }
    context.progress(u"measure"_s);
    Plan plan;
    plan.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    plan.device = data.value("device"_L1).toString();
    plan.uuid = data.value("uuid"_L1).toString();
    plan.destination = data.value("destination"_L1).toString();
    plan.destinationUuid = data.value("destinationUuid"_L1).toString();
    plan.caches = data.value("caches"_L1).toBool();
    const bool hidden = data.value("hidden"_L1).toBool();

    Workspace workspace;
    const Source source = openSource(workspace, plan.device, plan.uuid, true, context);
    if (!source.errorCode.isEmpty()) {
        return source.failure();
    }
    const std::optional<Volume> destination = findVolume(source.devices, plan.destination, plan.destinationUuid);
    if (!destination || !isPossibleDestination(*destination, source) || identify(*destination)) {
        return JobResult::failure(Protocol::Error::PlanOutdated);
    }
    if (destination->isMounted()) {
        return JobResult::failure(Protocol::Error::Mounted, {}, {{u"devices"_s, QJsonArray{destination->path}}});
    }
    const TargetRoot destinationFiles = openVolume(workspace, *destination);
    const Space space = spaceOf(destinationFiles);
    if (space.free < 0) {
        return JobResult::failure(Protocol::Error::Destination);
    }
    bool resuming = false;
    bool synced = false;
    plan.folder = chooseFolder(destinationFiles, source.system, &resuming, &synced);
    plan.verify = resuming && !synced;
    const FileCopy::Limits limits = FileCopy::limitsOf(destination->filesystem);

    // Only names that the helper itself finds in the folders are accepted.
    Measure measure;
    QList<Entry> homeEntries;
    const QByteArray root = QFile::encodeName(source.homes);
    listFolder(root, homeEntries);
    const QJsonArray selection = data.value("selection"_L1).toArray();
    for (const QJsonValue &value : selection) {
        const QJsonObject chosen = value.toObject();
        const auto entry = std::find_if(homeEntries.begin(), homeEntries.end(), [&chosen](const Entry &candidate) {
            return candidate.type == EntryType::Folder && shown(candidate.name) == chosen.value("home"_L1).toString();
        });
        if (entry == homeEntries.end()) {
            return JobResult::failure(Protocol::Error::PlanOutdated);
        }
        Home home;
        home.name = entry->name;
        if (!limits.linuxNames && !FileCopy::isPortableName(home.name)) {
            measure.skipped.add(shown(home.name), u"name"_s);
            continue;
        }
        QSet<QString> wanted;
        const QJsonArray folders = chosen.value("folders"_L1).toArray();
        for (const QJsonValue &folder : folders) {
            wanted.insert(folder.toString());
        }
        const QByteArray homePath = root + '/' + home.name;
        QList<Entry> entries;
        listFolder(homePath, entries);
        for (const Entry &item : std::as_const(entries)) {
            const bool take = item.name.startsWith('.') ? hidden
                : item.type == EntryType::Folder        ? wanted.contains(shown(item.name))
                                                        : chosen.value("looseFiles"_L1).toBool();
            if (take) {
                home.items.append(item.name);
            }
        }
        home.excluded = measureHome(homePath, home.name, home.items, plan.caches, limits, space.block, measure, context);
        plan.homes.append(home);
    }
    qint64 needed = measure.space;
    if (resuming) {
        needed = qMax<qint64>(0, needed - usedSpace(QFile::encodeName(destinationFiles.realPath(u'/' + plan.folder)), space.block, context));
    }
    // Room for the folders and tables of the destination itself.
    needed += needed / 100 + 16 * 1024 * 1024;
    if (context.isCancelled()) {
        return JobResult::failure(Protocol::Error::Cancelled);
    }
    plan.bytes = measure.bytes;
    const bool enough = needed <= space.free;
    if (enough && measure.files > 0) {
        m_plan = plan;
    }
    return JobResult::success({
        {u"plan"_s, m_plan.id},
        {u"folder"_s, plan.folder},
        {u"resuming"_s, resuming},
        {u"files"_s, measure.files},
        {u"bytes"_s, measure.bytes},
        {u"needed"_s, needed},
        {u"free"_s, space.free},
        {u"enough"_s, enough},
        // Shortcuts are kept as they are where the format allows.
        {u"linksLost"_s, limits.linuxNames ? 0 : measure.links},
        {u"skipped"_s, measure.skipped.toJson()},
    });
}

JobResult PersonalFiles::execute(const QJsonObject &data, const JobContext &context)
{
    const Plan plan = std::exchange(m_plan, {});
    if (plan.id.isEmpty() || data.value("plan"_L1).toString() != plan.id) {
        return JobResult::failure(Protocol::Error::PlanOutdated);
    }
    context.progress(u"copy"_s, {{u"done"_s, 0}, {u"total"_s, plan.bytes}});

    Workspace workspace;
    const Source source = openSource(workspace, plan.device, plan.uuid, true, context);
    if (!source.errorCode.isEmpty()) {
        return source.failure();
    }
    // Everything is checked again: a disk may have been changed for another since the plan.
    const std::optional<Volume> destination = findVolume(source.devices, plan.destination, plan.destinationUuid);
    if (!destination || !isPossibleDestination(*destination, source)) {
        return JobResult::failure(Protocol::Error::PlanOutdated);
    }
    if (destination->isMounted()) {
        return JobResult::failure(Protocol::Error::Mounted, {}, {{u"devices"_s, QJsonArray{destination->path}}});
    }
    if (context.isCancelled()) {
        return JobResult::failure(Protocol::Error::Cancelled);
    }

    const QString mounted = workspace.mountWritable(destination->path, destination->filesystem);
    if (mounted.isEmpty()) {
        return JobResult::failure(Protocol::Error::Destination);
    }
    const QString folder = mounted + u'/' + plan.folder;
    // The kernel stops writing to a disk whose organization is found to be damaged,
    // which happens when it was unplugged during a copy.
    const auto isDamaged = [&] {
        struct statvfs info;
        return QFileInfo::exists(destination->path) && ::statvfs(QFile::encodeName(mounted).constData(), &info) == 0 && (info.f_flag & ST_RDONLY);
    };
    const auto cannotWrite = [&] {
        return JobResult::failure(isDamaged() ? Protocol::Error::DestinationDamaged : Protocol::Error::Destination);
    };
    // In the live session, the person who will open the disk.
    bool known = false;
    const uint person = qEnvironmentVariable("PKEXEC_UID").toUInt(&known);
    if (!makeFolder(folder, known ? person : 0, known ? person : 0, 0755) || !writeFile(folder + u'/' + Marker, source.system.root.uuid.toUtf8())
        || !workspace.syncWritable()) {
        return cannotWrite();
    }

    const QString temporary = folder + u'/' + TemporaryFolder;
    // Whatever an unplugged copy left there. Links are removed, not followed.
    if (!QFileInfo(temporary).isSymLink()) {
        QDir(temporary).removeRecursively();
    }
    if (!makeFolder(temporary, 0, 0, 0700)) {
        return cannotWrite();
    }

    const bool linuxNames = FileCopy::limitsOf(destination->filesystem).linuxNames;
    QStringList options{u"--temp-dir="_s + temporary, u"--recursive"_s, u"--times"_s, u"--partial"_s, u"--from0"_s, u"--no-inc-recursive"_s, u"--info=progress2,name0"_s,
                        u"--no-human-readable"_s, u"--outbuf=N"_s, u"--8-bit-output"_s};
    if (linuxNames) {
        options += {u"--links"_s, u"--perms"_s, u"--owner"_s, u"--group"_s, u"--numeric-ids"_s, u"--chmod=u-s,g-s"_s};
    } else {
        // FAT stores even seconds only.
        options += {u"--no-links"_s, u"--modify-window=2"_s};
    }

    if (plan.verify) {
        // If the disk was unplugged, a file may have the right size and date and the wrong contents.
        options.append(u"--checksum"_s);
    }

    QByteArray errors;
    QElapsedTimer sinceProgress;
    sinceProgress.start();
    qint64 before = 0;
    QString failure;
    QString detail;
    // Not a place that the person sees: the workspace in memory.
    const QString listFile = workspace.temporaryFile();
    const QString excludeFile = workspace.temporaryFile();
    for (const Home &home : plan.homes) {
        if (home.items.isEmpty()) {
            continue;
        }
        const QByteArray from = QFile::encodeName(source.homes) + '/' + home.name;
        const QString to = folder + u'/' + QFile::decodeName(home.name);
        struct stat info;
        if (::lstat(from.constData(), &info) != 0 || !S_ISDIR(info.st_mode) || !makeFolder(to, info.st_uid, info.st_gid, info.st_mode & 0777)) {
            detail = u"personal folder: %1"_s.arg(QString::fromLocal8Bit(std::strerror(errno)));
            failure = Protocol::Error::CopyStopped;
            break;
        }
        QList<QByteArray> items;
        for (const QByteArray &item : home.items) {
            // "./" keeps a name that starts with '#' or ';' from being a comment.
            items.append("./" + item);
        }
        QList<QByteArray> patterns;
        for (const QByteArray &path : home.excluded) {
            patterns.append(FileCopy::excludePattern(path));
        }
        if (!plan.caches) {
            for (const char *cache : Caches) {
                patterns.append(cache);
            }
            patterns.append(CachePattern);
        }
        if (!writeFile(listFile, joined(items)) || !writeFile(excludeFile, joined(patterns))) {
            failure = Protocol::Error::ToolFailed;
            break;
        }
        qint64 done = 0;
        const CommandResult rsync = context.runCopy(u"/usr/bin/rsync"_s,
                                                    options + QStringList{u"--files-from="_s + listFile, u"--exclude-from="_s + excludeFile, QFile::decodeName(from) + u'/', to + u'/'},
                                                    [&](const QByteArray &output) {
                                                        done = qMax(done, FileCopy::parseProgress(output));
                                                        if (sinceProgress.elapsed() >= 250) {
                                                            sinceProgress.restart();
                                                            context.progress(u"copy"_s, {{u"done"_s, before + done}, {u"total"_s, plan.bytes}});
                                                        }
                                                    });
        before += done;
        errors.append(rsync.output);
        if (context.isCancelled()) {
            failure = Protocol::Error::Cancelled;
            break;
        }
        // 23 and 24: some files could not be read or disappeared; the others were copied.
        if (!rsync.ok && !(rsync.finished && (rsync.exitCode == 23 || rsync.exitCode == 24))) {
            detail = rsync.detail;
            failure = rsync.output.contains("No space left on device") ? Protocol::Error::NoSpace : Protocol::Error::CopyStopped;
            break;
        }
    }

    // Names relative to what the person knows, whichever side the error was on.
    Report failed;
    const QList<QByteArray> paths = FileCopy::parseErrors(errors);
    const QByteArray sourcePrefix = QFile::encodeName(source.homes) + '/';
    const QByteArray destinationPrefix = QFile::encodeName(folder) + '/';
    QSet<QByteArray> listed;
    bool destinationErrors = false;
    for (QByteArray path : paths) {
        if (path.startsWith(destinationPrefix)) {
            path.remove(0, destinationPrefix.size());
            destinationErrors = true;
        } else if (path.startsWith(sourcePrefix)) {
            path.remove(0, sourcePrefix.size());
        }
        if (!listed.contains(path)) {
            listed.insert(path);
            failed.add(shown(path), u"error"_s);
        }
    }
    QDir(temporary).removeRecursively();
    if (failure.isEmpty()) {
        context.progress(u"finish"_s);
        if (destinationErrors && !QFileInfo::exists(folder + u'/' + Marker)) {
            // The disk went away in the middle.
            detail = QString::fromUtf8(errors.left(500));
            failure = Protocol::Error::CopyStopped;
        } else {
            QFile::remove(folder + u'/' + Marker);
        }
    }
    if (failure != Protocol::Error::Cancelled && isDamaged()) {
        failure = Protocol::Error::DestinationDamaged;
    }
    if (!failure.isEmpty() && workspace.syncWritable()) {
        writeFile(folder + u'/' + Marker, source.system.root.uuid.toUtf8() + '\n' + MarkerSynced);
    }
    const bool closed = workspace.finishWritable();
    if (failure.isEmpty() && !closed) {
        detail = u"the destination reported write errors"_s;
        failure = Protocol::Error::CopyStopped;
    }
    if (!failure.isEmpty()) {
        return JobResult::failure(failure, detail, {{u"folder"_s, plan.folder}});
    }
    return JobResult::success({{u"folder"_s, plan.folder}, {u"bytes"_s, plan.bytes}, {u"failed"_s, failed.toJson()}});
}
}
