#include "filecopy.h"

#include <QStringDecoder>
#include <QStringList>

#include <cstring>

using namespace Qt::StringLiterals;

namespace Resgate::FileCopy
{
bool isDestination(const QString &filesystem)
{
    return filesystem == "vfat"_L1 || filesystem == "exfat"_L1 || filesystem == "ntfs"_L1 || filesystem == "ext4"_L1 || filesystem == "btrfs"_L1
        || filesystem == "xfs"_L1;
}

Limits limitsOf(const QString &filesystem)
{
    if (filesystem == "vfat"_L1) {
        return {.linuxNames = false, .maximumSize = 4294967295};
    }
    return {.linuxNames = filesystem != "exfat"_L1 && filesystem != "ntfs"_L1, .maximumSize = 0};
}

bool isPortableName(const QByteArray &name)
{
    for (const char character : name) {
        if (uchar(character) < 32 || std::strchr("\\:*?\"<>|", character)) {
            return false;
        }
    }
    if (name.endsWith('.') || name.endsWith(' ')) {
        return false;
    }
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = decoder(name);
    return !decoder.hasError() && text.size() <= 255;
}

QString caseKey(const QByteArray &name)
{
    return QString::fromUtf8(name).toCaseFolded();
}

QString folderName(const QString &computer, const QDate &date)
{
    QString name;
    for (const QChar character : computer.simplified().left(60)) {
        name.append(character.isLetterOrNumber() || character == u'-' || character == u'_' || character == u' ' ? character : u'-');
    }
    return QStringList{u"Resgate"_s, name.trimmed(), date.toString(Qt::ISODate)}.join(u' ').simplified();
}

QByteArray excludePattern(const QByteArray &path)
{
    // rsync(1): the backslash is an escape only in patterns that have a wildcard.
    if (!path.contains('*') && !path.contains('?') && !path.contains('[')) {
        return path;
    }
    QByteArray pattern;
    for (const char character : path) {
        if (std::strchr("*?[]\\", character)) {
            pattern.append('\\');
        }
        pattern.append(character);
    }
    return pattern;
}

qint64 parseProgress(const QByteArray &output)
{
    // "\r   20971524  99%  800.00MB/s ...": the last complete one.
    const QList<QByteArray> pieces = output.split('\r');
    for (auto piece = pieces.rbegin(); piece != pieces.rend(); ++piece) {
        const QList<QByteArray> words = piece->simplified().split(' ');
        if (words.size() >= 2 && words.at(1).endsWith('%')) {
            bool ok = false;
            const qint64 bytes = words.at(0).toLongLong(&ok);
            if (ok) {
                return bytes;
            }
        }
    }
    return -1;
}

QList<QByteArray> parseErrors(const QByteArray &output)
{
    QList<QByteArray> paths;
    const QList<QByteArray> lines = output.split('\n');
    for (const QByteArray &line : lines) {
        // rsync: [sender] send_files failed to open "/a/b": Permission denied (13)
        const qsizetype first = line.indexOf('"');
        const qsizetype last = line.lastIndexOf('"');
        if (first < 0 || last <= first + 1) {
            continue;
        }
        const QByteArray path = line.sliced(first + 1, last - first - 1);
        if (!paths.contains(path)) {
            paths.append(path);
        }
    }
    return paths;
}
}
