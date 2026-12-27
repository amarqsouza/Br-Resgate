#include "diskcloser.h"

#include "widgets.h"

#include <KLocalizedString>

#include <QMessageBox>
#include <QProcess>
#include <QPushButton>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
// Each one: "unmount" or "lock", and its device.
void closeNext(QWidget *parent, QList<std::pair<QString, QString>> steps, const std::function<void(bool)> &done)
{
    if (steps.isEmpty()) {
        done(true);
        return;
    }
    // udisks refuses, without forcing, if a program is using the disk.
    auto *process = new QProcess(parent);
    const auto [action, device] = steps.takeFirst();
    QObject::connect(process, &QProcess::finished, parent, [=] {
        process->deleteLater();
        closeNext(parent, steps, done);
    });
    QObject::connect(process, &QProcess::errorOccurred, parent, [=](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            done(false);
        }
    });
    process->start(u"/usr/bin/udisksctl"_s, {action, u"--no-user-interaction"_s, u"--block-device"_s, device});
}
}

void offerToCloseDisks(QWidget *parent, const QStringList &devices, const std::function<void(bool)> &done, const QStringList &encrypted)
{
    QList<std::pair<QString, QString>> steps;
    for (const QString &device : devices) {
        steps.append({u"unmount"_s, device});
    }
    for (const QString &device : encrypted) {
        steps.append({u"lock"_s, device});
    }
    QMessageBox *question = createMessage(QMessageBox::Question,
                                          i18nc("@title:window", "Disk in Use"),
                                          i18nc("@info", "The disk is open in the file manager or in another program. To continue, it has to be closed. Close it now?"),
                                          i18nc("@action:button", "Cancel"),
                                          parent);
    question->setObjectName("unmountQuestion"_L1);
    question->setAttribute(Qt::WA_DeleteOnClose);
    const QPushButton *close = question->addButton(i18nc("@action:button", "Close the Disk and Continue"), QMessageBox::AcceptRole);
    QObject::connect(question, &QMessageBox::buttonClicked, parent, [=](const QAbstractButton *button) {
        if (button == close) {
            closeNext(parent, steps, done);
        } else {
            done(false);
        }
    });
    question->open();
}
}
