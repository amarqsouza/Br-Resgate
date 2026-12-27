#include "encryption.h"

#include <QRegularExpression>

#include <algorithm>
#include <fnmatch.h>

using namespace Qt::StringLiterals;

namespace Resgate
{
const LuksSlot *LuksHeader::slot(int number) const
{
    const auto found = std::find_if(keySlots.begin(), keySlots.end(), [number](const LuksSlot &slot) {
        return slot.number == number;
    });
    return found == keySlots.end() ? nullptr : &*found;
}

bool LuksHeader::isFull() const
{
    return keySlots.size() >= (version == 1 ? 8 : 32);
}

LuksHeader parseLuksDump(const QByteArray &output)
{
    static const QRegularExpression version(u"^Version:\\s+(\\d+)"_s);
    static const QRegularExpression slotOfOne(u"^Key Slot (\\d+): ENABLED"_s);
    static const QRegularExpression slotOfTwo(u"^  (\\d+): luks2\\b"_s);
    static const QRegularExpression kdf(u"^\\s+PBKDF:\\s+(\\S+)"_s);
    LuksHeader header;
    bool inSlots = false;
    const QStringList lines = QString::fromUtf8(output).split(u'\n');
    for (const QString &line : lines) {
        if (!line.isEmpty() && !line.at(0).isSpace()) {
            // The digests and tokens that come later also have numbers.
            inSlots = line.startsWith("Keyslots:"_L1);
        }
        if (const auto match = version.match(line); match.hasMatch() && header.version == 0) {
            header.version = match.captured(1).toInt();
        } else if (const auto one = slotOfOne.match(line); one.hasMatch()) {
            header.keySlots.append(LuksSlot{one.captured(1).toInt(), u"pbkdf2"_s});
        } else if (const auto two = slotOfTwo.match(line); inSlots && two.hasMatch()) {
            header.keySlots.append(LuksSlot{two.captured(1).toInt(), {}});
        } else if (const auto name = kdf.match(line); inSlots && name.hasMatch() && !header.keySlots.isEmpty()) {
            header.keySlots.last().kdf = name.captured(1);
        }
    }
    if (header.version != 1 && header.version != 2) {
        return {};
    }
    return header;
}

int parseUnlockedSlot(const QByteArray &output)
{
    static const QRegularExpression unlocked(u"Key slot (\\d+) unlocked"_s);
    const auto match = unlocked.match(QString::fromUtf8(output));
    return match.hasMatch() ? match.captured(1).toInt() : -1;
}

bool InitramfsContents::hasKey(const QString &key, const QString &mapping) const
{
    // The hook of Calamares keeps the path; the one of Debian uses the name of the mapping.
    return keys.contains(key.sliced(key.startsWith(u'/') ? 1 : 0)) || keys.contains(u"cryptroot/keyfiles/%1.key"_s.arg(mapping));
}

InitramfsContents parseInitramfsList(const QByteArray &output)
{
    // "-rw-r--r--   1 root     root           90 Dec 25 10:00 cryptroot/crypttab"
    static const QRegularExpression entry(u"^([-dlcbps])\\S*\\s+\\d+\\s+\\S+\\s+\\S+\\s+(\\d+)\\s+\\S+\\s+\\d+\\s+\\S+\\s+(.+)$"_s);
    InitramfsContents contents;
    const QList<QByteArray> lines = output.split('\n');
    for (const QByteArray &line : lines) {
        // Thousands of lines: only the few that may matter are worth the comparison.
        if (!line.contains("crypt")) {
            continue;
        }
        const auto match = entry.match(QString::fromUtf8(line));
        if (!match.hasMatch() || match.capturedView(1) == "d"_L1) {
            continue;
        }
        QString path = match.captured(3).section(" -> "_L1, 0, 0);
        while (path.startsWith("./"_L1) || path.startsWith(u'/')) {
            path.remove(0, path.startsWith(u'/') ? 1 : 2);
        }
        if (path.endsWith("bin/cryptsetup"_L1)) {
            contents.cryptsetup = true;
        } else if (path == "cryptroot/crypttab"_L1) {
            contents.tableSize = match.captured(2).toLongLong();
        } else if (match.captured(2) != "0"_L1 && (path == "crypto_keyfile.bin"_L1 || path.startsWith("cryptroot/keyfiles/"_L1))) {
            contents.keys.append(path);
        }
    }
    return contents;
}

bool isPortablePassword(const QByteArray &password)
{
    return std::all_of(password.begin(), password.end(), [](char character) {
        return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9')
            || QByteArrayView(" !@#$%&*()-_=+,.<>").contains(character);
    });
}

bool isMappingName(const QString &name)
{
    static const QRegularExpression valid(u"^[A-Za-z0-9_][A-Za-z0-9_.+-]{0,99}$"_s);
    return valid.match(name).hasMatch() && name != "control"_L1 && !name.startsWith("br-resgate"_L1);
}

bool matchesPattern(const QString &pattern, const QString &path)
{
    return !pattern.isEmpty() && ::fnmatch(pattern.toUtf8().constData(), path.toUtf8().constData(), 0) == 0;
}
}
