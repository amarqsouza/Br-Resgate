#include "hibernationrepair.h"

#include "protocol.h"
#include "repairmount.h"

#include <QFile>

using namespace Qt::StringLiterals;

namespace Resgate::HibernationRepair
{
namespace
{
constexpr int MinuteMs = 60 * 1000;

// The same identification and name: fstab goes on finding it.
QStringList arguments(const SwapIdentity &identity, const QString &path)
{
    QStringList list;
    if (!identity.uuid.isEmpty()) {
        list.append({u"--uuid"_s, identity.uuid});
    }
    if (!identity.label.isEmpty()) {
        list.append({u"--label"_s, identity.label});
    }
    return list + QStringList{path};
}

QByteArray readPage(const QString &device)
{
    QFile file(device);
    return file.open(QIODevice::ReadOnly | QIODevice::Unbuffered) ? file.read(4096) : QByteArray();
}
}

StepPlan plan(const PlanContext &context)
{
    StepPlan step;
    const HibernatedSwap &swap = context.diagnosis.hibernated;
    QStringList places = swap.files;
    for (const Volume &volume : swap.partitions) {
        places.append(volume.path);
        step.commands.append(commandLine(u"/usr/sbin/mkswap"_s, arguments({volume.uuid, volume.label}, volume.path)));
    }
    for (const QString &file : swap.files) {
        step.commands.append(commandLine(u"/usr/sbin/mkswap"_s, arguments({u"…"_s, {}}, file)));
    }
    step.data = {{u"places"_s, QJsonArray::fromStringList(places)}};
    if (places.isEmpty()) {
        step.blockers.append(u"nothingToDo"_s);
    }
    if (!swap.files.isEmpty()) {
        context.requireDisk(context.diagnosis.systemPlaces(), step);
    }
    return step;
}

JobResult execute(Diagnosis &known, const JobContext &context)
{
    context.progress(u"hibernation"_s);
    QStringList failed;
    const auto forget = [&failed](const QString &path, const QByteArray &page) {
        // Read again: only what is still a hibernated session is written over.
        if (!isHibernationSignature(page)) {
            return;
        }
        const CommandResult result = runCommand(u"/usr/sbin/mkswap"_s, arguments(parseSwapIdentity(page), path), 5 * MinuteMs);
        if (!result.ok) {
            failed.append(result.detail);
        }
    };
    for (const Volume &volume : std::as_const(known.hibernated.partitions)) {
        forget(volume.path, readPage(volume.path));
    }
    if (!known.hibernated.files.isEmpty()) {
        RepairMount mount;
        if (!openSystem(mount, known, {})) {
            return blocked(u"mount"_s, mount.detail());
        }
        for (const QString &file : std::as_const(known.hibernated.files)) {
            // The path has no links left: it does not lead outside the system.
            forget(mount.files().realPath(file), mount.files().readStart(file, 4096).value_or(QByteArray()));
        }
        if (!mount.close()) {
            return JobResult::failure(Protocol::Error::RepairIncomplete, mount.detail());
        }
    }
    return failed.isEmpty() ? JobResult::success({}) : JobResult::failure(Protocol::Error::ToolFailed, failed.join(u"; "_s));
}
}
