#include "encryptionrepair.h"

#include "backupset.h"
#include "bootfiles.h"
#include "protocol.h"
#include "repairmount.h"
#include "unlockeddisks.h"
#include "volumes.h"

#include <QDateTime>
#include <QJsonArray>

#include <algorithm>
#include <sys/random.h>

using namespace Qt::StringLiterals;

namespace Resgate::EncryptionRepair
{
namespace
{
constexpr int MinuteMs = 60 * 1000;
constexpr qint64 MiB = 1024 * 1024;
constexpr qsizetype KeySize = 2048; // as Calamares
const QString Cryptsetup = u"/usr/sbin/cryptsetup"_s;
const QString Table = u"/etc/crypttab"_s;
const QString HookSettings = u"/etc/cryptsetup-initramfs/conf-hook"_s;
const QString MaskSettings = u"/etc/initramfs-tools/conf.d/br-resgate-umask"_s;
const QString KeyHook = u"/usr/share/initramfs-tools/hooks/encrypt_hook"_s;
const QString GrubDefaults = u"/etc/default/grub"_s;

void removeKeyScript(CrypttabEntry &entry)
{
    entry.options.removeIf([](const QString &option) {
        return option.startsWith("keyscript="_L1);
    });
}

bool isSame(const CrypttabEntry &left, const CrypttabEntry &right)
{
    return left.line == right.line && left.name == right.name && left.device == right.device && left.key == right.key && left.options == right.options;
}

// What each line has to say, and what else is needed for it to work.
Plan decide(const EncryptionSetup &setup, bool withoutKey)
{
    Plan plan;
    const EncryptedVolume *root = setup.root();
    // A file that already opens one of them stays: another one would close it.
    const bool usable = setup.standardKeyWorks || std::any_of(setup.volumes.begin(), setup.volumes.end(), [](const EncryptedVolume &volume) {
        return volume.part.entry.key == StandardKey && volume.key == KeyState::Works;
    });
    bool keyInUse = false;
    for (const EncryptedVolume &volume : setup.volumes) {
        const EncryptedPart &part = volume.part;
        if (part.partition.path.isEmpty()) {
            continue;
        }
        CrypttabEntry wanted = part.entry;
        const bool isRoot = &volume == root;
        if (wanted.line == 0) {
            wanted = {part.name, {}, setup.bootInside && usable ? QString(StandardKey) : u"none"_s, {u"luks"_s}, 0};
        }
        if (part.assumed || part.entry.line == 0) {
            wanted.device = "UUID="_L1 + part.partition.uuid;
        }
        wanted.name = part.name;
        const bool lost = part.entry.usesKeyFile() && (volume.key == KeyState::Missing || volume.key == KeyState::Refused);
        const auto useStandardKey = [&] {
            wanted.key = StandardKey;
            keyInUse = true;
            // Without a secret that opens it, there is no way to register another one.
            if (!(isRoot ? setup.standardKeyWorks : part.entry.key == StandardKey && volume.key == KeyState::Works) && !part.partition.opened.isEmpty()) {
                plan.keyFor.append(part.partition.path);
            }
        };
        if (isRoot && !setup.bootInside) {
            // Whoever took the disk would find the key in /boot, which is not encrypted.
            wanted.key = u"none"_s;
        } else if (isRoot && (lost || (!part.entry.usesKeyFile() && !part.entry.keyScript().isEmpty()))) {
            if (withoutKey && !setup.standardKeyWorks) {
                wanted.key = u"none"_s;
            } else {
                useStandardKey();
            }
        } else if (!isRoot && lost) {
            if (setup.bootInside && !withoutKey && part.entry.key == StandardKey && !part.partition.opened.isEmpty()) {
                useStandardKey();
            } else {
                wanted.key = u"none"_s;
            }
        }
        if (!wanted.usesKeyFile()) {
            removeKeyScript(wanted);
        }
        if (isRoot && wanted.usesKeyFile() && !setup.takesKey(wanted)) {
            // The way of Debian: its hook takes the file, without a program in between.
            removeKeyScript(wanted);
            plan.pattern = setup.takesKey(wanted) ? QString() : wanted.key;
            plan.privateInitramfs = !setup.privateInitramfs;
        }
        if (!isSame(wanted, part.entry)) {
            plan.lines.append(wanted);
        }
    }
    plan.newKey = keyInUse && !usable;
    plan.packages = setup.missingPackages;
    if (root) {
        plan.cryptodisk = setup.bootInside && !setup.cryptodisk;
        plan.removeHook = setup.bootInside ? QString() : setup.keyHook;
        if (setup.bootInside && !setup.passwordForGrub && root->passwordSlot >= 0) {
            plan.convert = root->part.partition.path;
            plan.slot = root->passwordSlot;
        }
    }
    return plan;
}

bool changesStartup(const Plan &plan, const EncryptionSetup &setup)
{
    return !plan.lines.isEmpty() || !plan.keyFor.isEmpty() || !plan.pattern.isEmpty() || !plan.packages.isEmpty() || !plan.removeHook.isEmpty() || setup.keyExposed || !setup.kernelsWithoutSupport.isEmpty()
        || !setup.kernelsWithoutKey.isEmpty() || !setup.kernelsOutdated.isEmpty();
}

QStringList addKeyArguments(const QString &partition, const QString &file)
{
    // Random and long: many iterations would only make the start slower.
    return {u"luksAddKey"_s, u"--pbkdf"_s, u"pbkdf2"_s, u"--pbkdf-force-iterations"_s, u"1000"_s, u"--key-file"_s, u"-"_s, partition, file};
}

QStringList convertArguments(const Plan &plan)
{
    return {u"luksConvertKey"_s, u"--key-slot"_s, QString::number(plan.slot), u"--pbkdf"_s, u"pbkdf2"_s, u"--key-file"_s, u"-"_s, plan.convert};
}

// slot: -1 for any of them.
bool opens(const QString &partition, const QByteArray &secret, int slot = -1)
{
    QStringList arguments{u"open"_s, u"--test-passphrase"_s, u"--type"_s, u"luks"_s, u"--key-file"_s, u"-"_s};
    if (slot >= 0) {
        arguments.append({u"--key-slot"_s, QString::number(slot)});
    }
    return runWithSecret(Cryptsetup, arguments + QStringList{partition}, 10 * MinuteMs, secret).ok;
}

// Names of the files; empty if any of them could not be written and read again.
QStringList backUpHeaders(const Plan &plan, const EncryptionSetup &setup, QString *detail)
{
    Workspace workspace;
    const QString folder = workspace.mountWritable(plan.destination.path, plan.destination.filesystem);
    if (folder.isEmpty()) {
        *detail = u"mount "_s + plan.destination.path;
        return {};
    }
    QStringList names;
    const QString date = QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmmss"_s);
    for (const EncryptedVolume &volume : setup.volumes) {
        const Volume &partition = volume.part.partition;
        if (partition.path.isEmpty() || (!plan.keyFor.contains(partition.path) && plan.convert != partition.path)) {
            continue;
        }
        const QString name = u"br-resgate-%1-%2.luks"_s.arg(partition.uuid.left(8), date);
        const QString path = folder + u'/' + name;
        const CommandResult copied = runCommand(Cryptsetup, {u"luksHeaderBackup"_s, partition.path, u"--header-backup-file"_s, path}, 10 * MinuteMs);
        const LuksHeader header = copied.ok ? parseLuksDump(runCommand(Cryptsetup, {u"luksDump"_s, path}, MinuteMs).output) : LuksHeader();
        if (header.version == 0 || header.keySlots.size() != volume.header.keySlots.size()) {
            *detail = copied.ok ? u"luksDump "_s + name : copied.detail;
            return {};
        }
        names.append(name);
    }
    if (!workspace.finishWritable()) {
        *detail = u"sync "_s + plan.destination.path;
        return {};
    }
    return names;
}

// The files and the key: everything, or nothing.
JobResult changeSystem(const Plan &plan, Diagnosis &known, const UnlockedDisks &disks, const JobContext &context)
{
    QString detail;
    RepairMount mount;
    if (!openSystem(mount, known, {})) {
        return blocked(u"mount"_s, mount.detail());
    }
    const TargetRoot &files = mount.files();
    std::optional<BackupSet> backup = BackupSet::create(files, u"R8"_s);
    bool saved = backup.has_value();
    for (const QString &path : startupFiles() + QStringList{GrubDefaults}) {
        // A key that is not replaced has no reason to be anywhere else.
        saved = saved && ((path == StandardKey && !plan.newKey) || backup->addFile(path));
    }
    if (!saved || !backup->save(BackupSet::Started)) {
        return JobResult::failure(Protocol::Error::Backup, u"backup"_s);
    }
    context.progress(u"encryption"_s);

    // The code of the error and its reason; both empty on success.
    const auto failure = [&]() -> std::pair<QString, QString> {
        if (!plan.keyFor.isEmpty()) {
            QByteArray key;
            if (plan.newKey) {
                key.resize(KeySize);
                if (::getrandom(key.data(), size_t(key.size()), 0) != ssize_t(key.size())) {
                    return {Protocol::Error::KeySlot, u"getrandom"_s};
                }
                struct stat like = {};
                like.st_mode = 0400;
                like.st_atim.tv_nsec = UTIME_NOW;
                like.st_mtim.tv_nsec = UTIME_NOW;
                if (!files.write(StandardKey, key, like)) {
                    Secret::erase(key);
                    return {Protocol::Error::RepairFailed, StandardKey};
                }
            } else {
                key = files.read(StandardKey, MiB).value_or(QByteArray());
            }
            const Secret keep(key);
            for (const QString &partition : std::as_const(plan.keyFor)) {
                const UnlockedDisks::Disk *disk = disks.find(partition);
                if (!disk) {
                    return {Protocol::Error::KeySlot, partition};
                }
                QByteArray secret = disk->secret.copy();
                const CommandResult added = runWithSecret(Cryptsetup, addKeyArguments(partition, files.realPath(StandardKey)), 10 * MinuteMs, secret);
                QByteArray content = keep.copy();
                const bool works = added.ok && opens(partition, content) && opens(partition, secret);
                Secret::erase(content);
                Secret::erase(secret);
                if (!works) {
                    return {Protocol::Error::KeySlot, added.ok ? partition : added.detail};
                }
            }
        }
        QByteArray table = files.read(Table, MiB).value_or(QByteArray());
        for (const CrypttabEntry &entry : std::as_const(plan.lines)) {
            table = setCrypttabEntry(table, entry);
        }
        const auto change = [&files](const QString &path, const QByteArray &content) {
            return files.read(path, MiB) == content || (files.createFolder(path.section(u'/', 0, -2)) && files.write(path, content, files.info(path)));
        };
        if (!plan.lines.isEmpty() && !change(Table, table)) {
            return {Protocol::Error::RepairFailed, Table};
        }
        if (!plan.pattern.isEmpty() && !change(HookSettings, setShellVariable(files.read(HookSettings, MiB).value_or(QByteArray()), "KEYFILE_PATTERN", plan.pattern.toUtf8()))) {
            return {Protocol::Error::RepairFailed, HookSettings};
        }
        if (plan.privateInitramfs && !change(MaskSettings, "UMASK=0077\n")) {
            return {Protocol::Error::RepairFailed, MaskSettings};
        }
        if (!plan.removeHook.isEmpty() && !files.remove(plan.removeHook)) {
            return {Protocol::Error::RepairFailed, plan.removeHook};
        }
        if (plan.cryptodisk && !change(GrubDefaults, setGrubOption(files.read(GrubDefaults, MiB).value_or(QByteArray()), "GRUB_ENABLE_CRYPTODISK", "y"))) {
            return {Protocol::Error::RepairFailed, GrubDefaults};
        }
        return {};
    }();
    if (!failure.first.isEmpty()) {
        const bool restored = backup->restore({}, &detail) && backup->save(BackupSet::Undone);
        const bool closed = mount.close();
        return JobResult::failure(restored && closed ? failure.first : QString(Protocol::Error::RepairIncomplete), QStringList{failure.second, detail}.join(u' ').trimmed());
    }
    const bool recorded = backup->finish({});
    const QByteArray table = files.read(Table, MiB).value_or(QByteArray());
    if (!mount.close() || !recorded) {
        return JobResult::failure(Protocol::Error::RepairIncomplete, mount.detail());
    }

    // What the next repairs have to know.
    known.system.crypttab = parseCrypttab(table);
    known.encryption.crypttab = table;
    for (EncryptedVolume &volume : known.encryption.volumes) {
        for (const CrypttabEntry &entry : std::as_const(known.system.crypttab)) {
            if (entry.name == volume.part.name) {
                volume.part.entry = entry;
            }
        }
    }
    return {};
}
}

QStringList startupFiles()
{
    return {Table, HookSettings, MaskSettings, KeyHook, StandardKey};
}

bool isNeeded(const Diagnosis &diagnosis)
{
    if (!diagnosis.encryption.rootInside && diagnosis.encryption.volumes.isEmpty()) {
        return false;
    }
    const Plan plan = decide(diagnosis.encryption, false);
    return changesStartup(plan, diagnosis.encryption) || plan.cryptodisk || plan.changesHeader();
}

StepPlan plan(const PlanContext &context, Plan &plan)
{
    StepPlan step;
    const Diagnosis &diagnosis = context.diagnosis;
    const EncryptionSetup &setup = diagnosis.encryption;
    const QJsonObject wanted = context.request.value("encryption"_L1).toObject();
    const bool withoutKey = wanted.value("withoutKey"_L1).toBool();
    plan = decide(setup, withoutKey);
    // Offered only when a new key would really be registered.
    const bool keyOptional = withoutKey ? !decide(setup, false).keyFor.isEmpty() : !plan.keyFor.isEmpty();

    if (changesStartup(plan, setup)) {
        step.needs.append(u"R4"_s);
    }
    if (plan.cryptodisk) {
        step.needs.append(u"R5"_s);
    }
    QJsonArray notFound;
    for (const EncryptedVolume &volume : setup.volumes) {
        if (volume.part.partition.path.isEmpty() && volume.part.folder.startsWith(u'/')) {
            notFound.append(volume.part.folder);
        }
        if (plan.keyFor.contains(volume.part.partition.path) && volume.header.isFull()) {
            step.blockers.append(u"noKeySlot"_s);
        }
    }
    QJsonArray destinations;
    if (plan.changesHeader()) {
        QStringList used;
        for (const Diagnosis::Place &place : diagnosis.places) {
            used.append(place.volume.disk);
        }
        const QList<Volume> volumes = context.devices.volumes();
        for (const Volume &volume : volumes) {
            if (!isExternalDestination(context.devices, volume, used) || (!volume.isMounted() && identify(volume))) {
                continue;
            }
            const Disk *disk = context.devices.disk(volume.disk);
            destinations.append(QJsonObject{{u"device"_s, volume.path}, {u"label"_s, volume.label}, {u"size"_s, volume.size}, {u"model"_s, disk ? disk->model : QString()}});
            if (volume.path == wanted.value("backup"_L1).toString()) {
                plan.destination = volume;
            }
        }
        if (plan.destination.path.isEmpty()) {
            step.blockers.append(destinations.isEmpty() ? u"connectBackupDisk"_s : u"chooseBackupDisk"_s);
        }
    }
    if (!changesStartup(plan, setup) && !plan.cryptodisk && !plan.changesHeader()) {
        step.blockers.append(notFound.isEmpty() ? u"nothingToDo"_s : u"diskNotFound"_s);
    }
    context.requireDisk({diagnosis.places.constFirst()}, step);

    step.data = {
        {u"table"_s, !plan.lines.isEmpty()},
        {u"key"_s, !plan.keyFor.isEmpty()},
        {u"keyOptional"_s, keyOptional},
        {u"withoutKey"_s, withoutKey && keyOptional},
        {u"asksTwice"_s, setup.bootInside && std::any_of(plan.lines.begin(), plan.lines.end(), [&setup](const CrypttabEntry &entry) {
             return setup.root() && entry.name == setup.root()->part.name && !entry.usesKeyFile();
         })},
        {u"packages"_s, QJsonArray::fromStringList(plan.packages)},
        {u"cryptodisk"_s, plan.cryptodisk},
        {u"exposed"_s, setup.keyExposed || !plan.removeHook.isEmpty()},
        {u"convert"_s, !plan.convert.isEmpty()},
        {u"header"_s, plan.changesHeader()},
        {u"destinations"_s, destinations},
        {u"backup"_s, plan.destination.path},
        {u"notFound"_s, notFound},
    };
    for (const QString &partition : {plan.keyFor.value(0), plan.convert}) {
        if (!partition.isEmpty() && !step.commands.join(u'\n').contains("luksHeaderBackup "_L1 + partition)) {
            step.commands.append(commandLine(Cryptsetup, {u"luksHeaderBackup"_s, partition, u"--header-backup-file"_s, u"br-resgate-….luks"_s}));
        }
    }
    for (const QString &partition : std::as_const(plan.keyFor)) {
        step.commands.append(commandLine(Cryptsetup, addKeyArguments(partition, StandardKey)));
    }
    if (!plan.convert.isEmpty()) {
        step.commands.append(commandLine(Cryptsetup, convertArguments(plan)));
    }
    for (const CrypttabEntry &entry : std::as_const(plan.lines)) {
        CrypttabEntry shown = entry;
        shown.line = 0;
        step.commands.append(insideSystem(u"%1:%2: %3"_s.arg(Table, entry.line > 0 ? QString::number(entry.line) : u"+"_s, QString::fromUtf8(setCrypttabEntry({}, shown)).trimmed())));
    }
    if (!plan.pattern.isEmpty()) {
        step.commands.append(insideSystem(HookSettings + ": KEYFILE_PATTERN="_L1 + plan.pattern));
    }
    if (plan.privateInitramfs) {
        step.commands.append(insideSystem(MaskSettings + ": UMASK=0077"_L1));
    }
    if (!plan.removeHook.isEmpty()) {
        step.commands.append(insideSystem("rm "_L1 + plan.removeHook));
    }
    if (plan.cryptodisk) {
        step.commands.append(insideSystem(GrubDefaults + ": GRUB_ENABLE_CRYPTODISK=y"_L1));
    }
    return step;
}

JobResult execute(const Plan &chosen, Diagnosis &known, const UnlockedDisks &disks, const JobContext &context)
{
    Plan plan = chosen;
    context.progress(u"encryption"_s);
    // It makes the password easier to guess: the person has to agree (specs.md, R8).
    const bool refused = !plan.convert.isEmpty() && context.ask(u"convertKey"_s, {}, {u"convert"_s, u"stop"_s}) != "convert"_L1;
    if (refused) {
        plan.convert.clear();
    }
    if (context.isCancelled()) {
        return JobResult::failure(Protocol::Error::Cancelled);
    }
    QString detail;
    QStringList headers;
    if (plan.changesHeader()) {
        context.progress(u"headerBackup"_s);
        headers = backUpHeaders(plan, known.encryption, &detail);
        if (headers.isEmpty()) {
            return JobResult::failure(Protocol::Error::HeaderBackup, detail);
        }
    }

    known.packagesToInstall = plan.packages;
    if (plan.changesFiles()) {
        if (const JobResult result = changeSystem(plan, known, disks, context); !result.errorCode.isEmpty()) {
            return result;
        }
    }

    // Last: the rest is already right, and does not depend on it.
    if (!plan.convert.isEmpty()) {
        const UnlockedDisks::Disk *disk = disks.find(plan.convert);
        QByteArray secret = disk ? disk->secret.copy() : QByteArray();
        const CommandResult converted = secret.isEmpty() ? CommandResult() : runWithSecret(Cryptsetup, convertArguments(plan), 10 * MinuteMs, secret);
        const bool works = converted.ok && opens(plan.convert, secret, plan.slot);
        Secret::erase(secret);
        if (!works) {
            return JobResult::failure(Protocol::Error::KeySlot, converted.detail);
        }
    }
    if (refused) {
        return JobResult::failure(Protocol::Error::KeyRefused);
    }
    return JobResult::success({{u"headers"_s, QJsonArray::fromStringList(headers)}});
}
}
