#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

// What GRUB and the firmware use to start the system.
namespace Resgate
{
struct GrubConfig {
    QStringList uuids;   // file systems that search and root= name, without repetition
    QStringList kernels; // file names of the linux lines, without the folder
    bool startsWindows = false;
};
GrubConfig parseGrubConfig(const QByteArray &content);

// Sets KEY=value in /etc/default/grub, keeping everything else as it is.
QByteArray setGrubOption(const QByteArray &content, const QByteArray &key, const QByteArray &value);

struct EfiEntry {
    QString number; // "0001"
    QString name;
    bool active = false;
    QString partitionUuid; // lower case; empty when it is not a file on a partition
    QString loader;        // "/EFI/debian/shimx64.efi"
};
struct EfiBootEntries {
    QStringList order;
    QList<EfiEntry> entries;

    const EfiEntry *entry(const QString &number) const;
};
// Output of efibootmgr, versions 17 (with -v) and 18.
EfiBootEntries parseEfibootmgr(const QByteArray &output);

// First sector of the disk: GRUB's boot code writes its own name there.
bool hasGrubBootCode(const QByteArray &firstSector);

// Last bytes of the first page of a swap area, where the kernel marks hibernation.
bool isHibernationSignature(const QByteArray &firstPage);
// What the first page of a swap area says about it. Hibernation does not change this part.
struct SwapIdentity {
    QString uuid;
    QString label;
};
SwapIdentity parseSwapIdentity(const QByteArray &firstPage);
}
