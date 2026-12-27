#include "report.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>
#include <sys/utsname.h>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
constexpr qsizetype MaxOutput = 128 * 1024; // of one command
constexpr qsizetype MaxReport = 2 * 1024 * 1024;

// These work on the personal files, and their own arguments may name them.
bool isPersonal(const QString &program)
{
    return program.endsWith("/rsync"_L1) || program.endsWith("/du"_L1);
}

// Their argument is the name of a person.
bool isAboutUser(const QString &program)
{
    return program.endsWith("/chpasswd"_L1) || program.endsWith("/unix_chkpwd"_L1);
}

QByteArray compact(const QJsonObject &object)
{
    return object.isEmpty() ? QByteArray() : ' ' + QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QString now()
{
    return QDateTime::currentDateTimeUtc().toString(u"yyyy-MM-dd HH:mm:ss"_s);
}

QByteArray firstLineWith(const QString &path, const QByteArray &key)
{
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        const QList<QByteArray> lines = file.read(65536).split('\n');
        for (const QByteArray &line : lines) {
            if (line.startsWith(key)) {
                return line.sliced(key.size()).replace('"', "");
            }
        }
    }
    return {};
}
}

Report::Entry *Report::command(int number)
{
    const auto found = std::find_if(m_entries.rbegin(), m_entries.rend(), [number](const Entry &entry) {
        return entry.number == number;
    });
    return found == m_entries.rend() ? nullptr : &*found;
}

void Report::add(const CommandEvent &event)
{
    if (event.kind == CommandEvent::Started) {
        const QString line = isPersonal(event.program) || isAboutUser(event.program) ? event.program + u" […]"_s : commandLine(event.program, event.arguments);
        m_entries.append({.time = now(), .title = (event.inside ? u"chroot$ "_s : u"$ "_s) + line, .program = event.program, .body = {}, .omitted = 0, .end = {}, .number = event.number});
        m_size += line.size();
        return;
    }
    Entry *entry = command(event.number);
    if (!entry) {
        return;
    }
    if (event.kind == CommandEvent::Ended) {
        entry->end = !event.failure.isEmpty() ? event.failure : event.exitCode != 0 ? u"exit %1"_s.arg(event.exitCode) : QString();
        return;
    }
    // The end of an output says more than its beginning.
    entry->body.append(event.text);
    m_size += event.text.size();
    if (entry->body.size() > MaxOutput) {
        const qsizetype excess = entry->body.size() - MaxOutput;
        entry->body.remove(0, excess);
        entry->omitted += excess;
        m_size -= excess;
    }
    for (qsizetype index = 0; m_size > MaxReport && index < m_entries.size(); ++index) {
        // The oldest outputs go first; the commands themselves always stay.
        Entry &old = m_entries[index];
        m_size -= old.body.size();
        old.omitted += old.body.size();
        old.body.clear();
    }
}

void Report::add(const QString &title, const QByteArray &body)
{
    m_entries.append({.time = now(), .title = title, .program = {}, .body = body, .omitted = 0, .end = {}, .number = 0});
    m_size += body.size();
}

void Report::add(const QString &operation, const QJsonObject &data)
{
    QByteArray body;
    if (operation == "diagnose"_L1) {
        const QJsonObject system = data.value("system"_L1).toObject();
        body = system.value("name"_L1).toString().toUtf8() + ' ' + system.value("version"_L1).toString().toUtf8() + ", " + system.value("device"_L1).toString().toUtf8() + ", UUID "
            + system.value("uuid"_L1).toString().toUtf8() + '\n';
        const QJsonArray checks = data.value("checks"_L1).toArray();
        for (const QJsonValue &value : checks) {
            const QJsonObject check = value.toObject();
            body += check.value("id"_L1).toString().leftJustified(4).toUtf8() + check.value("status"_L1).toString().leftJustified(8).toUtf8() + check.value("code"_L1).toString().toUtf8()
                + compact(check.value("data"_L1).toObject()) + '\n';
        }
    } else if (operation == "plan"_L1) {
        for (const QLatin1StringView list : {"steps"_L1, "refused"_L1}) {
            const QJsonArray steps = data.value(list).toArray();
            for (const QJsonValue &value : steps) {
                const QJsonObject step = value.toObject();
                QStringList blockers;
                const QJsonArray array = step.value("blockers"_L1).toArray();
                for (const QJsonValue &blocker : array) {
                    blockers.append(blocker.toString());
                }
                body += QByteArray(list.data(), list.size()) + ' ' + step.value("repair"_L1).toString().toUtf8() + ' ' + blockers.join(u' ').toUtf8() + '\n';
            }
        }
    } else {
        // "steps" of a sequence, or the only answer of undoing.
        const QJsonArray steps = data.contains("steps"_L1) ? data.value("steps"_L1).toArray() : QJsonArray{data};
        for (const QJsonValue &value : steps) {
            QJsonObject step = value.toObject();
            const QString repair = step.take("repair"_L1).toString();
            const QString state = step.take("state"_L1).toString(u"done"_s);
            body += repair.toUtf8() + ' ' + state.toUtf8() + compact(step) + '\n';
        }
    }
    add(operation, body);
}

