#include "passwordrepair.h"

#include "protocol.h"
#include "repairmount.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate::PasswordRepair
{
namespace
{
constexpr int MinuteMs = 60 * 1000;
const QString Chpasswd = u"/usr/sbin/chpasswd"_s;
// The program that the login itself uses to compare a password.
const QString Checker = u"/usr/sbin/unix_chkpwd"_s;
constexpr int AccountExpired = 13; // PAM_ACCT_EXPIRED

void erase(QByteArray &text)
{
    text.fill('\0');
    text.clear();
}
}

StepPlan plan(const PlanContext &context, QString &user)
{
    StepPlan step;
    QStringList names;
    for (const User &candidate : context.diagnosis.system.users) {
        names.append(candidate.name);
    }
    user = names.size() == 1 ? names.constFirst() : context.request.value("user"_L1).toString();
    if (!names.contains(user)) {
        user.clear();
        step.blockers.append(names.isEmpty() ? u"noUsers"_s : u"chooseUser"_s);
    }
    step.data = {{u"users"_s, QJsonArray::fromStringList(names)}, {u"user"_s, user}};
    if (!context.diagnosis.hasPasswordTools) {
        step.blockers.append(u"noPasswordTools"_s);
    }
    step.commands = {insideSystem(commandLine(Chpasswd, {}))};
    context.requireDisk({context.diagnosis.places.constFirst()}, step);
    return step;
}

JobResult execute(const QString &user, Diagnosis &known, const JobContext &context)
{
    context.progress(u"password"_s);
    RepairMount mount;
    if (!openSystem(mount, known, {}) || !mount.prepareChroot(known.boot.uefi)) {
        return blocked(u"mount"_s, mount.detail());
    }
    QString password = context.askSecret(u"newPassword"_s, {{u"user"_s, user}});
    if (password.isEmpty()) {
        return JobResult::failure(Protocol::Error::Cancelled);
    }
    QByteArray text = password.toUtf8();
    password.fill(u'\0');
    QByteArray line = user.toUtf8() + ':' + text + '\n';
    const CommandResult changed = mount.runWithSecret(Chpasswd, {}, 5 * MinuteMs, line);
    erase(line);

    // chpasswd may say that all went well without having written it. It is compared as
    // the login will do, by the system itself.
    bool accepted = changed.ok;
    QString detail = changed.detail;
    if (accepted && mount.files().exists(Checker)) {
        text.append('\0');
        const CommandResult checked = mount.runWithSecret(Checker, {user, u"nullok"_s}, MinuteMs, text);
        accepted = checked.ok;
        detail = checked.detail;
    }
    erase(text);
    bool expired = false;
    if (accepted && mount.files().exists(Checker)) {
        expired = mount.run(Checker, {user, u"chkexpiry"_s}, MinuteMs).exitCode == AccountExpired;
    }
    if (!mount.close()) {
        return JobResult::failure(Protocol::Error::RepairIncomplete, mount.detail());
    }
    if (!accepted) {
        return JobResult::failure(Protocol::Error::PasswordNotSet, detail);
    }
    return JobResult::success({{u"expired"_s, expired}});
}
}
