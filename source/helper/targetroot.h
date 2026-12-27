#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <optional>
#include <sys/stat.h>
#include <sys/statvfs.h>

namespace Resgate
{
// Reads files of the examined system. The kernel resolves every path, symbolic
// links included, inside that system: a link to /etc/shadow there never reaches
// the live session's own file. Move-only; owns the folder descriptor.
class TargetRoot
{
public:
    TargetRoot() = default;
    explicit TargetRoot(const QString &folder);
    TargetRoot(TargetRoot &&other) noexcept;
    TargetRoot &operator=(TargetRoot &&other) noexcept;
    ~TargetRoot();

    bool isValid() const
    {
        return m_fd >= 0;
    }
    // Empty when it is not a regular file, cannot be read or is over the limit.
    std::optional<QByteArray> read(const QString &path, qint64 limit = 64 * 1024 * 1024) const;
    // The first bytes, however large the file is.
    std::optional<QByteArray> readStart(const QString &path, qint64 size) const;
    bool exists(const QString &path) const;
    // -1 when it is not a regular file.
    qint64 fileSize(const QString &path) const;
    // Names, in order; empty when it is not a folder.
    QStringList list(const QString &path) const;
    std::optional<struct statvfs> space(const QString &path = QStringLiteral("/")) const;
    // Where a folder or file really is, seen from outside, with its links resolved inside; empty on failure.
    QString realPath(const QString &path) const;
    // The writing part. Everything fails on a read-only mount, which is how the
    // examination opens them. Symbolic links are resolved inside the root, and the
    // last part of the path is never followed.
    std::optional<struct stat> info(const QString &path) const;
    // What a symbolic link says, without following it; empty when it is not one.
    QString linkTarget(const QString &path) const;
    bool createFolder(const QString &path, mode_t mode = 0755) const;
    // Replaces the file at once, or not at all, and waits until it is on the disk.
    // like: owner, permissions and date to use; without it, root and 0644.
    bool write(const QString &path, const QByteArray &content, const std::optional<struct stat> &like = {}) const;
    bool remove(const QString &path) const;
    bool removeFolder(const QString &path) const;
    bool sync() const;

    // O_PATH descriptors, to mount on them; -1 on failure. The caller closes them.
    int openFolder(const QString &path) const;
    int openFile(const QString &path) const;

private:
    bool unlink(const QString &path, int flags) const;
    int open(const QString &path, int flags) const;

    int m_fd = -1;
};
}
