#include "unlockeddisks.h"

#include "encryption.h"
#include "operations.h"
#include "protocol.h"
#include "volumes.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>

#include <algorithm>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
constexpr int MinuteMs = 60 * 1000;
const QString Cryptsetup = u"/usr/sbin/cryptsetup"_s;
// Which ones are open, in case the helper is killed. Never a secret.
const QString Memory = u"/run/br-resgate.open"_s;
const QString UdevRules = u"/run/udev/rules.d/99-br-resgate-crypt.rules"_s;

// Some versions of cryptsetup correct a damaged header just by reading it: until a
// repair is confirmed, the kernel itself refuses to write to the partition.
void protect(const QString &partition, bool readOnly)
{
    const int fd = ::open(QFile::encodeName(partition).constData(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        const int value = readOnly;
        ::ioctl(fd, BLKROSET, &value);
        ::close(fd);
    }
}

bool closeMapping(const QString &name)
{
    for (int attempt = 0; QFile::exists("/dev/mapper/"_L1 + name); ++attempt) {
        if (runCommand(Cryptsetup, {u"close"_s, name}, MinuteMs).ok) {
            break;
        }
        // Someone may still be finding out what it is.
        if (attempt == 20) {
            return false;
        }
        ::usleep(200000);
    }
    return true;
}

void settle()
{
    runCommand(u"/usr/bin/udevadm"_s, {u"settle"_s, u"--timeout=10"_s});
}

// The file manager does not have to offer what is open only for the repair.
void hide(const QStringList &names)
{
    QByteArray rules;
    for (const QString &name : names) {
        rules += "ENV{DM_NAME}==\"" + name.toUtf8() + "\", ENV{UDISKS_IGNORE}=\"1\"\n";
    }
    if (rules.isEmpty()) {
        QFile::remove(UdevRules);
        return;
    }
    QDir().mkpath(u"/run/udev/rules.d"_s);
    QFile file(UdevRules);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(rules);
        file.close();
        file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
    }
    runCommand(u"/usr/bin/udevadm"_s, {u"control"_s, u"--reload"_s});
}

const Volume *findVolume(const QList<Volume> &volumes, const std::function<bool(const Volume &)> &matches)
{
    const auto found = std::find_if(volumes.begin(), volumes.end(), matches);
    return found == volumes.end() ? nullptr : &*found;
}
}

UnlockedDisks::~UnlockedDisks()
{
    close();
}

void UnlockedDisks::removeLeftovers()
{
    QFile file(Memory);
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QStringList lines = QString::fromUtf8(file.readAll()).split(u'\n', Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QString name = line.section(u' ', 0, 0);
        const QString partition = line.section(u' ', 1);
        if (isMappingName(name) && partition.startsWith("/dev/"_L1)) {
            closeMapping(name);
            protect(partition, false);
        }
    }
    QFile::remove(Memory);
    QFile::remove(UdevRules);
}

void UnlockedDisks::remember() const
{
    if (m_disks.empty()) {
        QFile::remove(Memory);
        hide({});
        return;
    }
    QFile file(Memory);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        for (const Disk &disk : m_disks) {
            file.write(disk.name.toUtf8() + ' ' + disk.partition.toUtf8() + '\n');
        }
    }
}

const UnlockedDisks::Disk *UnlockedDisks::find(const QString &partition) const
{
    const auto found = std::find_if(m_disks.begin(), m_disks.end(), [&partition](const Disk &disk) {
        return disk.partition == partition;
    });
    return found == m_disks.end() ? nullptr : &*found;
}

UnlockedDisks::Result UnlockedDisks::open(Disk &disk, bool writable, QString *detail)
{
    protect(disk.partition, !writable);
    QStringList arguments{u"open"_s, u"--type"_s, u"luks"_s, u"--verbose"_s, u"--key-file"_s, u"-"_s};
    if (!writable) {
        arguments.append(u"--readonly"_s);
    }
    arguments.append({disk.partition, disk.name});
    QByteArray secret = disk.secret.copy();
    const CommandResult result = runWithSecret(Cryptsetup, arguments, 10 * MinuteMs, secret);
    Secret::erase(secret);
    if (result.ok) {
        disk.slot = parseUnlockedSlot(result.output + result.errors);
        return Result::Opened;
    }
    protect(disk.partition, false);
    *detail = result.detail;
    constexpr int NoPermission = 2;
    return result.finished && result.exitCode == NoPermission ? Result::WrongSecret : Result::Failed;
}

