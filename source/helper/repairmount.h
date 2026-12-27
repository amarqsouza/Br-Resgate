#pragma once

#include "commandrunner.h"
#include "targetroot.h"

#include <QHash>
#include <QStringList>

namespace Resgate
{
// The installed system mounted for writing, and its programs run inside it
// (specs.md, seção 7.3). Only created after the person confirmed a plan.
// Private to the helper: if it is killed, the kernel undoes all the mounts.
class RepairMount
{
public:
    RepairMount() = default;
    ~RepairMount();
    Q_DISABLE_COPY_MOVE(RepairMount)

    bool open(const QString &device);
    // folder: "/boot", "/var" or "/boot/efi"; created if it does not exist.
    bool mountInside(const QString &folder, const QString &device, const QString &filesystem);
    // /dev, /proc, /sys and what else the programs of the system expect.
    // uefi: the system starts in UEFI, even if this session does not.
    bool prepareChroot(bool uefi);
    // Also what dpkg and APT need: no service starts, nothing asks for an answer
    // and names are resolved as in the live session. After prepareChroot().
    bool preparePackages();
    // The connection of the live session may have changed since.
    void updateNameServers() const;
    // language: value for LANG; empty for messages in English.
    CommandResult run(const QString &program, const QStringList &arguments, int timeoutMs, const QString &language = {}) const;
    // secret: given in the standard input, and never shown.
    CommandResult runWithSecret(const QString &program, const QStringList &arguments, int timeoutMs, const QByteArray &secret) const;

    const TargetRoot &files() const
    {
        return m_files;
    }
    // The language of the installed system, for what its programs write to the disk,
    // such as the names in the startup menu. Empty if unknown.
    QString language() const;
    // Writes everything out and unmounts in the reverse order. False if anything failed.
    bool close();
    // Of the last failure.
    QString detail() const
    {
        return m_detail;
    }

private:
    bool mountAt(const QString &folder, const char *source, const char *type, unsigned long flags, const char *options);
    // source: a file in the /run of the system, which is in memory.
    bool replaceFile(const QString &path, const QString &source);

    QString m_folder;
    TargetRoot m_files;
    QStringList m_inside; // in the order of mounting
    QStringList m_placeholders; // empty files created only to mount on them
    QHash<QString, QString> m_environment;
    QString m_detail;
};
}
