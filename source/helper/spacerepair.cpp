#include "spacerepair.h"

#include "protocol.h"
#include "repairmount.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate::SpaceRepair
{
namespace
{
constexpr int MinuteMs = 60 * 1000;
constexpr qint64 MiB = 1024 * 1024;
const QString Journalctl = u"/usr/bin/journalctl"_s;
const QString Dpkg = u"/usr/bin/dpkg"_s;

QStringList vacuumArguments(const QString &folder)
{
    return {u"--directory="_s + folder, u"--vacuum-size=100M"_s};
}

// The partitions that are mounted for the repair, and how much is free in each one.
QHash<QString, struct statvfs> measure(const TargetRoot &files, const QList<SpacePlace> &places)
{
    QHash<QString, struct statvfs> found;
    for (const SpacePlace &place : places) {
        const std::optional<struct statvfs> space = files.space(place.folder);
        // The personal files stay closed: that folder would show the space of the root.
        if (space && place.folder != "/home"_L1) {
            found.insert(place.folder, *space);
        }
    }
    return found;
}
}

QStringList chosenItems(const QJsonObject &request, const Diagnosis &diagnosis)
{
    const QJsonValue wanted = request.value("items"_L1);
    QStringList items;
    for (const SpaceItem &item : diagnosis.space.items) {
        if (!wanted.isArray() || wanted.toArray().contains(item.id)) {
            items.append(item.id);
        }
    }
    return items;
}

StepPlan plan(const PlanContext &context)
{
    StepPlan step;
    const SpaceSetup &space = context.diagnosis.space;
    QJsonArray places;
    for (const SpacePlace &place : space.places) {
        if (place.full) {
            const qint64 after = space.freeAfter(place, context.items);
            places.append(QJsonObject{{u"place"_s, place.folder}, {u"free"_s, qMax<qint64>(place.free, 0)}, {u"after"_s, qMax<qint64>(after, 0)}, {u"enough"_s, after >= place.needed}});
        }
    }
    QJsonArray items;
    for (const SpaceItem &item : space.items) {
        QJsonObject bytes;
        qint64 total = 0;
        for (const auto &[place, count] : item.bytes.asKeyValueRange()) {
            total += count;
        }
        items.append(QJsonObject{{u"id"_s, item.id}, {u"bytes"_s, total}, {u"selected"_s, context.items.contains(item.id)}, {u"kernels"_s, QJsonArray::fromStringList(item.kernels)}});
    }
    QJsonArray largest;
    for (const auto &[path, bytes] : space.largest) {
        largest.append(QJsonObject{{u"path"_s, path}, {u"bytes"_s, bytes}});
    }
    for (const SpaceItem &item : space.items) {
        if (!context.items.contains(item.id)) {
            continue;
        }
        if (!item.files.isEmpty()) {
            step.commands.append(insideSystem(u"rm %1 (%2)"_s.arg(item.id == "packages"_L1 ? u"/var/cache/apt/archives/*.deb"_s : u"/boot/initrd.img-*.new"_s).arg(item.files.size())));
        }
        for (const QString &folder : item.folders) {
            step.commands.append(commandLine(Journalctl, vacuumArguments(folder)));
        }
        if (!item.packages.isEmpty()) {
            step.commands.append(insideSystem(commandLine(Dpkg, QStringList{u"--purge"_s} + item.packages)));
        }
    }
    step.data = {{u"places"_s, places}, {u"items"_s, items}, {u"largest"_s, largest}};

    if (space.items.isEmpty()) {
        step.blockers.append(places.isEmpty() ? u"nothingToDo"_s : u"nothingToFree"_s);
    } else if (context.items.isEmpty()) {
        step.blockers.append(u"nothingChosen"_s);
    }
    context.requireDisk(context.diagnosis.systemPlaces(), step);
    if (context.items.contains("kernels"_L1)) {
        // The startup menu is created again without them.
        context.requireFolders({}, step);
    }
    return step;
}

JobResult execute(const QStringList &items, Diagnosis &known, const JobContext &context)
{
    context.progress(u"space"_s);
    RepairMount mount;
    if (!openSystem(mount, known, efiVolumeOf(known))) {
        return blocked(u"mount"_s, mount.detail());
    }
    const TargetRoot &files = mount.files();
    const QHash<QString, struct statvfs> before = measure(files, known.space.places);
    QStringList problems;
    for (const SpaceItem &item : std::as_const(known.space.items)) {
        if (!items.contains(item.id)) {
            continue;
        }
        for (const QString &file : item.files) {
            if (!files.remove(file)) {
                problems.append(file);
            }
        }
        for (const QString &folder : item.folders) {
            // The path has no links left: it does not lead outside the system.
            const QString path = files.realPath(folder);
            const CommandResult result = runCommand(Journalctl, vacuumArguments(path), 10 * MinuteMs);
            if (path.isEmpty() || !result.ok) {
                problems.append(result.detail);
            }
        }
        if (!item.packages.isEmpty()) {
            context.progress(u"oldKernels"_s);
            // dpkg itself, and not APT, which refuses to work after an interrupted update.
            // It checks that no other package needs them, and runs what creates the menu again.
            const CommandResult result = mount.prepareChroot(known.boot.uefi) && mount.preparePackages()
                ? mount.run(Dpkg, QStringList{u"--purge"_s} + item.packages, 60 * MinuteMs, mount.language())
                : CommandResult{};
            if (!result.ok) {
                problems.append(result.detail + mount.detail());
            }
        }
    }
    files.sync();
    const QHash<QString, struct statvfs> after = measure(files, known.space.places);
    qint64 freed = 0;
    for (SpacePlace &place : known.space.places) {
        if (after.contains(place.folder) && before.contains(place.folder)) {
            const struct statvfs &space = after[place.folder];
            freed += qMax<qint64>((qint64(space.f_bfree) - qint64(before[place.folder].f_bfree)) * qint64(space.f_frsize), 0);
            place.read(space);
        }
    }
    if (!mount.close()) {
        return JobResult::failure(Protocol::Error::RepairIncomplete, mount.detail());
    }
    if (!problems.isEmpty()) {
        qWarning("br-resgate-helper: space: %s", qUtf8Printable(problems.join(u"; "_s)));
    }
    return freed >= MiB ? JobResult::success({{u"freed"_s, freed}}) : blocked(u"nothingToFree"_s, problems.join(u"; "_s));
}
}
