#include "texts.h"

#include "protocol.h"

#include <KFormat>
#include <KLocalizedString>

#include <QJsonArray>
#include <QLocale>
#include <QStringList>

using namespace Qt::StringLiterals;

namespace Resgate::Texts
{
namespace
{
const QStringList English{u"en_US"_s};

// languages: empty for the one in use.
QString nameOf(const QString &path, const QStringList &languages)
{
    const auto in = [&languages](const KLocalizedString &name) {
        return languages.isEmpty() ? name.toString() : name.toString(languages);
    };
    if (path == "/"_L1) {
        return in(ki18nc("@item place on the disk", "main system area"));
    }
    if (path == "/home"_L1) {
        return in(ki18nc("@item place on the disk", "personal files"));
    }
    if (path == "/boot"_L1 || path == "/boot/efi"_L1) {
        return in(ki18nc("@item place on the disk", "startup files (%1)").subs(path));
    }
    return path;
}

QStringList strings(const QJsonValue &value)
{
    QStringList list;
    const QJsonArray array = value.toArray();
    for (const QJsonValue &item : array) {
        list.append(item.toString());
    }
    return list;
}

QString folders(const QStringList &paths, const QStringList &languages = {})
{
    QStringList names;
    for (const QString &path : paths) {
        names.append(nameOf(path, languages));
    }
    return (languages.isEmpty() ? QLocale() : QLocale(languages.constFirst())).createSeparatedList(names);
}

QString disk(const QString &code)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "The disk reports that it is healthy.");
    }
    if (code == "failing"_L1) {
        return careful(ki18nc("@info", "The disk reports that it is about to fail. Copy your files to another disk before anything else."));
    }
    if (code == "worn"_L1) {
        return careful(ki18nc("@info", "The disk has areas that it can no longer read. Copy your files to another disk before anything else."));
    }
    return i18nc("@info", "The disk does not report its health. This is common in USB adapters and virtual machines.");
}

QString hibernation(const QString &code)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "The system is not hibernated.");
    }
    if (code == "hibernated"_L1) {
        return careful(ki18nc("@info", "The system is hibernated, with your session saved. Changing the disk now would damage it. Start the computer normally and shut it down completely."));
    }
    if (code == "encryptedSwap"_L1) {
        return i18nc("@info", "The swap space is encrypted, so it is not possible to know whether the system is hibernated.");
    }
    return i18nc("@info", "The system could not be read.");
}

QString filesystem(const QString &code, const QJsonObject &data)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "The organization of the files on the disk is correct.");
    }
    if (code == "fixable"_L1) {
        return i18nc("@info", "There are errors that can be corrected safely in: %1.", folders(strings(data.value("folders"_L1))));
    }
    if (code == "needsAttention"_L1) {
        return careful(ki18nc("@info", "There are serious errors in: %1. Copy your files to another disk before repairing."), strings(data.value("folders"_L1)));
    }
    return i18nc("@info", "It was not possible to check the organization of the files.");
}

QString space(const QString &code, const QJsonObject &data)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "There is enough free space for the system to work and be updated.");
    }
    if (code == "full"_L1) {
        const KFormat format;
        QStringList places;
        const QJsonArray array = data.value("places"_L1).toArray();
        for (const QJsonValue &value : array) {
            const QJsonObject place = value.toObject();
            places.append(i18nc("@item place on the disk (free space)", "%1 (%2 free)", folder(place.value("place"_L1).toString()), format.formatByteSize(place.value("free"_L1).toDouble())));
        }
        return i18nc("@info", "There is almost no free space in: %1.", QLocale().createSeparatedList(places));
    }
    return i18nc("@info", "Part of the system could not be opened to measure the free space.");
}

