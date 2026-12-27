#include "copyassistant.h"

#include "diskcloser.h"
#include "protocol.h"
#include "sleepinhibitor.h"
#include "texts.h"
#include "widgets.h"

#include <KFormat>
#include <KLocalizedString>

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
enum Page { ChoicePage, PlanPage, CopyPage };
constexpr int NameRole = Qt::UserRole;
constexpr int LooseFilesRole = Qt::UserRole + 1;

QString bytes(const QJsonValue &value)
{
    return KFormat().formatByteSize(value.toDouble());
}

// Each line has the path and why; returns whether there is anything to show.
bool fillList(QListWidget *list, const QJsonObject &report)
{
    list->clear();
    const QJsonArray items = report.value("items"_L1).toArray();
    for (const QJsonValue &value : items) {
        const QJsonObject item = value.toObject();
        list->addItem(i18nc("@item file: why it is not copied", "%1: %2", item.value("path"_L1).toString(), Texts::skippedReason(item.value("reason"_L1).toString())));
    }
    const qint64 remaining = report.value("count"_L1).toInteger() - items.size();
    if (remaining > 0) {
        list->addItem(i18ncp("@item end of a long list", "and %1 more", "and %1 more", remaining));
    }
    list->setVisible(list->count() > 0);
    return list->count() > 0;
}

QListWidget *createList(QWidget *parent, const QString &name)
{
    auto *list = new QListWidget(parent);
    list->setAccessibleName(name);
    list->setWordWrap(true);
    list->setUniformItemSizes(false);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    return list;
}
}

CopyAssistant::CopyAssistant(HelperClient *client, QWidget *parent)
    : QStackedWidget(parent)
    , m_client(client)
    , m_inhibitor(new SleepInhibitor(this))
{
    addWidget(createChoicePage());
    addWidget(createPlanPage());
    addWidget(createCopyPage());

    connect(m_client, &HelperClient::resultReceived, this, [this](qint64 id, const QJsonObject &data) {
        if (id != m_request) {
            return;
        }
        const Task task = m_task;
        setTask(Task::None);
        switch (task) {
        case Task::Folders:
            showFolders(data);
            break;
        case Task::Plan:
            showPlan(data);
            break;
        case Task::Copy:
            showResult(data);
            break;
        case Task::None:
            break;
        }
    });
    connect(m_client, &HelperClient::errorReceived, this, [this](qint64 id, const QString &code, const QString &detail, const QJsonObject &data) {
        if (id != m_request) {
            return;
        }
        if (!detail.isEmpty()) {
            qWarning("br-resgate: %s: %s", qUtf8Printable(code), qUtf8Printable(detail));
        }
        showError(code, data);
    });
    connect(m_client, &HelperClient::failed, this, [this](HelperClient::Failure failure) {
        if (m_task != Task::None) {
            showError(failure == HelperClient::Failure::NotAuthorized ? QString(Protocol::Error::NotRoot) : m_task == Task::Copy ? QString(Protocol::Error::CopyStopped) : QString(), {});
        }
    });
    connect(m_client, &HelperClient::progressReceived, this, [this](qint64 id, const QString &step, const QJsonObject &data) {
        if (id != m_request) {
            return;
        }
        if (step == "copy"_L1) {
            showProgress(data);
        } else if (m_task == Task::Copy) {
            m_progress->setRange(0, 0);
            m_copyText->setText(Texts::progress(step));
            m_copyCancel->setEnabled(false);
        } else {
            m_choiceStatus->setText(Texts::progress(step));
        }
    });
}

