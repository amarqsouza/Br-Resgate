#include "bootfiles.h"

#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
GrubConfig parseGrubConfig(const QByteArray &content)
{
    GrubConfig config;
    const auto addUuid = [&config](const QString &uuid) {
        if (!uuid.isEmpty() && !config.uuids.contains(uuid)) {
            config.uuids.append(uuid);
        }
    };
    static const QRegularExpression uuidPattern(u"^[0-9A-Fa-f-]{8,36}$"_s);
    const QList<QByteArray> lines = content.split('\n');
    for (const QByteArray &rawLine : lines) {
        const QByteArray line = rawLine.simplified();
        if (line.startsWith('#')) {
            continue;
        }
        if (line.toLower().contains("bootmgfw.efi")) {
            config.startsWindows = true;
        }
        const QStringList words = QString::fromUtf8(line).split(u' ');
        const QString command = words.constFirst();
        if (command == "search.fs_uuid"_L1) {
            addUuid(words.value(1));
        } else if (command == "search"_L1 && words.contains("--fs-uuid"_L1)) {
            if (uuidPattern.match(words.constLast()).hasMatch()) {
                addUuid(words.constLast());
            }
        } else if (command == "linux"_L1 || command == "linuxefi"_L1) {
            const QString kernel = words.value(1).section(u'/', -1);
            if (!kernel.isEmpty() && !config.kernels.contains(kernel)) {
                config.kernels.append(kernel);
            }
        }
    }
    return config;
}

QByteArray setGrubOption(const QByteArray &content, const QByteArray &key, const QByteArray &value)
{
    // The file is a shell script: the last assignment is the one that counts.
    const QByteArray start = key + '=';
    const QByteArray assignment = start + value;
    QList<QByteArray> lines = content.split('\n');
    for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
        if (line->trimmed().startsWith(start)) {
            *line = assignment;
            return lines.join('\n');
        }
    }
    const bool ended = content.isEmpty() || content.endsWith('\n');
    return content + (ended ? "" : "\n") + assignment + '\n';
}

const EfiEntry *EfiBootEntries::entry(const QString &number) const
{
    const auto found = std::find_if(entries.begin(), entries.end(), [&number](const EfiEntry &entry) {
        return entry.number == number;
    });
    return found == entries.end() ? nullptr : &*found;
}

EfiBootEntries parseEfibootmgr(const QByteArray &output)
{
    static const QRegularExpression entryPattern(u"^Boot([0-9A-Fa-f]{4})(\\*?) +([^\\t]*)(?:\\t(.*))?$"_s);
    static const QRegularExpression partitionPattern(u"HD\\(\\d+,GPT,([0-9A-Fa-f-]{36})"_s);
    // Version 17: /File(\EFI\x.efi); some firmware and version 18: /\EFI\x.efi
    static const QRegularExpression filePattern(u"/(?:File\\()?(\\\\[^)]*?\\.efi)"_s, QRegularExpression::CaseInsensitiveOption);

    EfiBootEntries result;
    const QList<QByteArray> lines = output.split('\n');
    for (const QByteArray &rawLine : lines) {
        const QString line = QString::fromUtf8(rawLine);
        if (line.startsWith("BootOrder:"_L1)) {
            result.order = line.sliced(10).trimmed().split(u',', Qt::SkipEmptyParts);
            continue;
        }
        const QRegularExpressionMatch match = entryPattern.match(line);
        if (!match.hasMatch()) {
            continue;
        }
        EfiEntry entry;
        entry.number = match.captured(1);
        entry.active = !match.captured(2).isEmpty();
        entry.name = match.captured(3).trimmed();
        const QString device = match.captured(4);
        entry.partitionUuid = partitionPattern.match(device).captured(1).toLower();
        entry.loader = filePattern.match(device).captured(1).replace(u'\\', u'/');
        result.entries.append(entry);
    }
    return result;
}

bool hasGrubBootCode(const QByteArray &firstSector)
{
    return firstSector.size() >= 512 && firstSector.first(440).contains("GRUB");
}

SwapIdentity parseSwapIdentity(const QByteArray &firstPage)
{
    // After 1024 bytes and three numbers: 16 bytes of UUID and 16 of name.
    constexpr qsizetype Start = 1024 + 3 * 4;
    if (firstPage.size() < Start + 32) {
        return {};
    }
    const QByteArray id = firstPage.sliced(Start, 16);
    const QByteArray label = firstPage.sliced(Start + 16, 16);
    const bool empty = id.count('\0') == id.size();
    return {empty ? QString() : QUuid::fromRfc4122(id).toString(QUuid::WithoutBraces), QString::fromUtf8(label.first(label.indexOf('\0') < 0 ? label.size() : label.indexOf('\0')))};
}

bool isHibernationSignature(const QByteArray &firstPage)
{
    if (firstPage.size() < 4096) {
        return false;
    }
    const QByteArray signature = firstPage.sliced(4096 - 10, 10);
    return signature.startsWith("S1SUSPEND") || signature.startsWith("S2SUSPEND") || signature.startsWith("ULSUSPEND") || signature.startsWith("LINHIB0001");
}
}
