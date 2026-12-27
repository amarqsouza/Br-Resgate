#pragma once

#include "repairplan.h"

// Repair R1 (specs.md, seção 6): corrects the organization of the files on the
// disk, in the mode of e2fsck that is safe without anyone looking. With "force" in
// the request, offered only in the advanced mode, also what may lose files.
namespace Resgate::DiskRepair
{
StepPlan plan(const PlanContext &context);
// Cannot be undone, nor cancelled once it starts.
JobResult execute(bool force, Diagnosis &known, const JobContext &context);
}
