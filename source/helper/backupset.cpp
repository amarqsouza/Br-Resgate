#include "backupset.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
const QString Backups = u"/var/backups/br-resgate"_s;
constexpr qint64 MaxFile = 256 * 1024 * 1024;

QString hashOf(const QByteArray &content)
{
    return QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
}

// Only places that a repair changes: the manifest is on the disk under repair.
bool isAllowed(const QString &path)
{
    static const QStringList Files{u"/etc/default/grub"_s, u"/etc/fstab"_s, u"/etc/initramfs-tools/conf.d/resume"_s,
                                   // Of repair R8. The key only leaves the encrypted disk if /var does, and then
                                   // it is one that no longer opens anything.
                                   u"/etc/crypttab"_s, u"/etc/cryptsetup-initramfs/conf-hook"_s, u"/etc/initramfs-tools/conf.d/br-resgate-umask"_s,
                                   u"/usr/share/initramfs-tools/hooks/encrypt_hook"_s, u"/crypto_keyfile.bin"_s};
    return (path.startsWith("/boot/"_L1) || Files.contains(path)) && !path.contains("/../"_L1) && !path.endsWith("/.."_L1);
}

// Changed by GRUB itself on every start.
bool isIgnored(const QString &path)
{
    return path.endsWith("/grubenv"_L1);
}

// False if anything cannot be read, or is not a file or a folder.
bool listTree(const TargetRoot &root, const QString &folder, QStringList &files, QStringList &folders)
{
    if (!root.info(folder)) {
        return true;
    }
    folders.append(folder);
    const QStringList names = root.list(folder);
    for (const QString &name : names) {
        const QString path = folder + u'/' + name;
        const std::optional<struct stat> info = root.info(path);
        if (!info) {
            return false;
        }
        if (S_ISDIR(info->st_mode)) {
            if (!listTree(root, path, files, folders)) {
                return false;
            }
        } else if (S_ISREG(info->st_mode)) {
            if (!isIgnored(path)) {
                files.append(path);
            }
        } else if (!S_ISLNK(info->st_mode)) {
            return false;
        }
    }
    return true;
}

std::optional<QByteArray> readArea(const BackupSet::Area &area)
{
    const int fd = ::open(QFile::encodeName(area.device).constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return std::nullopt;
    }
    QByteArray content(area.length, Qt::Uninitialized);
    qsizetype done = 0;
    while (done < content.size()) {
        const ssize_t count = ::pread(fd, content.data() + done, size_t(content.size() - done), area.offset + done);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            break;
        }
        done += count;
    }
    ::close(fd);
    return done == content.size() ? std::optional(content) : std::nullopt;
}

bool writeArea(const BackupSet::Area &area, const QByteArray &content)
{
    const int fd = ::open(QFile::encodeName(area.device).constData(), O_WRONLY | O_CLOEXEC);
    if (fd < 0 || content.size() != area.length) {
        if (fd >= 0) {
            ::close(fd);
        }
        return false;
    }
    qsizetype done = 0;
    while (done < content.size()) {
        const ssize_t count = ::pwrite(fd, content.constData() + done, size_t(content.size() - done), area.offset + done);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            break;
        }
        done += count;
    }
    const bool ok = done == content.size() && ::fsync(fd) == 0;
    ::close(fd);
    return ok;
}

const BackupSet::Area *findArea(const QList<BackupSet::Area> &areas, const QString &id)
{
    const auto found = std::find_if(areas.begin(), areas.end(), [&id](const BackupSet::Area &area) {
        return area.id == id;
    });
    return found == areas.end() ? nullptr : &*found;
}

QJsonObject readManifest(const TargetRoot &root, const QString &folder)
{
    return QJsonDocument::fromJson(root.read(folder + "/manifest.json"_L1, 16 * 1024 * 1024).value_or(QByteArray())).object();
}

bool isBackupName(const QString &name)
{
    static const QRegularExpression pattern(u"^\\d{8}-\\d{6}(-\\d+)?$"_s);
    return pattern.match(name).hasMatch();
}
}

BackupSet::BackupSet(const TargetRoot &root, const QString &name)
    : m_root(&root)
    , m_folder(Backups + u'/' + name)
{
}

std::optional<BackupSet> BackupSet::create(const TargetRoot &root, const QString &repair)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QString base = now.toString(u"yyyyMMdd-HHmmss"_s);
    QString name = base;
    for (int number = 2; root.info(Backups + u'/' + name); ++number) {
        name = u"%1-%2"_s.arg(base).arg(number);
    }
    BackupSet set(root, name);
    // Only root reads it: it may hold what only root could read before.
    if (!root.createFolder(Backups, 0700) || !root.createFolder(set.m_folder, 0700)) {
        return std::nullopt;
    }
    set.m_manifest = {{u"version"_s, 1}, {u"repair"_s, repair}, {u"name"_s, name}, {u"date"_s, now.toString(Qt::ISODate)}};
    return set;
}

