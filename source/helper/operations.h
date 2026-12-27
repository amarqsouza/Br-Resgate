#pragma once

#include "diagnosis.h"
#include "job.h"

// The operations of the protocol that already exist. None writes to a disk.
namespace Resgate
{
JobResult scan(const JobContext &context);
// data: "device" and "uuid" of a system that scan() returned.
// diagnosis: what the repairs need to know, or empty if it did not reach the end.
// disks: the encrypted ones that are open.
class UnlockedDisks;
JobResult diagnose(const QJsonObject &data, const JobContext &context, const UnlockedDisks &disks, std::optional<Diagnosis> &diagnosis);
}