QString fstab(const QString &code, const QJsonObject &data)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "The system finds all the disks that it uses when it starts.");
    }
    if (code == "missing"_L1) {
        QStringList places;
        const QJsonArray array = data.value("entries"_L1).toArray();
        for (const QJsonValue &value : array) {
            const QJsonObject entry = value.toObject();
            const bool swap = entry.value("swap"_L1).toBool() || entry.value("resume"_L1).toBool();
            places.append(swap ? Texts::swap() : folder(entry.value("mountPoint"_L1).toString()));
        }
        places.removeDuplicates();
        return i18nc("@info", "When it starts, the system looks for a disk that does not exist or is not connected, for: %1.", QLocale().createSeparatedList(places));
    }
    if (code == "noFile"_L1 || code == "noRoot"_L1) {
        return i18nc("@info", "The list of disks that the system uses when it starts is missing or incomplete.");
    }
    if (code == "invalidLines"_L1) {
        return i18nc("@info", "The list of disks that the system uses when it starts has invalid lines.");
    }
    if (code == "ambiguous"_L1) {
        return i18nc("@info", "Two connected disks have the same identification, perhaps because one is a copy of the other. Disconnect one of them and examine again.");
    }
    return i18nc("@info", "The system could not be read.");
}

QString packages(const QString &code)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "No installation or update was left unfinished.");
    }
    if (code == "incomplete"_L1) {
        return i18nc("@info", "An installation or update was interrupted before it finished.");
    }
    return i18nc("@info", "The list of installed programs could not be read.");
}

QString kernels(const QString &code)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "The files that start the system are present.");
    }
    if (code == "noKernel"_L1) {
        return i18nc("@info", "The core of the system, which starts everything else, is missing.");
    }
    if (code == "noInitramfs"_L1) {
        return i18nc("@info", "Some of the files that start the system are missing.");
    }
    return i18nc("@info", "The folder with the files that start the system could not be opened.");
}

QString grub(const QString &code)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "The startup menu is installed and belongs to this system.");
    }
    if (code == "noMenu"_L1) {
        return i18nc("@info", "The startup menu is missing or damaged.");
    }
    if (code == "otherDisk"_L1) {
        return i18nc("@info", "The startup menu points to a disk that is not this system's.");
    }
    if (code == "noLoader"_L1) {
        return i18nc("@info", "The program that shows the startup menu is not installed on the disk.");
    }
    return i18nc("@info", "The startup files could not be read.");
}

QString efiEntry(const QString &code)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "The computer knows how to start this system.");
    }
    if (code == "noEntry"_L1) {
        return i18nc("@info", "The computer has no record of this system, so it may not start it.");
    }
    if (code == "inactive"_L1) {
        return i18nc("@info", "The computer's record of this system is disabled.");
    }
    if (code == "windowsFirst"_L1) {
        return i18nc("@info", "The computer starts Windows directly, without showing the startup menu.");
    }
    if (code == "biosSession"_L1) {
        return i18nc("@info", "The USB drive was started in BIOS mode, but this system uses UEFI. To check this, restart and choose the USB drive option that mentions UEFI.");
    }
    return i18nc("@info", "The computer's list of systems could not be read.");
}

QString windows(const QString &code)
{
    if (code == "ok"_L1) {
        return i18nc("@info", "Windows is in the startup menu.");
    }
    if (code == "notInMenu"_L1) {
        return i18nc("@info", "Windows is installed on this computer, but it is not in the startup menu.");
    }
    return i18nc("@info", "The startup menu could not be read.");
}

