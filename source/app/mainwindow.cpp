#include "mainwindow.h"

#include "copyassistant.h"
#include "diskcloser.h"
#include "logview.h"
#include "preferences.h"
#include "protocol.h"
#include "repairassistant.h"
#include "texts.h"
#include "unlockdialog.h"
#include "widgets.h"

#include <KFormat>
#include <KLocalizedString>

#include <QCheckBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QCloseEvent>
#include <QDateTime>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
enum Page { WelcomePage, SystemsPage, DiagnosisPage, CopyPage, RepairPage };
constexpr int SystemRole = Qt::UserRole;

// Rows as tall as their wrapped text needs: the default delegate cuts it with "…".
class WrappingDelegate : public QStyledItemDelegate
{
public:
    explicit WrappingDelegate(QTreeWidget *view)
        : QStyledItemDelegate(view)
        , m_view(view)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        if (index.column() == 1) {
            const int margin = 2 * (m_view->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, m_view) + 1);
            const int width = m_view->columnWidth(1) - margin;
            const QRect text = QFontMetrics(m_view->font()).boundingRect(QRect(0, 0, width, 10000), Qt::TextWordWrap, index.data().toString());
            size.setHeight(qMax(size.height(), text.height() + 2 * margin));
        }
        return size;
    }

private:
    QTreeWidget *m_view;
};

QString systemName(const QJsonObject &system)
{
    const QString name = system.value("name"_L1).toString();
    const QString version = system.value("version"_L1).toString();
    if (name.isEmpty()) {
        return system.value("unsupported"_L1).toString() == "encrypted"_L1 ? i18nc("@item a system on an encrypted disk", "Encrypted system")
                                                                              : i18nc("@item a system that could not be identified", "Unidentified system");
    }
    return version.isEmpty() ? name : i18nc("@item name and version of a system", "%1 %2", name, version);
}

QPushButton *createCopyButton(QWidget *parent)
{
    return new QPushButton(QIcon::fromTheme(u"edit-copy"_s), i18nc("@action:button", "Copy My Files…"), parent);
}

// Encrypted, and its password was not given yet.
bool isLocked(const QJsonObject &system)
{
    return system.value("unsupported"_L1).toString() == "encrypted"_L1;
}

QString systemCard(const QJsonObject &system)
{
    const QString model = system.value("diskModel"_L1).toString();
    const QString device = system.value("device"_L1).toString();
    const QString size = KFormat().formatByteSize(system.value("size"_L1).toDouble());
    QStringList lines{systemName(system)};
    lines.append(model.isEmpty() ? i18nc("@item partition, size", "%1, %2", device, size) : i18nc("@item disk model, partition, size", "%1, %2, %3", model, device, size));
    QStringList users;
    const QJsonArray array = system.value("users"_L1).toArray();
    for (const QJsonValue &user : array) {
        users.append(user.toString());
    }
    if (!users.isEmpty()) {
        lines.append(i18nc("@item list of user names", "Users: %1", QLocale().createSeparatedList(users)));
    }
    const QString reason = system.value("unsupported"_L1).toString();
    if (!reason.isEmpty()) {
        lines.append(Texts::unsupportedReason(reason));
    }
    return lines.join(u'\n');
}
}

