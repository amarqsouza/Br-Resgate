#pragma once

#include "repairplan.h"

// Repair R6 (specs.md, seção 6): a new password for a person who uses the system.
// The password comes in a secret question, never in the request, and goes to
// chpasswd by its standard input.
namespace Resgate::PasswordRepair
{
// The request may have "user"; with only one, it is chosen.
StepPlan plan(const PlanContext &context, QString &user);
// Asks "newPassword" (user). Cannot be undone: a copy of the old one would let someone
// use the system and hide it.
JobResult execute(const QString &user, Diagnosis &known, const JobContext &context);
}