QWidget *CopyAssistant::createChoicePage()
{
    auto *page = new QWidget(this);
    m_choiceTitle = createTitle(page);
    m_folders = new QTreeWidget(page);
    m_folders->setObjectName("copyFolders"_L1);
    m_folders->setAccessibleName(i18nc("@label", "Folders to copy"));
    m_folders->setHeaderHidden(true);
    connect(m_folders, &QTreeWidget::itemChanged, this, &CopyAssistant::updateChoice);

    m_hidden = new CheckBox(i18nc("@option:check", "Also copy program settings and other hidden files"), page);
    m_hidden->setObjectName("copyHidden"_L1);
    m_caches = new CheckBox(i18nc("@option:check", "Include temporary files and the trash"), page);
    m_caches->setEnabled(false);
    connect(m_hidden, &QCheckBox::toggled, this, [this](bool checked) {
        m_caches->setEnabled(checked);
        updateChoice();
    });

    m_destination = new QComboBox(page);
    m_destination->setObjectName("copyDestination"_L1);
    m_destination->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto *destinationLabel = new QLabel(i18nc("@label:listbox", "Copy &to:"), page);
    destinationLabel->setBuddy(m_destination);
    m_refresh = new QPushButton(QIcon::fromTheme(u"view-refresh"_s), i18nc("@action:button", "Look for Disks Again"), page);
    connect(m_refresh, &QPushButton::clicked, this, &CopyAssistant::loadFolders);
    auto *destination = new QHBoxLayout;
    destination->addWidget(destinationLabel);
    destination->addWidget(m_destination, 1);
    destination->addWidget(m_refresh);

    m_choiceStatus = createText(page);
    m_choiceStatus->setObjectName("copyStatus"_L1);
    m_choiceBack = new QPushButton(QIcon::fromTheme(u"go-previous"_s), i18nc("@action:button", "Back"), page);
    connect(m_choiceBack, &QPushButton::clicked, this, &CopyAssistant::finished);
    m_choiceCancel = new QPushButton(QIcon::fromTheme(u"dialog-cancel"_s), i18nc("@action:button", "Cancel"), page);
    connect(m_choiceCancel, &QPushButton::clicked, m_client, &HelperClient::cancel);
    m_continue = new QPushButton(QIcon::fromTheme(u"go-next"_s), i18nc("@action:button", "Continue"), page);
    m_continue->setObjectName("copyContinue"_L1);
    connect(m_continue, &QPushButton::clicked, this, [this] {
        m_closedDisks.clear();
        requestPlan();
    });
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_choiceBack);
    buttons->addStretch();
    buttons->addWidget(m_choiceCancel);
    buttons->addWidget(m_continue);

    auto *layout = new QVBoxLayout(page);
    layout->addWidget(m_choiceTitle);
    layout->addWidget(createText(page, i18nc("@info", "Choose what to copy and connect an external disk or USB drive to receive the copy. The files of this system are only read, never changed.")));
    layout->addWidget(m_folders, 1);
    layout->addWidget(m_hidden);
    layout->addWidget(m_caches);
    layout->addLayout(destination);
    layout->addWidget(m_choiceStatus);
    layout->addLayout(buttons);
    return page;
}

QWidget *CopyAssistant::createPlanPage()
{
    auto *page = new QWidget(this);
    m_planText = createText(page);
    m_planText->setObjectName("planText"_L1);
    m_planWarning = createText(page);
    m_planWarning->setObjectName("planWarning"_L1);
    m_skipped = createList(page, i18nc("@label", "Files that will not be copied"));
    m_skipped->setObjectName("planSkipped"_L1);
    auto *back = new QPushButton(QIcon::fromTheme(u"go-previous"_s), i18nc("@action:button", "Back"), page);
    connect(back, &QPushButton::clicked, this, [this] {
        setCurrentIndex(ChoicePage);
    });
    m_copyButton = new QPushButton(QIcon::fromTheme(u"edit-copy"_s), i18nc("@action:button", "Copy"), page);
    m_copyButton->setObjectName("planCopy"_L1);
    connect(m_copyButton, &QPushButton::clicked, this, &CopyAssistant::copy);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(back);
    buttons->addStretch();
    buttons->addWidget(m_copyButton);
    auto *layout = new QVBoxLayout(page);
    layout->addWidget(createTitle(page, i18nc("@title", "What Will Be Done")));
    layout->addWidget(m_planText);
    layout->addWidget(m_planWarning);
    layout->addWidget(m_skipped, 1);
    layout->addStretch();
    layout->addLayout(buttons);
    return page;
}