MainWindow::MainWindow(HelperClient *client, QWidget *parent)
    : QWidget(parent)
    , m_client(client)
    , m_pages(new QStackedWidget(this))
    , m_advanced(new QCheckBox(i18nc("@option:check", "&Advanced mode"), this))
    , m_log(new LogView(this))
    , m_copy(new CopyAssistant(client, this))
    , m_repair(new RepairAssistant(client, this))
    , m_unlock(new UnlockDialog(this))
{
    m_client->setParent(this);
    setWindowTitle(i18nc("@title:window", "Repair an Installed System"));
    m_pages->addWidget(createWelcomePage());
    m_pages->addWidget(createSystemsPage());
    m_pages->addWidget(createDiagnosisPage());
    m_pages->addWidget(m_copy);
    connect(m_copy, &CopyAssistant::finished, this, [this] {
        m_pages->setCurrentIndex(m_pageBeforeCopy);
    });
    m_pages->addWidget(m_repair);
    connect(m_repair, &RepairAssistant::goBack, this, [this] {
        m_pages->setCurrentIndex(DiagnosisPage);
    });
    connect(m_repair, &RepairAssistant::finished, this, [this](const QString &message) {
        // The new examination shows the before and the after.
        const QStringList before = m_problems;
        m_offeredUnmount = false;
        record(i18nc("@title:group in the report", "Result"), {message});
        diagnose();
        m_outcome = message;
        m_problemsBefore = before;
    });
    auto *layout = new QVBoxLayout(this);
    auto *splitter = new QSplitter(Qt::Vertical, this);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(m_pages);
    splitter->addWidget(m_log);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);
    layout->addWidget(splitter, 1);
    layout->addWidget(m_advanced);
    m_log->hide();
    m_advanced->setObjectName("advanced"_L1);
    m_advanced->setToolTip(i18nc("@info:tooltip", "Shows the commands and technical names, and offers corrections that may lose something. For who knows the system."));
    connect(m_advanced, &QCheckBox::toggled, this, &MainWindow::setAdvanced);
    // Kept from the start: the mode may be chosen after something happened.
    connect(m_client, &HelperClient::logReceived, m_log, &LogView::add);
    resize(860, 640);
    // Enter starts, without the mouse: outside of a dialog, only the button with the focus answers to it.
    m_startButton->setFocus();

    connect(m_client, &HelperClient::resultReceived, this, [this](qint64 id, const QJsonObject &data) {
        if (id == m_reportRequest) {
            saveReport(data.value("text"_L1).toString());
            return;
        }
        if (id != m_request) {
            return;
        }
        const Task task = m_task;
        setBusy(false);
        if (task == Task::Scan) {
            showSystems(data);
        } else if (task == Task::Unlock) {
            showUnlocked(data);
        } else if (task == Task::Diagnosis) {
            showDiagnosis(data);
        }
    });
    connect(m_client, &HelperClient::questionReceived, this, [this](qint64 id, qint64 question, const QString &, const QJsonObject &data) {
        if (id == m_request && m_task == Task::Unlock) {
            m_unlock->disconnect(this);
            connect(m_unlock, &UnlockDialog::answered, this, [this, question](const QString &password) {
                m_client->answer(question, password);
            });
            connect(m_unlock, &QDialog::rejected, m_client, &HelperClient::cancel);
            m_unlock->ask(data);
        }
    });
    connect(m_client, &HelperClient::errorReceived, this, [this](qint64 id, const QString &code, const QString &detail, const QJsonObject &data) {
        if (id == m_reportRequest) {
            // What this window knows is still worth saving.
            saveReport(code);
            return;
        }
        if (id != m_request) {
            return;
        }
        if (!detail.isEmpty()) {
            qWarning("br-resgate: %s: %s", qUtf8Printable(code), qUtf8Printable(detail));
        }
        showError(code, data);
    });
    connect(m_client, &HelperClient::failed, this, [this](HelperClient::Failure failure) {
        if (m_reportRequest > 0) {
            saveReport({});
            return;
        }
        if (m_task == Task::None) {
            return;
        }
        showError(failure == HelperClient::Failure::NotAuthorized ? QString(Protocol::Error::NotRoot) : QString(), {});
    });
    connect(m_client, &HelperClient::progressReceived, this, [this](qint64 id, const QString &step) {
        if (id != m_request) {
            return;
        }
        if (m_task == Task::Diagnosis) {
            m_summary->setText(Texts::progress(step));
        }
    });
}

QWidget *MainWindow::createWelcomePage()
{
    auto *page = new QWidget(this);
    m_welcomeStatus = createText(page);
    m_welcomeStatus->setObjectName("welcomeStatus"_L1);
    m_startButton = new QPushButton(QIcon::fromTheme(u"system-search"_s), i18nc("@action:button", "Look for Systems"), page);
    m_startButton->setObjectName("start"_L1);
    m_startButton->setDefault(true);
    connect(m_startButton, &QPushButton::clicked, this, &MainWindow::scan);

    m_preferences = new Preferences(page);
    connect(m_preferences, &Preferences::languageChosen, this, &MainWindow::languageChosen);

    auto *icon = new QLabel(page);
    icon->setPixmap(QIcon::fromTheme(u"com.br_os.resgate"_s).pixmap(64));
    auto *heading = new QHBoxLayout;
    heading->addWidget(icon);
    heading->addWidget(createTitle(page, i18nc("@title", "Repair an Installed System")), 1);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_preferences, 1);
    buttons->addWidget(m_startButton);
    auto *layout = new QVBoxLayout(page);
    layout->addLayout(heading);
    layout->addWidget(createText(page, i18nc("@info", "This program looks for the systems installed on this computer and finds out why they do not start. Nothing on the disks is changed without your confirmation.")));
    layout->addWidget(m_welcomeStatus);
    layout->addStretch();
    if (const QString notice = Texts::reviewNotice(); !notice.isEmpty()) {
        QLabel *review = createText(page, notice);
        review->setObjectName("translationState"_L1);
        layout->addWidget(review);
    }
    layout->addLayout(buttons);
    return page;
}

