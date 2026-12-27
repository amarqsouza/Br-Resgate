#include "repairs.h"

#include "backupset.h"
#include "diskrepair.h"
#include "hibernationrepair.h"
#include "packagerepair.h"
#include "passwordrepair.h"
#include "protocol.h"
#include "repairmount.h"
#include "spacerepair.h"
#include "unlockeddisks.h"
#include "volumes.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
const QStringList Order{u"R0"_s, u"R1"_s, u"R2"_s, u"R3"_s, u"R8"_s, u"R4"_s, u"R5"_s, u"R6"_s};
const QString ReportFolder = u"/var/log/br-resgate"_s;
constexpr qsizetype KeptReports = 10;

// What the files that start the system have a copy of.
QHash<QString, QByteArray> readStartupFiles(const TargetRoot &files)
{
    QHash<QString, QByteArray> contents;
    for (const QString &path : EncryptionRepair::startupFiles() + QStringList{u"/etc/initramfs-tools/conf.d/resume"_s}) {
        contents.insert(path, files.read(path, 1024 * 1024).value_or(QByteArray()));
    }
    return contents;
}

QStringList sorted(QStringList repairs)
{
    repairs.removeDuplicates();
    repairs.removeIf([](const QString &repair) {
        return !Order.contains(repair);
    });
    std::sort(repairs.begin(), repairs.end(), [](const QString &left, const QString &right) {
        return Order.indexOf(left) < Order.indexOf(right);
    });
    return repairs;
}

QStringList partitionsOf(const Diagnosis &diagnosis)
{
    QStringList paths;
    for (const Diagnosis::Place &place : diagnosis.places) {
        paths.append(place.volume.path);
    }
    for (const EfiChoice &choice : diagnosis.boot.efiChoices) {
        paths.append(choice.volume.path);
    }
    return paths;
}

// The disks are still the ones that were examined, and nobody else is using them.
// Empty when the repairs may go on.
// repairs: what is about to be done. Only R0 deals with a hibernated system.
JobResult checkState(const QStringList &repairs, const QJsonObject &data, const std::optional<BlockDevices> &devices, const QString &detail, const std::optional<Diagnosis> &diagnosis)
{
    if (!devices) {
        return JobResult::failure(Protocol::Error::ToolFailed, detail);
    }
    const bool same = diagnosis && (data.isEmpty() || diagnosis->isFor(data.value("device"_L1).toString(), data.value("uuid"_L1).toString()));
    if (!same || !diagnosis->isCurrent(*devices)) {
        return JobResult::failure(Protocol::Error::PlanOutdated);
    }
    if (diagnosis->hasProblem(u"D2"_s) && repairs != QStringList{u"R0"_s}) {
        return JobResult::failure(Protocol::Error::Hibernated);
    }
    QStringList partitions = partitionsOf(*diagnosis);
    for (const Volume &volume : diagnosis->hibernated.partitions) {
        partitions.append(volume.path);
    }
    const QStringList mounted = Diagnosis::mounted(*devices, partitions);
    if (!mounted.isEmpty()) {
        return JobResult::failure(Protocol::Error::Mounted, {}, {{u"devices"_s, QJsonArray::fromStringList(mounted)}});
    }
    return {};
}
}

QString Repairs::repairFor(const Check &check, const Diagnosis &diagnosis)
{
    if (check.status != Check::Problem) {
        return {};
    }
    if (check.id == "D3"_L1) {
        const bool fixable = std::any_of(diagnosis.places.begin(), diagnosis.places.end(), [](const Diagnosis::Place &place) {
            return place.state == FilesystemState::Fixable;
        });
        return fixable ? u"R1"_s : QString();
    }
    if (check.id == "D4"_L1) {
        // Even with nothing to delete, it shows what takes the space.
        return u"R2"_s;
    }
    if (check.id == "D5"_L1) {
        const bool solvable = std::any_of(diagnosis.fstab.defects.begin(), diagnosis.fstab.defects.end(), [](const FstabDefect &defect) {
            return defect.solution != FstabDefect::NotFound;
        });
        return solvable || diagnosis.fstab.obsoleteResume ? u"R3"_s : QString();
    }
    if (check.id == "D6"_L1 || (check.id == "D7"_L1 && check.code != "noKernel"_L1)) {
        return u"R4"_s;
    }
    if (check.id == "D12"_L1 || check.id == "D13"_L1 || check.id == "D14"_L1 || check.id == "D15"_L1) {
        return EncryptionRepair::isNeeded(diagnosis) ? u"R8"_s : QString();
    }
    if (check.id == "D8"_L1 || check.id == "D9"_L1 || check.id == "D10"_L1) {
        return u"R5"_s;
    }
    return {};
}

