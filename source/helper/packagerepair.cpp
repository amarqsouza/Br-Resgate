#include "packagerepair.h"

#include "encryptionrepair.h"

#include "protocol.h"
#include "repairmount.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate::PackageRepair
{
namespace
{
constexpr int MinuteMs = 60 * 1000;
constexpr int HoursMs = 60 * MinuteMs;
constexpr qint64 MiB = 1024 * 1024;
const QString Dpkg = u"/usr/bin/dpkg"_s;
const QString AptGet = u"/usr/bin/apt-get"_s;
const QString UpdateInitramfs = u"/usr/sbin/update-initramfs"_s;
const QStringList ConfigureArguments{u"--force-confdef"_s, u"--force-confold"_s, u"--configure"_s, u"-a"_s};

PackageDatabase readPackages(const RepairMount &mount)
{
    return parsePackages(mount.files().read(u"/var/lib/dpkg/status"_s).value_or(QByteArray()));
}

// Asked to the disk: the messages of the programs are in the language of the system.
bool isFull(const TargetRoot &files)
{
    const auto isShort = [&files](const QString &folder, qint64 needed) {
        const std::optional<struct statvfs> space = files.space(folder);
        return space && (qint64(space->f_bfree) * qint64(space->f_frsize) < needed || (space->f_files > 0 && space->f_ffree < 100));
    };
    return isShort(u"/"_s, 20 * MiB) || isShort(u"/var"_s, 20 * MiB) || isShort(u"/boot"_s, qMax(largestInitramfs(files), 4 * MiB));
}

JobResult packageFailure(const CommandResult &result, const RepairMount &mount)
{
    if (isFull(mount.files())) {
        return blocked(u"noSpace"_s, result.detail);
    }
    return JobResult::failure(Protocol::Error::Packages, result.detail, {{u"packages"_s, QJsonArray::fromStringList(readPackages(mount).incomplete())}});
}

// What APT does to solve what dpkg alone cannot, always in the same terms.
class Apt
{
public:
    // packages: to be installed too; usually none.
    Apt(const RepairMount &mount, const QStringList &packages, const JobContext &context)
        : m_mount(mount)
        , m_packages(packages)
        , m_context(context)
    {
    }

    static QStringList arguments(const QStringList &options, const QStringList &packages = {})
    {
        QStringList arguments{u"--yes"_s, u"-o"_s, u"Dpkg::Options::=--force-confdef"_s, u"-o"_s, u"Dpkg::Options::=--force-confold"_s, u"-o"_s, u"Dpkg::Use-Pty=0"_s};
        arguments.append(NetworkOptions);
        arguments.append(options);
        arguments.append({u"--fix-broken"_s, u"install"_s});
        arguments.append(packages);
        return arguments;
    }
    CommandResult fix(const QStringList &options, int timeoutMs, const QString &language = {}) const
    {
        return m_mount.run(AptGet, arguments(options, m_packages), timeoutMs, language);
    }

    // Empty when it could not even be calculated.
    std::optional<AptPlan> simulate()
    {
        m_last = fix({u"--simulate"_s}, 20 * MinuteMs);
        return m_last.ok ? std::optional(parseAptSimulation(m_last.output)) : std::nullopt;
    }

    AptDownloads missingFiles()
    {
        const CommandResult result = fix({u"--print-uris"_s}, 20 * MinuteMs);
        return parseAptUris(result.output);
    }

    // The lists of what the servers have. Without the network, asks and tries again.
    // False when the person gave up.
    bool update()
    {
        while (true) {
            m_context.progress(u"packageLists"_s);
            m_mount.updateNameServers();
            m_last = m_mount.run(AptGet, NetworkOptions + QStringList{u"update"_s}, 30 * MinuteMs);
            m_updated = true;
            // It says that all is well even without the network. A server with a problem
            // does not prevent the use of the others.
            const QByteArray messages = '\n' + m_last.output;
            if (messages.contains("\nGet:") || messages.contains("\nHit:") || !isNetworkFailure(m_last.errors + m_last.output)) {
                return true;
            }
            if (!askForNetwork({})) {
                return false;
            }
        }
    }
    bool isUpdated() const
    {
        return m_updated;
    }

    enum class Download { Done, Refused, Failed };
    Download download(const AptDownloads &files)
    {
        while (true) {
            m_context.progress(u"packagesDownload"_s, {{u"count"_s, files.count}, {u"bytes"_s, files.bytes}});
            m_mount.updateNameServers();
            m_last = fix({u"--download-only"_s}, 6 * HoursMs);
            if (m_last.ok) {
                return Download::Done;
            }
            if (!isNetworkFailure(m_last.errors + m_last.output)) {
                return Download::Failed;
            }
            if (!askForNetwork(files)) {
                return Download::Refused;
            }
        }
    }

    const CommandResult &last() const
    {
        return m_last;
    }

private:
    bool askForNetwork(const AptDownloads &files) const
    {
        return m_context.ask(u"network"_s, {{u"count"_s, files.count}, {u"bytes"_s, files.bytes}}, {u"retry"_s, u"stop"_s}) == "retry"_L1;
    }

    // The question about the network comes soon, instead of after many attempts.
    inline static const QStringList NetworkOptions{u"-o"_s, u"Acquire::Retries=1"_s, u"-o"_s, u"Acquire::http::Timeout=30"_s, u"-o"_s, u"Acquire::https::Timeout=30"_s};

    const RepairMount &m_mount;
    QStringList m_packages;
    const JobContext &m_context;
    CommandResult m_last;
    bool m_updated = false;
};

// Finishes what dpkg left unfinished. packages: what to install besides, after that.
JobResult finishPackages(const RepairMount &mount, const QStringList &packages, bool advanced, const JobContext &context)
{
    const QString language = mount.language();
    context.progress(u"packagesConfigure"_s);
    // What fails here, APT tries again below.
    const CommandResult configured = mount.run(Dpkg, ConfigureArguments, 6 * HoursMs, language);

    context.progress(u"packagesCheck"_s);
    Apt apt(mount, packages, context);
    std::optional<AptPlan> plan = apt.simulate();
    const auto network = [&apt] {
        return JobResult::failure(Protocol::Error::Network, QString::fromUtf8(apt.last().errors.right(2000)).trimmed());
    };
    // Without knowing what the servers have, APT prefers to remove what it cannot download.
    if (!plan || !plan->removed.isEmpty()) {
        if (!apt.update()) {
            return network();
        }
        plan = apt.simulate();
    }
    QStringList accepted; // removals
    while (true) {
        if (!plan) {
            return packageFailure(apt.last(), mount);
        }
        const PackageDatabase database = readPackages(mount);
        const QStringList needed = protectedPackages(plan->removed, database);
        QStringList untouchable = needed;
        if (advanced) {
            // Nobody can use a system without these, whatever they know about it.
            untouchable.removeIf([&database](const QString &name) {
                const Package *package = database.find(name);
                return !package || !package->essential;
            });
        }
        if (!untouchable.isEmpty()) {
            return JobResult::failure(Protocol::Error::PackagesProtected, {}, {{u"packages"_s, QJsonArray::fromStringList(untouchable)}});
        }
        if (!plan->removed.isEmpty() && plan->removed != accepted) {
            if (context.ask(u"removePackages"_s, {{u"packages"_s, QJsonArray::fromStringList(plan->removed)}, {u"protected"_s, QJsonArray::fromStringList(needed)}}, {u"remove"_s, u"stop"_s}) != "remove"_L1) {
                return JobResult::failure(Protocol::Error::PackagesRefused);
            }
            accepted = plan->removed;
        }
        const AptDownloads files = apt.missingFiles();
        if (files.count == 0) {
            break;
        }
        const Apt::Download result = apt.download(files);
        if (result == Apt::Download::Done) {
            break;
        }
        if (result == Apt::Download::Refused) {
            return network();
        }
        if (apt.isUpdated()) {
            return packageFailure(apt.last(), mount);
        }
        // The servers have newer versions than the ones in the lists.
        if (!apt.update()) {
            return network();
        }
        plan = apt.simulate();
    }
    if (!plan->isEmpty() || !configured.ok) {
        context.progress(u"packagesInstall"_s);
        // Exactly what was simulated: if nothing was to be removed, nothing is.
        const CommandResult fixed = apt.fix(accepted.isEmpty() ? QStringList{u"--no-remove"_s} : QStringList(), 12 * HoursMs, language);
        if (!fixed.ok) {
            return packageFailure(fixed, mount);
        }
    }
    return readPackages(mount).incomplete().isEmpty() ? JobResult() : packageFailure(configured, mount);
}
}

StepPlan plan(const PlanContext &context)
{
    StepPlan step;
    const Diagnosis &diagnosis = context.diagnosis;
    const PackageSetup &packages = diagnosis.packages;
    const bool unfinished = diagnosis.hasProblem(u"D6"_s);
    step.data = {{u"unfinished"_s, unfinished}, {u"packages"_s, int(packages.incomplete.size())}, {u"kernels"_s, QJsonArray::fromStringList(packages.kernelsWithoutInitramfs)}};
    if (!packages.hasTools) {
        step.blockers.append(u"noPackageTools"_s);
    }
    context.requireDisk(diagnosis.systemPlaces(), step);
    context.requireFolders({}, step);
    // Less than what the diagnosis recommends, but enough to finish what was begun. Each
    // file that starts a kernel is written whole before replacing the old one.
    const qint64 initramfs = packages.initramfsSize > 0 ? packages.initramfsSize * 11 / 10 : 120 * MiB;
    const qint64 files = initramfs * qMax<qint64>(packages.kernelsWithoutInitramfs.size(), 1) + 2 * MiB;
    const bool separateBoot = diagnosis.place(u"/boot"_s) != nullptr;
    context.requireSpace(u"/boot"_s, files, step);
    context.requireSpace(u"/"_s, 100 * MiB + (separateBoot ? 0 : files), step);
    context.requireSpace(u"/var"_s, 50 * MiB, step);
    // The packages of GRUB install it by themselves, but not always in the folder that
    // the computer starts: in Br OS, they create another one. R5 leaves the right one.
    if (std::any_of(packages.incomplete.begin(), packages.incomplete.end(), isBootLoaderPackage)) {
        step.needs.append(u"R5"_s);
    }
    // Created with a wrong configuration, the new files would not open the disk either.
    const bool encryption = diagnosis.hasProblem(u"D12"_s) || diagnosis.hasProblem(u"D13"_s) || diagnosis.hasProblem(u"D14"_s);
    if (encryption && EncryptionRepair::isNeeded(diagnosis)) {
        step.needs.append(u"R8"_s);
    }
    step.commands = {insideSystem(commandLine(Dpkg, ConfigureArguments)), insideSystem(commandLine(AptGet, Apt::arguments({}))), insideSystem(commandLine(UpdateInitramfs, {u"-u"_s, u"-k"_s, u"…"_s}))};
    return step;
}

QStringList createInitramfs(const RepairMount &mount, const JobContext &context)
{
    const TargetRoot &files = mount.files();
    const QStringList modules = files.list(u"/usr/lib/modules"_s);
    QStringList kernels = kernelsOf(files);
    kernels.removeIf([&modules](const QString &version) {
        return !modules.contains(version);
    });
    const QStringList missing = kernelsWithoutInitramfs(files, kernels);
    for (qsizetype index = 0; index < kernels.size(); ++index) {
        const QString &version = kernels.at(index);
        context.progress(u"initramfs"_s, {{u"kernel"_s, version}, {u"index"_s, int(index + 1)}, {u"count"_s, int(kernels.size())}});
        // One by one: "-u -k all" ignores exactly the kernels that have none. The old
        // one is only replaced when the new one is complete.
        const CommandResult result = mount.run(UpdateInitramfs, {missing.contains(version) ? u"-c"_s : u"-u"_s, u"-k"_s, version}, HoursMs, mount.language());
        if (!result.ok) {
            qWarning("br-resgate-helper: %s", qUtf8Printable(result.detail));
        }
    }
    return kernelsWithoutInitramfs(files, kernels);
}

namespace
{
// The kernels whose files would not open the disk of the system (specs.md, R8).
QStringList kernelsThatStayClosed(const RepairMount &mount, const EncryptionSetup &setup)
{
    QStringList closed;
    const EncryptedVolume *root = setup.root();
    if (!root) {
        return closed;
    }
    const CrypttabEntry &entry = root->part.entry;
    const QStringList kernels = kernelsOf(mount.files());
    const QStringList without = kernelsWithoutInitramfs(mount.files(), kernels);
    for (const QString &version : kernels) {
        if (without.contains(version)) {
            continue;
        }
        const CommandResult list = mount.run(u"/usr/bin/lsinitramfs"_s, {u"-l"_s, "/boot/initrd.img-"_L1 + version}, 5 * MinuteMs);
        const InitramfsContents contents = parseInitramfsList(list.output);
        if (!list.ok || !contents.opensDisk() || (entry.usesKeyFile() && !contents.hasKey(entry.key, root->part.name)) || (!setup.bootInside && !contents.keys.isEmpty())) {
            closed.append(version);
        }
    }
    return closed;
}
}

JobResult execute(bool advanced, Diagnosis &known, const JobContext &context)
{
    RepairMount mount;
    if (!openSystem(mount, known, efiVolumeOf(known)) || !mount.prepareChroot(known.boot.uefi) || !mount.preparePackages()) {
        return blocked(u"mount"_s, mount.detail());
    }
    JobResult result = finishPackages(mount, {}, advanced, context);
    if (const QStringList packages = std::exchange(known.packagesToInstall, {}); !packages.isEmpty()) {
        // Even if something else could not be finished: this one is what opens the disk.
        const JobResult installed = finishPackages(mount, packages, advanced, context);
        result = result.errorCode.isEmpty() ? installed : result;
    }
    // Even with a package that could not be finished: without these files the system
    // does not start, and they may not depend on it.
    known.packages.kernelsWithoutInitramfs = createInitramfs(mount, context);
    known.packages.incomplete = readPackages(mount).incomplete();
    if (result.errorCode.isEmpty() && !known.packages.kernelsWithoutInitramfs.isEmpty()) {
        result = isFull(mount.files()) ? blocked(u"noSpace"_s)
                                       : JobResult::failure(Protocol::Error::Initramfs, {}, {{u"kernels"_s, QJsonArray::fromStringList(known.packages.kernelsWithoutInitramfs)}});
    }
    if (const QStringList closed = kernelsThatStayClosed(mount, known.encryption); !closed.isEmpty() && result.errorCode.isEmpty()) {
        result = JobResult::failure(Protocol::Error::InitramfsEncryption, {}, {{u"kernels"_s, QJsonArray::fromStringList(closed)}});
    }
    if (!mount.close()) {
        return JobResult::failure(Protocol::Error::RepairIncomplete, mount.detail());
    }
    return result;
}
}