QWidget *MainWindow::createSystemsPage()
{
    auto *page = new QWidget(this);
    m_systems = new QListWidget(page);
    m_systems->setObjectName("systems"_L1);
    m_systems->setAccessibleName(i18nc("@label", "Systems found"));
    m_systems->setWordWrap(true);
    m_systems->setSpacing(4);
    m_systems->setIconSize({48, 48});
    m_systemStatus = createText(page);
    m_systemStatus->setObjectName("systemStatus"_L1);
    m_scanButton = new QPushButton(QIcon::fromTheme(u"view-refresh"_s), i18nc("@action:button", "Look Again"), page);
    m_copyButton = createCopyButton(page);
    m_copyButton->setObjectName("copy"_L1);
    connect(m_copyButton, &QPushButton::clicked, this, [this] {
        const QJsonObject system = m_systems->currentItem()->data(SystemRole).toJsonObject();
        if (isLocked(system)) {
            m_offeredUnmount = false;
            unlock(system, Next::Copy);
        } else {
            startCopy(system);
        }
    });
    m_lockButton = new QPushButton(QIcon::fromTheme(u"object-locked"_s), i18nc("@action:button closes an encrypted disk", "Lock the Disk"), page);
    m_lockButton->setObjectName("lock"_L1);
    m_lockButton->hide();
    connect(m_lockButton, &QPushButton::clicked, this, [this] {
        m_task = Task::Scan;
        setBusy(true);
        m_systemStatus->setText(Texts::progress({}));
        m_request = m_client->request(u"lock"_s);
    });
    m_diagnoseButton = new QPushButton(QIcon::fromTheme(u"go-next"_s), i18nc("@action:button", "Examine"), page);
    m_diagnoseButton->setObjectName("diagnose"_L1);
    connect(m_scanButton, &QPushButton::clicked, this, &MainWindow::scan);
    connect(m_diagnoseButton, &QPushButton::clicked, this, [this] {
        m_offeredUnmount = false;
        const QJsonObject system = m_systems->currentItem()->data(SystemRole).toJsonObject();
        if (isLocked(system)) {
            unlock(system, Next::Diagnosis);
        } else {
            m_system = system;
            diagnose();
        }
    });
    connect(m_systems, &QListWidget::currentItemChanged, this, &MainWindow::updateSystemChoice);
    connect(m_systems, &QListWidget::itemActivated, this, [this] {
        m_diagnoseButton->click();
    });

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_scanButton);
    buttons->addWidget(m_lockButton);
    buttons->addStretch();
    buttons->addWidget(m_copyButton);
    buttons->addWidget(m_diagnoseButton);
    auto *layout = new QVBoxLayout(page);
    layout->addWidget(createTitle(page, i18nc("@title", "Choose the System")));
    layout->addWidget(m_systems, 1);
    layout->addWidget(m_systemStatus);
    layout->addLayout(buttons);
    return page;
}

