#include "targetroot.h"

#include <QFile>

#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
QByteArray readUpTo(int fd, qint64 size)
{
    QByteArray content;
    char buffer[65536];
    while (content.size() < size) {
        const ssize_t count = ::read(fd, buffer, size_t(qMin<qint64>(sizeof buffer, size - content.size())));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            break;
        }
        content.append(buffer, count);
    }
    return content;
}

QString parentOf(const QString &path)
{
    const QString parent = path.section(u'/', 0, -2);
    return parent.isEmpty() ? u"/"_s : parent;
}

QByteArray nameOf(const QString &path)
{
    return QFile::encodeName(path.section(u'/', -1));
}

bool isRegular(int fd, struct stat &info)
{
    return ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
}
}

TargetRoot::TargetRoot(const QString &folder)
    : m_fd(::open(QFile::encodeName(folder).constData(), O_PATH | O_DIRECTORY | O_CLOEXEC))
{
}

TargetRoot::TargetRoot(TargetRoot &&other) noexcept
    : m_fd(std::exchange(other.m_fd, -1))
{
}

TargetRoot &TargetRoot::operator=(TargetRoot &&other) noexcept
{
    std::swap(m_fd, other.m_fd);
    return *this;
}

TargetRoot::~TargetRoot()
{
    if (m_fd >= 0) {
        ::close(m_fd);
    }
}

int TargetRoot::open(const QString &path, int flags) const
{
    if (m_fd < 0) {
        return -1;
    }
    struct open_how how = {};
    how.flags = quint64(flags | O_CLOEXEC);
    how.resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS;
    const QByteArray name = QFile::encodeName(path);
    long fd = -1;
    // EAGAIN: something was renamed or mounted meanwhile, and the kernel asks to repeat.
    for (int attempt = 0; attempt < 10; ++attempt) {
        fd = ::syscall(SYS_openat2, m_fd, name.constData(), &how, sizeof how);
        if (fd >= 0 || (errno != EAGAIN && errno != EINTR)) {
            break;
        }
    }
    return int(fd);
}

std::optional<QByteArray> TargetRoot::read(const QString &path, qint64 limit) const
{
    // O_NONBLOCK: a named pipe in the place of the file must not hang the helper.
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) {
        return std::nullopt;
    }
    std::optional<QByteArray> content;
    struct stat info;
    if (isRegular(fd, info) && info.st_size <= limit) {
        content = readUpTo(fd, limit);
        // Shorter than its size: a read error of the disk.
        if (content->size() < info.st_size) {
            content.reset();
        }
    }
    ::close(fd);
    return content;
}

std::optional<QByteArray> TargetRoot::readStart(const QString &path, qint64 size) const
{
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) {
        return std::nullopt;
    }
    std::optional<QByteArray> content;
    struct stat info;
    if (isRegular(fd, info)) {
        content = readUpTo(fd, size);
    }
    ::close(fd);
    return content;
}

bool TargetRoot::exists(const QString &path) const
{
    const int fd = open(path, O_PATH);
    if (fd < 0) {
        return false;
    }
    ::close(fd);
    return true;
}

qint64 TargetRoot::fileSize(const QString &path) const
{
    const int fd = open(path, O_PATH);
    if (fd < 0) {
        return -1;
    }
    struct stat info;
    const qint64 size = isRegular(fd, info) ? info.st_size : -1;
    ::close(fd);
    return size;
}

QStringList TargetRoot::list(const QString &path) const
{
    QStringList names;
    const int fd = open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) {
        return names;
    }
    DIR *folder = ::fdopendir(fd);
    if (!folder) {
        ::close(fd);
        return names;
    }
    while (const dirent *entry = ::readdir(folder)) {
        const QString name = QFile::decodeName(entry->d_name);
        if (name != QLatin1StringView(".") && name != QLatin1StringView("..")) {
            names.append(name);
        }
    }
    ::closedir(folder);
    names.sort();
    return names;
}

std::optional<struct statvfs> TargetRoot::space(const QString &path) const
{
    const int fd = openFolder(path);
    if (fd < 0) {
        return std::nullopt;
    }
    struct statvfs info;
    const bool ok = ::fstatvfs(fd, &info) == 0;
    ::close(fd);
    return ok ? std::optional(info) : std::nullopt;
}

QString TargetRoot::realPath(const QString &path) const
{
    const int fd = open(path, O_PATH);
    if (fd < 0) {
        return {};
    }
    const QString real = QFile::symLinkTarget(u"/proc/self/fd/%1"_s.arg(fd));
    ::close(fd);
    return real;
}

