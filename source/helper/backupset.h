#pragma once

#include "targetroot.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include <functional>
#include <optional>

namespace Resgate
{
// What a repair is about to change, kept in the installed system to be undone,
// now or in another session (specs.md, seção 8):
//   /var/backups/br-resgate/<date-time>/manifest.json and the copies.
class BackupSet
{
public:
    // Names of what the manifest says about its own state.
    static constexpr QLatin1StringView Started{"started"}; // the repair did not reach its end
    static constexpr QLatin1StringView Done{"done"};
    static constexpr QLatin1StringView Undone{"undone"};

    // A piece of a disk outside the files. The disk is not in the manifest: its
    // name may be another in the next session.
    struct Area {
        QString id;
        QString device;
        qint64 offset = 0;
        qint64 length = 0;
    };

    // Creates the folder.
    static std::optional<BackupSet> create(const TargetRoot &root, const QString &repair);
    static std::optional<BackupSet> load(const TargetRoot &root, const QString &name);
    // The newest one that can still be undone: its name, "repair", "date" and "state". Empty if none.
    static QJsonObject latest(const TargetRoot &root);

    // Before the repair. A file that does not exist is recorded as such.
    bool addFile(const QString &path);
    // Every file in a folder, and which ones there are: what appears later is removed by restore().
    bool addTree(const QString &folder);
    bool addArea(const Area &area);
    void setValue(const QString &key, const QJsonValue &value);
    QJsonValue value(const QString &key) const;

    // Waits until everything, manifest included, is on the disk.
    bool save(const QString &state);
    // After the repair: records how things were left.
    bool finish(const QList<Area> &areas);

    // Nothing was changed since finish(). A repair that did not reach its end says true.
    bool isUnchanged(const QList<Area> &areas) const;
    // Checks all the copies before writing the first one.
    bool restore(const QList<Area> &areas, QString *detail);

private:
    explicit BackupSet(const TargetRoot &root, const QString &name);

    QString copyPath(const QString &file) const;
    bool store(const QByteArray &content, QJsonObject &item);
    QJsonObject currentState(const QList<Area> &areas) const;

    const TargetRoot *m_root;
    QString m_folder;
    QJsonObject m_manifest;
    QJsonArray m_items;
    int m_copies = 0;
};
}