QWidget *CopyAssistant::createCopyPage()
{
    auto *page = new QWidget(this);
    m_copyTitle = createTitle(page);
    m_copyText = createText(page);
    m_copyText->setObjectName("copyText"_L1);
    m_progress = new QProgressBar(page);
    m_progress->setAccessibleName(i18nc("@label", "Copy in progress"));
    m_failed = createList(page, i18nc("@label", "Files that could not be copied"));
    m_failed->setObjectName("copyFailed"_L1);
    m_copyList = new QPushButton(QIcon::fromTheme(u"edit-copy"_s), i18nc("@action:button copies the text of the list to the clipboard", "Copy This List"), page);
    connect(m_copyList, &QPushButton::clicked, this, [this] {
        QStringList lines;
        for (int row = 0; row < m_failed->count(); ++row) {
            lines.append(m_failed->item(row)->text());
        }
        QGuiApplication::clipboard()->setText(lines.join(u'\n'));
    });
    m_copyCancel = new QPushButton(QIcon::fromTheme(u"dialog-cancel"_s), i18nc("@action:button", "Cancel"), page);
    m_copyCancel->setObjectName("copyCancel"_L1);
    connect(m_copyCancel, &QPushButton::clicked, this, [this] {
        m_copyCancel->setEnabled(false);
        m_client->cancel();
    });
    m_retry = new QPushButton(QIcon::fromTheme(u"view-refresh"_s), i18nc("@action:button", "Try Again"), page);
    m_retry->setObjectName("copyRetry"_L1);
    connect(m_retry, &QPushButton::clicked, this, &CopyAssistant::loadFolders);
    m_done = new QPushButton(QIcon::fromTheme(u"dialog-ok"_s), i18nc("@action:button", "Done"), page);
    m_done->setObjectName("copyDone"_L1);
    connect(m_done, &QPushButton::clicked, this, &CopyAssistant::finished);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_copyList);
    buttons->addStretch();
    buttons->addWidget(m_copyCancel);
    buttons->addWidget(m_retry);
    buttons->addWidget(m_done);
    auto *layout = new QVBoxLayout(page);
    layout->addWidget(m_copyTitle);
    layout->addWidget(m_copyText);
    layout->addWidget(m_progress);
    layout->addWidget(m_failed, 1);
    layout->addStretch();
    layout->addLayout(buttons);
    return page;
}

void CopyAssistant::setTask(Task task)
{
    m_task = task;
    const bool busy = task != Task::None;
    for (QWidget *widget : std::initializer_list<QWidget *>{m_folders, m_hidden, m_destination, m_refresh, m_choiceBack}) {
        widget->setEnabled(!busy);
    }
    m_caches->setEnabled(!busy && m_hidden->isChecked());
    m_choiceCancel->setVisible(busy);
    m_progress->setVisible(task == Task::Copy);
    m_copyCancel->setVisible(task == Task::Copy);
    m_copyCancel->setEnabled(task == Task::Copy);
    m_retry->setVisible(!busy);
    m_done->setVisible(!busy);
    if (task == Task::Copy) {
        m_inhibitor->start(i18nc("@info why the computer cannot be switched off", "Copying personal files"));
    } else {
        m_inhibitor->stop();
    }
    updateChoice();
}

void CopyAssistant::start(const QJsonObject &system, const QString &systemName)
{
    m_system = system;
    m_folders->clear();
    m_destination->clear();
    m_hidden->setChecked(false);
    m_caches->setChecked(false);
    m_choiceTitle->setText(i18nc("@title %1 is the name of a system", "Copy My Files from %1", systemName));
    loadFolders();
}

void CopyAssistant::loadFolders()
{
    setTask(Task::Folders);
    setCurrentIndex(ChoicePage);
    m_choiceStatus->setText(Texts::progress(u"folders"_s));
    m_request = m_client->request(u"folders"_s, {{u"device"_s, m_system.value("device"_L1)}, {u"uuid"_s, m_system.value("uuid"_L1)}});
}

