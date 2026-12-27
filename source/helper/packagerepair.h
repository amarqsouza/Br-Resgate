#pragma once

#include "repairplan.h"

// Repair R4 (specs.md, seção 6): finishes an interrupted installation or update and
// creates again the files that start each kernel, with the programs of the system itself.
namespace Resgate::PackageRepair
{
StepPlan plan(const PlanContext &context);
// Cannot be undone. May ask "removePackages" (packages) and "network" (count, bytes).
// advanced: it may also ask to remove programs that the system needs, except the
// essential ones, and says which they are ("protected").
JobResult execute(bool advanced, Diagnosis &known, const JobContext &context);

// The initramfs of every kernel that has its modules, inside a mounted system.
// Returns the kernels that stayed without one.
QStringList createInitramfs(const RepairMount &mount, const JobContext &context);
}
