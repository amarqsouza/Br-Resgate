#pragma once

#include "blockdevices.h"
#include "job.h"
#include "repairplan.h"
#include "systemfiles.h"

// R8: makes an encrypted system open its disk when it starts (specs.md, seção 6). It only
// corrects the configuration and the keys: R4 installs what is missing and creates the
// files that start the system, and R5 installs GRUB.
namespace Resgate
{
class UnlockedDisks;

namespace EncryptionRepair
{
struct Plan {
    QList<CrypttabEntry> lines; // of crypttab, as they will be
    bool newKey = false;        // creates the key file; otherwise the one that exists is used
    QStringList keyFor;         // partitions that have to accept the key file
    QString pattern;            // for KEYFILE_PATTERN; empty to leave it
    bool privateInitramfs = false;
    bool cryptodisk = false;
    QString removeHook; // the script that would take the key to a /boot that is not encrypted
    QStringList packages; // for R4 to install
    QString convert; // partition whose password GRUB cannot use yet
    int slot = -1;
    Volume destination; // of the safety copy of the headers

    bool changesFiles() const
    {
        return !lines.isEmpty() || !keyFor.isEmpty() || !pattern.isEmpty() || cryptodisk || !removeHook.isEmpty();
    }
    bool changesHeader() const
    {
        return !keyFor.isEmpty() || !convert.isEmpty();
    }
};

// Whether there is something that this repair solves, whatever is chosen in it.
bool isNeeded(const Diagnosis &diagnosis);
// "encryption" in the request: "backup", the device for the safety copy, and
// "withoutKey", to ask the password twice instead of creating a key.
StepPlan plan(const PlanContext &context, Plan &plan);
JobResult execute(const Plan &plan, Diagnosis &known, const UnlockedDisks &disks, const JobContext &context);

// Files whose change only counts after the initramfs is created again.
QStringList startupFiles();
}
}