CheckText encryption(const QString &id, const QString &code, const QJsonObject &data)
{
    const QString places = folders(strings(data.value("folders"_L1)));
    if (id == "D11"_L1) {
        return {i18nc("@title what was examined", "Encryption of the disk"),
                code == "ok"_L1 ? i18nc("@info", "The disk is encrypted, and what protects it is in order.") : i18nc("@info", "What protects the encrypted disk could not be read.")};
    }
    if (id == "D12"_L1) {
        const QString title = i18nc("@title what was examined", "Settings of the encrypted disk");
        if (code == "ok"_L1) {
            return {title, i18nc("@info", "The system knows which disk to open and how.")};
        }
        if (code == "noEntry"_L1) {
            return {title, i18nc("@info", "The system has no instructions to open its encrypted disk when it starts.")};
        }
        if (code == "wrongDevice"_L1) {
            return {title, i18nc("@info", "When it starts, the system looks for an encrypted disk that does not exist or is not connected, for: %1.", places)};
        }
        if (code == "wrongName"_L1) {
            return {title, i18nc("@info", "The instructions to open the encrypted disk use a name that the rest of the system does not know.")};
        }
        if (code == "noKeyInLine"_L1) {
            return {title, i18nc("@info", "The instructions to open the encrypted disk contradict each other: the system accepts the password and then looks for a key that does not exist.")};
        }
        return {title, i18nc("@info", "A key that opens the disk is in the part that is not encrypted. Whoever takes this computer can open the disk without the password.")};
    }
    if (id == "D13"_L1) {
        const QString title = i18nc("@title what was examined", "Opening the disk when the system starts");
        if (code == "ok"_L1) {
            return {title, i18nc("@info", "The files that start the system can open the encrypted disk.")};
        }
        if (code == "noPackage"_L1) {
            return {title, i18nc("@info", "The program that opens the encrypted disk when the system starts is missing.")};
        }
        if (code == "noSupport"_L1) {
            return {title, i18nc("@info", "The files that start the system cannot open the encrypted disk.")};
        }
        if (code == "noKey"_L1) {
            return {title, i18nc("@info", "The files that start the system do not have the key of the encrypted disk.")};
        }
        if (code == "outdated"_L1) {
            return {title, i18nc("@info", "The files that start the system are older than the settings of the encrypted disk.")};
        }
        return {title, i18nc("@info", "The files that start the system could not be read.")};
    }
    if (id == "D14"_L1) {
        const QString title = i18nc("@title what was examined", "Key used after the password");
        if (code == "ok"_L1) {
            return {title, i18nc("@info", "The key works, so the password is asked only once.")};
        }
        if (code == "missing"_L1) {
            return {title, i18nc("@info", "The key was erased, for: %1. The computer accepts the password and stops before starting the system.", places)};
        }
        if (code == "refused"_L1) {
            return {title, i18nc("@info", "The key no longer opens the disk, for: %1. The computer accepts the password and stops before starting the system.", places)};
        }
        return {title, i18nc("@info", "The key could not be tested.")};
    }
    const QString title = i18nc("@title what was examined", "Password in the startup menu");
    if (code == "ok"_L1) {
        return {title, i18nc("@info", "The startup menu can open the encrypted disk.")};
    }
    if (code == "keyboard"_L1) {
        return {title, i18nc("@info", "The startup menu can open the encrypted disk. If it refuses the right password, the reason is the keyboard: at that moment it works as an American one, and some symbols and accents of your password are on other keys.")};
    }
    if (code == "disabled"_L1) {
        return {title, i18nc("@info", "The startup menu is not configured to open the encrypted disk.")};
    }
    return {title, i18nc("@info", "The password is protected in a way that the startup menu does not understand, so it refuses even the right password.")};
}
}

namespace
{
// A native speaker checked the warnings of the translation in use (specs.md, seção 9.1).
bool isReviewed()
{
    return i18nc("state of this translation. Write “reviewed” only after a native speaker checks the warnings about losing data; until then, write “pending”", "pending") == "reviewed"_L1;
}

QString bilingual(const QString &shown, const QString &original)
{
    return isReviewed() || shown == original ? shown : shown + u'\n' + original;
}
}

QString reviewNotice()
{
    const KLocalizedString notice = ki18nc("@info", "This translation was not checked by a native speaker yet. The most important warnings appear in English too.");
    const QString shown = notice.toString();
    // In English there is nothing to check.
    return isReviewed() || shown == notice.toString(English) ? QString() : shown;
}

QString careful(const KLocalizedString &text)
{
    return bilingual(text.toString(), text.toString(English));
}

QString careful(const KLocalizedString &text, const QStringList &paths)
{
    return bilingual(text.subs(folders(paths)).toString(), text.subs(folders(paths, English)).toString(English));
}

QString careful(const KLocalizedString &text, qint64 count)
{
    const QString shown = text.subs(count).toString();
    // KI18n has no other way to choose how the number is written.
    const QLocale current;
    QLocale::setDefault(QLocale(English.constFirst()));
    const QString original = text.subs(count).toString(English);
    QLocale::setDefault(current);
    return bilingual(shown, original);
}