QWidget *MainWindow::createDiagnosisPage()
{
    auto *page = new QWidget(this);
    m_diagnosisTitle = createTitle(page);
    m_summary = createText(page);
    m_summary->setObjectName("summary"_L1);
    m_progress = new QProgressBar(page);
    m_progress->setRange(0, 0);
    m_progress->setAccessibleName(i18nc("@label", "Examination in progress"));
    m_checks = new QTreeWidget(page);
    m_checks->setObjectName("checks"_L1);
    m_checks->setAccessibleName(i18nc("@label", "Results of the examination"));
    m_checks->setHeaderLabels({i18nc("@title:column what was examined", "Item"), i18nc("@title:column", "Result"), QString()});
    m_checks->header()->setStretchLastSection(false);
    m_checks->setRootIsDecorated(false);
    m_checks->setItemDelegate(new WrappingDelegate(m_checks));
    connect(m_checks->header(), &QHeaderView::sectionResized, m_checks, &QTreeWidget::doItemsLayout, Qt::QueuedConnection);
    m_checks->setWordWrap(true);
    m_checks->setSelectionMode(QAbstractItemView::SingleSelection);
    m_checks->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_checks->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_checks->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_backButton = new QPushButton(QIcon::fromTheme(u"go-previous"_s), i18nc("@action:button", "Choose Another System"), page);
    m_backButton->setObjectName("back"_L1);
    m_againButton = new QPushButton(QIcon::fromTheme(u"view-refresh"_s), i18nc("@action:button", "Examine Again"), page);
    m_againButton->setObjectName("again"_L1);
    m_copyAfterDiagnosisButton = createCopyButton(page);
    connect(m_copyAfterDiagnosisButton, &QPushButton::clicked, this, [this] {
        startCopy(m_system);
    });
    m_undoButton = new QPushButton(QIcon::fromTheme(u"edit-undo"_s), i18nc("@action:button", "Undo the Last Repair…"), page);
    m_undoButton->setObjectName("undo"_L1);
    connect(m_undoButton, &QPushButton::clicked, this, &MainWindow::askToUndo);
    m_repairButton = new QPushButton(QIcon::fromTheme(u"tools-wizard"_s), i18nc("@action:button", "Repair the Startup…"), page);
    m_repairButton->setObjectName("repair"_L1);
    connect(m_repairButton, &QPushButton::clicked, this, [this] {
        startRepair({u"R5"_s});
    });
    m_repairAllButton = new QPushButton(QIcon::fromTheme(u"tools-wizard"_s), i18nc("@action:button", "Repair Everything Recommended…"), page);
    m_repairAllButton->setObjectName("repairAll"_L1);
    connect(m_repairAllButton, &QPushButton::clicked, this, [this] {
        startRepair(m_recommended);
    });
    m_passwordButton = new QPushButton(QIcon::fromTheme(u"dialog-password"_s), i18nc("@action:button", "New Password…"), page);
    m_passwordButton->setObjectName("password-reset"_L1);
    connect(m_passwordButton, &QPushButton::clicked, this, [this] {
        startRepair({u"R6"_s});
    });
    m_reportButton = new QPushButton(QIcon::fromTheme(u"document-save"_s), i18nc("@action:button", "Save Report…"), page);
    m_reportButton->setObjectName("report"_L1);
    connect(m_reportButton, &QPushButton::clicked, this, &MainWindow::requestReport);
    m_restartButton = new QPushButton(QIcon::fromTheme(u"system-reboot"_s), i18nc("@action:button", "Restart…"), page);
    m_restartButton->setObjectName("restart"_L1);
    connect(m_restartButton, &QPushButton::clicked, this, &MainWindow::askToRestart);
    m_cancelButton = new QPushButton(QIcon::fromTheme(u"dialog-cancel"_s), i18nc("@action:button", "Cancel"), page);
    m_cancelButton->setObjectName("cancel"_L1);
    connect(m_backButton, &QPushButton::clicked, this, [this] {
        m_pages->setCurrentIndex(SystemsPage);
    });
    connect(m_againButton, &QPushButton::clicked, this, [this] {
        m_offeredUnmount = false;
        diagnose();
    });
    connect(m_cancelButton, &QPushButton::clicked, this, [this] {
        m_cancelButton->setEnabled(false);
        m_client->cancel();
    });

    // Two rows: in some languages the texts do not fit in one.
    auto *actions = new QHBoxLayout;
    actions->addWidget(m_copyAfterDiagnosisButton);
    actions->addWidget(m_passwordButton);
    actions->addStretch();
    actions->addWidget(m_undoButton);
    actions->addWidget(m_repairButton);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_backButton);
    buttons->addStretch();
    buttons->addWidget(m_cancelButton);
    buttons->addWidget(m_restartButton);
    buttons->addWidget(m_againButton);
    buttons->addWidget(m_repairAllButton);
    auto *heading = new QHBoxLayout;
    heading->addWidget(m_diagnosisTitle, 1);
    heading->addWidget(m_reportButton, 0, Qt::AlignTop);
    auto *layout = new QVBoxLayout(page);
    layout->addLayout(heading);
    layout->addWidget(m_summary);
    layout->addWidget(m_progress);
    layout->addWidget(m_checks, 1);
    layout->addLayout(actions);
    layout->addLayout(buttons);
    return page;
}

