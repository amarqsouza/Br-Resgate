#include "repairmount.h"

#include "systemfiles.h"
#include "workspace.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/mount.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
// In the /run of the system while it is mounted, which is in memory.
const QString Own = u"/run/br-resgate"_s;
const QString NameServers = Own + u"/resolv.conf"_s;
const QString PolicyFile = u"/usr/sbin/policy-rc.d"_s;

QByteArray sessionNameServers()
{
    QFile file(u"/etc/resolv.conf"_s);
    return file.open(QIODevice::ReadOnly) ? file.read(65536) : QByteArray();
}
}

RepairMount::~RepairMount()
{
    close();
}

bool RepairMount::open(const QString &device)
{
    const QString folder = u"/run/br-resgate/target"_s;
    const QByteArray target = QFile::encodeName(folder);
    if (!m_folder.isEmpty() || !QDir().mkpath(folder)) {
        return false;
    }
    if (::mount(QFile::encodeName(device).constData(), target.constData(), "ext4", MS_NOSUID | MS_NODEV | MS_NOATIME, "errors=remount-ro") != 0) {
        m_detail = u"mount /: %1"_s.arg(QString::fromLocal8Bit(std::strerror(errno)));
        QDir().rmdir(folder);
        return false;
    }
    m_folder = folder;
    m_files = TargetRoot(folder);
    return m_files.isValid();
}

bool RepairMount::mountInside(const QString &folder, const QString &device, const QString &filesystem)
{
    const bool fat = filesystem == "vfat"_L1;
    return mountAt(folder,
                   QFile::encodeName(device).constData(),
                   fat ? "vfat" : "ext4",
                   MS_NOSUID | MS_NODEV | MS_NOATIME,
                   fat ? "utf8=1,shortname=mixed,umask=0077,errors=remount-ro" : "errors=remount-ro");
}

