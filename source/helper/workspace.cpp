#include "workspace.h"

#include "commandrunner.h"

#include <QDir>
#include <QFile>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <optional>
#include <fcntl.h>
#include <linux/loop.h>
#include <sched.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
const QString Folder = u"/run/br-resgate"_s;
const QString Dmsetup = u"/usr/sbin/dmsetup"_s;
constexpr QLatin1StringView SnapshotPrefix{"br-resgate-"};
// In memory, like all of /run. Keeps the desktop from offering the snapshots as
// new disks, and the by-uuid links pointing to the real partitions.
const QString UdevRules = u"/run/udev/rules.d/99-br-resgate.rules"_s;

int nextNumber()
{
    static int number = 0;
    return ++number;
}

QByteArray mountOptions(const QString &filesystem)
{
    if (filesystem == "ext4"_L1) {
        // errors=continue: a damaged file system may ask for a kernel panic.
        return "noload,errors=continue";
    }
    if (filesystem == "xfs"_L1) {
        return "norecovery";
    }
    if (filesystem == "btrfs"_L1) {
        return "rescue=nologreplay";
    }
    return {};
}

void writeUdevRules()
{
    if (QFile::exists(UdevRules) || !QDir().mkpath(u"/run/udev/rules.d"_s)) {
        return;
    }
    QFile rules(UdevRules);
    if (rules.open(QIODevice::WriteOnly)) {
        rules.write("ENV{DM_NAME}==\"br-resgate-*\", ENV{UDISKS_IGNORE}=\"1\", OPTIONS+=\"link_priority=-100\"\n"
                    "KERNEL==\"loop[0-9]*\", ENV{UDISKS_IGNORE}=\"1\", OPTIONS+=\"link_priority=-100\"\n");
        rules.close();
        rules.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
    }
}

// A loop device that the kernel removes by itself when nothing uses it any more,
// even if the helper is killed: losetup can only ask for that in a second step.
// It has to be in use, mounted or in a snapshot, before this object ends.
class LoopDevice
{
public:
    enum Access { ReadOnly, ReadWrite };

    LoopDevice(const QString &file, Access access)
    {
        const int flags = (access == ReadOnly ? O_RDONLY : O_RDWR) | O_CLOEXEC;
        const int backing = ::open(QFile::encodeName(file).constData(), flags);
        const int control = ::open("/dev/loop-control", O_RDWR | O_CLOEXEC);
        // Another program may take the free number first: then the kernel says EBUSY.
        for (int attempt = 0; backing >= 0 && control >= 0 && m_fd < 0 && attempt < 20; ++attempt) {
            const int number = ::ioctl(control, LOOP_CTL_GET_FREE);
            if (number < 0) {
                break;
            }
            const QByteArray path = "/dev/loop" + QByteArray::number(number);
            const int loop = ::open(path.constData(), flags);
            if (loop < 0) {
                break;
            }
            struct loop_config config = {};
            config.fd = quint32(backing);
            config.info.lo_flags = LO_FLAGS_AUTOCLEAR | (access == ReadOnly ? LO_FLAGS_READ_ONLY : 0);
            if (::ioctl(loop, LOOP_CONFIGURE, &config) == 0) {
                m_fd = loop;
                m_path = QString::fromLatin1(path);
                break;
            }
            const bool taken = errno == EBUSY;
            ::close(loop);
            if (!taken) {
                break;
            }
        }
        if (backing >= 0) {
            ::close(backing);
        }
        if (control >= 0) {
            ::close(control);
        }
    }
    ~LoopDevice()
    {
        if (m_fd >= 0) {
            ::close(m_fd);
        }
    }
    Q_DISABLE_COPY_MOVE(LoopDevice)

    // Empty on failure.
    QString path() const
    {
        return m_path;
    }

private:
    int m_fd = -1;
    QString m_path;
};