std::optional<BackupSet> BackupSet::load(const TargetRoot &root, const QString &name)
{
    if (!isBackupName(name)) {
        return std::nullopt;
    }
    BackupSet set(root, name);
    set.m_manifest = readManifest(root, set.m_folder);
    set.m_items = set.m_manifest.value("items"_L1).toArray();
    if (set.m_manifest.value("version"_L1).toInt() != 1) {
        return std::nullopt;
    }
    return set;
}

QJsonObject BackupSet::latest(const TargetRoot &root)
{
    QStringList names = root.list(Backups).filter(QRegularExpression(u"^\\d{8}-\\d{6}"_s));
    std::sort(names.begin(), names.end(), std::greater<>());
    for (const QString &name : std::as_const(names)) {
        const QJsonObject manifest = isBackupName(name) ? readManifest(root, Backups + u'/' + name) : QJsonObject();
        const QString state = manifest.value("state"_L1).toString();
        if (state == Undone) {
            continue;
        }
        if (manifest.value("version"_L1).toInt() == 1 && (state == Started || state == Done)) {
            return {{u"name"_s, name}, {u"repair"_s, manifest.value("repair"_L1)}, {u"date"_s, manifest.value("date"_L1)}, {u"state"_s, state}};
        }
        // One without manifest was interrupted before the repair changed anything.
    }
    return {};
}

QString BackupSet::copyPath(const QString &file) const
{
    return m_folder + u'/' + file;
}

bool BackupSet::store(const QByteArray &content, QJsonObject &item)
{
    const QString file = u"%1.bak"_s.arg(++m_copies, 4, 10, QLatin1Char('0'));
    item.insert(u"copy"_s, file);
    item.insert(u"hash"_s, hashOf(content));
    struct stat owner = {};
    owner.st_mode = 0600;
    owner.st_atim.tv_nsec = UTIME_NOW;
    owner.st_mtim.tv_nsec = UTIME_NOW;
    return m_root->write(copyPath(file), content, owner);
}

bool BackupSet::addFile(const QString &path)
{
    if (!isAllowed(path)) {
        return false;
    }
    QJsonObject item{{u"path"_s, path}};
    const std::optional<struct stat> info = m_root->info(path);
    if (!info) {
        item.insert(u"absent"_s, true);
        m_items.append(item);
        return true;
    }
    const std::optional<QByteArray> content = S_ISREG(info->st_mode) ? m_root->read(path, MaxFile) : std::nullopt;
    if (!content) {
        return false;
    }
    item.insert(u"mode"_s, int(info->st_mode & 07777));
    item.insert(u"owner"_s, qint64(info->st_uid));
    item.insert(u"group"_s, qint64(info->st_gid));
    item.insert(u"modified"_s, qint64(info->st_mtim.tv_sec));
    if (!store(*content, item)) {
        return false;
    }
    m_items.append(item);
    return true;
}

bool BackupSet::addTree(const QString &folder)
{
    QStringList files;
    QStringList folders;
    if (!isAllowed(folder) || !listTree(*m_root, folder, files, folders)) {
        return false;
    }
    QJsonArray trees = m_manifest.value("trees"_L1).toArray();
    trees.append(QJsonObject{{u"path"_s, folder}, {u"folders"_s, QJsonArray::fromStringList(folders)}});
    m_manifest.insert(u"trees"_s, trees);
    return std::all_of(files.begin(), files.end(), [this](const QString &file) {
        return addFile(file);
    });
}

bool BackupSet::addArea(const Area &area)
{
    const std::optional<QByteArray> content = readArea(area);
    QJsonObject item{{u"area"_s, area.id}, {u"offset"_s, area.offset}, {u"length"_s, area.length}};
    if (!content || !store(*content, item)) {
        return false;
    }
    m_items.append(item);
    return true;
}

void BackupSet::setValue(const QString &key, const QJsonValue &value)
{
    m_manifest.insert(key, value);
}

QJsonValue BackupSet::value(const QString &key) const
{
    return m_manifest.value(key);
}

bool BackupSet::save(const QString &state)
{
    m_manifest.insert(u"state"_s, state);
    m_manifest.insert(u"items"_s, m_items);
    struct stat owner = {};
    owner.st_mode = 0600;
    owner.st_atim.tv_nsec = UTIME_NOW;
    owner.st_mtim.tv_nsec = UTIME_NOW;
    return m_root->write(copyPath(u"manifest.json"_s), QJsonDocument(m_manifest).toJson(), owner) && m_root->sync();
}

