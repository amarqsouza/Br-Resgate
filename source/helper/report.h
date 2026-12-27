#pragma once

#include "blockdevices.h"
#include "commandrunner.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace Resgate
{
// The technical report (specs.md, seção 8): what was examined, run and changed since
// the helper started. For who helps the person, in English and with the codes. Has no
// passwords, no names of people or of their files, and no serial numbers.
class Report
{
public:
    void add(const CommandEvent &event);
    // operation: "diagnose", "plan", "execute" or "undo". data: what was answered. Only
    // the parts that say nothing about the person are used.
    void add(const QString &operation, const QJsonObject &data);
    void addFailure(const QString &operation, const QString &code, const QString &detail);

    // identifiers: serial numbers and the like, to hide wherever they are.
    QByteArray text(const BlockDevices &devices, const QStringList &identifiers) const;

    // What a program wrote, without what may be the name of a file of the person.
    static QByteArray withoutNames(const QString &program, const QByteArray &output);
    static QByteArray withoutIdentifiers(const QByteArray &text, const QStringList &identifiers);

private:
    struct Entry {
        QString time;
        QString title;   // of what is not a command
        QString program; // of a command
        QByteArray body;
        qsizetype omitted = 0; // bytes that did not fit
        QString end;
        int number = 0;
    };

    Entry *command(int number);
    void add(const QString &title, const QByteArray &body);

    QList<Entry> m_entries;
    qsizetype m_size = 0;
};
}