void MainWindow::setBusy(bool busy)
{
    if (!busy) {
        m_task = Task::None;
    }
    m_startButton->setEnabled(!busy);
    m_preferences->setEnabled(!busy);
    m_scanButton->setEnabled(!busy);
    m_systems->setEnabled(!busy);
    m_backButton->setEnabled(!busy);
    m_againButton->setVisible(!busy);
    m_copyAfterDiagnosisButton->setVisible(!busy);
    // showDiagnosis() shows them, if they apply.
    m_repairButton->hide();
    m_repairAllButton->hide();
    m_undoButton->hide();
    m_passwordButton->hide();
    m_restartButton->hide();
    m_reportButton->setVisible(!busy);
    m_cancelButton->setVisible(busy);
    m_cancelButton->setEnabled(busy);
    m_progress->setVisible(busy);
    updateSystemChoice();
}

void MainWindow::scan()
{
    m_task = Task::Scan;
    setBusy(true);
    m_welcomeStatus->setText(Texts::progress({}));
    m_systemStatus->setText(Texts::progress({}));
    m_request = m_client->request(u"scan"_s);
}

void MainWindow::showSystems(const QJsonObject &data)
{
    m_systems->clear();
    int supported = 0;
    QListWidgetItem *lastSupported = nullptr;
    // Of the encrypted partitions, the largest one is probably the system.
    QListWidgetItem *largestLocked = nullptr;
    double largestSize = 0;
    const QJsonArray systems = data.value("systems"_L1).toArray();
    for (const QJsonValue &value : systems) {
        const QJsonObject system = value.toObject();
        const QString reason = system.value("unsupported"_L1).toString();
        auto *item = new QListWidgetItem(QIcon::fromTheme(reason == "encrypted"_L1 ? u"object-locked"_s : u"drive-harddisk"_s), systemCard(system), m_systems);
        item->setData(SystemRole, system);
        if (reason.isEmpty()) {
            ++supported;
            lastSupported = item;
        } else if (const double size = system.value("size"_L1).toDouble(); isLocked(system) && size > largestSize) {
            largestLocked = item;
            largestSize = size;
        }
    }
    m_welcomeStatus->clear();
    m_systemStatus->setText(systems.isEmpty() ? i18nc("@info", "No installed system was found on the disks of this computer.")
                                              : i18ncp("@info", "%1 system found.", "%1 systems found.", systems.size()));
    if (supported == 1) {
        m_systems->setCurrentItem(lastSupported);
    } else if (supported == 0 && largestLocked) {
        m_systems->setCurrentItem(largestLocked);
    }
    m_pages->setCurrentIndex(SystemsPage);
    m_systems->setFocus();
    updateSystemChoice();
}

void MainWindow::updateSystemChoice()
{
    const QListWidgetItem *item = m_systems->currentItem();
    const QString reason = item ? item->data(SystemRole).toJsonObject().value("unsupported"_L1).toString() : QString();
    const bool ready = m_task == Task::None && item;
    m_diagnoseButton->setEnabled(ready && (reason.isEmpty() || reason == "encrypted"_L1));
    m_lockButton->setVisible(item && item->data(SystemRole).toJsonObject().value("unlocked"_L1).toBool());
    m_lockButton->setEnabled(ready);
    // The files can also be copied from systems that cannot be repaired, if the disk can be read.
    m_copyButton->setEnabled(ready && reason != "lvm"_L1 && reason != "raid"_L1);
}

void MainWindow::unlock(const QJsonObject &system, Next next)
{
    m_task = Task::Unlock;
    m_next = next;
    m_system = system;
    setBusy(true);
    m_systemStatus->setText(Texts::progress(u"unlock"_s));
    m_request = m_client->request(u"unlock"_s, {{u"device"_s, system.value("device"_L1)}, {u"uuid"_s, system.value("uuid"_L1)}});
}

void MainWindow::showUnlocked(const QJsonObject &data)
{
    m_unlock->disconnect(this);
    m_unlock->hide();
    showSystems(data);
    const QString opened = data.value("opened"_L1).toString();
    for (int row = 0; row < m_systems->count(); ++row) {
        const QJsonObject system = m_systems->item(row)->data(SystemRole).toJsonObject();
        if (!opened.isEmpty() && system.value("device"_L1).toString() == opened) {
            m_systems->setCurrentRow(row);
            if (m_next == Next::Copy) {
                startCopy(system);
            } else if (system.value("unsupported"_L1).toString().isEmpty()) {
                m_system = system;
                diagnose();
            }
            return;
        }
    }
    m_systemStatus->setText(i18nc("@info", "The disk was opened, but there is no system in it."));
}

