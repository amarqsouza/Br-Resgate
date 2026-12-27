#pragma once

#include "diagnosis.h"
#include "job.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

// What the repairs R1 to R5 share (specs.md, seção 6).
namespace Resgate
{
class RepairMount;

// The part of a plan that each repair decides about itself.
struct StepPlan {
    QStringList blockers; // why it cannot be done now
    QStringList needs;    // repairs that have to come in the same plan
    QJsonObject data;     // what it will do, for the interface
    // The commands that change something, for the advanced mode. Those of the installed
    // system come from insideSystem().
    QStringList commands;
};

// What is known while a plan is made. The conditions below add to a step what it
// lacks: a repair that solves it or, if none does, the reason why it cannot be done.
struct PlanContext {
    const QJsonObject &request;
    const BlockDevices &devices;
    const Diagnosis &diagnosis;
    QStringList steps; // the repairs in the plan so far
    QStringList items; // what repair R2 would delete

    // The partitions are free of errors: writing to a damaged one makes it worse.
    void requireDisk(const QList<Diagnosis::Place> &places, StepPlan &step) const;
    // These folders are where the system expects them. Empty: all but the personal files.
    void requireFolders(const QStringList &folders, StepPlan &step) const;
    void requireSpace(const QString &folder, qint64 bytes, StepPlan &step) const;
};

// Mounts for writing what a repair needs: everything but the personal files, which
// have nothing to do with it. efi: the EFI partition, or a volume without a path.
bool openSystem(RepairMount &mount, const Diagnosis &known, const Volume &efi);
// The one of this system; without a path when it is not known, or in BIOS.
Volume efiVolumeOf(const Diagnosis &known);

// Marks a command that runs inside the installed system.
QString insideSystem(const QString &command);

// The step could not even start, for a reason with the same names as in the plan.
JobResult blocked(const QString &blocker, const QString &detail = {});
}
