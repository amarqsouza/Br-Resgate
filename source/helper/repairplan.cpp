#include "repairplan.h"

#include "protocol.h"
#include "repairmount.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
void PlanContext::requireDisk(const QList<Diagnosis::Place> &places, StepPlan &step) const
{
    for (const Diagnosis::Place &place : places) {
        if (place.state == FilesystemState::Fixable) {
            step.needs.append(u"R1"_s);
        } else if (place.state != FilesystemState::Good) {
            step.blockers.append(u"filesystem"_s);
        }
    }
}

void PlanContext::requireFolders(const QStringList &folders, StepPlan &step) const
{
    const auto isNeeded = [&folders](const QString &folder) {
        return folders.isEmpty() ? folder != "/home"_L1 : folders.contains(folder);
    };
    if (std::any_of(diagnosis.missingFolders.begin(), diagnosis.missingFolders.end(), isNeeded)) {
        step.blockers.append(u"fstab"_s);
    }
    if (std::any_of(diagnosis.places.begin(), diagnosis.places.end(), [&isNeeded](const Diagnosis::Place &place) {
            return place.assumed && isNeeded(place.folder);
        })) {
        step.needs.append(u"R3"_s);
    }
}

void PlanContext::requireSpace(const QString &folder, qint64 bytes, StepPlan &step) const
{
    if (diagnosis.space.freeFor(folder) >= bytes) {
        return;
    }
    if (diagnosis.space.freeFor(folder, items) >= bytes) {
        step.needs.append(u"R2"_s);
    } else {
        step.blockers.append(u"noSpace"_s);
    }
}

bool openSystem(RepairMount &mount, const Diagnosis &known, const Volume &efi)
{
    bool ok = mount.open(known.system.root.path);
    const QList<Diagnosis::Place> places = known.systemPlaces();
    for (const Diagnosis::Place &place : places) {
        if (ok && place.folder != "/"_L1) {
            ok = mount.mountInside(place.folder, place.volume.path, u"ext4"_s);
        }
    }
    if (ok && !efi.path.isEmpty()) {
        ok = mount.mountInside(u"/boot/efi"_s, efi.path, u"vfat"_s);
    }
    return ok;
}

Volume efiVolumeOf(const Diagnosis &known)
{
    for (const EfiChoice &choice : known.boot.efiChoices) {
        if (known.boot.uefi && choice.volume.path == known.boot.efiPath) {
            return choice.volume;
        }
    }
    return {};
}

QString insideSystem(const QString &command)
{
    return u"chroot: "_s + command;
}

JobResult blocked(const QString &blocker, const QString &detail)
{
    return JobResult::failure(Protocol::Error::Blocked, detail, {{u"blocker"_s, blocker}});
}
}
