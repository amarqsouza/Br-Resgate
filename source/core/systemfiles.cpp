#include "systemfiles.h"

#include <algorithm>
#include <functional>
#include <utility>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
QStringList fields(const QByteArray &line)
{
    return QString::fromUtf8(line.simplified()).split(u' ', Qt::SkipEmptyParts);
}

// fstab(5): spaces and tabs inside a field are written in octal.
QString unescape(QString field)
{
    return field.replace("\\040"_L1, " "_L1).replace("\\011"_L1, "\t"_L1).replace("\\134"_L1, "\\"_L1);
}
}

bool FstabEntry::isBlockDevice() const
{
    if (device.startsWith("/dev/sr"_L1) || device.startsWith("/dev/cdrom"_L1) || device.startsWith("/dev/fd"_L1) || device.startsWith("/dev/loop"_L1)
        || device.startsWith("/dev/zram"_L1)) {
        return false;
    }
    return device.startsWith("UUID="_L1) || device.startsWith("LABEL="_L1) || device.startsWith("PARTUUID="_L1) || device.startsWith("PARTLABEL="_L1)
        || device.startsWith("/dev/"_L1);
}

const FstabEntry *Fstab::at(const QString &mountPoint) const
{
    // With repeated lines, the last one is mounted over the others.
    const auto found = std::find_if(entries.rbegin(), entries.rend(), [&mountPoint](const FstabEntry &entry) {
        return entry.mountPoint == mountPoint;
    });
    return found == entries.rend() ? nullptr : &*found;
}

Fstab parseFstab(const QByteArray &content)
{
    Fstab fstab;
    const QList<QByteArray> lines = content.split('\n');
    for (int index = 0; index < lines.size(); ++index) {
        const QByteArray line = lines.at(index).trimmed();
        if (line.isEmpty() || line.startsWith('#')) {
            continue;
        }
        const QStringList parts = fields(line);
        const auto isNumber = [&parts](qsizetype field) {
            bool ok = true;
            if (field < parts.size()) {
                parts.at(field).toInt(&ok);
            }
            return ok;
        };
        // As libmount: only the last three are optional, the last two are numbers, and
        // what comes after them, usually a comment, is not read.
        if (parts.size() < 3 || !isNumber(4) || !isNumber(5)) {
            fstab.invalidLines.append(index + 1);
            continue;
        }
        FstabEntry entry;
        entry.line = index + 1;
        entry.device = unescape(parts.at(0));
        entry.mountPoint = unescape(parts.at(1));
        while (entry.mountPoint.size() > 1 && entry.mountPoint.endsWith(u'/')) {
            entry.mountPoint.chop(1);
        }
        entry.type = parts.at(2);
        entry.options = parts.value(3).split(u',', Qt::SkipEmptyParts);
        fstab.entries.append(entry);
    }
    return fstab;
}

namespace
{
// Where a field is in a line of fstab: start and length. The length is 0 without the field.
std::pair<qsizetype, qsizetype> findField(const QByteArray &line, int field)
{
    const auto isSpace = [](char character) {
        return character == ' ' || character == '\t' || character == '\r';
    };
    qsizetype position = 0;
    for (int index = 0;; ++index) {
        while (position < line.size() && isSpace(line.at(position))) {
            ++position;
        }
        const qsizetype start = position;
        while (position < line.size() && !isSpace(line.at(position))) {
            ++position;
        }
        if (index == field || start == position) {
            return {start, position - start};
        }
    }
}

QByteArray changeLine(const QByteArray &content, int line, const std::function<void(QByteArray &)> &change)
{
    QList<QByteArray> lines = content.split('\n');
    if (line >= 1 && line <= lines.size()) {
        change(lines[line - 1]);
    }
    return lines.join('\n');
}
}

QByteArray setFstabDevice(const QByteArray &content, int line, const QString &device)
{
    return changeLine(content, line, [&device](QByteArray &text) {
        const auto [start, length] = findField(text, 0);
        text.replace(start, length, device.toUtf8());
    });
}

QByteArray addFstabOption(const QByteArray &content, int line, const QString &option)
{
    return changeLine(content, line, [&option](QByteArray &text) {
        const auto [start, length] = findField(text, 3);
        // Without options in the line, "defaults" is what it means.
        text.insert(start + length, length > 0 ? QByteArray(',' + option.toUtf8()) : QByteArray(" defaults," + option.toUtf8()));
    });
}

QByteArray appendFstabLine(const QByteArray &content, const QString &line)
{
    const bool ended = content.isEmpty() || content.endsWith('\n');
    return content + (ended ? "" : "\n") + line.toUtf8() + '\n';
}

