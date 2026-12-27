#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

// The package database of the installed system and what APT says about it (specs.md, R2 and R4).
namespace Resgate
{
struct Package {
    QString name;
    QString version;
    QString architecture;
    QByteArray state; // "installed", "half-configured"…
    bool flagged = false; // "reinstreq": it has to be installed again
    bool essential = false; // the system does not work without it
    qint64 installedSize = 0; // bytes, as the package declares

    // dpkg has nothing left to do with it.
    bool isFinished() const
    {
        return !flagged && (state == "installed" || state == "config-files" || state == "not-installed");
    }
    bool isInstalled() const
    {
        return !flagged && state == "installed";
    }
};

// /var/lib/dpkg/status
struct PackageDatabase {
    QList<Package> packages;

    const Package *find(const QString &name) const;
    // Names of the packages that dpkg did not finish handling.
    QStringList incomplete() const;
};
PackageDatabase parsePackages(const QByteArray &status);

// "name_version_arch.deb", as APT names the files that it downloads.
struct PackageFile {
    QString name;
    QString version;
};
PackageFile parsePackageFile(const QString &fileName);

// Output of `apt-get --simulate`.
struct AptPlan {
    QStringList installed; // new, or replaced by another version
    QStringList removed;

    bool isEmpty() const
    {
        return installed.isEmpty() && removed.isEmpty();
    }
};
AptPlan parseAptSimulation(const QByteArray &output);

// Output of `apt-get --print-uris`: what is not on the disk yet.
struct AptDownloads {
    int count = 0;
    qint64 bytes = 0;
};
AptDownloads parseAptUris(const QByteArray &output);

// The messages of a failed download say that the network, and not the server, is the problem.
bool isNetworkFailure(const QByteArray &messages);

// Of those that would be removed, the ones that the system cannot lose: essential
// packages, kernels, GRUB and the graphical environment.
QStringList protectedPackages(const QStringList &removed, const PackageDatabase &database);
// GRUB and the program that starts it with Secure Boot.
bool isBootLoaderPackage(const QString &name);

// "6.12.118+deb13-amd64" before "6.12.121+deb13-amd64". Negative, zero or positive.
int compareKernels(const QString &left, const QString &right);
// Packages that belong only to one version of the kernel. kept: the versions that stay.
QStringList kernelPackages(const QString &version, const QStringList &kept, const PackageDatabase &database);
}