void CopyAssistant::showFolders(const QJsonObject &data)
{
    // Looking for disks again keeps the choices already made.
    if (m_folders->topLevelItemCount() == 0) {
        const QSignalBlocker blocker(m_folders);
        const QJsonArray homes = data.value("homes"_L1).toArray();
        for (const QJsonValue &value : homes) {
            const QJsonObject home = value.toObject();
            const QString name = home.value("name"_L1).toString();
            auto *user = new QTreeWidgetItem(m_folders, {name});
            user->setIcon(0, QIcon::fromTheme(u"user-home"_s));
            user->setData(0, NameRole, name);
            user->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
            user->setCheckState(0, Qt::Checked);
            const auto add = [user](const QString &text, const QString &icon) {
                auto *item = new QTreeWidgetItem(user, {text});
                item->setIcon(0, QIcon::fromTheme(icon));
                item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
                item->setCheckState(0, Qt::Checked);
                return item;
            };
            const QJsonArray folders = home.value("folders"_L1).toArray();
            for (const QJsonValue &folder : folders) {
                add(folder.toString(), u"folder"_s)->setData(0, NameRole, folder.toString());
            }
            if (home.value("looseFiles"_L1).toBool()) {
                add(i18nc("@item files directly in the personal folder", "Files outside folders"), u"text-x-generic"_s)->setData(0, LooseFilesRole, true);
            }
        }
        m_folders->expandAll();
    }
    const QString previous = m_destination->currentData().toJsonObject().value("uuid"_L1).toString();
    m_destination->clear();
    const QJsonArray destinations = data.value("destinations"_L1).toArray();
    for (const QJsonValue &value : destinations) {
        const QJsonObject destination = value.toObject();
        const QString label = destination.value("label"_L1).toString();
        const QString model = destination.value("model"_L1).toString();
        const QString name = !label.isEmpty() ? label : !model.isEmpty() ? model : destination.value("device"_L1).toString();
        const QString text = destination.value("free"_L1).toInteger() < 0 ? i18nc("@item:inlistbox name of the disk (size)", "%1 (%2)", name, bytes(destination.value("size"_L1)))
                                                                          : i18nc("@item:inlistbox name of the disk (size, free space)", "%1 (%2, %3 free)", name, bytes(destination.value("size"_L1)), bytes(destination.value("free"_L1)));
        m_destination->addItem(QIcon::fromTheme(u"drive-removable-media"_s), text, destination);
        if (!previous.isEmpty() && destination.value("uuid"_L1).toString() == previous) {
            m_destination->setCurrentIndex(m_destination->count() - 1);
        }
    }
    m_choiceStatus->setText(destinations.isEmpty() ? i18nc("@info", "No external disk was found. Connect one, other than the Br OS USB drive, and look again.") : QString());
    updateChoice();
}

QJsonArray CopyAssistant::selection() const
{
    QJsonArray homes;
    for (int row = 0; row < m_folders->topLevelItemCount(); ++row) {
        const QTreeWidgetItem *user = m_folders->topLevelItem(row);
        QJsonArray folders;
        bool looseFiles = false;
        for (int child = 0; child < user->childCount(); ++child) {
            const QTreeWidgetItem *item = user->child(child);
            if (item->checkState(0) != Qt::Checked) {
                continue;
            }
            if (item->data(0, LooseFilesRole).toBool()) {
                looseFiles = true;
            } else {
                folders.append(item->data(0, NameRole).toString());
            }
        }
        // Someone with nothing chosen is left out entirely, hidden files included.
        if (user->checkState(0) != Qt::Unchecked) {
            homes.append(QJsonObject{{u"home"_s, user->data(0, NameRole).toString()}, {u"folders"_s, folders}, {u"looseFiles"_s, looseFiles}});
        }
    }
    return homes;
}

void CopyAssistant::updateChoice()
{
    m_continue->setEnabled(m_task == Task::None && m_destination->currentIndex() >= 0 && !selection().isEmpty());
}

void CopyAssistant::requestPlan()
{
    const QJsonObject destination = m_destination->currentData().toJsonObject();
    m_destinationName = m_destination->currentText();
    setTask(Task::Plan);
    setCurrentIndex(ChoicePage);
    m_choiceStatus->setText(Texts::progress(u"measure"_s));
    m_request = m_client->request(u"plan"_s,
                                  {{u"repair"_s, u"R7"_s},
                                   {u"device"_s, m_system.value("device"_L1)},
                                   {u"uuid"_s, m_system.value("uuid"_L1)},
                                   {u"destination"_s, destination.value("device"_L1)},
                                   {u"destinationUuid"_s, destination.value("uuid"_L1)},
                                   {u"hidden"_s, m_hidden->isChecked()},
                                   {u"caches"_s, m_hidden->isChecked() && m_caches->isChecked()},
                                   {u"selection"_s, selection()}});
}

