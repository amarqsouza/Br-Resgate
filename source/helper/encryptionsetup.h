#pragma once

#include "blockdevices.h"
#include "checks.h"
#include "encryption.h"
#include "installedsystem.h"
#include "packages.h"

#include <functional>

// How an encrypted system starts: crypttab, key file, initramfs and GRUB (specs.md, D11 to D15).
namespace Resgate
{
// The key file that the installer of Br OS (Calamares) creates.
inline constexpr QLatin1StringView StandardKey{"/crypto_keyfile.bin"};

// An encrypted partition that the system opens, and its line in crypttab.
struct EncryptedPart {
    CrypttabEntry entry; // line 0: the root, without a line in crypttab
    Volume partition;    // without a path when it was not found
    bool assumed = false; // the line points somewhere else, but it can only be this one
    QString name;        // the mapping that the rest of the system expects
    QString folder;      // where it is used, "swap", or empty
};
// The root first, if it is encrypted. Without the ones that have a new key on every start.
QList<EncryptedPart> encryptedParts(const BlockDevices &devices, const InstalledSystem &system);

enum class KeyState { NotUsed, Works, Missing, Refused, Unknown };

struct EncryptedVolume {
    EncryptedPart part;
    LuksHeader header;
    KeyState key = KeyState::NotUsed;
    int passwordSlot = -1; // the one that the password of the person opens; -1 if not known
};

// What repair R8 needs to know, read together with the diagnosis.
struct EncryptionSetup {
    QList<EncryptedVolume> volumes;
    bool rootInside = false;
    bool bootInside = false; // GRUB itself has to open the disk
    QByteArray crypttab;
    bool standardKeyWorks = false; // StandardKey exists and opens the root, used or not
    QStringList missingPackages;   // that open the disks when the system starts
    QString keyHook;               // the script of Calamares that takes StandardKey to the initramfs; usually none
    bool keyExposed = false;       // a key is in a /boot that is not encrypted
    bool privateInitramfs = false; // only root reads it
    QString keyPattern;            // KEYFILE_PATTERN
    QStringList kernelsWithoutSupport;
    QStringList kernelsWithoutKey;
    QStringList kernelsOutdated; // created before the last change of crypttab
    QStringList kernelsNotRead;
    bool cryptodisk = false;     // GRUB_ENABLE_CRYPTODISK
    bool passwordForGrub = true; // GRUB can use the password of the person

    const EncryptedVolume *root() const
    {
        return rootInside && !volumes.isEmpty() ? &volumes.constFirst() : nullptr;
    }
    // The initramfs will have this key, with the configuration as it is.
    bool takesKey(const CrypttabEntry &entry) const;
};

// What examineEncryption() cannot read by itself; the tests give it.
struct EncryptionReader {
    std::function<LuksHeader(const Volume &)> header;
    std::function<KeyState(const Volume &, const QByteArray &)> tryKey;
    // The slot that the password opens, -1 if there is none; and whether it is portable.
    std::function<std::pair<int, bool>(const Volume &)> password;
    // Path in the system of an initramfs.
    std::function<std::optional<InitramfsContents>(const QString &)> initramfs;
};
EncryptionSetup examineEncryption(const SystemView &view, const PackageDatabase &database, const EncryptionReader &reader);

// D11 to D15; empty without encryption. portable: the password is typed in the same way everywhere.
QList<Check> checkEncryption(const EncryptionSetup &setup, bool portable);
}