JobResult UnlockedDisks::ask(Disk disk, const QJsonObject &question, const JobContext &context)
{
    QJsonObject data = question;
    while (true) {
        QString answer = context.askSecret(u"unlock"_s, data);
        if (answer.isEmpty()) {
            return JobResult::failure(Protocol::Error::Cancelled);
        }
        QByteArray password = answer.toUtf8();
        answer.fill(u'\0');
        disk.portable = isPortablePassword(password);
        disk.secret = Secret(password);
        disk.isPassword = true;
        context.progress(u"unlock"_s);
        QString detail;
        switch (open(disk, false, &detail)) {
        case Result::Opened:
            m_disks.push_back(std::move(disk));
            remember();
            return {};
        case Result::WrongSecret:
            data.insert(u"wrong"_s, true);
            break;
        case Result::Failed:
            return JobResult::failure(Protocol::Error::Unlock, detail);
        }
    }
}

bool UnlockedDisks::rename(const QString &partition, const QString &name, QString *detail)
{
    const auto disk = std::find_if(m_disks.begin(), m_disks.end(), [&partition](const Disk &candidate) {
        return candidate.partition == partition;
    });
    if (disk == m_disks.end() || disk->name == name || !isMappingName(name) || QFile::exists("/dev/mapper/"_L1 + name)) {
        return true;
    }
    const QString previous = std::exchange(disk->name, name);
    hide({name});
    if (!closeMapping(previous) || open(*disk, false, detail) != Result::Opened) {
        disk->name = previous;
        return false;
    }
    remember();
    return true;
}

