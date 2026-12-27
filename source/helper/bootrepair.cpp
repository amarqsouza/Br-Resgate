#include "bootrepair.h"

#include "protocol.h"
#include "repairmount.h"

#include <QDir>
#include <QFile>
#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate::BootRepair
{
namespace
{
constexpr qint64 MiB = 1024 * 1024;
constexpr int MinuteMs = 60 * 1000;
const QString GrubDefaults = u"/etc/default/grub"_s;
const QString Efibootmgr = u"/usr/bin/efibootmgr"_s;
const QString GrubInstall = u"/usr/sbin/grub-install"_s;
const QString UpdateGrub = u"/usr/sbin/update-grub"_s;

qint64 readNumber(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed().toLongLong() : 0;
}

// First sector used by a partition, or 0.
qint64 firstPartitionStart(const QString &disk)
{
    const QString folder = "/sys/block/"_L1 + disk.section(u'/', -1);
    qint64 first = 0;
    const QStringList names = QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : names) {
        if (QFile::exists(folder + u'/' + name + "/partition"_L1)) {
            const qint64 start = readNumber(folder + u'/' + name + "/start"_L1);
            first = first == 0 ? start : qMin(first, start);
        }
    }
    return first;
}

qint64 partitionNumber(const Volume &volume)
{
    return readNumber("/sys/class/block/"_L1 + volume.path.section(u'/', -1) + "/partition"_L1);
}

std::optional<EfiBootEntries> readEntries()
{
    const CommandResult result = runCommand(Efibootmgr, {u"-v"_s});
    return result.ok ? std::optional(parseEfibootmgr(result.output)) : std::nullopt;
}

bool isEntryOf(const EfiEntry &entry, const QString &partitionUuid, const QString &loader)
{
    return entry.partitionUuid.compare(partitionUuid, Qt::CaseInsensitive) == 0 && entry.loader.compare(loader, Qt::CaseInsensitive) == 0;
}

// The one that Secure Boot needs, when the system has it.
QString loaderIn(const TargetRoot &files, const QString &folder)
{
    const QString path = "/EFI/"_L1 + folder;
    for (const QString &name : {u"/shimx64.efi"_s, u"/grubx64.efi"_s}) {
        if (files.fileSize("/boot/efi"_L1 + path + name) > 0) {
            return path + name;
        }
    }
    return {};
}

QStringList installArguments(const Plan &plan, const BootSetup &boot)
{
    if (!boot.uefi) {
        return {u"--target=i386-pc"_s, boot.disk.path};
    }
    // The entry of the firmware is written apart: grub-install would erase the entries
    // of any other system with the same name, even on another disk.
    QStringList arguments{u"--target=x86_64-efi"_s, u"--efi-directory=/boot/efi"_s, u"--bootloader-id="_s + plan.folder, u"--no-nvram"_s};
    if (plan.fallback) {
        arguments.append(u"--force-extra-removable"_s);
    }
    return arguments;
}

QStringList entryArguments(const Plan &plan, qint64 number, const QString &loader)
{
    return {u"--create"_s, u"--disk"_s, plan.efi.disk, u"--part"_s, QString::number(number), u"--label"_s, plan.folder, u"--loader"_s, QString(loader).replace(u'/', u'\\')};
}

// The menu exists, and leads to this system.
bool isMenuGood(const TargetRoot &files, const QString &bootUuid)
{
    const GrubConfig config = parseGrubConfig(files.read(u"/boot/grub/grub.cfg"_s, 4 * MiB).value_or(QByteArray()));
    return (config.uuids.isEmpty() || config.uuids.contains(bootUuid)) && std::any_of(config.kernels.begin(), config.kernels.end(), [&files](const QString &kernel) {
        return files.exists("/boot/"_L1 + kernel);
    });
}
}

// The parts of the disk outside the files that grub-install changes in BIOS. The
// partition table is never among them: it may have changed for good reasons since.
QList<BackupSet::Area> areasOf(const BootSetup &boot)
{
    if (boot.uefi) {
        return {};
    }
    QList<BackupSet::Area> areas{{u"bootCode"_s, boot.disk.path, 0, 440}};
    if (boot.disk.partitionTable == "gpt"_L1) {
        for (const Volume &volume : boot.disk.volumes) {
            if (volume.kind == VolumeKind::BiosBoot) {
                areas.append({u"biosBoot"_s, volume.path, 0, qMin(volume.size, 16 * MiB)});
                break;
            }
        }
    } else if (const qint64 start = qMin<qint64>(firstPartitionStart(boot.disk.path), 2048); start > 1) {
        areas.append({u"beforePartitions"_s, boot.disk.path, 512, (start - 1) * 512});
    }
    return areas;
}