CheckText check(const QJsonObject &check)
{
    const QString id = check.value("id"_L1).toString();
    const QString code = check.value("code"_L1).toString();
    const QJsonObject data = check.value("data"_L1).toObject();
    if (id == "D1"_L1) {
        return {i18nc("@title what was examined", "Disk health"), disk(code)};
    }
    if (id == "D2"_L1) {
        return {i18nc("@title what was examined", "Hibernation"), hibernation(code)};
    }
    if (id == "D3"_L1) {
        return {i18nc("@title what was examined", "Organization of the files"), filesystem(code, data)};
    }
    if (id == "D4"_L1) {
        return {i18nc("@title what was examined", "Free space"), space(code, data)};
    }
    if (id == "D5"_L1) {
        return {i18nc("@title what was examined", "Disks used by the system"), fstab(code, data)};
    }
    if (id == "D6"_L1) {
        return {i18nc("@title what was examined", "Installed programs"), packages(code)};
    }
    if (id == "D7"_L1) {
        return {i18nc("@title what was examined", "System startup files"), kernels(code)};
    }
    if (id == "D8"_L1) {
        return {i18nc("@title what was examined", "Startup menu"), grub(code)};
    }
    if (id == "D9"_L1) {
        return {i18nc("@title what was examined", "Computer's list of systems"), efiEntry(code)};
    }
    if (id == "D10"_L1) {
        return {i18nc("@title what was examined", "Windows"), windows(code)};
    }
    if (id == "D11"_L1 || id == "D12"_L1 || id == "D13"_L1 || id == "D14"_L1 || id == "D15"_L1) {
        return encryption(id, code, data);
    }
    return {id, code};
}

QString status(const QString &status)
{
    if (status == "ok"_L1) {
        return i18nc("@info result of a check", "All right");
    }
    if (status == "problem"_L1) {
        return i18nc("@info result of a check", "Problem found");
    }
    return i18nc("@info result of a check", "Could not be checked");
}

int repairOrder(const QString &checkId)
{
    // D1 and D2 change what may be done; the others follow the order of the repairs (specs.md, seção 6).
    static const QStringList order{u"D2"_s, u"D1"_s, u"D3"_s, u"D4"_s, u"D5"_s, u"D11"_s, u"D12"_s, u"D13"_s, u"D14"_s, u"D15"_s, u"D6"_s, u"D7"_s, u"D8"_s, u"D9"_s, u"D10"_s};
    const qsizetype position = order.indexOf(checkId);
    return position < 0 ? int(order.size()) : int(position);
}

QString unsupportedReason(const QString &reason)
{
    if (reason == "encrypted"_L1) {
        return i18nc("@info", "The disk is encrypted: its password will be asked.");
    }
    if (reason == "lvm"_L1) {
        return i18nc("@info", "Disks organized with LVM are not supported yet.");
    }
    if (reason == "raid"_L1) {
        return i18nc("@info", "Disks combined with RAID are not supported yet.");
    }
    if (reason == "filesystem"_L1) {
        return i18nc("@info", "This disk format (Btrfs, XFS or another) is not supported yet.");
    }
    if (reason == "system"_L1) {
        return i18nc("@info", "This system or version is not supported yet.");
    }
    return i18nc("@info", "The way this system is divided on the disk is not supported yet.");
}