JobResult UnlockedDisks::unlock(const QJsonObject &data, const JobContext &context)
{
    QString detail;
    std::optional<BlockDevices> devices = readDevices(context, &detail);
    if (!devices) {
        return JobResult::failure(Protocol::Error::ToolFailed, detail);
    }
    // Never trusts the request: the device must be one that the helper itself finds now.
    const QString path = data.value("device"_L1).toString();
    const QString uuid = data.value("uuid"_L1).toString();
    QList<Volume> volumes = devices->volumes();
    const Volume *found = findVolume(volumes, [&](const Volume &volume) {
        return !path.isEmpty() && volume.path == path && volume.uuid == uuid;
    });
    if (!found) {
        return JobResult::failure(Protocol::Error::NotFound);
    }
    const Volume chosen = *found;
    // On failure or refusal, only what was open before stays open.
    const size_t before = m_disks.size();
    const auto giveUp = [&](const JobResult &result) {
        while (m_disks.size() > before) {
            closeMapping(m_disks.back().name);
            protect(m_disks.back().partition, false);
            m_disks.pop_back();
        }
        remember();
        return result;
    };
    const auto describe = [&](const Volume &volume, const QString &folder) {
        const Resgate::Disk *disk = devices->disk(volume.disk);
        return QJsonObject{{u"device"_s, volume.path}, {u"size"_s, volume.size}, {u"model"_s, disk ? disk->model : QString()}, {u"folder"_s, folder}, {u"wrong"_s, false}};
    };
    const auto inUse = [](const Volume &volume) {
        return JobResult::failure(Protocol::Error::Mounted, {}, {{u"devices"_s, QJsonArray{volume.opened}}, {u"encrypted"_s, QJsonArray{volume.path}}});
    };

    if (chosen.kind == VolumeKind::Luks && !find(chosen.path)) {
        if (!chosen.opened.isEmpty()) {
            return inUse(chosen); // by the file manager, for example
        }
        // The name that Calamares gives; corrected below, when the system can be read.
        QString name = "luks-"_L1 + chosen.uuid;
        if (!isMappingName(name) || QFile::exists("/dev/mapper/"_L1 + name)) {
            name = u"resgate-%1"_s.arg(::getpid());
        }
        hide({name});
        Disk disk{.partition = chosen.path, .uuid = chosen.uuid, .name = name, .secret = {}};
        if (const JobResult result = ask(std::move(disk), describe(chosen, {}), context); !result.errorCode.isEmpty()) {
            return giveUp(result);
        }
    }

    const auto refresh = [&] {
        settle();
        devices = readDevices(context, &detail);
        volumes = devices ? devices->volumes() : QList<Volume>();
    };
    QString container = chosen.kind == VolumeKind::Luks ? chosen.path : QString();
    const auto rootVolume = [&]() -> std::optional<Volume> {
        const Volume *volume = findVolume(volumes, [&](const Volume &candidate) {
            return container.isEmpty() ? candidate.path == chosen.path : candidate.container == container;
        });
        return volume ? std::optional(*volume) : std::nullopt;
    };
    refresh();
    std::optional<Volume> root = rootVolume();
    std::optional<InstalledSystem> system = root ? identify(*root) : std::nullopt;
    if (!system && !container.isEmpty() && find(chosen.path)->isPassword) {
        // Closed, the partitions of a system look all the same: the person may have chosen
        // the one of the personal files. The password is usually the same.
        const QList<Volume> candidates = volumes;
        for (const Volume &candidate : candidates) {
            const QString name = "luks-"_L1 + candidate.uuid;
            if (candidate.kind != VolumeKind::Luks || candidate.disk != chosen.disk || !candidate.opened.isEmpty() || !isMappingName(name) || QFile::exists("/dev/mapper/"_L1 + name)) {
                continue;
            }
            const Disk *known = find(chosen.path);
            QByteArray password = known->secret.copy();
            hide({known->name, name});
            Disk disk{.partition = candidate.path, .uuid = candidate.uuid, .name = name, .secret = Secret(password), .isPassword = true, .slot = -1, .portable = known->portable};
            if (open(disk, false, &detail) != Result::Opened) {
                continue;
            }
            m_disks.push_back(std::move(disk));
            remember();
            refresh();
            container = candidate.path;
            root = rootVolume();
            system = root ? identify(*root) : std::nullopt;
            if (system) {
                break;
            }
            closeMapping(name);
            protect(candidate.path, false);
            m_disks.pop_back();
            remember();
            container = chosen.path;
        }
    }
    if (system && !root->container.isEmpty()) {
        const QList<EncryptedPart> parts = encryptedParts(*devices, *system);
        const QString name = parts.isEmpty() ? QString() : parts.constFirst().name;
        if (!rename(container, name, &detail)) {
            return giveUp(JobResult::failure(Protocol::Error::Unlock, detail));
        }
        refresh();
        root = rootVolume();
    }
    if (system && root) {
        // What else the system opens when it starts: with its key or with the same
        // password. Only what has files is worth asking for another one.
        const QList<EncryptedPart> parts = encryptedParts(*devices, *system);
        for (const EncryptedPart &part : parts) {
            if (part.partition.path.isEmpty() || part.partition.path == root->container) {
                continue;
            }
            if (find(part.partition.path)) {
                if (!rename(part.partition.path, part.name, &detail)) {
                    return giveUp(JobResult::failure(Protocol::Error::Unlock, detail));
                }
                continue;
            }
            if (!part.partition.opened.isEmpty()) {
                return giveUp(inUse(part.partition));
            }
            hide({part.name});
            Disk disk{.partition = part.partition.path, .uuid = part.partition.uuid, .name = part.name, .secret = {}};
            Result result = Result::WrongSecret;
            if (part.entry.usesKeyFile()) {
                Workspace workspace;
                QByteArray key = openVolume(workspace, *root).read(part.entry.key, 1024 * 1024).value_or(QByteArray());
                if (!key.isEmpty()) {
                    disk.secret = Secret(key);
                    result = open(disk, false, &detail);
                }
            }
            for (size_t index = 0; result == Result::WrongSecret && index < m_disks.size(); ++index) {
                if (m_disks[index].isPassword) {
                    QByteArray password = m_disks[index].secret.copy();
                    disk.secret = Secret(password);
                    disk.isPassword = true;
                    disk.portable = m_disks[index].portable;
                    result = open(disk, false, &detail);
                }
            }
            if (result == Result::Opened) {
                m_disks.push_back(std::move(disk));
                remember();
            } else if (part.folder.startsWith(u'/')) {
                if (const JobResult asked = ask(std::move(disk), describe(part.partition, part.folder), context); !asked.errorCode.isEmpty()) {
                    return giveUp(asked);
                }
            }
        }
        refresh();
        root = rootVolume();
    }
    QStringList names;
    for (const Disk &disk : m_disks) {
        names.append(disk.name);
    }
    hide(names);

    JobResult result = scan(context);
    if (!result.errorCode.isEmpty()) {
        return giveUp(result);
    }
    result.data.insert(u"opened"_s, system && root ? root->path : QString());
    return result;
}

JobResult UnlockedDisks::lock(const JobContext &context)
{
    close();
    settle();
    return scan(context);
}

bool UnlockedDisks::setWritable(bool writable, QString *detail)
{
    for (Disk &disk : m_disks) {
        if (!closeMapping(disk.name)) {
            *detail = u"cryptsetup close "_s + disk.name;
            return false;
        }
    }
    for (Disk &disk : m_disks) {
        if (open(disk, writable, detail) != Result::Opened) {
            return false;
        }
    }
    settle();
    return true;
}

void UnlockedDisks::close()
{
    while (!m_disks.empty()) {
        closeMapping(m_disks.back().name);
        protect(m_disks.back().partition, false);
        m_disks.pop_back();
        remember();
    }
}
}