qint64 spaceInBoot(bool installed)
{
    // The files that are already there are written over.
    return installed ? 4 * MiB : 24 * MiB;
}

StepPlan plan(const PlanContext &context, Plan &plan)
{
    StepPlan step;
    const Diagnosis &diagnosis = context.diagnosis;
    const BootSetup &boot = diagnosis.boot;
    plan = {};
    plan.osProber = diagnosis.hasProblem(u"D10"_s);

    context.requireDisk(diagnosis.systemPlaces(), step);
    context.requireFolders({u"/boot"_s, u"/var"_s}, step);
    context.requireSpace(u"/var"_s, SpaceForBackup, step);
    context.requireSpace(u"/boot"_s, spaceInBoot(boot.installed), step);
    if (diagnosis.encryption.bootInside && !diagnosis.encryption.cryptodisk) {
        // grub-install refuses to put GRUB in an encrypted disk without being allowed to.
        step.needs.append(u"R8"_s);
    }
    // An unfinished update may be what is missing: then it is checked again after it.
    const bool afterUpdate = context.steps.contains("R4"_L1) && diagnosis.hasProblem(u"D6"_s);
    if (!boot.hasTools && !afterUpdate) {
        step.blockers.append(u"noGrub"_s);
    }
    if (!boot.hasKernel && !afterUpdate) {
        step.blockers.append(u"noKernel"_s);
    }

    QJsonArray choices;
    if (boot.uefi) {
        const QString wanted = context.request.value("efi"_L1).toString(boot.efiPath);
        for (const EfiChoice &choice : boot.efiChoices) {
            const Disk *disk = context.devices.disk(choice.volume.disk);
            choices.append(QJsonObject{{u"device"_s, choice.volume.path}, {u"size"_s, choice.volume.size}, {u"model"_s, disk ? disk->model : QString()}, {u"windows"_s, choice.windows}});
            if (choice.volume.path == wanted) {
                plan.efi = choice.volume;
                plan.folder = boot.folderFor(choice);
                if (choice.free < 8 * MiB) {
                    step.blockers.append(u"noSpace"_s);
                }
            }
        }
        if (boot.efiChoices.isEmpty()) {
            step.blockers.append(u"noEfiPartition"_s);
        } else if (plan.efi.path.isEmpty()) {
            step.blockers.append(u"chooseEfi"_s);
        }
        plan.entry = boot.uefiSession;
        // The firmware cannot be reached from a session in BIOS mode.
        plan.fallback = !plan.entry && context.request.value("fallback"_L1).toBool();
        plan.entryFirst = diagnosis.hasProblem(u"D9"_s);
        if (!plan.entry && !plan.fallback) {
            step.blockers.append(u"biosSession"_s);
        }
    } else {
        const QList<BackupSet::Area> areas = areasOf(boot);
        if (areas.size() < 2) {
            step.blockers.append(boot.disk.partitionTable == "gpt"_L1 ? u"noBiosBoot"_s : u"noRoomInDisk"_s);
        }
    }
    step.data = {
        {u"uefi"_s, boot.uefi},
        {u"disk"_s, boot.disk.path},
        {u"diskModel"_s, boot.disk.model},
        {u"diskSize"_s, boot.disk.size},
        {u"efi"_s, plan.efi.path},
        {u"efiChoices"_s, choices},
        {u"folder"_s, plan.folder},
        {u"fallback"_s, plan.fallback},
        {u"entry"_s, plan.entry},
        {u"windows"_s, plan.osProber},
    };
    if (plan.osProber) {
        step.commands.append(insideSystem(GrubDefaults + ": GRUB_DISABLE_OS_PROBER=false"_L1));
    }
    step.commands.append({insideSystem(commandLine(GrubInstall, installArguments(plan, boot))), insideSystem(UpdateGrub)});
    if (plan.entry && !plan.efi.path.isEmpty()) {
        step.commands.append(commandLine(Efibootmgr, entryArguments(plan, partitionNumber(plan.efi), "/EFI/"_L1 + plan.folder + "/shimx64.efi"_L1)));
    }
    return step;
}