QString error(const QString &code)
{
    if (code == Protocol::Error::NotLive) {
        return i18nc("@info", "This program only works from the Br OS USB drive.");
    }
    if (code == Protocol::Error::NotRoot) {
        return i18nc("@info", "Permission to examine the disks was not granted.");
    }
    if (code == Protocol::Error::Busy) {
        return i18nc("@info", "Another copy of this program is already open. Close it and try again.");
    }
    if (code == Protocol::Error::Cancelled) {
        return i18nc("@info", "The examination was cancelled. Nothing was changed.");
    }
    if (code == Protocol::Error::NotFound) {
        return i18nc("@info", "The system was not found any more. Check whether the disk is still connected.");
    }
    if (code == Protocol::Error::Mounted) {
        return i18nc("@info", "The disk of this system is in use. Close the windows and programs that use it and try again.");
    }
    if (code == Protocol::Error::NoFiles) {
        return i18nc("@info", "No personal folder was found in this system.");
    }
    if (code == Protocol::Error::PlanOutdated) {
        return i18nc("@info", "The disks changed since the last step. Go back and choose again.");
    }
    if (code == Protocol::Error::NoSpace) {
        return i18nc("@info", "The destination disk is full. The copy was not completed.");
    }
    if (code == Protocol::Error::Destination) {
        return i18nc("@info", "It is not possible to write to the destination disk. If it was used in Windows, connect it there, choose “Safely Remove Hardware” and try again.");
    }
    if (code == Protocol::Error::DestinationDamaged) {
        return i18nc("@info", "The destination disk is damaged and does not accept new files. This may happen when it is unplugged during a copy. Use another disk, or have this one checked for errors, for example in Windows, and try again.");
    }
    if (code == Protocol::Error::Hibernated) {
        return careful(ki18nc("@info", "The system is hibernated, and changing the disk now would damage files. Start it normally and shut it down completely first."));
    }
    if (code == Protocol::Error::Backup) {
        return i18nc("@info", "The files could not be saved before the repair, so nothing was repaired.");
    }
    if (code == Protocol::Error::RepairFailed) {
        return i18nc("@info", "The repair did not work, and everything was put back as it was before.");
    }
    if (code == Protocol::Error::RepairIncomplete) {
        return i18nc("@info", "The repair was interrupted, and part of what it wrote may be incomplete. Repair again or, if it is offered, use “Undo the Last Repair”.");
    }
    if (code == Protocol::Error::UndoChanged) {
        return i18nc("@info", "The system was used or updated after the repair, and putting the old files back could keep it from starting. Nothing was changed.");
    }
    if (code == Protocol::Error::UndoFailed) {
        return i18nc("@info", "The repair could not be undone.");
    }
    if (code == Protocol::Error::Unlock) {
        return i18nc("@info", "The encrypted disk could not be opened, for a reason other than the password.");
    }
    if (code == Protocol::Error::CopyStopped) {
        return i18nc("@info", "The copy stopped before the end. Check whether the destination disk is still connected and try again: the copy continues from where it stopped.");
    }
    return i18nc("@info", "The disks could not be examined. Nothing was changed.");
}

QString progress(const QString &step, const QJsonObject &data)
{
    if (step == "unlock"_L1) {
        return i18nc("@info:progress", "Opening the encrypted disk. This may take a few seconds…");
    }
    if (step == "encryption"_L1) {
        return i18nc("@info:progress", "Repairing the opening of the encrypted disk…");
    }
    if (step == "headerBackup"_L1) {
        return i18nc("@info:progress", "Saving the safety copy to the USB drive. Do not remove it yet…");
    }
    if (step == "password"_L1) {
        return i18nc("@info:progress", "Changing the password…");
    }
    if (step == "hibernation"_L1) {
        return i18nc("@info:progress", "Forgetting the hibernated session…");
    }
    if (step == "diskErrors"_L1) {
        return i18nc("@info:progress", "Correcting errors in: %1. On large disks this may take several minutes…", folder(data.value("folder"_L1).toString()));
    }
    if (step == "space"_L1) {
        return i18nc("@info:progress", "Freeing space…");
    }
    if (step == "oldKernels"_L1) {
        return i18nc("@info:progress", "Removing old versions of the core of the system…");
    }
    if (step == "fstab"_L1) {
        return i18nc("@info:progress", "Correcting the list of disks…");
    }
    if (step == "packagesConfigure"_L1) {
        return i18nc("@info:progress", "Finishing the installation of programs. This may take many minutes…");
    }
    if (step == "packagesCheck"_L1) {
        return i18nc("@info:progress", "Checking whether anything is missing…");
    }
    if (step == "packageLists"_L1) {
        return i18nc("@info:progress", "Getting the list of available programs from the Internet…");
    }
    if (step == "packagesDownload"_L1) {
        return i18ncp("@info:progress %2 is a size", "Downloading %1 file (%2)…", "Downloading %1 files (%2)…", data.value("count"_L1).toInt(), KFormat().formatByteSize(data.value("bytes"_L1).toDouble()));
    }
    if (step == "packagesInstall"_L1) {
        return i18nc("@info:progress", "Installing what was missing. This may take many minutes…");
    }
    if (step == "initramfs"_L1) {
        return i18nc("@info:progress %1 of %2 versions of the kernel", "Creating the files that start the system (%1 of %2)…", data.value("index"_L1).toInt(), data.value("count"_L1).toInt());
    }
    if (step == "filesystem"_L1) {
        return i18nc("@info:progress", "Checking the organization of the files. On large disks this may take several minutes…");
    }
    if (step == "folders"_L1) {
        return i18nc("@info:progress", "Looking for personal folders and external disks…");
    }
    if (step == "measure"_L1) {
        return i18nc("@info:progress", "Measuring the files. This may take a few minutes…");
    }
    if (step == "backup"_L1) {
        return i18nc("@info:progress", "Saving the files that will be changed…");
    }
    if (step == "grubInstall"_L1) {
        return i18nc("@info:progress", "Installing the program that starts the system…");
    }
    if (step == "grubMenu"_L1) {
        return i18nc("@info:progress", "Creating the startup menu and looking for other systems…");
    }
    if (step == "firmware"_L1) {
        return i18nc("@info:progress", "Checking the list of systems of the computer…");
    }
    if (step == "finishRepair"_L1) {
        return i18nc("@info:progress", "Finishing and checking what was written…");
    }
    if (step == "undo"_L1) {
        return i18nc("@info:progress", "Putting the files back as they were before…");
    }
    if (step == "finish"_L1) {
        return i18nc("@info:progress", "Finishing. Do not remove the disk yet…");
    }
    if (step == "files"_L1) {
        return i18nc("@info:progress", "Checking the system and its startup…");
    }
    return i18nc("@info:progress", "Examining the disks…");
}

