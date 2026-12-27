#pragma once

#include "encryptionsetup.h"
#include "job.h"
#include "secret.h"

#include <QJsonObject>

#include <vector>

namespace Resgate
{
// The encrypted partitions that this program opened, with what opens them again
// (specs.md, seção 5.4). Open only for reading, with the partition itself closed to
// writing by the kernel, except while a repair that was confirmed is running.
class UnlockedDisks
{
public:
    struct Disk {
        QString partition;
        QString uuid;
        QString name;  // in /dev/mapper: the one that the system itself uses
        Secret secret; // a password, or the contents of a key file
        bool isPassword = false;
        int slot = -1;         // of the header, which this secret opens
        bool portable = true; // see isPortablePassword()
    };

    UnlockedDisks() = default;
    ~UnlockedDisks();
    Q_DISABLE_COPY_MOVE(UnlockedDisks)

    // Closes what a killed helper may have left open. Before anything else.
    static void removeLeftovers();

    // data: "device" and "uuid" of a system that scan() says is encrypted. Asks the
    // password until it is right or the person gives up. Answers as scan(), and also
    // "opened": the device of the system, now readable; empty if there is none inside.
    JobResult unlock(const QJsonObject &data, const JobContext &context);
    // Closes everything and answers as scan().
    JobResult lock(const JobContext &context);
    bool isEmpty() const
    {
        return m_disks.empty();
    }
    const Disk *find(const QString &partition) const;

    // Closes and opens again everything. On failure they stay closed.
    bool setWritable(bool writable, QString *detail);
    void close();

private:
    enum class Result { Opened, WrongSecret, Failed };
    static Result open(Disk &disk, bool writable, QString *detail);
    // Asks and opens. The error of the result is empty on success.
    JobResult ask(Disk disk, const QJsonObject &question, const JobContext &context);
    bool rename(const QString &partition, const QString &name, QString *detail);
    void remember() const;

    std::vector<Disk> m_disks;
};
}