std::optional<struct stat> TargetRoot::info(const QString &path) const
{
    const int folder = openFolder(parentOf(path));
    struct stat info;
    const bool ok = folder >= 0 && ::fstatat(folder, nameOf(path).constData(), &info, AT_SYMLINK_NOFOLLOW) == 0;
    if (folder >= 0) {
        ::close(folder);
    }
    return ok ? std::optional(info) : std::nullopt;
}

QString TargetRoot::linkTarget(const QString &path) const
{
    const int folder = openFolder(parentOf(path));
    if (folder < 0) {
        return {};
    }
    char target[4096];
    const ssize_t length = ::readlinkat(folder, nameOf(path).constData(), target, sizeof target);
    ::close(folder);
    return length > 0 ? QFile::decodeName(QByteArray(target, length)) : QString();
}

bool TargetRoot::createFolder(const QString &path, mode_t mode) const
{
    if (exists(path)) {
        const int fd = openFolder(path);
        if (fd >= 0) {
            ::close(fd);
        }
        return fd >= 0;
    }
    const QString parent = parentOf(path);
    if (parent == path || !createFolder(parent, mode)) {
        return false;
    }
    const int folder = openFolder(parent);
    if (folder < 0) {
        return false;
    }
    const QByteArray name = nameOf(path);
    // chmod: the umask of the helper is stricter.
    const bool ok = ::mkdirat(folder, name.constData(), mode) == 0 && (::fchmodat(folder, name.constData(), mode, 0) == 0 || errno == EPERM);
    ::close(folder);
    return ok;
}

bool TargetRoot::write(const QString &path, const QByteArray &content, const std::optional<struct stat> &like) const
{
    const int folder = openFolder(parentOf(path));
    if (folder < 0) {
        return false;
    }
    const QByteArray name = nameOf(path);
    const QByteArray temporary = "br-resgate.new";
    struct stat current;
    bool ok = !name.isEmpty() && (::fstatat(folder, name.constData(), &current, AT_SYMLINK_NOFOLLOW) != 0 || S_ISREG(current.st_mode));
    if (ok) {
        ::unlinkat(folder, temporary.constData(), 0); // of an interrupted repair
        const int fd = ::openat(folder, temporary.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        ok = fd >= 0;
        for (qsizetype written = 0; ok && written < content.size();) {
            const ssize_t count = ::write(fd, content.constData() + written, size_t(content.size() - written));
            if (count < 0 && errno != EINTR) {
                ok = false;
            }
            written += qMax<ssize_t>(count, 0);
        }
        if (ok) {
            // FAT has neither owners nor permissions and says EPERM.
            ok = (::fchown(fd, like ? like->st_uid : 0, like ? like->st_gid : 0) == 0 || errno == EPERM)
                && (::fchmod(fd, like ? like->st_mode & 07777 : 0644) == 0 || errno == EPERM);
            if (like) {
                const struct timespec times[2] = {like->st_atim, like->st_mtim};
                ::futimens(fd, times);
            }
            ok = ok && ::fsync(fd) == 0;
        }
        if (fd >= 0) {
            ok = ::close(fd) == 0 && ok;
        }
        ok = ok && ::renameat(folder, temporary.constData(), folder, name.constData()) == 0;
        if (!ok) {
            ::unlinkat(folder, temporary.constData(), 0);
        }
    }
    ::close(folder);
    return ok;
}

bool TargetRoot::remove(const QString &path) const
{
    return unlink(path, 0);
}

bool TargetRoot::removeFolder(const QString &path) const
{
    return unlink(path, AT_REMOVEDIR);
}

bool TargetRoot::unlink(const QString &path, int flags) const
{
    const int folder = openFolder(parentOf(path));
    if (folder < 0) {
        return errno == ENOENT;
    }
    const bool ok = ::unlinkat(folder, nameOf(path).constData(), flags) == 0 || errno == ENOENT;
    ::close(folder);
    return ok;
}

bool TargetRoot::sync() const
{
    const int fd = open(u"/"_s, O_RDONLY | O_DIRECTORY);
    const bool ok = fd >= 0 && ::syncfs(fd) == 0;
    if (fd >= 0) {
        ::close(fd);
    }
    return ok;
}

int TargetRoot::openFolder(const QString &path) const
{
    return open(path, O_PATH | O_DIRECTORY);
}

int TargetRoot::openFile(const QString &path) const
{
    struct stat info;
    const int fd = open(path, O_PATH);
    if (fd >= 0 && !isRegular(fd, info)) {
        ::close(fd);
        return -1;
    }
    return fd;
}
}