QString repair(const QJsonObject &step)
{
    const QString id = step.value("repair"_L1).toString();
    if (id == "R0"_L1) {
        return i18nc("@title name of a repair", "Forget the hibernated session");
    }
    if (id == "R6"_L1) {
        return i18nc("@title name of a repair", "Set a new password");
    }
    if (id == "R1"_L1) {
        return i18nc("@title name of a repair", "Correct the organization of the files");
    }
    if (id == "R2"_L1) {
        return i18nc("@title name of a repair", "Free space");
    }
    if (id == "R3"_L1) {
        return i18nc("@title name of a repair", "Correct the list of disks");
    }
    if (id == "R4"_L1) {
        return step.value("unfinished"_L1).toBool() ? i18nc("@title name of a repair", "Finish the interrupted update") : i18nc("@title name of a repair", "Create the startup files again");
    }
    if (id == "R8"_L1) {
        return i18nc("@title name of a repair", "Repair the opening of the encrypted disk");
    }
    return i18nc("@title name of a repair", "Repair the startup menu");
}

QString entryFailed()
{
    return i18nc("@info", "The list of systems of the computer could not be changed. If this system does not start, choose it in the startup menu of the computer.");
}

namespace
{
// Of R8: the person has to know that the files are there, however it ended.
QString safetyCopy(const QJsonObject &step)
{
    const QStringList files = strings(step.value("headers"_L1));
    return files.isEmpty() ? QString() : u' ' + i18nc("@info %1 are names of files", "The safety copy is in the USB drive: %1. Keep it in a safe place.", QLocale().createSeparatedList(files));
}
}

