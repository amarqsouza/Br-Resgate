#pragma once

#include "repairplan.h"

// Repair R0 (specs.md, seções 5.3 e 6), only in the advanced mode: forgets the
// session saved by hibernation, so that the disk can be repaired. What was open and
// not saved is lost, and it cannot be undone.
namespace Resgate::HibernationRepair
{
StepPlan plan(const PlanContext &context);
JobResult execute(Diagnosis &known, const JobContext &context);
}