void CopyAssistant::showPlan(const QJsonObject &data)
{
    m_plan = data.value("plan"_L1).toString();
    m_choiceStatus->clear();
    const qint64 files = data.value("files"_L1).toInteger();
    QStringList text;
    if (files == 0) {
        text.append(i18nc("@info", "There is no file to copy in the chosen folders."));
    } else {
        text.append(i18ncp("@info %2 is a size", "%1 file will be copied (%2).", "%1 files will be copied (%2).", files, bytes(data.value("bytes"_L1))));
        text.append(i18nc("@info", "Destination: folder “%1” on %2.", data.value("folder"_L1).toString(), m_destinationName));
        if (data.value("resuming"_L1).toBool()) {
            text.append(i18nc("@info", "There is an unfinished copy of this system on that disk. It will be continued."));
        }
        text.append(i18nc("@info", "The original files are not changed. The other files on the destination disk are kept."));
        if (!data.value("enough"_L1).toBool()) {
            text.append(i18nc("@info", "There is not enough space: %1 are needed and %2 are free. Go back and choose fewer folders or another disk.", bytes(data.value("needed"_L1)), bytes(data.value("free"_L1))));
        }
    }
    m_planText->setText(text.join(u'\n'));

    QStringList warning;
    const QJsonObject skipped = data.value("skipped"_L1).toObject();
    if (fillList(m_skipped, skipped)) {
        warning.append(Texts::careful(ki18ncp("@info", "Attention: %1 file or folder will NOT be copied:", "Attention: %1 files or folders will NOT be copied:"), skipped.value("count"_L1).toInteger()));
    }
    const qint64 links = data.value("linksLost"_L1).toInteger();
    if (links > 0) {
        warning.prepend(i18ncp("@info", "%1 shortcut to another place will not be copied, because the destination disk does not accept it.", "%1 shortcuts to other places will not be copied, because the destination disk does not accept them.", links));
    }
    m_planWarning->setText(warning.join(u'\n'));
    m_planWarning->setVisible(!warning.isEmpty());
    m_copyButton->setEnabled(!m_plan.isEmpty());
    setCurrentIndex(PlanPage);
}

void CopyAssistant::copy()
{
    setTask(Task::Copy);
    m_copyTitle->setText(i18nc("@title", "Copying"));
    m_failed->hide();
    m_copyList->hide();
    m_progress->setRange(0, 0);
    m_copyText->setText(Texts::progress({}));
    setCurrentIndex(CopyPage);
    m_request = m_client->request(u"execute"_s, {{u"plan"_s, m_plan}});
}

void CopyAssistant::showProgress(const QJsonObject &data)
{
    const double total = data.value("total"_L1).toDouble();
    const double done = qMin(data.value("done"_L1).toDouble(), total);
    // In thousandths: the values in bytes do not fit in the bar.
    m_progress->setRange(0, 1000);
    m_progress->setValue(total > 0 ? int(done / total * 1000) : 0);
    m_copyText->setText(i18nc("@info:progress amounts of data", "%1 of %2 copied. Do not remove the disk.", bytes(done), bytes(total)));
}

void CopyAssistant::showResult(const QJsonObject &data)
{
    const QJsonObject failed = data.value("failed"_L1).toObject();
    const bool some = fillList(m_failed, failed);
    m_copyList->setVisible(some);
    QStringList text;
    if (some) {
        m_copyTitle->setText(i18nc("@title", "Copy Finished with Errors"));
    } else {
        m_copyTitle->setText(i18nc("@title", "Copy Finished"));
    }
    text.append(i18nc("@info", "The files are in the folder “%1” of the destination disk.", data.value("folder"_L1).toString()));
    text.append(i18nc("@info", "The disk can be removed now."));
    if (some) {
        text.append(Texts::careful(ki18ncp("@info", "%1 file or folder could not be copied completely:", "%1 files or folders could not be copied completely:"), failed.value("count"_L1).toInteger()));
    }
    m_copyText->setText(text.join(u'\n'));
    m_retry->setVisible(some);
}

void CopyAssistant::showError(const QString &code, const QJsonObject &data)
{
    const Task task = m_task;
    setTask(Task::None);
    if (code == Protocol::Error::Mounted) {
        QStringList devices;
        const QJsonArray array = data.value("devices"_L1).toArray();
        for (const QJsonValue &device : array) {
            devices.append(device.toString());
        }
        // The plan reports one disk at a time: the source and then the destination.
        setCurrentIndex(ChoicePage);
        m_choiceStatus->setText(Texts::error(code));
        if (m_closedDisks.contains(devices.value(0))) {
            return;
        }
        offerToCloseDisks(this, devices, [this, devices](bool closed) {
            if (closed) {
                m_closedDisks.append(devices);
                requestPlan();
            }
        });
        return;
    }
    if (task != Task::Copy) {
        m_choiceStatus->setText(code == Protocol::Error::Cancelled ? QString() : Texts::error(code));
        return;
    }
    m_failed->hide();
    m_copyList->hide();
    m_copyTitle->setText(i18nc("@title", "Copy Not Finished"));
    m_copyText->setText(code == Protocol::Error::Cancelled ? i18nc("@info", "The copy was cancelled. What was already copied is on the destination disk, and a new copy continues from there. The disk can be removed now.")
                                                           : Texts::error(code));
}
}