QString repairResult(const QJsonObject &step)
{
    const QString id = step.value("repair"_L1).toString();
    const QString state = step.value("state"_L1).toString();
    if (state == "notDone"_L1) {
        return i18nc("@info name of a repair that did not start", "Not done: %1.", repair(step));
    }
    if (state == "done"_L1) {
        if (id == "R0"_L1) {
            return i18nc("@info", "The hibernated session was forgotten.");
        }
        if (id == "R1"_L1) {
            return step.value("force"_L1).toBool() ? i18nc("@info", "The organization of the files was corrected, including the serious errors. If a file is missing, look in the folder “lost+found” of the disk.")
                                                   : i18nc("@info", "The organization of the files was corrected.");
        }
        if (id == "R6"_L1) {
            return step.value("expired"_L1).toBool() ? i18nc("@info", "The password was changed, but the account has an expiration date that has already passed, and it may not be possible to use it.")
                                                     : i18nc("@info", "The password was changed.");
        }
        if (id == "R2"_L1) {
            return i18nc("@info %1 is a size", "%1 of space was freed.", KFormat().formatByteSize(step.value("freed"_L1).toDouble()));
        }
        if (id == "R3"_L1) {
            return i18nc("@info", "The list of disks was corrected.");
        }
        if (id == "R4"_L1) {
            return i18nc("@info", "The installed programs and the startup files are complete.");
        }
        if (id == "R8"_L1) {
            return i18nc("@info", "The opening of the encrypted disk was repaired.") + safetyCopy(step);
        }
        const QString done = i18nc("@info", "The startup menu was repaired.");
        return step.value("entryFailed"_L1).toBool() ? done + u' ' + entryFailed() : done;
    }

    const QString code = step.value("code"_L1).toString();
    QStringList names;
    const QJsonArray array = step.value(code == Protocol::Error::Initramfs || code == Protocol::Error::InitramfsEncryption ? "kernels"_L1 : "packages"_L1).toArray();
    for (const QJsonValue &name : array) {
        names.append(name.toString());
    }
    // Hundreds of names say less than a few.
    const bool more = names.size() > 8;
    const QString list = more ? names.first(8).join(u", "_s) + u", …"_s : names.join(u", "_s);
    QString reason = error(code);
    if (code == Protocol::Error::Blocked) {
        reason = blocker(step.value("blocker"_L1).toString());
    } else if (code == Protocol::Error::DiskErrors) {
        reason = careful(ki18nc("@info", "There are errors in: %1 that cannot be corrected safely. Copy your files to another disk."), {step.value("folder"_L1).toString()});
    } else if (code == Protocol::Error::Packages) {
        reason = names.isEmpty() ? i18nc("@info", "The programs of the installed system reported an error.") : i18nc("@info", "These programs could not be finished: %1.", list);
    } else if (code == Protocol::Error::PackagesProtected) {
        reason = i18nc("@info", "It would be necessary to remove programs that the system needs: %1. Nothing was removed.", list);
    } else if (code == Protocol::Error::PackagesRefused) {
        reason = i18nc("@info", "The removal of programs was refused.");
    } else if (code == Protocol::Error::PasswordNotSet) {
        reason = i18nc("@info", "The installed system did not accept the new password. The old one still works.");
    } else if (code == Protocol::Error::Cancelled) {
        reason = i18nc("@info", "It was cancelled.");
    } else if (code == Protocol::Error::ToolFailed) {
        reason = i18nc("@info", "A program that it needs reported an error.");
    } else if (code == Protocol::Error::Network) {
        reason = i18nc("@info", "There was no connection to the Internet.");
    } else if (code == Protocol::Error::HeaderBackup) {
        reason = i18nc("@info", "The safety copy could not be saved to the USB drive, so nothing was changed. Try with another one.");
    } else if (code == Protocol::Error::KeySlot) {
        reason = i18nc("@info", "The disk did not accept the change. Your password still works.");
    } else if (code == Protocol::Error::KeyRefused) {
        reason = i18nc("@info", "You chose not to change the protection of the password, so the startup menu still does not accept it.");
    } else if (code == Protocol::Error::InitramfsEncryption) {
        reason = i18nc("@info", "The files that start these versions of the core of the system would still not open the encrypted disk: %1.", list);
    } else if (code == Protocol::Error::Initramfs) {
        reason = i18nc("@info", "The files that start these versions of the core of the system could not be created: %1.", list);
    }
    return i18nc("@info name of a repair and why it failed", "Not completed: %1. %2", repair(step), reason) + safetyCopy(step);
}