QString Repairs::advancedRepairFor(const Check &check)
{
    if (check.status == Check::Problem && check.id == "D2"_L1) {
        return u"R0"_s;
    }
    return check.status == Check::Problem && check.id == "D3"_L1 && check.code == "needsAttention"_L1 ? u"R1"_s : QString();
}

QStringList Repairs::recommended(const Diagnosis &diagnosis)
{
    QStringList repairs;
    for (const Check &check : diagnosis.checks) {
        repairs.append(repairFor(check, diagnosis));
    }
    if (diagnosis.space.items.isEmpty()) {
        repairs.removeAll(u"R2"_s);
    }
    return sorted(repairs);
}

StepPlan Repairs::planStep(const QString &repair, const PlanContext &context, Plan &plan) const
{
    if (repair == "R0"_L1) {
        return HibernationRepair::plan(context);
    }
    if (repair == "R1"_L1) {
        return DiskRepair::plan(context);
    }
    if (repair == "R2"_L1) {
        return SpaceRepair::plan(context);
    }
    if (repair == "R3"_L1) {
        return FstabRepair::plan(context, plan.fstab);
    }
    if (repair == "R4"_L1) {
        return PackageRepair::plan(context);
    }
    if (repair == "R6"_L1) {
        return PasswordRepair::plan(context, plan.user);
    }
    if (repair == "R8"_L1) {
        return EncryptionRepair::plan(context, plan.encryption);
    }
    return BootRepair::plan(context, plan.boot);
}

JobResult Repairs::plan(const QJsonObject &data, const JobContext &context, const std::optional<Diagnosis> &diagnosis)
{
    m_plan = {};
    QString detail;
    const std::optional<BlockDevices> devices = readDevices(context, &detail);
    QStringList requested;
    const QJsonArray array = data.value("repairs"_L1).toArray();
    for (const QJsonValue &repair : array) {
        requested.append(repair.toString());
    }
    requested = sorted(requested);
    if (const JobResult state = checkState(requested, data, devices, detail, diagnosis); !state.errorCode.isEmpty()) {
        return state;
    }
    if (requested.isEmpty()) {
        return JobResult::failure(Protocol::Error::BadRequest);
    }

    Plan plan;
    PlanContext planning{.request = data, .devices = *devices, .diagnosis = *diagnosis, .steps = {}, .items = SpaceRepair::chosenItems(data, *diagnosis)};
    QHash<QString, StepPlan> steps;
    QHash<QString, StepPlan> refused; // with what each one said then
    while (true) {
        // What was asked for that is still possible, and everything that it needs.
        planning.steps = requested;
        planning.steps.removeIf([&refused](const QString &repair) {
            return refused.contains(repair);
        });
        steps.clear();
        for (bool grew = true; grew;) {
            grew = false;
            const QStringList current = planning.steps;
            for (const QString &repair : current) {
                const StepPlan step = planStep(repair, planning, plan);
                steps.insert(repair, step);
                for (const QString &needed : step.needs) {
                    if (!planning.steps.contains(needed)) {
                        planning.steps.append(needed);
                        grew = true;
                    }
                }
            }
        }
        // A repair is as impossible as the ones that it needs.
        for (qsizetype pass = 0; pass < Order.size(); ++pass) {
            for (StepPlan &step : steps) {
                const bool stuck = std::any_of(step.needs.begin(), step.needs.end(), [&steps](const QString &needed) {
                    return !steps.value(needed).blockers.isEmpty();
                });
                if (stuck && step.blockers.isEmpty()) {
                    step.blockers.append(u"depends"_s);
                }
            }
        }
        const auto impossible = std::find_if(requested.begin(), requested.end(), [&](const QString &repair) {
            return !refused.contains(repair) && !steps.value(repair).blockers.isEmpty();
        });
        if (impossible == requested.end()) {
            break;
        }
        refused.insert(*impossible, steps.value(*impossible));
        for (const QString &needed : steps.value(*impossible).needs) {
            // It is what the person has to solve first, even without having asked for it.
            if (!steps.value(needed).blockers.isEmpty() && !refused.contains(needed)) {
                refused.insert(needed, steps.value(needed));
            }
        }
    }

    const auto describe = [&requested](const QString &repair, StepPlan step) {
        step.blockers.removeDuplicates();
        step.data.insert(u"repair"_s, repair);
        step.data.insert(u"needed"_s, !requested.contains(repair));
        step.data.insert(u"commands"_s, QJsonArray::fromStringList(step.commands));
        step.data.insert(u"blockers"_s, QJsonArray::fromStringList(step.blockers));
        return step.data;
    };
    QJsonArray possible;
    plan.steps = sorted(planning.steps);
    for (const QString &repair : std::as_const(plan.steps)) {
        possible.append(describe(repair, steps.value(repair)));
    }
    QJsonArray impossible;
    const QStringList refusedRepairs = sorted(refused.keys());
    for (const QString &repair : refusedRepairs) {
        impossible.append(describe(repair, refused.value(repair)));
    }

    QStringList warnings;
    if (diagnosis->hasProblem(u"D1"_s)) {
        warnings.append(u"diskFailing"_s);
    }
    if (diagnosis->checks.value(u"D2"_s).status == Check::Unknown) {
        warnings.append(u"maybeHibernated"_s);
    }
    plan.force = plan.steps.contains("R1"_L1) && steps.value(u"R1"_s).data.value("force"_L1).toBool();
    plan.advanced = data.value("advanced"_L1).toBool();
    plan.encryptionNeeds = steps.value(u"R8"_s).needs;
    plan.encryptionNeeds.removeIf([](const QString &repair) {
        return Order.indexOf(repair) < Order.indexOf("R8"_L1);
    });
    if (plan.force) {
        warnings.append(u"mayLoseFiles"_s);
    }
    if (plan.steps.contains("R0"_L1)) {
        warnings.append(u"losesSession"_s);
    }
    if (plan.steps.contains("R8"_L1) && plan.encryption.destination.isMounted()) {
        return JobResult::failure(Protocol::Error::Mounted, {}, {{u"devices"_s, QJsonArray{plan.encryption.destination.path}}});
    }
    if (!plan.steps.isEmpty()) {
        plan.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        plan.items = planning.items;
        m_plan = plan;
    }
    return JobResult::success({
        {u"plan"_s, m_plan.id},
        {u"steps"_s, possible},
        {u"refused"_s, impossible},
        {u"warnings"_s, QJsonArray::fromStringList(warnings)},
    });
}

