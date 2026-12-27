#include "protocol.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <array>
#include <utility>

namespace Resgate::Protocol
{
namespace
{
constexpr std::array<std::pair<QLatin1StringView, Operation>, 11> Operations{{
    {QLatin1StringView("scan"), Operation::Scan},
    {QLatin1StringView("unlock"), Operation::Unlock},
    {QLatin1StringView("lock"), Operation::Lock},
    {QLatin1StringView("diagnose"), Operation::Diagnose},
    {QLatin1StringView("folders"), Operation::Folders},
    {QLatin1StringView("plan"), Operation::Plan},
    {QLatin1StringView("execute"), Operation::Execute},
    {QLatin1StringView("answer"), Operation::Answer},
    {QLatin1StringView("undo"), Operation::Undo},
    {QLatin1StringView("report"), Operation::Report},
    {QLatin1StringView("cancel"), Operation::Cancel},
}};

QByteArray message(qint64 id, const QString &type, const QJsonObject &fields)
{
    QJsonObject object = fields;
    object.insert(QStringLiteral("version"), Version);
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("type"), type);
    // Compact JSON escapes line breaks inside strings: always a single line.
    return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
}
}

ParsedRequest parseRequest(const QByteArray &line)
{
    ParsedRequest parsed;
    if (line.size() > MaxRequestSize) {
        parsed.errorCode = Error::BadRequest;
        return parsed;
    }
    const QJsonDocument document = QJsonDocument::fromJson(line);
    if (!document.isObject()) {
        parsed.errorCode = Error::BadRequest;
        return parsed;
    }
    const QJsonObject object = document.object();
    const qint64 id = object.value(QLatin1StringView("id")).toInteger(0);
    if (id <= 0) {
        parsed.errorCode = Error::BadRequest;
        return parsed;
    }
    parsed.id = id;
    if (object.value(QLatin1StringView("version")).toInt(-1) != Version) {
        parsed.errorCode = Error::Version;
        return parsed;
    }
    const QJsonValue data = object.value(QLatin1StringView("data"));
    const QJsonValue type = object.value(QLatin1StringView("type"));
    if (!type.isString() || !(data.isUndefined() || data.isObject())) {
        parsed.errorCode = Error::BadRequest;
        return parsed;
    }
    for (const auto &[name, operation] : Operations) {
        if (type.toString() == name) {
            parsed.request = Request{id, operation, data.toObject()};
            return parsed;
        }
    }
    parsed.errorCode = Error::UnknownOperation;
    return parsed;
}

QByteArray request(qint64 id, const QString &operation, const QJsonObject &data)
{
    return message(id, operation, {{QStringLiteral("data"), data}});
}

QByteArray result(qint64 id, const QJsonObject &data)
{
    return message(id, QStringLiteral("result"), {{QStringLiteral("data"), data}});
}

QByteArray error(qint64 id, const QString &code, const QString &detail, const QJsonObject &data)
{
    QJsonObject fields{{QStringLiteral("code"), code}};
    if (!detail.isEmpty()) {
        fields.insert(QStringLiteral("detail"), detail);
    }
    if (!data.isEmpty()) {
        fields.insert(QStringLiteral("data"), data);
    }
    return message(id, QStringLiteral("error"), fields);
}

QByteArray progress(qint64 id, const QString &step, const QJsonObject &data)
{
    return message(id, QStringLiteral("progress"), {{QStringLiteral("step"), step}, {QStringLiteral("data"), data}});
}

QByteArray log(qint64 id, const QJsonObject &data)
{
    return message(id, QStringLiteral("log"), {{QStringLiteral("data"), data}});
}

QByteArray question(qint64 id, qint64 number, const QString &code, const QJsonObject &data, const QStringList &options)
{
    return message(id,
                   QStringLiteral("question"),
                   {{QStringLiteral("question"), number}, {QStringLiteral("code"), code}, {QStringLiteral("data"), data}, {QStringLiteral("options"), QJsonArray::fromStringList(options)}, {QStringLiteral("secret"), options.isEmpty()}});
}
}
