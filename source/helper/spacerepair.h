#pragma once

#include "repairplan.h"

// Repair R2 (specs.md, seção 6): frees space, deleting only what the person chose
// from a list that never has anything personal.
namespace Resgate::SpaceRepair
{
// The items that the request chooses or, without a choice, all of them.
QStringList chosenItems(const QJsonObject &request, const Diagnosis &diagnosis);
StepPlan plan(const PlanContext &context);
// Cannot be undone.
JobResult execute(const QStringList &items, Diagnosis &known, const JobContext &context);
}
