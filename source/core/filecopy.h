#pragma once

#include <QByteArray>
#include <QDate>
#include <QList>
#include <QString>

// The pure part of repair R7, the copy of personal files (specs.md, seção 6).
namespace Resgate::FileCopy
{
// What a destination cannot hold.
struct Limits {
    bool linuxNames = true;  // case-sensitive names, with any character, and symbolic links
    qint64 maximumSize = 0;  // of one file; 0 without limit
};
bool isDestination(const QString &filesystem);
Limits limitsOf(const QString &filesystem);

// Names that Windows formats refuse or silently change.
bool isPortableName(const QByteArray &name);
// Two names with the same key are the same file on those formats.
QString caseKey(const QByteArray &name);

// "Resgate <computer> 2026-12-25", valid in every format.
QString folderName(const QString &computer, const QDate &date);

// A path from the source folder, starting with '/', as an exact rsync pattern.
QByteArray excludePattern(const QByteArray &path);
// Bytes copied so far, from a piece of `--info=progress2`; -1 if it has none.
qint64 parseProgress(const QByteArray &output);
// Paths named by the error messages of rsync, without repetition.
QList<QByteArray> parseErrors(const QByteArray &output);
}