JobResult Repairs::executeStep(const QString &repair, const Plan &plan, Diagnosis &known, const JobContext &context) const
{
    if (repair == "R0"_L1) {
        return HibernationRepair::execute(known, context);
    }
    if (repair == "R1"_L1) {
        return DiskRepair::execute(plan.force, known, context);
    }
    if (repair == "R2"_L1) {
        return SpaceRepair::execute(plan.items, known, context);
    }
    if (repair == "R3"_L1) {
        return FstabRepair::execute(plan.fstab, known, context);
    }
    if (repair == "R4"_L1) {
        return PackageRepair::execute(plan.advanced, known, context);
    }
    if (repair == "R6"_L1) {
        return PasswordRepair::execute(plan.user, known, context);
    }
    if (repair == "R8"_L1) {
        return EncryptionRepair::execute(plan.encryption, known, *m_disks, context);
    }
    return BootRepair::execute(plan.boot, known, context);
}

JobResult Repairs::withDisks(const std::function<JobResult()> &work) const
{
    if (!m_disks || m_disks->isEmpty()) {
        return work();
    }
    QString detail;
    if (!m_disks->setWritable(true, &detail)) {
        QString ignored;
        m_disks->setWritable(false, &ignored);
        return JobResult::failure(Protocol::Error::Unlock, detail);
    }
    const JobResult result = work();
    if (!m_disks->setWritable(false, &detail)) {
        // The next examination asks the password again.
        qWarning("br-resgate-helper: %s", qUtf8Printable(detail));
        m_disks->close();
    }
    return result;
}

JobResult Repairs::execute(const JobContext &context, std::optional<Diagnosis> &diagnosis)
{
    return withDisks([&] {
        return executeNow(context, diagnosis);
    });
}

JobResult Repairs::undo(const QJsonObject &data, const JobContext &context, std::optional<Diagnosis> &diagnosis) const
{
    return withDisks([&] {
        return undoNow(data, context, diagnosis);
    });
}

