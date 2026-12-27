#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

// One JSON object per line between the interface and the helper (specs.md, seção 7.2).
namespace Resgate::Protocol
{
inline constexpr int Version = 1;
// A longer line is refused, so the helper never buffers without limit.
inline constexpr qsizetype MaxRequestSize = 1024 * 1024;

// Stable error codes. The interface translates them; the helper never sends text for the user.
namespace Error
{
inline constexpr QLatin1StringView BadRequest{"E_BAD_REQUEST"};
inline constexpr QLatin1StringView Version{"E_VERSION"};
inline constexpr QLatin1StringView UnknownOperation{"E_UNKNOWN_OPERATION"};
inline constexpr QLatin1StringView NotImplemented{"E_NOT_IMPLEMENTED"};
inline constexpr QLatin1StringView NotRoot{"E_NOT_ROOT"};
inline constexpr QLatin1StringView NotLive{"E_NOT_LIVE"};
inline constexpr QLatin1StringView ToolFailed{"E_TOOL_FAILED"};
inline constexpr QLatin1StringView Busy{"E_BUSY"}; // another request, or another copy of the program, is at work
inline constexpr QLatin1StringView Cancelled{"E_CANCELLED"};
inline constexpr QLatin1StringView Mounted{"E_MOUNTED"}; // data.devices: what has to be unmounted first
inline constexpr QLatin1StringView NotFound{"E_NOT_FOUND"}; // the system is not there any more
inline constexpr QLatin1StringView Unsupported{"E_UNSUPPORTED"};
inline constexpr QLatin1StringView PlanOutdated{"E_PLAN_OUTDATED"}; // the disks changed after the plan
inline constexpr QLatin1StringView NoFiles{"E_NO_FILES"}; // no personal folder could be opened
inline constexpr QLatin1StringView NoSpace{"E_NO_SPACE"};
inline constexpr QLatin1StringView Destination{"E_DESTINATION"}; // cannot be opened for writing
inline constexpr QLatin1StringView DestinationDamaged{"E_DESTINATION_DAMAGED"};
inline constexpr QLatin1StringView Hibernated{"E_HIBERNATED"};
inline constexpr QLatin1StringView Backup{"E_BACKUP"}; // nothing was changed
inline constexpr QLatin1StringView RepairFailed{"E_REPAIR_FAILED"}; // and everything was put back
inline constexpr QLatin1StringView RepairIncomplete{"E_REPAIR_INCOMPLETE"}; // and not everything could be put back
inline constexpr QLatin1StringView UndoChanged{"E_UNDO_CHANGED"}; // the system changed after the repair
inline constexpr QLatin1StringView UndoFailed{"E_UNDO_FAILED"};
inline constexpr QLatin1StringView NoQuestion{"E_NO_QUESTION"}; // an answer to a question that was not asked, or not one of its options
// Why one step of the repairs did not reach its end.
inline constexpr QLatin1StringView Blocked{"E_BLOCKED"}; // data.blocker: found when the step was about to start
inline constexpr QLatin1StringView DiskErrors{"E_DISK_ERRORS"}; // data.folder: has errors that the safe mode does not correct
inline constexpr QLatin1StringView Packages{"E_PACKAGES"}; // data.packages: still not finished
inline constexpr QLatin1StringView PackagesProtected{"E_PACKAGES_PROTECTED"}; // data.packages: APT would remove them
inline constexpr QLatin1StringView PackagesRefused{"E_PACKAGES_REFUSED"}; // the person did not agree with the removals
inline constexpr QLatin1StringView Network{"E_NETWORK"};
inline constexpr QLatin1StringView Initramfs{"E_INITRAMFS"}; // data.kernels: without the files that start them
inline constexpr QLatin1StringView PasswordNotSet{"E_PASSWORD_NOT_SET"};
// Encrypted disks. A wrong password is not an error: it is asked again.
inline constexpr QLatin1StringView Unlock{"E_UNLOCK"}; // could not be opened for another reason
inline constexpr QLatin1StringView HeaderBackup{"E_HEADER_BACKUP"}; // the safety copy could not be written; nothing was changed
inline constexpr QLatin1StringView KeySlot{"E_KEY_SLOT"}; // the new key was not accepted; the password still works
inline constexpr QLatin1StringView KeyRefused{"E_KEY_REFUSED"}; // the person did not agree with the change of the password protection
inline constexpr QLatin1StringView InitramfsEncryption{"E_INITRAMFS_ENCRYPTION"}; // data.kernels: their files would not open the disk
inline constexpr QLatin1StringView CopyStopped{"E_COPY_STOPPED"}; // for example, the disk was unplugged
}

// The only operations that exist. There is no "run a command" (specs.md, seção 7.1).
enum class Operation { Scan, Unlock, Lock, Diagnose, Folders, Plan, Execute, Answer, Undo, Report, Cancel };

struct Request {
    qint64 id = 0;
    Operation operation = Operation::Scan;
    QJsonObject data;
};

struct ParsedRequest {
    std::optional<Request> request;
    // Set when request is empty.
    QString errorCode;
    // The id to answer with; 0 when the line had no valid id.
    qint64 id = 0;
};

ParsedRequest parseRequest(const QByteArray &line);

QByteArray request(qint64 id, const QString &operation, const QJsonObject &data = {});
QByteArray result(qint64 id, const QJsonObject &data);
// detail is technical, for the advanced mode and the log.
QByteArray error(qint64 id, const QString &code, const QString &detail = {}, const QJsonObject &data = {});
// step is a stable name that the interface translates.
QByteArray progress(qint64 id, const QString &step, const QJsonObject &data = {});
// What a program of the system is doing: "kind" is "command", "output" or "end".
QByteArray log(qint64 id, const QJsonObject &data);
// The operation waits for an "answer" with this number and one of the options (specs.md, seção 7.2).
// Without options, the answer is a secret, such as a password: it is not kept nor shown anywhere.
QByteArray question(qint64 id, qint64 number, const QString &code, const QJsonObject &data, const QStringList &options);
}