QByteArray withoutLines(const QByteArray &content, const QList<int> &lines)
{
    QList<QByteArray> kept;
    const QList<QByteArray> all = content.split('\n');
    for (int index = 0; index < all.size(); ++index) {
        if (!lines.contains(index + 1)) {
            kept.append(all.at(index));
        }
    }
    return kept.join('\n');
}

bool CrypttabEntry::hasRandomKey() const
{
    return key == "/dev/urandom"_L1 || key == "/dev/random"_L1;
}

bool CrypttabEntry::usesKeyFile() const
{
    return key.startsWith(u'/') && !key.startsWith("/dev/"_L1);
}

QString CrypttabEntry::keyScript() const
{
    for (const QString &option : options) {
        if (option.startsWith("keyscript="_L1)) {
            return option.sliced(10);
        }
    }
    return {};
}

QList<CrypttabEntry> parseCrypttab(const QByteArray &content)
{
    QList<CrypttabEntry> entries;
    const QList<QByteArray> lines = content.split('\n');
    for (int index = 0; index < lines.size(); ++index) {
        const QStringList parts = fields(lines.at(index));
        if (parts.size() >= 2 && !parts.at(0).startsWith(u'#')) {
            entries.append({unescape(parts.at(0)), unescape(parts.at(1)), unescape(parts.value(2)), parts.value(3).split(u',', Qt::SkipEmptyParts), index + 1});
        }
    }
    return entries;
}

QByteArray setCrypttabEntry(const QByteArray &content, const CrypttabEntry &entry)
{
    const auto escape = [](QString field) {
        return field.replace(u'\\', "\\134"_L1).replace(u' ', "\\040"_L1).replace(u'\t', "\\011"_L1);
    };
    const QStringList values{escape(entry.name), escape(entry.device), entry.key.isEmpty() ? u"none"_s : escape(entry.key), entry.options.join(u',')};
    if (entry.line == 0) {
        return appendFstabLine(content, values.join(u' ').trimmed());
    }
    return changeLine(content, entry.line, [&values](QByteArray &text) {
        for (int index = 0; index < values.size(); ++index) {
            const auto [start, length] = findField(text, index);
            const QByteArray value = values.at(index).toUtf8();
            if (length > 0) {
                text.replace(start, length, value);
            } else if (!value.isEmpty()) {
                text = text.trimmed() + ' ' + value;
            }
        }
    });
}

QByteArray setShellVariable(const QByteArray &content, const QByteArray &name, const QByteArray &value)
{
    QList<QByteArray> lines = content.split('\n');
    const QByteArray assignment = name + "=\"" + value + '"';
    bool found = false;
    for (QByteArray &line : lines) {
        // Every one of them: the last is what counts.
        if (line.trimmed().startsWith(QByteArray(name + '='))) {
            line = assignment;
            found = true;
        }
    }
    return found ? lines.join('\n') : appendFstabLine(content, QString::fromUtf8(assignment));
}

QHash<QString, QString> parseKeyValues(const QByteArray &content)
{
    QHash<QString, QString> values;
    const QList<QByteArray> lines = content.split('\n');
    for (const QByteArray &rawLine : lines) {
        const QString line = QString::fromUtf8(rawLine.trimmed());
        const qsizetype equals = line.indexOf(u'=');
        if (equals <= 0 || line.startsWith(u'#')) {
            continue;
        }
        QString value = line.sliced(equals + 1).trimmed();
        if (value.size() >= 2 && (value.startsWith(u'"') || value.startsWith(u'\'')) && value.endsWith(value.front())) {
            value = value.sliced(1, value.size() - 2);
        }
        values.insert(line.first(equals).trimmed(), value);
    }
    return values;
}

QList<User> parseUsers(const QByteArray &passwd)
{
    QList<User> users;
    const QList<QByteArray> lines = passwd.split('\n');
    for (const QByteArray &line : lines) {
        const QList<QByteArray> parts = line.split(':');
        if (parts.size() != 7) {
            continue;
        }
        const uint id = parts.at(2).toUInt();
        const QByteArray shell = parts.at(6).trimmed();
        if (id >= 1000 && id <= 59999 && !shell.endsWith("/nologin") && !shell.endsWith("/false")) {
            users.append({QString::fromUtf8(parts.at(0)), id, QString::fromUtf8(parts.at(5))});
        }
    }
    return users;
}

QString swapUnitDevice(const QByteArray &content)
{
    return parseKeyValues(content).value(u"What"_s);
}
}