QJsonObject BackupSet::currentState(const QList<Area> &areas) const
{
    QStringList paths;
    QJsonObject state;
    const QJsonArray trees = m_manifest.value("trees"_L1).toArray();
    for (const QJsonValue &tree : trees) {
        QStringList folders;
        listTree(*m_root, tree.toObject().value("path"_L1).toString(), paths, folders);
    }
    for (const QJsonValue &value : m_items) {
        const QJsonObject item = value.toObject();
        if (const Area *area = findArea(areas, item.value("area"_L1).toString())) {
            const std::optional<QByteArray> content = readArea(*area);
            state.insert("area:"_L1 + area->id, content ? hashOf(*content) : QString());
        } else if (item.contains("path"_L1)) {
            paths.append(item.value("path"_L1).toString());
        }
    }
    paths.removeDuplicates();
    for (const QString &path : std::as_const(paths)) {
        if (const std::optional<QByteArray> content = m_root->read(path, MaxFile)) {
            state.insert(path, hashOf(*content));
        }
    }
    return state;
}

bool BackupSet::finish(const QList<Area> &areas)
{
    m_manifest.insert(u"after"_s, currentState(areas));
    return save(Done);
}

bool BackupSet::isUnchanged(const QList<Area> &areas) const
{
    return m_manifest.value("state"_L1).toString() != Done || m_manifest.value("after"_L1).toObject() == currentState(areas);
}

bool BackupSet::restore(const QList<Area> &areas, QString *detail)
{
    const auto fail = [detail](const QString &what) {
        *detail = u"restore: "_s + what;
        return false;
    };
    // First, everything that could go wrong without having written anything.
    for (const QJsonValue &value : std::as_const(m_items)) {
        const QJsonObject item = value.toObject();
        const QString path = item.value("path"_L1).toString();
        if (item.contains("area"_L1)) {
            const Area *area = findArea(areas, item.value("area"_L1).toString());
            if (!area || area->offset != item.value("offset"_L1).toInteger(-1) || area->length != item.value("length"_L1).toInteger(-1)) {
                return fail(u"the disk is not divided as before"_s);
            }
        } else if (!isAllowed(path)) {
            return fail(path);
        }
        if (!item.value("absent"_L1).toBool()) {
            const QString copy = item.value("copy"_L1).toString();
            const std::optional<QByteArray> content = copy.contains(u'/') ? std::nullopt : m_root->read(copyPath(copy), MaxFile);
            if (!content || hashOf(*content) != item.value("hash"_L1).toString()) {
                return fail(u"damaged copy of "_s + path);
            }
        }
    }

    QStringList known;
    bool ok = true;
    for (const QJsonValue &value : std::as_const(m_items)) {
        const QJsonObject item = value.toObject();
        const QString path = item.value("path"_L1).toString();
        known.append(path);
        if (item.value("absent"_L1).toBool()) {
            ok = m_root->remove(path) && ok;
            continue;
        }
        const QByteArray content = m_root->read(copyPath(item.value("copy"_L1).toString()), MaxFile).value_or(QByteArray());
        if (const Area *area = findArea(areas, item.value("area"_L1).toString())) {
            // Written even if equal in the cache: it is what the firmware reads.
            ok = writeArea(*area, content) && ok;
            continue;
        }
        if (m_root->read(path, MaxFile) == content) {
            continue;
        }
        struct stat info = {};
        info.st_mode = mode_t(item.value("mode"_L1).toInt(0644));
        info.st_uid = uid_t(item.value("owner"_L1).toInteger());
        info.st_gid = gid_t(item.value("group"_L1).toInteger());
        info.st_mtim.tv_sec = item.value("modified"_L1).toInteger();
        info.st_atim = info.st_mtim;
        if (!m_root->createFolder(path.section(u'/', 0, -2)) || !m_root->write(path, content, info)) {
            *detail = u"restore: "_s + path;
            ok = false;
        }
    }
    // What the repair created.
    const QJsonArray trees = m_manifest.value("trees"_L1).toArray();
    for (const QJsonValue &value : trees) {
        const QJsonObject tree = value.toObject();
        QStringList files;
        QStringList folders;
        if (!isAllowed(tree.value("path"_L1).toString()) || !listTree(*m_root, tree.value("path"_L1).toString(), files, folders)) {
            ok = false;
            continue;
        }
        for (const QString &file : std::as_const(files)) {
            if (!known.contains(file)) {
                ok = m_root->remove(file) && ok;
            }
        }
        const QJsonArray before = tree.value("folders"_L1).toArray();
        std::sort(folders.begin(), folders.end(), std::greater<>()); // the inner ones first
        for (const QString &folder : std::as_const(folders)) {
            if (!before.contains(folder)) {
                m_root->removeFolder(folder);
            }
        }
    }
    return ok;
}
}
