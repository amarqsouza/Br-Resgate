#include "fstabrepair.h"

#include "backupset.h"
#include "protocol.h"
#include "repairmount.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate::FstabRepair
{
namespace
{
constexpr int MinuteMs = 60 * 1000;
constexpr qint64 MiB = 1024 * 1024;
const QString FstabPath = u"/etc/fstab"_s;
const QString ResumePath = u"/etc/initramfs-tools/conf.d/resume"_s;

QJsonObject describe(const FstabCandidate &candidate, const BlockDevices &devices)
{
    const Disk *disk = devices.disk(candidate.volume.disk);
    return {{u"device"_s, candidate.volume.path},
            {u"label"_s, candidate.volume.label},
            {u"size"_s, candidate.volume.size},
            {u"model"_s, disk ? disk->model : QString()},
            {u"contents"_s, QJsonArray::fromStringList(candidate.contents)}};
}

// The swap partition that the system will use after the changes; empty without exactly one.
QString swapAfter(const PlanContext &context, const QList<Change> &changes)
{
    QStringList uuids;
    const auto add = [&](const QString &device) {
        const QList<Volume> found = context.devices.find(device, context.diagnosis.system.root.disk);
        if (found.size() == 1 && found.constFirst().kind == VolumeKind::Swap) {
            uuids.append(found.constFirst().uuid);
        }
    };
    for (const FstabEntry &entry : context.diagnosis.system.fstab.entries) {
        const bool changed = std::any_of(changes.begin(), changes.end(), [&entry](const Change &change) {
            return change.line == entry.line;
        });
        if (entry.isSwap() && !changed) {
            add(entry.device);
        }
    }
    for (const Change &change : changes) {
        if (change.type == "swap"_L1) {
            add(change.device);
        }
    }
    return uuids.size() == 1 ? uuids.constFirst() : QString();
}

// What findmnt thinks of a list of disks, with the folders of the system itself.
std::optional<QByteArray> verify(const RepairMount &mount, const QByteArray &fstab, QString *detail)
{
    // In memory: the /run of the system is not the one of the disk.
    const QString path = u"/run/br-resgate-fstab"_s;
    // With a line that it does not understand, findmnt 2.41 ends with a segmentation fault.
    if (!mount.files().write(path, withoutLines(fstab, parseFstab(fstab).invalidLines))) {
        *detail = path;
        return std::nullopt;
    }
    const CommandResult result = mount.run(u"/usr/bin/findmnt"_s, {u"--verify"_s, u"--tab-file"_s, path}, MinuteMs);
    if (!result.finished) {
        *detail = result.detail;
        return std::nullopt;
    }
    return result.output;
}
}

StepPlan plan(const PlanContext &context, Plan &plan)
{
    StepPlan step;
    const Diagnosis &diagnosis = context.diagnosis;
    const QJsonObject wanted = context.request.value("choices"_L1).toObject();
    plan = {};
    QJsonArray changes;
    QJsonArray choices;
    QJsonArray notFound;
    for (const FstabDefect &defect : diagnosis.fstab.defects) {
        const FstabCandidate *chosen = defect.solution == FstabDefect::Certain ? &defect.candidates.constFirst() : nullptr;
        if (defect.solution == FstabDefect::Choose) {
            const QString device = wanted.value(defect.id()).toString();
            QJsonArray candidates;
            for (const FstabCandidate &candidate : defect.candidates) {
                candidates.append(describe(candidate, context.devices));
                if (candidate.volume.path == device) {
                    chosen = &candidate;
                }
            }
            choices.append(QJsonObject{{u"id"_s, defect.id()}, {u"mountPoint"_s, defect.mountPoint}, {u"swap"_s, defect.isSwap()}, {u"candidates"_s, candidates}, {u"chosen"_s, chosen ? device : QString()}});
        } else if (defect.solution == FstabDefect::NotFound) {
            notFound.append(defect.mountPoint);
        }
        if (chosen && chosen->volume.uuid.isEmpty()) {
            chosen = nullptr;
        }
        if (!chosen && defect.solution != FstabDefect::Optional) {
            continue;
        }
        plan.changes.append({defect.line, defect.mountPoint, defect.type, chosen ? "UUID="_L1 + chosen->volume.uuid : QString()});
        QJsonObject change{{u"mountPoint"_s, defect.mountPoint}, {u"swap"_s, defect.isSwap()}, {u"optional"_s, !chosen}, {u"new"_s, defect.line == 0}, {u"old"_s, defect.device}};
        if (chosen) {
            change.insert(u"partition"_s, describe(*chosen, context.devices));
        }
        changes.append(change);
    }
    if (diagnosis.fstab.obsoleteResume) {
        const QString swap = swapAfter(context, plan.changes);
        plan.resume = swap.isEmpty() ? u"none"_s : "UUID="_L1 + swap;
        // Only counts after the files that start the system are created again.
        step.needs.append(u"R4"_s);
    }
    step.data = {{u"changes"_s, changes}, {u"choices"_s, choices}, {u"notFound"_s, notFound}, {u"resume"_s, !plan.resume.isEmpty()}};
    if (plan.changes.isEmpty() && plan.resume.isEmpty()) {
        step.blockers.append(!choices.isEmpty()                               ? u"chooseDisk"_s
                                 : !notFound.isEmpty()                          ? u"diskNotFound"_s
                                 : !diagnosis.system.fstab.invalidLines.isEmpty() ? u"invalidLines"_s
                                                                                : u"nothingToDo"_s);
    }
    for (const Change &change : std::as_const(plan.changes)) {
        const QByteArray line = apply(change.line > 0 ? diagnosis.fstab.content : QByteArray(), {change}).split('\n').value(qMax(change.line - 1, 0));
        step.commands.append(insideSystem(u"/etc/fstab:%1: %2"_s.arg(change.line > 0 ? QString::number(change.line) : u"+"_s, QString::fromUtf8(line))));
    }
    if (!plan.resume.isEmpty()) {
        step.commands.append(insideSystem(ResumePath + ": RESUME="_L1 + plan.resume));
    }
    context.requireDisk({diagnosis.places.constFirst()}, step);
    return step;
}

QByteArray apply(const QByteArray &fstab, const QList<Change> &changes)
{
    QByteArray content = fstab;
    for (const Change &change : changes) {
        if (change.line > 0) {
            content = change.device.isEmpty() ? addFstabOption(content, change.line, u"nofail"_s) : setFstabDevice(content, change.line, change.device);
            continue;
        }
        const bool swap = change.type == "swap"_L1;
        const bool fat = change.type == "vfat"_L1;
        const QString options = change.mountPoint == "/"_L1 ? u"errors=remount-ro"_s : fat ? u"umask=0077"_s : swap ? u"sw"_s : u"defaults"_s;
        const QString pass = change.mountPoint == "/"_L1 ? u"1"_s : swap ? u"0"_s : u"2"_s;
        content = appendFstabLine(content, u"%1 %2 %3 %4 0 %5"_s.arg(change.device, change.mountPoint, change.type, options, pass));
    }
    return content;
}

QStringList newErrors(const QByteArray &before, const QByteArray &after)
{
    const auto errorsOf = [](const QByteArray &output) {
        QStringList errors;
        QString mountPoint;
        const QList<QByteArray> lines = output.split('\n');
        for (const QByteArray &line : lines) {
            const QString text = QString::fromUtf8(line);
            if (!text.startsWith(u' ')) {
                mountPoint = text;
            } else if (text.contains("[E]"_L1) && !text.contains("source:"_L1)) {
                errors.append(mountPoint + text);
            }
        }
        return errors;
    };
    const QStringList known = errorsOf(before);
    QStringList found = errorsOf(after);
    found.removeIf([&known](const QString &error) {
        return known.contains(error);
    });
    return found;
}

JobResult execute(const Plan &plan, Diagnosis &known, const JobContext &context)
{
    context.progress(u"fstab"_s);
    RepairMount mount;
    if (!openSystem(mount, known, efiVolumeOf(known)) || !mount.prepareChroot(known.boot.uefi)) {
        return blocked(u"mount"_s, mount.detail());
    }
    const TargetRoot &files = mount.files();
    const QByteArray before = files.read(FstabPath, MiB).value_or(QByteArray());
    const QByteArray after = apply(before, plan.changes);
    QString detail;
    // Before replacing the file: a list that the system does not understand stops it.
    const std::optional<QByteArray> oldOutput = verify(mount, before, &detail);
    const std::optional<QByteArray> newOutput = verify(mount, after, &detail);
    const QStringList errors = oldOutput && newOutput ? newErrors(*oldOutput, *newOutput) : QStringList{detail};
    if (!errors.isEmpty()) {
        return JobResult::failure(Protocol::Error::RepairFailed, u"findmnt: "_s + errors.join(u"; "_s));
    }

    std::optional<BackupSet> backup = BackupSet::create(files, u"R3"_s);
    if (!backup || !backup->addFile(FstabPath) || (!plan.resume.isEmpty() && !backup->addFile(ResumePath)) || !backup->save(BackupSet::Started)) {
        return JobResult::failure(Protocol::Error::Backup, u"backup"_s);
    }
    const bool written = (after == before || files.write(FstabPath, after, files.info(FstabPath)))
        && (plan.resume.isEmpty() || files.write(ResumePath, "RESUME=" + plan.resume.toUtf8() + '\n', files.info(ResumePath)));
    if (!written) {
        const bool restored = backup->restore({}, &detail) && backup->save(BackupSet::Undone);
        const bool closed = mount.close();
        return JobResult::failure(restored && closed ? Protocol::Error::RepairFailed : Protocol::Error::RepairIncomplete, FstabPath + u' ' + detail);
    }
    const bool recorded = backup->finish({});
    if (!mount.close() || !recorded) {
        return JobResult::failure(Protocol::Error::RepairIncomplete, mount.detail());
    }
    // From here on the system finds by itself what was only assumed.
    for (Diagnosis::Place &place : known.places) {
        place.assumed = false;
    }
    known.system.hasFstab = true;
    known.system.fstab = parseFstab(after);
    return JobResult::success({});
}
}