void MainWindow::diagnose()
{
    m_task = Task::Diagnosis;
    setBusy(true);
    m_checks->clear();
    m_diagnosis = {};
    m_outcome.clear();
    m_problemsBefore.clear();
    m_problems.clear();
    m_diagnosisTitle->setText(systemName(m_system));
    m_summary->setText(Texts::progress({}));
    m_pages->setCurrentIndex(DiagnosisPage);
    m_request = m_client->request(u"diagnose"_s, {{u"device"_s, m_system.value("device"_L1)}, {u"uuid"_s, m_system.value("uuid"_L1)}});
}

void MainWindow::showDiagnosis(const QJsonObject &data)
{
    m_diagnosis = data;
    updateDiagnosis();
    QStringList lines;
    for (int row = 0; row < m_checks->topLevelItemCount(); ++row) {
        const QTreeWidgetItem *item = m_checks->topLevelItem(row);
        lines.append(item->text(0) + ": "_L1 + item->text(1).section(u'\n', 0, 1).replace(u'\n', ". "_L1));
    }
    record(i18nc("@title:group in the report: name of a system", "Examination of %1", systemName(m_system)), lines);
}

void MainWindow::updateDiagnosis()
{
    const QJsonObject &data = m_diagnosis;
    m_checks->clear();
    m_problems.clear();
    QList<QJsonObject> checks;
    const QJsonArray array = data.value("checks"_L1).toArray();
    for (const QJsonValue &value : array) {
        checks.append(value.toObject());
    }
    // Problems first, in the order of repair; then what could not be checked.
    const auto rank = [](const QJsonObject &check) {
        const QString status = check.value("status"_L1).toString();
        return (status == "problem"_L1 ? 0 : status == "ok"_L1 ? 200 : 100) + Texts::repairOrder(check.value("id"_L1).toString());
    };
    std::sort(checks.begin(), checks.end(), [&rank](const QJsonObject &left, const QJsonObject &right) {
        return rank(left) < rank(right);
    });

    int problems = 0;
    int unknown = 0;
    for (const QJsonObject &check : std::as_const(checks)) {
        const QString status = check.value("status"_L1).toString();
        const QString id = check.value("id"_L1).toString();
        if (status == "problem"_L1) {
            ++problems;
            m_problems.append(id);
        }
        const bool repaired = status == "ok"_L1 && m_problemsBefore.contains(id);
        unknown += status == "unknown"_L1;
        const Texts::CheckText text = Texts::check(check);
        auto *item = new QTreeWidgetItem(m_checks);
        item->setIcon(0, QIcon::fromTheme(status == "ok"_L1 ? u"dialog-ok-apply"_s : status == "problem"_L1 ? u"dialog-warning"_s : u"dialog-question"_s));
        item->setText(0, text.title);
        // Two separate sentences, one per line; the state is never only an icon.
        item->setText(1, (repaired ? i18nc("@item state of an item that had a problem before the repair", "Repaired") : Texts::status(status)) + u'\n' + text.explanation);
        QString repair = data.value("repairsBlocked"_L1).toBool() ? QString() : check.value("repair"_L1).toString();
        if (m_advanced->isChecked()) {
            const QJsonObject details = check.value("data"_L1).toObject();
            item->setText(1, item->text(1) + u'\n' + id + ": "_L1 + check.value("code"_L1).toString() + (details.isEmpty() ? QString() : u' ' + QString::fromUtf8(QJsonDocument(details).toJson(QJsonDocument::Compact))));
            repair = repair.isEmpty() ? check.value("advancedRepair"_L1).toString() : repair;
        }
        if (!repair.isEmpty()) {
            // In a cell of its own, the button would be as tall as the text next to it.
            auto *cell = new QWidget(m_checks);
            auto *button = new QPushButton(i18nc("@action:button", "Repair…"), cell);
            auto *layout = new QHBoxLayout(cell);
            layout->setContentsMargins(4, 0, 4, 0);
            layout->addWidget(button, 0, Qt::AlignVCenter);
            button->setObjectName("repair-"_L1 + id);
            button->setAccessibleName(i18nc("@action:button %1 is an item with a problem", "Repair: %1", text.title));
            connect(button, &QPushButton::clicked, this, [this, repair] {
                startRepair({repair});
            });
            m_checks->setItemWidget(item, 2, cell);
        }
    }

    QStringList summary;
    if (!m_outcome.isEmpty()) {
        summary.append(m_outcome);
    }
    if (problems > 0) {
        summary.append(i18ncp("@info", "%1 problem was found.", "%1 problems were found.", problems));
        if (data.value("repairsBlocked"_L1).toBool()) {
            summary.append(i18nc("@info", "No repair is possible while the system is hibernated."));
        }
    } else {
        summary.append(i18nc("@info", "No problem was found."));
    }
    if (unknown > 0) {
        summary.append(i18ncp("@info", "%1 item could not be checked.", "%1 items could not be checked.", unknown));
    }
    if (m_outcome.isEmpty()) {
        summary.append(i18nc("@info", "Nothing on the disk was changed."));
    }
    m_summary->setText(summary.join(u'\n'));
    m_undo = data.value("undo"_L1).toObject();
    const bool blocked = data.value("repairsBlocked"_L1).toBool();
    // The one of the startup is offered even without a problem: not every damage to it can be seen.
    m_recommended.clear();
    const QJsonArray recommended = data.value("recommended"_L1).toArray();
    for (const QJsonValue &repair : recommended) {
        m_recommended.append(repair.toString());
    }
    // With a problem in the startup, its own button is in the list.
    m_repairButton->setVisible(!blocked && !m_recommended.contains("R5"_L1));
    m_repairAllButton->setVisible(!m_recommended.isEmpty());
    m_repairAllButton->setDefault(true);
    m_undoButton->setVisible(!blocked && !m_undo.isEmpty());
    m_passwordButton->setVisible(!blocked);
    // After a repair: the only way to know is to start the system.
    m_restartButton->setVisible(!m_outcome.isEmpty());
    m_checks->setFocus();
}

