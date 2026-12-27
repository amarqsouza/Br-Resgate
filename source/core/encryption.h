#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

// Disks encrypted with LUKS (specs.md, seções 5.4 and 6, R8).
namespace Resgate
{
struct LuksSlot {
    int number = 0;
    QString kdf; // "pbkdf2", "argon2i" or "argon2id"
};
struct LuksHeader {
    int version = 0; // 0 when it could not be read
    QList<LuksSlot> keySlots;

    const LuksSlot *slot(int number) const;
    bool isFull() const;
};
// Output of `cryptsetup luksDump`, of LUKS1 and LUKS2.
LuksHeader parseLuksDump(const QByteArray &output);
// "Key slot 1 unlocked.", of `cryptsetup --verbose open`; -1 when it does not say.
int parseUnlockedSlot(const QByteArray &output);

// What matters in the output of `lsinitramfs -l`.
struct InitramfsContents {
    bool cryptsetup = false;
    qint64 tableSize = -1; // of cryptroot/crypttab, which says what to open; -1 without it
    QStringList keys;      // "crypto_keyfile.bin", "cryptroot/keyfiles/…"

    // Can it open the disk of the system? key: the file that crypttab names, or empty.
    bool opensDisk() const
    {
        return cryptsetup && tableSize > 0;
    }
    bool hasKey(const QString &key, const QString &mapping) const;
};
InitramfsContents parseInitramfsList(const QByteArray &output);

// All its characters are in the same place in the American keyboard, which GRUB uses,
// and in the other ones with the letters in the same order.
bool isPortablePassword(const QByteArray &password);

// A name that the device mapper and every script accept without escaping.
bool isMappingName(const QString &name);

// The value of a shell variable matches this path, as the shell would compare it.
bool matchesPattern(const QString &pattern, const QString &path);
}