QString blocker(const QString &code)
{
    if (code == "connectBackupDisk"_L1) {
        return i18nc("@info", "Before changing what protects the disk, a safety copy has to be saved. Connect a USB drive other than the one you started from, and look again.");
    }
    if (code == "chooseBackupDisk"_L1) {
        return i18nc("@info", "Choose the USB drive where the safety copy will be saved.");
    }
    if (code == "noKeySlot"_L1) {
        return i18nc("@info", "The encrypted disk already has the maximum number of passwords and keys, and this program does not remove any.");
    }
    if (code == "nothingToDo"_L1) {
        return i18nc("@info", "There is nothing to repair here.");
    }
    if (code == "depends"_L1) {
        return i18nc("@info", "It depends on another repair that cannot be done now.");
    }
    if (code == "needsAttention"_L1) {
        return careful(ki18nc("@info", "The errors are serious, and correcting them may lose files. Copy your files to another disk first. After that, the advanced mode offers the correction."));
    }
    if (code == "noUsers"_L1) {
        return i18nc("@info", "No user account was found in this system.");
    }
    if (code == "chooseUser"_L1) {
        return i18nc("@info", "Choose who will have a new password.");
    }
    if (code == "noPasswordTools"_L1) {
        return i18nc("@info", "The program that changes passwords is missing in the installed system.");
    }
    if (code == "nothingToFree"_L1) {
        return i18nc("@info", "Nothing that takes space can be deleted without losing personal files.");
    }
    if (code == "nothingChosen"_L1) {
        return i18nc("@info", "Choose at least one item to delete.");
    }
    if (code == "chooseDisk"_L1) {
        return i18nc("@info", "More than one partition may be the right one. Choose it below.");
    }
    if (code == "diskNotFound"_L1) {
        return i18nc("@info", "The disk that the system looks for was not found.");
    }
    if (code == "invalidLines"_L1) {
        return i18nc("@info", "The list of disks has lines that this program does not understand, and it does not change them. They have to be corrected by someone who knows the system.");
    }
    if (code == "noPackageTools"_L1) {
        return i18nc("@info", "The programs that install and update the system are missing in it.");
    }
    if (code == "mount"_L1) {
        return i18nc("@info", "The disk of the system could not be opened for writing.");
    }
    if (code == "filesystem"_L1) {
        return careful(ki18nc("@info", "The organization of the files on the disk has serious errors, or could not be checked, and writing there could make it worse. Copy your files to another disk."));
    }
    if (code == "fstab"_L1) {
        return i18nc("@info", "A partition that the system uses was not found. Check whether its disk is connected, or correct the list of disks first.");
    }
    if (code == "noGrub"_L1) {
        return i18nc("@info", "The programs that install the startup menu are missing in the installed system.");
    }
    if (code == "noKernel"_L1) {
        return i18nc("@info", "The installed system has no kernel, its main part, and a new menu would have nothing to start.");
    }
    if (code == "noSpace"_L1) {
        return i18nc("@info", "There is not enough free space on the disk of the system.");
    }
    if (code == "noEfiPartition"_L1) {
        return i18nc("@info", "The startup partition (EFI) of this system was not found.");
    }
    if (code == "chooseEfi"_L1) {
        return i18nc("@info", "There is more than one startup partition. Choose the one of this system below.");
    }
    if (code == "biosSession"_L1) {
        return i18nc("@info", "The USB drive was started in BIOS mode, but this system uses UEFI. Restart the computer and, in its startup menu, choose the option of the USB drive that mentions UEFI.");
    }
    if (code == "noBiosBoot"_L1) {
        return i18nc("@info", "The disk has no partition reserved for starting in BIOS mode, and this program does not create partitions.");
    }
    if (code == "noRoomInDisk"_L1) {
        return i18nc("@info", "There is no room before the first partition of the disk for the startup program.");
    }
    return i18nc("@info", "The reason could not be identified.");
}

QString repairWarning(const QString &code)
{
    if (code == "mayLoseFiles"_L1) {
        return careful(ki18nc("@info", "Correcting serious errors may make files disappear, including personal ones. Copy your files to another disk before continuing."));
    }
    if (code == "losesSession"_L1) {
        return careful(ki18nc("@info", "What was open and not saved when the system hibernated will be lost. If the system still starts, start it instead and shut it down completely."));
    }
    if (code == "diskFailing"_L1) {
        return careful(ki18nc("@info", "The disk shows signs of failure, and writing to it may make it worse. Copy your files to another disk before repairing."));
    }
    if (code == "maybeHibernated"_L1) {
        return careful(ki18nc("@info", "It could not be checked whether the system is hibernated. If it is, changing the disk may damage files. Continue only if you are sure that it was shut down."));
    }
    return {};
}

QString skippedReason(const QString &reason)
{
    if (reason == "name"_L1) {
        return i18nc("@item why a file is not copied", "the name has characters that the destination disk does not accept");
    }
    if (reason == "sameName"_L1) {
        return i18nc("@item why a file is not copied", "there is another with the same name, except for capital letters, and the destination disk accepts only one");
    }
    if (reason == "tooLarge"_L1) {
        return i18nc("@item why a file is not copied", "larger than 4 GiB, the limit of the destination disk");
    }
    if (reason == "unreadable"_L1) {
        return i18nc("@item why a file is not copied", "could not be read");
    }
    return i18nc("@item why a file is not copied", "there was an error, and the copy may be missing or incomplete");
}

QString swap()
{
    return i18nc("@item place on the disk", "swap space");
}

QString folder(const QString &path)
{
    return nameOf(path, {});
}
}
