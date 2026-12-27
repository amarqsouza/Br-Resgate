#pragma once

#include "repairplan.h"

// Repair R3 (specs.md, seção 6): makes the list of disks of the system agree with
// the disks that exist. Can be undone.
namespace Resgate::FstabRepair
{
struct Change {
    int line = 0; // 0: a new line
    QString mountPoint;
    QString type;
    QString device; // "UUID=…"; empty: only stop waiting for it
};
struct Plan {
    QList<Change> changes;
    QString resume; // new value of RESUME; empty: it stays
};

StepPlan plan(const PlanContext &context, Plan &plan);
QByteArray apply(const QByteArray &fstab, const QList<Change> &changes);
// Errors of `findmnt --verify` that the old file did not have. A disk that is not
// connected is not one of them: findmnt says so even of lines with nofail.
QStringList newErrors(const QByteArray &before, const QByteArray &after);
JobResult execute(const Plan &plan, Diagnosis &known, const JobContext &context);
}
