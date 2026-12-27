#include "diskrepair.h"

#include "protocol.h"

using namespace Qt::StringLiterals;

namespace Resgate::DiskRepair
{
namespace
{
constexpr int HoursMs = 60 * 60 * 1000;
const QString E2fsck = u"/usr/sbin/e2fsck"_s;

QStringList arguments(const Diagnosis::Place &place)
{
    return {u"-f"_s, place.state == FilesystemState::Fixable ? u"-p"_s : u"-y"_s, place.volume.path};
}
}

StepPlan plan(const PlanContext &context)
{
    StepPlan step;
    QStringList fixable;
    QStringList attention;
    for (const Diagnosis::Place &place : context.diagnosis.places) {
        if (place.state == FilesystemState::Fixable) {
            fixable.append(place.folder);
            step.commands.append(commandLine(E2fsck, arguments(place)));
        } else if (place.state == FilesystemState::NeedsAttention) {
            attention.append(place.folder);
            if (context.request.value("force"_L1).toBool()) {
                step.commands.append(commandLine(E2fsck, arguments(place)));
            }
        }
    }
    const bool force = context.request.value("force"_L1).toBool() && !attention.isEmpty();
    if (fixable.isEmpty() && !force) {
        step.blockers.append(attention.isEmpty() ? u"nothingToDo"_s : u"needsAttention"_s);
    }
    // The other one stays as it is, and the person has to know it.
    step.data = {{u"folders"_s, QJsonArray::fromStringList(fixable)}, {u"attention"_s, QJsonArray::fromStringList(attention)}, {u"force"_s, force}};
    return step;
}

JobResult execute(bool force, Diagnosis &known, const JobContext &context)
{
    for (Diagnosis::Place &place : known.places) {
        const bool serious = place.state == FilesystemState::NeedsAttention;
        if (place.state != FilesystemState::Fixable && !(force && serious)) {
            continue;
        }
        context.progress(u"diskErrors"_s, {{u"folder"_s, place.folder}});
        // Not cancellable: stopping in the middle is what damages a disk.
        CommandResult result = runCommand(E2fsck, arguments(place), 24 * HoursMs);
        if (serious && result.finished && result.exitCode >= 4 && result.exitCode < 8) {
            // What it recovers may show other errors: a second time is usually enough.
            result = runCommand(E2fsck, arguments(place), 24 * HoursMs);
        }
        // The exit code is a sum of flags: up to 3, everything was corrected.
        if (!result.finished || result.exitCode >= 4) {
            place.state = FilesystemState::NeedsAttention;
            return JobResult::failure(Protocol::Error::DiskErrors, result.detail + u' ' + QString::fromUtf8(result.output.right(2000)).trimmed(), {{u"folder"_s, place.folder}});
        }
        place.state = FilesystemState::Good;
    }
    return JobResult::success({{u"force"_s, force}});
}
}
