#pragma once

#include <QStringList>

#include <functional>

class QWidget;

namespace Resgate
{
// Asks and, if accepted, unmounts disks that the session has mounted, as the user.
// done(true): try again; it may still be in use. done(false): refused.
// encrypted: partitions to be locked after that.
void offerToCloseDisks(QWidget *parent, const QStringList &devices, const std::function<void(bool)> &done, const QStringList &encrypted = {});
}
