#pragma once

#include "bootrepair.h"
#include "encryptionrepair.h"
#include "fstabrepair.h"
#include "repairplan.h"

#include <functional>

namespace Resgate
{
class UnlockedDisks;

// The repairs that write to the installed system, one or several in their fixed
// order: R1 → R2 → R3 → R8 → R4 → R5 (specs.md, seção 6). Each depends on the ones before.
// R0, which forgets a hibernated session, and R6, a new password, are never recommended.
class Repairs
{
public:
    // Records what was done and gives the text of the report, to be kept in the system.
    using Reporter = std::function<QByteArray(const QString &operation, const QJsonObject &data)>;
    // disks: the encrypted ones that are open. They can be written to only during a repair.
    explicit Repairs(Reporter report = {}, UnlockedDisks *disks = nullptr)
        : m_report(std::move(report))
        , m_disks(disks)
    {
    }

    // What the diagnosis says that is worth doing, in order.
    static QStringList recommended(const Diagnosis &diagnosis);
    // The repair for a check that found a problem; empty if there is none.
    static QString repairFor(const Check &check, const Diagnosis &diagnosis);
    // The same, for what only the advanced mode offers: it may lose something.
    static QString advancedRepairFor(const Check &check);

    // Says what would be done, or why it cannot be. Reads nothing new from the disk.
    // data: "device", "uuid" and "repairs"; the choices of each repair are "items" (R2),
    // "choices" (R3), "efi" and "fallback" (R5), "user" (R6), "encryption" (R8). What a repair depends on comes
    // with it. The advanced mode adds "advanced" (see PackageRepair) and "force" (R1).
    JobResult plan(const QJsonObject &data, const JobContext &context, const std::optional<Diagnosis> &diagnosis);
    bool hasPlan(const QString &id) const
    {
        return !id.isEmpty() && m_plan.id == id;
    }
    // Can be cancelled only between two repairs. The result says how each one ended.
    JobResult execute(const JobContext &context, std::optional<Diagnosis> &diagnosis);
    // R8 changes what the ones after it use to create the startup files and menu. Without
    // them, the disk still does not open: it was not done either.
    static QJsonArray settled(QJsonArray results, const QStringList &encryptionNeeds);
    // data: "device", "uuid" and "backup", the name that the diagnosis gave.
    JobResult undo(const QJsonObject &data, const JobContext &context, std::optional<Diagnosis> &diagnosis) const;

private:
    struct Plan {
        QString id;
        QStringList steps;
        QStringList items; // of R2
        FstabRepair::Plan fstab;
        BootRepair::Plan boot;
        EncryptionRepair::Plan encryption;
        QStringList encryptionNeeds; // what R8 depends on and comes after it
        QString user; // of R6
        bool force = false; // R1
        bool advanced = false;
    };

    JobResult executeNow(const JobContext &context, std::optional<Diagnosis> &diagnosis);
    JobResult undoNow(const QJsonObject &data, const JobContext &context, std::optional<Diagnosis> &diagnosis) const;
    StepPlan planStep(const QString &repair, const PlanContext &context, Plan &plan) const;
    JobResult executeStep(const QString &repair, const Plan &plan, Diagnosis &known, const JobContext &context) const;

    // Keeps the report in the system, in Folder. Returns its path; empty if it could not.
    QString keepReport(const RepairMount &mount, const QByteArray &text) const;

    // Runs this with the encrypted disks open for writing, and closes them to it again.
    JobResult withDisks(const std::function<JobResult()> &work) const;

    Reporter m_report;
    UnlockedDisks *m_disks;
    Plan m_plan;
};
}