qint64 availableMemory()
{
    QFile file(u"/proc/meminfo"_s);
    if (file.open(QIODevice::ReadOnly)) {
        const QList<QByteArray> lines = file.readAll().split('\n');
        for (const QByteArray &line : lines) {
            if (line.startsWith("MemAvailable:")) {
                return line.sliced(13).simplified().split(' ').constFirst().toLongLong() * 1024;
            }
        }
    }
    return 0;
}

// The kernel settings of the write cache of a disk; empty if unknown.
QString cacheFolder(const QString &device)
{
    struct stat info;
    if (::stat(QFile::encodeName(device).constData(), &info) != 0 || !S_ISBLK(info.st_mode)) {
        return {};
    }
    const QString block = u"/sys/dev/block/%1:%2"_s.arg(major(info.st_rdev)).arg(minor(info.st_rdev));
    // The cache belongs to the disk, not to the partition.
    QFile number(QFile::exists(block + "/partition"_L1) ? block + "/../dev"_L1 : block + "/dev"_L1);
    return number.open(QIODevice::ReadOnly) ? u"/sys/class/bdi/"_s + QString::fromLatin1(number.readAll().trimmed()) : QString();
}

QByteArray replaceSetting(const QString &path, const QByteArray &value)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite | QIODevice::Unbuffered)) {
        return {};
    }
    const QByteArray previous = file.readAll().trimmed();
    file.seek(0);
    return file.write(value) == value.size() ? previous : QByteArray();
}

QString failure(const char *what)
{
    return QString::fromLatin1(what) + ": "_L1 + QString::fromLocal8Bit(std::strerror(errno));
}
}