namespace
{
// Returns what is needed to undo it; empty if it failed.
QJsonObject writeEntry(const Plan &plan, const TargetRoot &files)
{
    const QString loader = loaderIn(files, plan.folder);
    const std::optional<EfiBootEntries> before = readEntries();
    const qint64 number = partitionNumber(plan.efi);
    if (!before || number <= 0 || plan.efi.partitionUuid.isEmpty()) {
        return {};
    }
    QJsonObject change{{u"order"_s, QJsonArray::fromStringList(before->order)}, {u"partition"_s, plan.efi.partitionUuid}, {u"loader"_s, loader}};
    const EfiEntry *ours = nullptr;
    for (const EfiEntry &entry : before->entries) {
        if (isEntryOf(entry, plan.efi.partitionUuid, loader) && (!ours || (!ours->active && entry.active))) {
            ours = &entry;
        }
    }
    if (!ours) {
        // Creates it and puts it first.
        if (!runCommand(Efibootmgr, entryArguments(plan, number, loader)).ok) {
            return {};
        }
        const std::optional<EfiBootEntries> after = readEntries();
        if (!after) {
            return {};
        }
        for (const EfiEntry &entry : after->entries) {
            if (!before->entry(entry.number) && isEntryOf(entry, plan.efi.partitionUuid, loader)) {
                change.insert(u"created"_s, entry.number);
                return change;
            }
        }
        return {};
    }
    if (!ours->active) {
        if (!runCommand(Efibootmgr, {u"--active"_s, u"--bootnum"_s, ours->number}).ok) {
            return {};
        }
        change.insert(u"activated"_s, ours->number);
    }
    if (plan.entryFirst || !before->order.contains(ours->number)) {
        QStringList order = before->order;
        order.removeAll(ours->number);
        order.prepend(ours->number);
        if (order != before->order && !runCommand(Efibootmgr, {u"--bootorder"_s, order.join(u',')}).ok) {
            return {};
        }
    }
    return change;
}

}

