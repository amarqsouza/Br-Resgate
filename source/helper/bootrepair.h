#pragma once

#include "backupset.h"
#include "repairplan.h"

// Repair R5 (specs.md, seção 6): installs GRUB again and creates its menu, with
// the programs of the installed system itself. Everything it changes is copied
// first, to be put back now, on a failure, or in another session.
namespace Resgate::BootRepair
{
struct Plan {
    Volume efi;     // with an empty path in BIOS
    QString folder; // in /EFI
    bool fallback = false; // also in /EFI/BOOT, which starts without an entry in the firmware
    bool entry = false;    // the entry of the firmware can be written
    bool entryFirst = false;
    bool osProber = false; // allow GRUB to look for Windows
};

// The request may have "efi" (path of the EFI partition to use) and "fallback".
StepPlan plan(const PlanContext &context, Plan &plan);
// After the first change it always goes to the end: half of this repair is worse
// than all or nothing. On a failure it undoes what it did.
JobResult execute(const Plan &plan, Diagnosis &known, const JobContext &context);

// What it writes, in bytes: GRUB itself, if it is not there yet, and the copies of
// everything that changes.
qint64 spaceInBoot(bool installed);
inline constexpr qint64 SpaceForBackup = 50 * 1024 * 1024;

// For undoing it: the parts of the disk outside the files, and the entry of the firmware.
QList<BackupSet::Area> areasOf(const BootSetup &boot);
bool removeEntry(const QJsonObject &change);
}