QJsonArray Repairs::settled(QJsonArray results, const QStringList &encryptionNeeds)
{
    const bool complete = std::none_of(results.begin(), results.end(), [&encryptionNeeds](const QJsonValue &value) {
        const QJsonObject result = value.toObject();
        return encryptionNeeds.contains(result.value("repair"_L1).toString()) && result.value("state"_L1).toString() != "done"_L1;
    });
    if (complete) {
        return results;
    }
    for (QJsonValueRef value : results) {
        QJsonObject result = value.toObject();
        if (result.value("repair"_L1).toString() == "R8"_L1 && result.value("state"_L1).toString() == "done"_L1) {
            result.insert(u"state"_s, u"failed"_s);
            result.insert(u"code"_s, QString(Protocol::Error::Blocked));
            result.insert(u"blocker"_s, u"depends"_s);
            value = result;
        }
    }
    return results;
}

JobResult Repairs::executeNow(const JobContext &context, std::optional<Diagnosis> &diagnosis)
{
    const Plan plan = std::exchange(m_plan, {});
    QString detail;
    // Checked again: the disks may have been changed since the plan.
    if (const JobResult state = checkState(plan.steps, {}, readDevices(context, &detail), detail, diagnosis); !state.errorCode.isEmpty()) {
        return state;
    }
    if (context.isCancelled()) {
        return JobResult::failure(Protocol::Error::Cancelled);
    }

    // From here on the disk changes, and what was known about it is no longer true:
    // each repair corrects it, and only for the next ones.
    Diagnosis known = *std::exchange(diagnosis, std::nullopt);
    QJsonArray results;
    bool stopped = false;
    for (qsizetype index = 0; index < plan.steps.size(); ++index) {
        const QString &repair = plan.steps.at(index);
        if (stopped || context.isCancelled()) {
            results.append(QJsonObject{{u"repair"_s, repair}, {u"state"_s, u"notDone"_s}});
            continue;
        }
        context.progress(u"repair"_s, {{u"repair"_s, repair}, {u"index"_s, int(index)}});
        const JobResult result = executeStep(repair, plan, known, context);
        QJsonObject item = result.data;
        item.insert(u"repair"_s, repair);
        item.insert(u"state"_s, result.errorCode.isEmpty() ? u"done"_s : u"failed"_s);
        if (!result.errorCode.isEmpty()) {
            item.insert(u"code"_s, result.errorCode);
            item.insert(u"detail"_s, result.detail);
            // Nothing more is written to a disk that has errors or refused to finish
            // writing, or whose partitions are not where the system expects them. The
            // other repairs check by themselves whether they still can be done.
            stopped = repair == "R1"_L1 || repair == "R3"_L1 || result.errorCode == Protocol::Error::RepairIncomplete;
        }
        results.append(item);
        if (repair != "R8"_L1 || !result.errorCode.isEmpty() || plan.encryptionNeeds.isEmpty()) {
            context.progress(u"repaired"_s, {{u"repair"_s, repair}, {u"index"_s, int(index)}, {u"ok"_s, result.errorCode.isEmpty()}});
        }
    }
    results = settled(results, plan.encryptionNeeds);
    QJsonObject data{{u"steps"_s, results}};
    if (m_report) {
        const QByteArray text = m_report(u"execute"_s, data);
        const QList<Diagnosis::Place> places = known.systemPlaces();
        const bool writable = !stopped && std::all_of(places.begin(), places.end(), [](const Diagnosis::Place &place) {
            return place.state == FilesystemState::Good;
        });
        // Only where something was already going to be written, and never on a damaged disk.
        RepairMount mount;
        if (writable && openSystem(mount, known, {})) {
            const QString path = keepReport(mount, text);
            data.insert(u"report"_s, mount.close() ? path : QString());
        }
    }
    return JobResult::success(data);
}