Workspace::Preparation Workspace::prepareProcess(QString *detail)
{
    // Held until the process ends.
    const int lock = ::open("/run/br-resgate.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock < 0) {
        *detail = failure("lock");
        return Preparation::Failed;
    }
    if (::flock(lock, LOCK_EX | LOCK_NB) != 0) {
        ::close(lock);
        return Preparation::OtherCopyRunning;
    }
    const QByteArray folder = QFile::encodeName(Folder);
    const QByteArray size = "mode=0700,size=" + QByteArray::number(qMax<qint64>(availableMemory() / 3, 64 * 1024 * 1024));
    // Slave: disks unmounted in the session are released here too, and nothing mounted here shows there.
    if (::unshare(CLONE_NEWNS) != 0 || ::mount(nullptr, "/", nullptr, MS_REC | MS_SLAVE, nullptr) != 0) {
        *detail = failure("namespace");
        return Preparation::Failed;
    }
    if ((::mkdir(folder.constData(), 0700) != 0 && errno != EEXIST)
        || ::mount("br-resgate", folder.constData(), "tmpfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, size.constData()) != 0) {
        *detail = failure("tmpfs");
        return Preparation::Failed;
    }
    return Preparation::Ready;
}

void Workspace::removeLeftovers()
{
    // Those of a repair whose helper was killed. Only they can have this root, and
    // the lock says that no other helper is working.
    endPrograms(Folder + "/target"_L1);
    const CommandResult devices = runCommand(Dmsetup, {u"ls"_s});
    const QStringList lines = QString::fromUtf8(devices.output).split(u'\n', Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QString name = line.section(u'\t', 0, 0);
        if (devices.ok && name.startsWith(SnapshotPrefix)) {
            runCommand(Dmsetup, {u"remove"_s, u"--retry"_s, name});
        }
    }
    QFile::remove(UdevRules);
}

void Workspace::endPrograms(const QString &root)
{
    for (int attempt = 0; attempt < 50; ++attempt) {
        bool found = false;
        const QStringList processes = QDir(u"/proc"_s).entryList({u"[1-9]*"_s}, QDir::Dirs);
        for (const QString &process : processes) {
            const QString processRoot = QFile::symLinkTarget(u"/proc/%1/root"_s.arg(process));
            if (processRoot == root || processRoot.startsWith(root + " ("_L1)) {
                ::kill(process.toInt(), SIGKILL);
                found = true;
            }
        }
        if (!found) {
            break;
        }
        ::usleep(100000);
    }
}

Workspace::~Workspace()
{
    clear();
}

TargetRoot Workspace::mount(const QString &device, const QString &filesystem)
{
    const QString folder = u"%1/mount-%2"_s.arg(Folder).arg(nextNumber());
    if (!QDir().mkpath(folder)) {
        return {};
    }
    if (!mountOn(QFile::encodeName(folder), device, filesystem)) {
        QDir().rmdir(folder);
        return {};
    }
    m_folders.append(folder);
    return TargetRoot(folder);
}

TargetRoot Workspace::openMounted(const QString &mountPoint)
{
    const QString folder = u"%1/mount-%2"_s.arg(Folder).arg(nextNumber());
    const QByteArray target = QFile::encodeName(folder);
    if (!QDir().mkpath(folder)) {
        return {};
    }
    if (::mount(QFile::encodeName(mountPoint).constData(), target.constData(), nullptr, MS_BIND, nullptr) != 0) {
        QDir().rmdir(folder);
        return {};
    }
    m_folders.append(folder);
    // Only this view becomes read-only; the session's mount stays as it is.
    if (::mount(nullptr, target.constData(), nullptr, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOATIME | MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr) != 0) {
        return {};
    }
    return TargetRoot(folder);
}

bool Workspace::mountOn(const QByteArray &target, const QString &device, const QString &filesystem)
{
    // A snapshot already keeps the writes in memory.
    const bool real = !m_snapshots.contains(device);
    QString source = device;
    std::optional<LoopDevice> loop;
    if (real) {
        writeUdevRules();
        source = loop.emplace(device, LoopDevice::ReadOnly).path();
        if (source.isEmpty()) {
            return false;
        }
    }
    // The name that lsblk gives and the one of the driver in the kernel.
    const QByteArray type = filesystem == "ntfs"_L1 ? "ntfs3" : filesystem.toLatin1();
    return ::mount(QFile::encodeName(source).constData(),
                            target.constData(),
                            type.constData(),
                            MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC,
                            mountOptions(filesystem).constData())
        == 0;
}

bool Workspace::mountInside(const TargetRoot &root, const QString &folder, const QString &device, const QString &filesystem)
{
    // By descriptor: a symbolic link in the examined system cannot lead the mount elsewhere.
    const int fd = root.openFolder(folder);
    if (fd < 0) {
        return false;
    }
    const bool ok = mountOn("/proc/self/fd/" + QByteArray::number(fd), device, filesystem);
    ::close(fd);
    // Undone together with the root, in clear().
    return ok;
}

QString Workspace::createSnapshot(const QString &device, qint64 size, bool inUse)
{
    writeUdevRules();
    const int number = nextNumber();
    const QString file = u"%1/writes-%2"_s.arg(Folder).arg(number);
    struct statvfs memory;
    QFile writes(file);
    // Sparse: it uses memory only for what is really written.
    if (::statvfs(QFile::encodeName(Folder).constData(), &memory) != 0 || !writes.open(QIODevice::WriteOnly)
        || !writes.resize(qint64(memory.f_bavail) * qint64(memory.f_frsize))) {
        QFile::remove(file);
        return {};
    }
    writes.close();
    m_files.append(file);

    const LoopDevice loop(file, LoopDevice::ReadWrite);
    if (loop.path().isEmpty()) {
        return {};
    }
    const QString name = SnapshotPrefix + QString::number(::getpid()) + u'-' + QString::number(number);
    // The device mapper refuses a mounted partition, but not a read-only loop over it.
    std::optional<LoopDevice> origin;
    if (inUse && origin.emplace(device, LoopDevice::ReadOnly).path().isEmpty()) {
        return {};
    }
    // N: not persistent. The snapshot target opens the origin only for reading.
    const QString table = u"0 %1 snapshot %2 %3 N 8"_s.arg(size / 512).arg(origin ? origin->path() : device, loop.path());
    const CommandResult created = runCommand(Dmsetup, {u"create"_s, name, u"--table"_s, table});
    if (!created.ok) {
        return {};
    }
    const QString path = "/dev/mapper/"_L1 + name;
    m_snapshots.append(path);
    return path;
}

QString Workspace::temporaryFile()
{
    m_files.append(u"%1/file-%2"_s.arg(Folder).arg(nextNumber()));
    return m_files.constLast();
}

QString Workspace::mountWritable(const QString &device, const QString &filesystem)
{
    const QString folder = u"%1/mount-%2"_s.arg(Folder).arg(nextNumber());
    if (!m_writable.isEmpty() || !QDir().mkpath(folder)) {
        return {};
    }
    QByteArray type = filesystem.toLatin1();
    QByteArray options;
    if (filesystem == "vfat"_L1) {
        options = "utf8=1,shortname=mixed,errors=remount-ro";
    } else if (filesystem == "exfat"_L1) {
        options = "iocharset=utf8,errors=remount-ro";
    } else if (filesystem == "ntfs"_L1) {
        // Refuses by itself a disk that Windows did not close properly.
        type = "ntfs3";
        options = "iocharset=utf8,windows_names";
    }
    if (::mount(QFile::encodeName(device).constData(), QFile::encodeName(folder).constData(), type.constData(), MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_NOATIME, options.constData()) != 0) {
        QDir().rmdir(folder);
        return {};
    }
    m_writable = folder;
    // Without this, a slow USB drive seems to receive gigabytes at once: the progress
    // would reach the end long before the copy, and cancelling would take minutes.
    if (const QString cache = cacheFolder(device); !cache.isEmpty()) {
        for (const auto &[name, value] : {std::pair{"/max_bytes"_L1, "67108864"}, std::pair{"/strict_limit"_L1, "1"}}) {
            const QByteArray previous = replaceSetting(cache + name, value);
            if (!previous.isEmpty()) {
                m_cacheSettings.append({cache + name, previous});
            }
        }
    }
    return folder;
}

bool Workspace::syncWritable() const
{
    const int fd = ::open(QFile::encodeName(m_writable).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    // syncfs reports write errors that no program was told about.
    const bool ok = fd >= 0 && ::syncfs(fd) == 0;
    if (fd >= 0) {
        ::close(fd);
    }
    return ok;
}

bool Workspace::finishWritable()
{
    if (m_writable.isEmpty()) {
        return true;
    }
    const QByteArray folder = QFile::encodeName(m_writable);
    bool ok = syncWritable();
    if (::umount2(folder.constData(), UMOUNT_NOFOLLOW) != 0) {
        ok = false;
        ::umount2(folder.constData(), MNT_DETACH | UMOUNT_NOFOLLOW);
    }
    while (!m_cacheSettings.isEmpty()) {
        const auto [path, value] = m_cacheSettings.takeLast();
        replaceSetting(path, value);
    }
    QDir().rmdir(m_writable);
    m_writable.clear();
    return ok;
}

bool Workspace::isSnapshotValid(const QString &snapshot)
{
    const CommandResult status = runCommand(Dmsetup, {u"status"_s, snapshot.section(u'/', -1)});
    return status.ok && !status.output.contains("Invalid") && !status.output.contains("Overflow");
}

void Workspace::clear()
{
    finishWritable();
    while (!m_folders.isEmpty()) {
        const QString folder = m_folders.takeLast();
        // MNT_DETACH also takes what mountInside() put in there.
        ::umount2(QFile::encodeName(folder).constData(), MNT_DETACH | UMOUNT_NOFOLLOW);
        QDir().rmdir(folder);
    }
    while (!m_snapshots.isEmpty()) {
        runCommand(Dmsetup, {u"remove"_s, u"--retry"_s, m_snapshots.takeLast().section(u'/', -1)});
    }
    while (!m_files.isEmpty()) {
        QFile::remove(m_files.takeLast());
    }
    QFile::remove(UdevRules);
}
}