void MainWindow::setAdvanced(bool advanced)
{
    m_log->setVisible(advanced);
    m_log->setMinimumHeight(fontMetrics().height() * 8);
    m_repair->setAdvanced(advanced);
    if (!m_diagnosis.isEmpty()) {
        updateDiagnosis();
    }
}

void MainWindow::askToRestart()
{
    QMessageBox *question = createMessage(QMessageBox::Question,
                                          i18nc("@title:window", "Restart the Computer"),
                                          Texts::careful(ki18nc("@info", "To start the installed system, remove the USB drive when the screen goes dark. What is open in this session is lost. Restart now?")),
                                          i18nc("@action:button", "Cancel"),
                                          this);
    question->setObjectName("restartQuestion"_L1);
    question->setAttribute(Qt::WA_DeleteOnClose);
    const QPushButton *restart = question->addButton(i18nc("@action:button", "Restart"), QMessageBox::AcceptRole);
    connect(question, &QMessageBox::finished, this, [question, restart] {
        if (question->clickedButton() == restart) {
            QDBusMessage call = QDBusMessage::createMethodCall(u"org.freedesktop.login1"_s, u"/org/freedesktop/login1"_s, u"org.freedesktop.login1.Manager"_s, u"Reboot"_s);
            call.setArguments({true});
            QDBusConnection::systemBus().asyncCall(call);
        }
    });
    question->open();
}

void MainWindow::record(const QString &title, const QStringList &lines)
{
    m_history.append(QLocale().toString(QDateTime::currentDateTime(), QLocale::ShortFormat) + u' ' + title + u'\n' + lines.join(u'\n') + u'\n');
}

void MainWindow::requestReport()
{
    m_reportButton->setEnabled(false);
    m_reportRequest = m_client->request(u"report"_s);
}

