#pragma once

#include <QByteArray>

// Output of `smartctl -H -A -j` (specs.md, D1).
namespace Resgate
{
enum class DiskHealth {
    Unavailable, // common in USB adapters and virtual machines
    Good,
    Worn,    // answers "passed", but already has sectors it cannot read
    Failing, // the disk itself predicts failure
};
DiskHealth parseSmart(const QByteArray &json);
}
