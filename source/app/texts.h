#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

// Translates the stable names of the helper into plain language (specs.md, seções 7.2 e 9).
class KLocalizedString;

namespace Resgate::Texts
{
// For the first page, while nobody reviewed the translation in use; empty otherwise.
QString reviewNotice();
// A warning about losing something. Until the translation is reviewed, in English too.
QString careful(const KLocalizedString &text);
// The same, with places on the disk in %1: each language names them in its own way.
QString careful(const KLocalizedString &text, const QStringList &paths);
// The same, with a number in %1: not every language writes it with 0 to 9.
QString careful(const KLocalizedString &text, qint64 count);

struct CheckText {
    QString title;       // what was examined
    QString explanation; // what was found and what it means
};
CheckText check(const QJsonObject &check);
QString status(const QString &status);

// Position of a check in the order of the repairs; the disk and hibernation come first.
int repairOrder(const QString &checkId);

QString unsupportedReason(const QString &reason);
QString error(const QString &code);
QString progress(const QString &step, const QJsonObject &data = {});
QString folder(const QString &path);
QString swap();
QString skippedReason(const QString &reason);
// Name of a repair. step: as in the plan or in the result.
QString repair(const QJsonObject &step);
// Why a repair cannot be done now, and what to do about it.
QString blocker(const QString &code);
QString repairWarning(const QString &code);
// How a repair ended.
QString repairResult(const QJsonObject &step);
QString entryFailed();
}
