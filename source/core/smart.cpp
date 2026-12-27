#include "smart.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

using namespace Qt::StringLiterals;

namespace Resgate
{
DiskHealth parseSmart(const QByteArray &json)
{
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    const QJsonValue passed = root.value("smart_status"_L1).toObject().value("passed"_L1);
    if (!passed.isBool()) {
        return DiskHealth::Unavailable;
    }
    if (!passed.toBool()) {
        return DiskHealth::Failing;
    }
    const QJsonArray attributes = root.value("ata_smart_attributes"_L1).toObject().value("table"_L1).toArray();
    for (const QJsonValue &value : attributes) {
        const QJsonObject attribute = value.toObject();
        const int id = attribute.value("id"_L1).toInt();
        // 197: sectors waiting for reallocation; 198: sectors that could not be corrected.
        // Some makers pack other counters in the high bytes of the raw value.
        const qint64 raw = attribute.value("raw"_L1).toObject().value("value"_L1).toInteger() & 0xffff;
        if ((id == 197 || id == 198) && raw > 0) {
            return DiskHealth::Worn;
        }
    }
    const QJsonObject nvme = root.value("nvme_smart_health_information_log"_L1).toObject();
    if (nvme.value("critical_warning"_L1).toInt() != 0 || nvme.value("media_errors"_L1).toInteger() > 0) {
        return DiskHealth::Worn;
    }
    return DiskHealth::Good;
}
}