bool RepairMount::prepareChroot(bool uefi)
{
    if (!mountAt(u"/dev"_s, "/dev", nullptr, MS_BIND, nullptr) || !mountAt(u"/dev/pts"_s, "/dev/pts", nullptr, MS_BIND, nullptr)
        || !mountAt(u"/proc"_s, "proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr)
        || !mountAt(u"/sys"_s, "sysfs", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr)
        // Nothing of the live session, and nothing left on the disk.
        || !mountAt(u"/run"_s, "tmpfs", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755") || !mountAt(u"/tmp"_s, "tmpfs", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777")) {
        return false;
    }
    // The programs ask udev about the disks.
    if (QFile::exists(u"/run/udev"_s) && !mountAt(u"/run/udev"_s, "/run/udev", nullptr, MS_BIND, nullptr)) {
        return false;
    }
    const QString variables = u"/sys/firmware/efi/efivars"_s;
    if (uefi && !QFile::exists(u"/sys/firmware/efi"_s)) {
        // os-prober looks for this folder to decide how to look for Windows: without
        // it, a menu created from a session in BIOS mode would lose Windows.
        // The size is what the packages of GRUB and shim read: only amd64 is supported.
        return mountAt(u"/sys/firmware"_s, "tmpfs", "tmpfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, "mode=0755") && m_files.createFolder(u"/sys/firmware/efi"_s)
            && m_files.write(u"/sys/firmware/efi/fw_platform_size"_s, "64\n");
    }
    return !QFile::exists(variables) || mountAt(variables, "efivarfs", "efivarfs", MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_RDONLY, nullptr);
}

bool RepairMount::preparePackages()
{
    m_environment = {
        {u"DEBIAN_FRONTEND"_s, u"noninteractive"_s},
        {u"DEBCONF_NONINTERACTIVE_SEEN"_s, u"true"_s},
        // The configuration that the person changed stays (specs.md, R4).
        {u"UCF_FORCE_CONFFOLD"_s, u"1"_s},
        {u"APT_LISTCHANGES_FRONTEND"_s, u"none"_s},
        {u"APT_LISTBUGS_FRONTEND"_s, u"none"_s},
        {u"NEEDRESTART_SUSPEND"_s, u"1"_s},
        {u"HOME"_s, u"/root"_s},
        {u"TERM"_s, u"dumb"_s},
    };
    struct stat executable = {};
    executable.st_mode = 0755;
    executable.st_atim.tv_nsec = UTIME_NOW;
    executable.st_mtim.tv_nsec = UTIME_NOW;
    if (!m_files.createFolder(Own) || !m_files.write(Own + u"/policy-rc.d"_s, "#!/bin/sh\nexit 101\n", executable) || !m_files.write(NameServers, sessionNameServers())) {
        m_detail = u"files in memory"_s;
        return false;
    }
    // Mounted over the place, and never written there: if the helper is killed, an
    // empty file that is not a program is all that stays, and nobody obeys it.
    if (!replaceFile(PolicyFile, Own + u"/policy-rc.d"_s)) {
        return false;
    }

    // Usually a link to /run, which is now empty and in memory.
    QString path = u"/etc/resolv.conf"_s;
    for (int links = 0; links < 10; ++links) {
        const QString target = m_files.linkTarget(path);
        if (target.isEmpty()) {
            break;
        }
        path = QDir::cleanPath(target.startsWith(u'/') ? target : path.section(u'/', 0, -2) + u'/' + target);
        while (path.startsWith("/../"_L1)) {
            path.remove(0, 3);
        }
    }
    if (path.startsWith("/run/"_L1) || path.startsWith("/var/run/"_L1)) {
        path.replace("/var/run/"_L1, "/run/"_L1);
        // An empty file to mount on, like in the disk.
        if (!m_files.createFolder(path.section(u'/', 0, -2)) || !m_files.write(path, {})) {
            m_detail = path;
            return false;
        }
    }
    return replaceFile(path, NameServers);
}

void RepairMount::updateNameServers() const
{
    // In its place: a new file would not be the one that is mounted.
    QFile file(m_folder + NameServers);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(sessionNameServers());
    }
}

bool RepairMount::replaceFile(const QString &path, const QString &source)
{
    if (!m_files.exists(path)) {
        if (!m_files.write(path, {})) {
            m_detail = u"%1: cannot be created"_s.arg(path);
            return false;
        }
        m_placeholders.append(path);
    } else if (path == PolicyFile && m_files.fileSize(path) == 0) {
        m_placeholders.append(path); // of a helper that was killed
    }
    const int from = m_files.openFile(source);
    const int to = m_files.openFile(path);
    const QByteArray origin = "/proc/self/fd/" + QByteArray::number(from);
    const QByteArray target = "/proc/self/fd/" + QByteArray::number(to);
    const bool ok = from >= 0 && to >= 0 && ::mount(origin.constData(), target.constData(), nullptr, MS_BIND, nullptr) == 0;
    if (!ok) {
        m_detail = u"mount %1: %2"_s.arg(path, QString::fromLocal8Bit(std::strerror(errno)));
    }
    for (const int fd : {from, to}) {
        if (fd >= 0) {
            ::close(fd);
        }
    }
    if (ok) {
        m_inside.append(m_files.realPath(path));
    }
    return ok;
}

QString RepairMount::language() const
{
    static const QRegularExpression valid(u"^[A-Za-z0-9_.@-]+$"_s);
    const QString language = parseKeyValues(m_files.read(u"/etc/default/locale"_s, 65536).value_or(QByteArray())).value(u"LANG"_s);
    return valid.match(language).hasMatch() ? language : QString();
}

bool RepairMount::mountAt(const QString &folder, const char *source, const char *type, unsigned long flags, const char *options)
{
    if (!m_files.createFolder(folder)) {
        m_detail = u"%1: cannot be created"_s.arg(folder);
        return false;
    }
    // By descriptor: a symbolic link in the system cannot lead the mount outside.
    const int fd = m_files.openFolder(folder);
    const QByteArray target = "/proc/self/fd/" + QByteArray::number(fd);
    const bool ok = fd >= 0 && ::mount(source, target.constData(), type, flags, options) == 0;
    if (!ok) {
        m_detail = u"mount %1: %2"_s.arg(folder, QString::fromLocal8Bit(std::strerror(errno)));
    }
    if (fd >= 0) {
        ::close(fd);
    }
    if (ok) {
        m_inside.append(m_files.realPath(folder));
    }
    return ok;
}

CommandResult RepairMount::run(const QString &program, const QStringList &arguments, int timeoutMs, const QString &language) const
{
    const int fd = m_files.openFolder(u"/"_s);
    if (fd < 0) {
        return {};
    }
    QHash<QString, QString> environment = m_environment;
    if (!language.isEmpty()) {
        environment.insert(u"LANG"_s, language);
    }
    const CommandResult result = runInside(fd, environment, program, arguments, timeoutMs);
    ::close(fd);
    return result;
}

CommandResult RepairMount::runWithSecret(const QString &program, const QStringList &arguments, int timeoutMs, const QByteArray &secret) const
{
    const int fd = m_files.openFolder(u"/"_s);
    if (fd < 0) {
        return {};
    }
    const CommandResult result = runInside(fd, m_environment, program, arguments, timeoutMs, secret);
    ::close(fd);
    return result;
}

bool RepairMount::close()
{
    if (m_folder.isEmpty()) {
        return true;
    }
    // A package may leave something running, against the rules, and it would hold the disk.
    Workspace::endPrograms(m_folder);
    bool ok = true;
    const auto unmount = [&](const QString &folder) {
        const QByteArray path = QFile::encodeName(folder);
        const int fd = ::open(path.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd >= 0) {
            // Says if any write failed, and leaves nothing for a slow disk to do later.
            ok = ::syncfs(fd) == 0 && ok;
            ::close(fd);
        }
        for (int attempt = 0; ::umount2(path.constData(), UMOUNT_NOFOLLOW) != 0; ++attempt) {
            if (errno != EBUSY || attempt == 20) {
                m_detail = u"umount %1: %2"_s.arg(folder, QString::fromLocal8Bit(std::strerror(errno)));
                ok = false;
                ::umount2(path.constData(), MNT_DETACH | UMOUNT_NOFOLLOW);
                break;
            }
            ::usleep(100000);
        }
    };
    if (!m_placeholders.isEmpty()) {
        // The files are the last ones that were mounted.
        while (!m_inside.isEmpty() && !QFileInfo(m_inside.constLast()).isDir()) {
            unmount(m_inside.takeLast());
        }
        while (!m_placeholders.isEmpty()) {
            const QString path = m_placeholders.takeLast();
            if (m_files.fileSize(path) == 0) {
                m_files.remove(path);
            }
        }
    }
    ok = m_files.sync() && ok;
    m_files = TargetRoot();
    m_environment.clear();
    while (!m_inside.isEmpty()) {
        unmount(m_inside.takeLast());
    }
    unmount(m_folder);
    QDir().rmdir(m_folder);
    m_folder.clear();
    return ok;
}
}
