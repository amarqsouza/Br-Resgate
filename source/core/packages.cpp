#include "packages.h"

#include <QHash>
#include <QRegularExpression>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
const Package *PackageDatabase::find(const QString &name) const
{
    const auto found = std::find_if(packages.begin(), packages.end(), [&name](const Package &package) {
        return package.name == name;
    });
    return found == packages.end() ? nullptr : &*found;
}

QStringList PackageDatabase::incomplete() const
{
    QStringList names;
    for (const Package &package : packages) {
        if (!package.isFinished()) {
            names.append(package.name);
        }
    }
    return names;
}

PackageDatabase parsePackages(const QByteArray &status)
{
    PackageDatabase database;
    Package current;
    bool known = false; // has a Status field
    const auto finish = [&] {
        if (known && !current.name.isEmpty()) {
            database.packages.append(current);
        }
        current = {};
        known = false;
    };
    qsizetype start = 0;
    // The file has many megabytes: walked in place, without splitting it.
    while (start < status.size()) {
        qsizetype end = status.indexOf('\n', start);
        if (end < 0) {
            end = status.size();
        }
        const QByteArrayView line = QByteArrayView(status).sliced(start, end - start);
        start = end + 1;
        const auto value = [&line](qsizetype length) {
            return line.sliced(length).trimmed();
        };
        if (line.trimmed().isEmpty()) {
            finish();
        } else if (line.startsWith("Package:")) {
            // Without the blank line between them, in a damaged file.
            if (!current.name.isEmpty()) {
                finish();
            }
            current.name = QString::fromUtf8(value(8));
        } else if (line.startsWith("Status:")) {
            known = true;
            // want, error flag and state: "install ok installed"
            const QList<QByteArray> words = value(7).toByteArray().simplified().split(' ');
            current.flagged = words.value(1) != "ok";
            current.state = words.value(2);
        } else if (line.startsWith("Version:")) {
            current.version = QString::fromUtf8(value(8));
        } else if (line.startsWith("Architecture:")) {
            current.architecture = QString::fromUtf8(value(13));
        } else if (line.startsWith("Installed-Size:")) {
            current.installedSize = value(15).toLongLong() * 1024;
        } else if (line.startsWith("Essential:") || line.startsWith("Protected:") || line.startsWith("Important:")) {
            current.essential |= value(10) == "yes";
        }
    }
    finish();
    return database;
}

PackageFile parsePackageFile(const QString &fileName)
{
    const QStringList parts = fileName.split(u'_');
    if (parts.size() != 3 || !parts.at(2).endsWith(".deb"_L1)) {
        return {};
    }
    // The ':' of the epoch is written "%3a".
    return {parts.at(0), QString::fromUtf8(QByteArray::fromPercentEncoding(parts.at(1).toUtf8()))};
}

AptPlan parseAptSimulation(const QByteArray &output)
{
    AptPlan plan;
    const QList<QByteArray> lines = output.split('\n');
    for (const QByteArray &line : lines) {
        // "package:i386" in systems with programs of another architecture.
        const QString package = QString::fromUtf8(line.split(' ').value(1).split(':').constFirst());
        if (line.startsWith("Inst ")) {
            plan.installed.append(package);
        } else if (line.startsWith("Remv ") || line.startsWith("Purg ")) {
            plan.removed.append(package);
        }
    }
    plan.installed.removeDuplicates();
    plan.removed.removeDuplicates();
    return plan;
}

AptDownloads parseAptUris(const QByteArray &output)
{
    AptDownloads downloads;
    const QList<QByteArray> lines = output.split('\n');
    for (const QByteArray &line : lines) {
        // 'http://…/x_1_amd64.deb' x_1_amd64.deb 53228 SHA256:…
        const QList<QByteArray> words = line.split(' ');
        if (line.startsWith('\'') && words.size() >= 3) {
            ++downloads.count;
            downloads.bytes += words.at(2).toLongLong();
        }
    }
    return downloads;
}

