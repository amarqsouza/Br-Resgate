#pragma once

#include "blockdevices.h"
#include "job.h"

#include <QHash>
#include <QStringList>

namespace Resgate
{
// Repair R7 (specs.md, seção 6): copies personal files to an external disk.
// The source is only read; the destination is another disk, mounted only by execute().
class PersonalFiles
{
public:
    // What can be copied and where to. data: "device" and "uuid" of a system.
    JobResult folders(const QJsonObject &data, const JobContext &context) const;
    // Measures the chosen files and what the destination cannot hold. Also takes
    // "destination", "destinationUuid", "hidden", "caches" and
    // "selection": [{"home", "folders": [...], "looseFiles"}].
    JobResult plan(const QJsonObject &data, const JobContext &context);
    // data: "plan", from the last plan().
    JobResult execute(const QJsonObject &data, const JobContext &context);

private:
    struct Home {
        QByteArray name;
        QList<QByteArray> items;    // what to copy: names directly inside the home folder
        QList<QByteArray> excluded; // paths inside it that stay out, starting with '/'
    };
    struct Plan {
        QString id;
        QString device;
        QString uuid;
        QString destination;
        QString destinationUuid;
        QString folder;
        bool caches = false;
        bool verify = false; // continues a copy that ended without everything on the disk
        QList<Home> homes;
        qint64 bytes = 0;
    };

    // Only one: a new plan replaces it, and execute() uses it up.
    Plan m_plan;
};
}
