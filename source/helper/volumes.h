#pragma once

#include "blockdevices.h"
#include "installedsystem.h"
#include "job.h"
#include "workspace.h"

#include <optional>

// Reading of disks and systems, shared by all the operations. Nothing here writes to a disk.
namespace Resgate
{
std::optional<BlockDevices> readDevices(const JobContext &context, QString *detail);
// Serial numbers and other names that only one disk in the world has, to be hidden.
QStringList readIdentifiers();

// A disk that can be taken away and written to, and is none of these: for copies.
bool isExternalDestination(const BlockDevices &devices, const Volume &volume, const QStringList &usedDisks);

// The files of a volume, mounted by the session or not.
TargetRoot openVolume(Workspace &workspace, const Volume &volume);

// The system on a volume, if there is one.
std::optional<InstalledSystem> identify(const Volume &volume);
}