bool isNetworkFailure(const QByteArray &messages)
{
    static constexpr const char *Signs[] = {
        "Temporary failure resolving", "Could not resolve",      "Could not connect", "Cannot initiate the connection", "Unable to connect",
        "Network is unreachable",      "Connection timed out",   "No route to host",  "Connection failed",              "connection timed out",
        "Something wicked happened resolving",
    };
    return std::any_of(std::begin(Signs), std::end(Signs), [&messages](const char *sign) {
        return messages.contains(sign);
    });
}

bool isBootLoaderPackage(const QString &name)
{
    return name.startsWith("grub-"_L1) || name == "grub2-common"_L1 || name.startsWith("shim-"_L1);
}

QStringList protectedPackages(const QStringList &removed, const PackageDatabase &database)
{
    static const QRegularExpression core(
        u"^(linux-image-.*"
        "|apt|dpkg|systemd|systemd-sysv|udev|initramfs-tools(-core)?|cryptsetup-initramfs|network-manager"
        "|kde-plasma-desktop|plasma-desktop|plasma-workspace|kwin-(x11|wayland)|sddm"
        "|gdm3|gnome-shell|gnome-session|lightdm|cinnamon|cinnamon-session|mate-session-manager|xfce4-session|lxqt-session"
        "|xserver-xorg(-core)?|xwayland|task-.*desktop)$"_s);
    QStringList found;
    for (const QString &name : removed) {
        const Package *package = database.find(name);
        if ((package && package->essential) || isBootLoaderPackage(name) || core.match(name).hasMatch()) {
            found.append(name);
        }
    }
    return found;
}

int compareKernels(const QString &left, const QString &right)
{
    qsizetype i = 0;
    qsizetype j = 0;
    const auto digits = [](const QString &text, qsizetype &position) {
        const qsizetype start = position;
        while (position < text.size() && text.at(position).isDigit()) {
            ++position;
        }
        return text.sliced(start, position - start).toLongLong();
    };
    // "-rc1" and "~" come before the version itself.
    const auto weight = [](const QString &text, qsizetype position) {
        const QStringView rest = QStringView(text).sliced(position);
        return rest.isEmpty() ? 1 : rest.startsWith("-rc"_L1) || rest.startsWith(u'~') ? 0 : 2;
    };
    while (i < left.size() || j < right.size()) {
        if (i < left.size() && j < right.size() && left.at(i).isDigit() && right.at(j).isDigit()) {
            const qint64 difference = digits(left, i) - digits(right, j);
            if (difference != 0) {
                return difference < 0 ? -1 : 1;
            }
            continue;
        }
        if (i < left.size() && j < right.size() && left.at(i) == right.at(j)) {
            ++i;
            ++j;
            continue;
        }
        const int difference = weight(left, i) - weight(right, j);
        if (difference != 0) {
            return difference;
        }
        return left.at(i) < right.at(j) ? -1 : 1;
    }
    return 0;
}

QStringList kernelPackages(const QString &version, const QStringList &kept, const PackageDatabase &database)
{
    // "6.12.118+deb13" of "6.12.118+deb13-amd64": shared by the kernels built together.
    const auto baseOf = [](const QString &kernel) {
        return kernel.section(u'-', 0, -2);
    };
    QStringList names{"linux-image-"_L1 + version, "linux-image-"_L1 + version + "-dbg"_L1, "linux-headers-"_L1 + version};
    const QString base = baseOf(version);
    const bool shared = std::any_of(kept.begin(), kept.end(), [&](const QString &other) {
        return baseOf(other) == base;
    });
    if (!base.isEmpty() && !shared) {
        names.append({"linux-headers-"_L1 + base + "-common"_L1, "linux-kbuild-"_L1 + base});
    }
    names.removeIf([&database](const QString &name) {
        const Package *package = database.find(name);
        return !package || package->state == "not-installed";
    });
    return names;
}
}
