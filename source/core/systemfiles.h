#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

// Text files of the installed system. Malformed lines are skipped or reported, never fatal.
namespace Resgate
{
struct FstabEntry {
    int line = 0; // from 1
    QString device;
    QString mountPoint;
    QString type;
    QStringList options;

    bool isSwap() const
    {
        return type == QLatin1StringView("swap");
    }
    // The device is missing: does the system still start without waiting for it?
    bool isOptional() const
    {
        return options.contains(QLatin1StringView("noauto")) || options.contains(QLatin1StringView("nofail"));
    }
    // Names a local disk or partition, not tmpfs, a network folder, a file or a CD drive.
    bool isBlockDevice() const;
};

struct Fstab {
    QList<FstabEntry> entries;
    QList<int> invalidLines;

    const FstabEntry *at(const QString &mountPoint) const;
};
Fstab parseFstab(const QByteArray &content);

// Changes to fstab that keep every other character as it is. line starts at 1.
QByteArray setFstabDevice(const QByteArray &content, int line, const QString &device);
QByteArray addFstabOption(const QByteArray &content, int line, const QString &option);
QByteArray appendFstabLine(const QByteArray &content, const QString &line);
QByteArray withoutLines(const QByteArray &content, const QList<int> &lines);

struct CrypttabEntry {
    QString name;
    QString device;
    QString key;
    QStringList options;
    int line = 0; // from 1

    // Names a file: not asked to the person, and not one of the devices of the kernel.
    bool usesKeyFile() const;
    // The program that gives the key instead of the file itself; empty without one.
    QString keyScript() const;
    // A new key on every start: nothing on it survives, not even hibernation.
    bool hasRandomKey() const;
};
QList<CrypttabEntry> parseCrypttab(const QByteArray &content);
// Writes the four fields of this entry in its line, or in a new one when line is 0.
// The other lines, and the spaces between the fields, stay as they are.
QByteArray setCrypttabEntry(const QByteArray &content, const CrypttabEntry &entry);
// Sets KEY="value" in a file that a shell reads, keeping everything else as it is.
QByteArray setShellVariable(const QByteArray &content, const QByteArray &name, const QByteArray &value);

// KEY=value files with shell quoting: os-release, conf.d/resume.
QHash<QString, QString> parseKeyValues(const QByteArray &content);

// People who use the system: UID 1000 to 59999 and a shell that allows login.
struct User {
    QString name;
    uint id = 0;
    QString home;
};
QList<User> parseUsers(const QByteArray &passwd);

// What= of a systemd .swap unit; empty if there is none.
QString swapUnitDevice(const QByteArray &content);
}