QString Repairs::keepReport(const RepairMount &mount, const QByteArray &text) const
{
    constexpr gid_t Administrators = 4; // "adm" in Debian: who may read the logs
    const TargetRoot &files = mount.files();
    const std::optional<struct statvfs> space = files.space(u"/var"_s);
    if (!space || qint64(space->f_bfree) * qint64(space->f_frsize) < 4 * text.size() || !files.createFolder(ReportFolder)) {
        return {};
    }
    struct stat like = {};
    like.st_mode = 0640;
    like.st_gid = Administrators;
    like.st_atim.tv_nsec = UTIME_NOW;
    like.st_mtim.tv_nsec = UTIME_NOW;
    const QString path = ReportFolder + u'/' + QDateTime::currentDateTimeUtc().toString(u"yyyyMMdd-HHmmss"_s) + ".txt"_L1;
    if (!files.write(path, text, like)) {
        return {};
    }
    static const QRegularExpression ours(u"^\\d{8}-\\d{6}\\.txt$"_s);
    const QStringList names = files.list(ReportFolder).filter(ours); // sorted: the oldest first
    for (qsizetype index = 0; index + KeptReports < names.size(); ++index) {
        files.remove(ReportFolder + u'/' + names.at(index));
    }
    return path;
}

JobResult Repairs::undoNow(const QJsonObject &data, const JobContext &context, std::optional<Diagnosis> &diagnosis) const
{
    QString detail;
    if (const JobResult state = checkState({}, data, readDevices(context, &detail), detail, diagnosis); !state.errorCode.isEmpty()) {
        return state;
    }
    const QList<Diagnosis::Place> places = diagnosis->systemPlaces();
    const bool good = std::all_of(places.begin(), places.end(), [](const Diagnosis::Place &place) {
        return place.state == FilesystemState::Good;
    });
    if (!good || diagnosis->missingFolders.contains("/boot"_L1) || diagnosis->missingFolders.contains("/var"_L1)) {
        return JobResult::failure(Protocol::Error::UndoFailed, u"file system or fstab"_s);
    }
    if (context.isCancelled()) {
        return JobResult::failure(Protocol::Error::Cancelled);
    }

    context.progress(u"undo"_s);
    const Diagnosis known = *std::exchange(diagnosis, std::nullopt);
    RepairMount mount;
    if (!openSystem(mount, known, {})) {
        return JobResult::failure(Protocol::Error::UndoFailed, mount.detail());
    }
    std::optional<BackupSet> backup = BackupSet::load(mount.files(), data.value("backup"_L1).toString());
    const QString state = backup ? backup->value(u"state"_s).toString() : QString();
    if (state != BackupSet::Started && state != BackupSet::Done) {
        return JobResult::failure(Protocol::Error::UndoFailed, u"no such backup"_s);
    }
    const bool startup = backup->value(u"repair"_s).toString() == "R5"_L1;
    const QList<BackupSet::Area> areas = startup ? BootRepair::areasOf(known.boot) : QList<BackupSet::Area>();
    if (const QString uuid = backup->value(u"efiUuid"_s).toString(); !uuid.isEmpty()) {
        const auto choice = std::find_if(known.boot.efiChoices.begin(), known.boot.efiChoices.end(), [&uuid](const EfiChoice &candidate) {
            return candidate.volume.uuid == uuid;
        });
        if (choice == known.boot.efiChoices.end() || !mount.mountInside(u"/boot/efi"_s, choice->volume.path, u"vfat"_s)) {
            return JobResult::failure(Protocol::Error::UndoFailed, u"EFI partition not found"_s);
        }
    }
    if (!backup->isUnchanged(areas)) {
        // An old menu would point to kernels that an update has already removed.
        return JobResult::failure(Protocol::Error::UndoChanged);
    }
    const QHash<QString, QByteArray> before = readStartupFiles(mount.files());
    const bool restored = backup->restore(areas, &detail);
    const QJsonObject change = backup->value(u"entry"_s).toObject();
    const bool entryRestored = restored && (known.boot.uefiSession ? BootRepair::removeEntry(change) : change.isEmpty());
    if (restored && readStartupFiles(mount.files()) != before && mount.prepareChroot(known.boot.uefi)) {
        // What starts the system has its own copy of these files.
        PackageRepair::createInitramfs(mount, context);
    }
    const bool saved = restored && backup->save(BackupSet::Undone);
    QJsonObject answer{{u"entryFailed"_s, !entryRestored}};
    if (m_report && saved) {
        answer.insert(u"report"_s, keepReport(mount, m_report(u"undo"_s, answer)));
    }
    if (!mount.close() || !saved) {
        return JobResult::failure(Protocol::Error::UndoFailed, QStringList{detail, mount.detail()}.join(u' ').trimmed());
    }
    return JobResult::success(answer);
}
}