void MainWindow::saveReport(const QString &technical)
{
    m_reportRequest = 0;
    m_reportButton->setEnabled(true);
    const QString text = i18nc("@title of the report", "Br Resgate, report") + u"\n\n"_s + m_history.join(u'\n') + u"\n----------------------------------------\n"_s + technical;
    auto *dialog = new QFileDialog(this, i18nc("@title:window", "Save the Report"), QStandardPaths::writableLocation(QStandardPaths::DesktopLocation));
    dialog->setObjectName("reportDialog"_L1);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setMimeTypeFilters({u"text/plain"_s});
    dialog->setDefaultSuffix(u"txt"_s);
    dialog->selectFile("br-resgate-"_L1 + QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmm"_s) + ".txt"_L1);
    connect(dialog, &QFileDialog::fileSelected, this, [this, text](const QString &path) {
        QSaveFile file(path);
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(text.toUtf8()) >= 0 && file.commit();
        // The live session is in memory, except for the disks that were opened in it.
        const QByteArray filesystem = QStorageInfo(QFileInfo(path).path()).fileSystemType();
        const bool lost = filesystem == "overlay" || filesystem == "tmpfs" || filesystem == "aufs";
        if (!saved || lost) {
            QMessageBox *box = createMessage(saved ? QMessageBox::Information : QMessageBox::Warning,
                                             i18nc("@title:window", "Save the Report"),
                                             saved ? Texts::careful(ki18nc("@info", "The report was saved, but this folder is lost when the computer is switched off. Save it also to another disk."))
                                                   : i18nc("@info", "The report could not be saved there. Choose another place."),
                                             i18nc("@action:button closes a message", "Close"),
                                             this);
            box->setObjectName("reportMessage"_L1);
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->open();
        }
    });
    dialog->open();
}

void MainWindow::startRepair(const QStringList &repairs)
{
    m_pages->setCurrentIndex(RepairPage);
    m_repair->start(m_system, repairs);
}

void MainWindow::askToUndo()
{
    const QString date = QLocale().toString(QDateTime::fromString(m_undo.value("date"_L1).toString(), Qt::ISODate).toLocalTime(), QLocale::ShortFormat);
    const bool accepted = confirm(this,
                                  i18nc("@title:window", "Undo the Last Repair"),
                                  m_undo.value("repair"_L1).toString() == "R8"_L1
                                      ? i18nc("@info %1 is a date and time", "Put the settings of the encrypted disk back as they were before the repair of %1? The problems that the repair solved will come back. The password does not change.", date)
                                      : m_undo.value("repair"_L1).toString() == "R3"_L1
                                      ? i18nc("@info %1 is a date and time", "Put the list of disks back as it was before the repair of %1? The problems that the repair solved will come back.", date)
                                      : i18nc("@info %1 is a date and time", "Put the startup files back as they were before the repair of %1? The problems that the repair solved will come back.", date),
                                  i18nc("@action:button", "Undo the Repair"),
                                  // Not "Cancel": in many languages, it is the same word as "undo".
                                  i18nc("@action:button", "Keep the Repair"));
    if (accepted) {
        m_pages->setCurrentIndex(RepairPage);
        m_repair->undo(m_system, m_undo.value("name"_L1).toString());
    }
}

void MainWindow::startCopy(const QJsonObject &system)
{
    m_pageBeforeCopy = m_pages->currentIndex();
    m_pages->setCurrentIndex(CopyPage);
    m_copy->start(system, systemName(system));
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_repair->isWriting()) {
        // It would go to the end anyway, but nobody would see how it ended.
        inform(this, i18nc("@title:window", "Repair in Progress"), i18nc("@info", "The system is being repaired. Wait until it ends to close the program."));
        event->ignore();
        return;
    }
    if (m_copy->isCopying()) {
        const bool stop = confirm(this,
                                  i18nc("@title:window", "Stop the Copy"),
                                  i18nc("@info", "Your files are still being copied. Stop now? The copy can be continued later from where it stopped."),
                                  i18nc("@action:button", "Stop the Copy"),
                                  i18nc("@action:button", "Keep Copying"));
        if (!stop) {
            event->ignore();
            return;
        }
    }
    QWidget::closeEvent(event);
}

void MainWindow::showError(const QString &code, const QJsonObject &data)
{
    const Task task = m_task;
    setBusy(false);
    m_unlock->disconnect(this);
    m_unlock->hide();
    if (code == Protocol::Error::Mounted && !m_offeredUnmount) {
        QStringList devices;
        const QJsonArray array = data.value("devices"_L1).toArray();
        for (const QJsonValue &device : array) {
            devices.append(device.toString());
        }
        QStringList encrypted;
        const QJsonArray encryptedArray = data.value("encrypted"_L1).toArray();
        for (const QJsonValue &device : encryptedArray) {
            encrypted.append(device.toString());
        }
        m_offeredUnmount = true;
        QLabel *status = task == Task::Unlock ? m_systemStatus : m_summary;
        status->setText(Texts::error(code));
        offerToCloseDisks(this, devices, [this, task, status](bool closed) {
            if (!closed) {
                status->setText(Texts::error(Protocol::Error::Mounted));
            } else if (task == Task::Unlock) {
                unlock(m_system, m_next);
            } else {
                diagnose();
            }
        }, encrypted);
        return;
    }
    const QString text = task == Task::Unlock && code == Protocol::Error::Cancelled ? i18nc("@info", "The disk stays locked.") : Texts::error(code);
    if (task == Task::Diagnosis) {
        m_summary->setText(text);
    } else {
        m_welcomeStatus->setText(text);
        m_systemStatus->setText(text);
    }
}
}