JobResult execute(const Plan &plan, Diagnosis &known, const JobContext &context)
{
    const QList<BackupSet::Area> areas = areasOf(known.boot);
    const Diagnosis::Place *boot = known.place(u"/boot"_s);
    const QString bootUuid = boot ? boot->volume.uuid : known.system.root.uuid;
    context.progress(u"backup"_s);
    RepairMount mount;
    if (!openSystem(mount, known, plan.efi)) {
        return blocked(u"mount"_s, mount.detail());
    }
    const TargetRoot &files = mount.files();
    // What the steps before this one may have changed.
    const auto freeIn = [&files](const QString &folder) {
        const std::optional<struct statvfs> space = files.space(files.exists(folder) ? folder : u"/"_s);
        return space ? qint64(space->f_bfree) * qint64(space->f_frsize) : 0;
    };
    if (freeIn(u"/var"_s) < SpaceForBackup || freeIn(u"/boot"_s) < spaceInBoot(known.boot.installed)) {
        return blocked(u"noSpace"_s);
    }
    if (kernelsOf(files).isEmpty()) {
        return blocked(u"noKernel"_s);
    }
    if (!files.exists(u"/usr/sbin/grub-install"_s) || !files.exists(u"/usr/sbin/update-grub"_s)) {
        return blocked(u"noGrub"_s);
    }
    std::optional<BackupSet> backup = BackupSet::create(files, u"R5"_s);
    bool saved = backup && backup->addFile(GrubDefaults) && backup->addTree(u"/boot/grub"_s);
    if (saved && known.boot.uefi) {
        backup->setValue(u"efiUuid"_s, plan.efi.uuid);
        saved = backup->addTree("/boot/efi/EFI/"_L1 + plan.folder) && (!plan.fallback || backup->addTree(u"/boot/efi/EFI/BOOT"_s));
    }
    for (const BackupSet::Area &area : areas) {
        saved = saved && backup->addArea(area);
    }
    if (!saved || !backup->save(BackupSet::Started)) {
        return JobResult::failure(Protocol::Error::Backup, u"backup"_s);
    }

    // The repair itself. An empty text means success.
    const QString failure = [&]() -> QString {
        if (!mount.prepareChroot(known.boot.uefi)) {
            return mount.detail();
        }
        if (plan.osProber) {
            const QByteArray defaults = files.read(GrubDefaults, MiB).value_or(QByteArray());
            if (!files.write(GrubDefaults, setGrubOption(defaults, "GRUB_DISABLE_OS_PROBER", "false"), files.info(GrubDefaults))) {
                return GrubDefaults;
            }
        }
        context.progress(u"grubInstall"_s);
        const CommandResult install = mount.run(GrubInstall, installArguments(plan, known.boot), 10 * MinuteMs);
        if (!install.ok) {
            return install.detail;
        }
        // Only the signed GRUB has one: it looks for it next to itself, and grub-install
        // does not take it there. Without it, it would stop at its command line.
        const QString config = "/boot/efi/EFI/"_L1 + plan.folder + "/grub.cfg"_L1;
        if (plan.fallback && files.exists(config)) {
            const std::optional<QByteArray> content = files.read(config, MiB);
            if (!content || !files.write(u"/boot/efi/EFI/BOOT/grub.cfg"_s, *content)) {
                return u"grub.cfg of the EFI partition"_s;
            }
        }
        context.progress(u"grubMenu"_s);
        const CommandResult menu = mount.run(UpdateGrub, {}, 20 * MinuteMs, mount.language());
        if (!menu.ok) {
            return menu.detail;
        }
        if (!isMenuGood(files, bootUuid)) {
            return u"grub.cfg does not start this system"_s;
        }
        if (known.boot.uefi && loaderIn(files, plan.folder).isEmpty()) {
            return u"no loader in the EFI partition"_s;
        }
        return {};
    }();

    if (!failure.isEmpty()) {
        context.progress(u"undo"_s);
        QString undoDetail;
        const bool restored = backup->restore(areas, &undoDetail) && backup->save(BackupSet::Undone);
        const bool closed = mount.close();
        return JobResult::failure(restored && closed ? Protocol::Error::RepairFailed : Protocol::Error::RepairIncomplete,
                                  QStringList{failure, undoDetail, closed ? QString() : mount.detail()}.join(u' ').trimmed());
    }

    bool entryWritten = false;
    if (plan.entry) {
        context.progress(u"firmware"_s);
        const QJsonObject change = writeEntry(plan, files);
        entryWritten = !change.isEmpty();
        backup->setValue(u"entry"_s, change);
    }
    context.progress(u"finishRepair"_s);
    const bool recorded = backup->finish(areas);
    if (!mount.close() || !recorded) {
        return JobResult::failure(Protocol::Error::RepairIncomplete, mount.detail());
    }
    // Without the entry the files are right all the same, and the new diagnosis says what is missing.
    return JobResult::success({{u"entryFailed"_s, plan.entry && !entryWritten}});
}

bool removeEntry(const QJsonObject &change)
{
    if (change.isEmpty()) {
        return true;
    }
    std::optional<EfiBootEntries> now = readEntries();
    if (!now) {
        return false;
    }
    bool ok = true;
    // The firmware reuses the numbers: only if it is still the entry of the repair.
    const auto ours = [&](const QString &key) -> const EfiEntry * {
        const EfiEntry *entry = now->entry(change.value(key).toString());
        return entry && isEntryOf(*entry, change.value("partition"_L1).toString(), change.value("loader"_L1).toString()) ? entry : nullptr;
    };
    if (const EfiEntry *created = ours(u"created"_s)) {
        ok = runCommand(Efibootmgr, {u"--delete-bootnum"_s, u"--bootnum"_s, created->number}).ok;
    }
    if (const EfiEntry *activated = ours(u"activated"_s)) {
        ok = runCommand(Efibootmgr, {u"--inactive"_s, u"--bootnum"_s, activated->number}).ok && ok;
    }
    now = readEntries();
    if (!now) {
        return false;
    }
    // The order of before, then what appeared since.
    QStringList order;
    const QJsonArray previous = change.value("order"_L1).toArray();
    for (const QJsonValue &number : previous) {
        if (now->entry(number.toString())) {
            order.append(number.toString());
        }
    }
    for (const QString &number : std::as_const(now->order)) {
        if (!order.contains(number)) {
            order.append(number);
        }
    }
    if (!order.isEmpty() && order != now->order) {
        ok = runCommand(Efibootmgr, {u"--bootorder"_s, order.join(u',')}).ok && ok;
    }
    return ok;
}
}