void Report::addFailure(const QString &operation, const QString &code, const QString &detail)
{
    add(operation, code.toUtf8() + (detail.isEmpty() ? QByteArray() : ": " + detail.toUtf8()) + '\n');
}

QByteArray Report::withoutNames(const QString &program, const QByteArray &output)
{
    if (isPersonal(program)) {
        return output.isEmpty() ? QByteArray() : QByteArrayLiteral("[not included: may have names of personal files]\n");
    }
    if (isAboutUser(program)) {
        static const QRegularExpression user(u"user [^),]+"_s);
        return QString::fromUtf8(output).replace(user, u"user […]"_s).toUtf8();
    }
    if (!program.endsWith("/e2fsck"_L1)) {
        return output;
    }
    // It writes names between quotes, and folders from their '/'.
    static const QRegularExpression name(u"'|(^|[^0-9A-Za-z])/(?!dev/|lost\\+found(?![/\\w]))"_s);
    QByteArray result;
    int hidden = 0;
    const QList<QByteArray> lines = output.split('\n');
    for (const QByteArray &line : lines) {
        if (name.match(QString::fromUtf8(line)).hasMatch()) {
            ++hidden;
        } else {
            result += line + '\n';
        }
    }
    while (result.endsWith("\n\n")) {
        result.chop(1);
    }
    return hidden > 0 ? result + "[" + QByteArray::number(hidden) + " lines not included: they have names of files]\n" : result;
}

QByteArray Report::withoutIdentifiers(const QByteArray &text, const QStringList &identifiers)
{
    QString result = QString::fromUtf8(text);
    for (const QString &identifier : identifiers) {
        const QString plain = identifier.trimmed();
        // Shorter ones, such as "0", would erase half of the report.
        if (plain.size() >= 5) {
            result.replace(plain, "[hidden]"_L1, Qt::CaseInsensitive);
        }
    }
    // In the entries of the firmware: the disk itself, and the network card.
    static const QRegularExpression device(u"(NVMe\\(0x[0-9A-Fa-f]+,|MAC\\()[0-9A-Fa-f-]+"_s);
    static const QRegularExpression serial(u"(\"(?:serial_number|wwn|eui64|nguid)\"\\s*:\\s*)(\"[^\"]*\"|\\{[^}]*\\})"_s);
    // Names that people give to their disks, and where the session opened them.
    static const QRegularExpression label(u"(\"(?:label|partlabel)\"\\s*:\\s*)\"[^\"]*\""_s);
    static const QRegularExpression opened(u"/media/[^\"\\s]+"_s);
    result.replace(label, u"\\1\"[hidden]\""_s).replace(opened, u"/media/[hidden]"_s);
    return result.replace(device, u"\\1[hidden]"_s).replace(serial, u"\\1\"[hidden]\""_s).toUtf8();
}

QByteArray Report::text(const BlockDevices &devices, const QStringList &identifiers) const
{
    struct utsname kernel = {};
    ::uname(&kernel);
    QByteArray result = "Br Resgate " BR_RESGATE_VERSION ", technical report\n" + now().toUtf8() + " UTC\n"
        + "Live session: " + firstLineWith(u"/etc/os-release"_s, "PRETTY_NAME=") + ", Linux " + kernel.release + ", " + (QFileInfo::exists(u"/sys/firmware/efi"_s) ? "UEFI" : "BIOS")
        + ", memory" + firstLineWith(u"/proc/meminfo"_s, "MemTotal:").simplified().prepend(' ') + "\n\n== Disks\n";
    for (const Disk &disk : devices.disks) {
        result += disk.path.toUtf8() + ": " + disk.model.toUtf8() + ", " + QByteArray::number(disk.size) + " bytes, " + disk.transport.toUtf8() + ", " + disk.partitionTable.toUtf8()
            + (disk.removable ? ", removable" : "") + (disk.readOnly ? ", read-only" : "") + '\n';
        for (const Volume &volume : disk.volumes) {
            result += "  " + volume.path.toUtf8() + ": " + volumeKindName(volume.kind).toUtf8() + ' ' + volume.filesystem.toUtf8() + ", " + QByteArray::number(volume.size) + " bytes, UUID "
                + volume.uuid.toUtf8() + (volume.isMounted() ? ", in use" : "") + '\n';
        }
    }
    // The disks are listed before each step, and usually did not change.
    QHash<QString, const Entry *> last;
    for (const Entry &entry : m_entries) {
        const bool isCommand = entry.number > 0;
        result += '\n' + (isCommand ? QByteArray() : "== ") + entry.time.toUtf8() + ' ' + entry.title.toUtf8() + '\n';
        if (entry.omitted > 0) {
            result += "[" + QByteArray::number(entry.omitted) + " bytes before this are not included]\n";
        }
        const Entry *before = isCommand ? last.value(entry.title) : nullptr;
        if (before && before->body == entry.body && entry.body.size() > 200) {
            result += "[the same output as at " + before->time.toUtf8() + "]\n";
        } else {
            result += withoutNames(entry.program, entry.body).replace('\0', '\n');
        }
        last.insert(entry.title, &entry);
        if (!result.endsWith('\n')) {
            result += '\n';
        }
        if (!entry.end.isEmpty()) {
            result += "-> " + entry.end.toUtf8() + '\n';
        }
    }
    return withoutIdentifiers(result, identifiers);
}
}
