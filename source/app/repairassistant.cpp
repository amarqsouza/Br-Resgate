#include "repairassistant.h"

#include "diskcloser.h"
#include "protocol.h"
#include "sleepinhibitor.h"
#include "stepview.h"
#include "texts.h"
#include "widgets.h"

#include <KFormat>
#include <KLocalizedString>

#include <QCheckBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QMessageBox>
#include <QPixmap>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Resgate
{
RepairAssistant::RepairAssistant(HelperClient *client, QWidget *parent)
    : QWidget(parent)
    , m_client(client)
    , m_inhibitor(new SleepInhibitor(this))
    , m_title(createTitle(this))
    , m_text(createText(this))
    , m_progress(new QProgressBar(this))
    , m_scroll(new QScrollArea(this))
    , m_states(new QTreeWidget(this))
    , m_warning(createText(this))
    , m_accept(new CheckBox(i18nc("@option:check", "I understand the risk and want to continue"), this))
    , m_back(new QPushButton(QIcon::fromTheme(u"go-previous"_s), i18nc("@action:button", "Back"), this))
    , m_stop(new QPushButton(QIcon::fromTheme(u"process-stop"_s), i18nc("@action:button", "Stop After This Repair"), this))
    , m_repair(new QPushButton(QIcon::fromTheme(u"tools-wizard"_s), i18nc("@action:button", "Repair"), this))
{
    m_text->setObjectName("repairText"_L1);
    m_warning->setObjectName("repairWarning"_L1);
    m_accept->setObjectName("repairAccept"_L1);
    m_back->setObjectName("repairBack"_L1);
    m_stop->setObjectName("repairStop"_L1);
    m_repair->setObjectName("repairExecute"_L1);
    m_states->setObjectName("repairStates"_L1);
    m_progress->setRange(0, 0);
    m_progress->setAccessibleName(i18nc("@label", "Repair in progress"));

    auto *plan = new QWidget(m_scroll);
    m_steps = new QVBoxLayout(plan);
    m_steps->setContentsMargins(0, 0, 0, 0);
    m_scroll->setObjectName("repairPlan"_L1);
    m_scroll->setAccessibleName(i18nc("@label", "What will be done"));
    m_scroll->setWidget(plan);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_states->setAccessibleName(i18nc("@label", "Repairs and how each one is"));
    m_states->setHeaderLabels({i18nc("@title:column", "Repair"), i18nc("@title:column how a repair is", "State")});
    m_states->setRootIsDecorated(false);
    m_states->setSelectionMode(QAbstractItemView::NoSelection);
    m_states->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);

    connect(m_back, &QPushButton::clicked, this, &RepairAssistant::goBack);
    connect(m_accept, &QCheckBox::toggled, this, &RepairAssistant::updateExecute);
    connect(m_repair, &QPushButton::clicked, this, &RepairAssistant::execute);
    connect(m_stop, &QPushButton::clicked, this, [this] {
        // The one in progress goes to its end: stopping in the middle would be worse.
        m_stop->setEnabled(false);
        m_stop->setText(i18nc("@action:button already pressed", "Stopping After This Repair"));
        m_client->cancel();
    });

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_back);
    buttons->addStretch();
    buttons->addWidget(m_stop);
    buttons->addWidget(m_repair);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_title);
    layout->addWidget(m_text);
    layout->addWidget(m_progress);
    layout->addWidget(m_scroll, 1);
    layout->addWidget(m_states, 1);
    layout->addWidget(m_warning);
    layout->addWidget(m_accept);
    layout->addLayout(buttons);

    connect(m_client, &HelperClient::resultReceived, this, [this](qint64 id, const QJsonObject &data) {
        if (id != m_request) {
            return;
        }
        const Task task = m_task;
        setTask(Task::None);
        if (task == Task::Plan) {
            showPlan(data);
        } else if (task == Task::Repair) {
            showResult(data);
        } else {
            QStringList message{i18nc("@info", "The repair was undone.")};
            if (data.value("entryFailed"_L1).toBool()) {
                message.append(Texts::entryFailed());
            }
            Q_EMIT finished(message.join(u'\n'));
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
    connect(m_client, &HelperClient::failed, this, [this](HelperClient::Failure) {
        if (m_task != Task::None) {
            showError(isWriting() ? QString(Protocol::Error::RepairIncomplete) : QString(), {});
        }
    });
    connect(m_client, &HelperClient::progressReceived, this, [this](qint64 id, const QString &step, const QJsonObject &data) {
        if (id == m_request) {
            showProgress(step, data);
        }
    });
    connect(m_client, &HelperClient::questionReceived, this, [this](qint64 id, qint64 question, const QString &code, const QJsonObject &data) {
        if (id == m_request) {
            showQuestion(question, code, data);
        }
    });
}

void RepairAssistant::setTask(Task task)
{
    m_task = task;
    const bool busy = task != Task::None;
    m_progress->setVisible(busy);
    m_back->setVisible(!isWriting());
    m_back->setEnabled(!busy);
    m_repair->setVisible(!isWriting());
    m_repair->setEnabled(false);
    m_scroll->setVisible(!isWriting());
    m_scroll->setEnabled(!busy);
    m_states->setVisible(task == Task::Repair);
    // There is no "Cancel" while the disk is changed. With more than one repair, it can
    // stop between them.
    m_stop->setVisible(task == Task::Repair && m_states->topLevelItemCount() > 1);
    m_stop->setEnabled(true);
    m_stop->setText(i18nc("@action:button", "Stop After This Repair"));
    if (isWriting()) {
        m_accept->hide();
        m_warning->setText(Texts::careful(ki18nc("@info", "Do not turn off the computer or remove the USB drive.")));
        m_warning->show();
        m_inhibitor->start(i18nc("@info why the computer cannot be switched off", "Repairing the installed system"));
    } else {
        m_inhibitor->stop();
    }
}

void RepairAssistant::setAdvanced(bool advanced)
{
    m_advanced = advanced;
    if (!advanced && m_task == Task::None && isVisible() && m_repairs.contains("R0"_L1)) {
        // The simple mode does not have it.
        Q_EMIT goBack();
        return;
    }
    if (m_task == Task::None && isVisible()) {
        requestPlan();
    }
}

void RepairAssistant::updateExecute()
{
    m_repair->setEnabled(m_task == Task::None && !m_plan.isEmpty() && (m_accept->isHidden() || m_accept->isChecked())
                         && std::all_of(m_views.cbegin(), m_views.cend(), [](const StepView *view) {
                                return view->isComplete();
                            }));
}

void RepairAssistant::clearPlan()
{
    m_views.clear();
    while (QLayoutItem *item = m_steps->takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

void RepairAssistant::start(const QJsonObject &system, const QStringList &repairs)
{
    m_system = system;
    m_repairs = repairs;
    m_offeredToClose = false;
    clearPlan();
    m_warning->hide();
    m_accept->hide();
    requestPlan();
}

void RepairAssistant::undo(const QJsonObject &system, const QString &backup)
{
    m_system = system;
    m_plan.clear();
    setTask(Task::Undo);
    m_title->setText(i18nc("@title", "Undoing the Repair"));
    m_text->setText(Texts::progress({}));
    m_text->show();
    m_request = m_client->request(u"undo"_s, {{u"device"_s, system.value("device"_L1)}, {u"uuid"_s, system.value("uuid"_L1)}, {u"backup"_s, backup}});
}

void RepairAssistant::requestPlan()
{
    setTask(Task::Plan);
    m_title->setText(i18nc("@title", "What Will Be Done"));
    m_text->setText(Texts::progress({}));
    m_text->show();
    QJsonObject data{{u"repairs"_s, QJsonArray::fromStringList(m_repairs)}, {u"device"_s, m_system.value("device"_L1)}, {u"uuid"_s, m_system.value("uuid"_L1)}};
    if (m_advanced) {
        data.insert(u"advanced"_s, true);
    }
    for (const StepView *view : std::as_const(m_views)) {
        view->addChoices(data);
    }
    if (!m_advanced) {
        // Chosen before leaving the advanced mode.
        data.remove(u"force"_s);
    }
    m_request = m_client->request(u"plan"_s, data);
}

void RepairAssistant::showPlan(const QJsonObject &data)
{
    m_plan = data.value("plan"_L1).toString();
    clearPlan();
    m_states->clear();
    const QJsonArray steps = data.value("steps"_L1).toArray();
    m_planned = steps;
    const QJsonArray refused = data.value("refused"_L1).toArray();
    const auto addView = [this](const QJsonObject &step, int number) {
        auto *view = new StepView(step, number, m_advanced, m_scroll->widget());
        // Later: the signal comes from inside a widget that the new plan deletes.
        connect(view, &StepView::changed, this, &RepairAssistant::requestPlan, Qt::QueuedConnection);
        connect(view, &StepView::completed, this, &RepairAssistant::updateExecute);
        m_steps->addWidget(view);
        m_views.append(view);
    };
    for (qsizetype index = 0; index < steps.size(); ++index) {
        const QJsonObject step = steps.at(index).toObject();
        addView(step, int(index) + 1);
        auto *item = new QTreeWidgetItem(m_states, {Texts::repair(step)});
        item->setData(0, Qt::UserRole, step.value("repair"_L1).toString());
    }
    bool titled = steps.isEmpty();
    for (const QJsonValue &value : refused) {
        const QJsonObject step = value.toObject();
        if (step.value("blockers"_L1).toArray().contains(u"nothingToDo"_s)) {
            continue;
        }
        if (!titled) {
            m_steps->addWidget(createTitle(m_scroll->widget(), i18nc("@title", "What Cannot Be Repaired Now")));
            titled = true;
        }
        addView(step, 0);
    }
    m_steps->addStretch();
    // Only waiting for the person to choose something below.
    const bool waiting = !refused.isEmpty() && std::all_of(refused.begin(), refused.end(), [](const QJsonValue &step) {
        const QJsonArray blockers = step.toObject().value("blockers"_L1).toArray();
        return std::all_of(blockers.begin(), blockers.end(), [](const QJsonValue &blocker) {
            return blocker.toString().startsWith("choose"_L1) || blocker == "nothingToDo"_L1;
        });
    });
    m_title->setText(!steps.isEmpty() ? i18nc("@title", "What Will Be Done") : waiting ? i18nc("@title", "A Choice Is Missing") : i18nc("@title", "Not Possible Now"));
    // Correcting a disk writes to whatever is on it, personal files included.
    const bool untouched = std::none_of(steps.begin(), steps.end(), [](const QJsonValue &step) {
        return step.toObject().value("repair"_L1).toString() == "R1"_L1;
    });
    m_text->setText(m_views.isEmpty() ? i18nc("@info", "There is nothing to repair.") : i18nc("@info", "Your personal files are not touched."));
    m_text->setVisible(m_views.isEmpty() || (!steps.isEmpty() && untouched));

    QStringList warnings;
    const QJsonArray warningArray = data.value("warnings"_L1).toArray();
    for (const QJsonValue &warning : warningArray) {
        warnings.append(Texts::repairWarning(warning.toString()));
    }
    // Extra confirmation only for real risks (specs.md, seção 5.3).
    const bool risky = !warnings.isEmpty() && !steps.isEmpty();
    m_warning->setText(warnings.join(u'\n'));
    m_warning->setVisible(risky);
    const QSignalBlocker blocker(m_accept);
    m_accept->setChecked(false);
    m_accept->setVisible(risky);
    m_repair->setText(m_repairs == QStringList{u"R6"_s} ? i18nc("@action:button", "Set the Password") : i18nc("@action:button", "Repair"));
    updateExecute();
}

void RepairAssistant::execute()
{
    for (int row = 0; row < m_states->topLevelItemCount(); ++row) {
        setState(row, {}, i18nc("@item state of a repair", "Waiting"));
    }
    setTask(Task::Repair);
    m_title->setText(i18nc("@title", "Repairing"));
    m_text->setText(Texts::progress({}));
    m_text->show();
    m_request = m_client->request(u"execute"_s, {{u"plan"_s, m_plan}});
}

void RepairAssistant::setState(int row, const QString &icon, const QString &state)
{
    if (QTreeWidgetItem *item = m_states->topLevelItem(row)) {
        // The state is never only an icon. An empty one keeps the names aligned.
        QPixmap empty(m_states->iconSize().isValid() ? m_states->iconSize() : QSize(16, 16));
        empty.fill(Qt::transparent);
        item->setIcon(0, icon.isEmpty() ? QIcon(empty) : QIcon::fromTheme(icon));
        item->setText(1, state);
    }
}

void RepairAssistant::showProgress(const QString &step, const QJsonObject &data)
{
    const int row = data.value("index"_L1).toInt();
    if (step == "repair"_L1) {
        setState(row, u"go-next"_s, i18nc("@item state of a repair", "In progress"));
        // There is nothing after the last one to stop before.
        m_stop->setVisible(row + 1 < m_states->topLevelItemCount());
    } else if (step == "repaired"_L1) {
        const bool ok = data.value("ok"_L1).toBool();
        setState(row, ok ? u"dialog-ok-apply"_s : u"dialog-warning"_s, ok ? i18nc("@item state of a repair", "Done") : i18nc("@item state of a repair", "Not completed"));
    } else {
        m_text->setText(Texts::progress(step, data));
    }
}

void RepairAssistant::showQuestion(qint64 question, const QString &code, const QJsonObject &data)
{
    delete m_question;
    if (code == "newPassword"_L1) {
        // Already typed: only now does it leave the page, and nothing keeps it.
        QString password;
        for (StepView *view : std::as_const(m_views)) {
            password += view->takePassword();
        }
        m_client->answer(question, password);
        password.fill(QChar::Null);
        return;
    }
    if (code == "convertKey"_L1) {
        m_question = new QMessageBox(QMessageBox::Warning, i18nc("@title:window", "Protection of the Password"),
                                     Texts::careful(ki18nc("@info", "The startup menu of this system only opens the disk if the password has an older kind of protection. With it, someone who has the disk discovers a short or common password more easily. A long password is still safe. Change the protection?")),
                                     QMessageBox::NoButton, this);
        m_question->setObjectName("repairQuestion"_L1);
        m_question->setAttribute(Qt::WA_DeleteOnClose);
        QPushButton *keep = m_question->addButton(i18nc("@action:button", "Do Not Change"), QMessageBox::RejectRole);
        const QPushButton *change = m_question->addButton(i18nc("@action:button", "Change and Continue"), QMessageBox::AcceptRole);
        m_question->setEscapeButton(keep);
        m_question->setDefaultButton(keep);
        connect(m_question, &QMessageBox::finished, this, [this, question, change, box = m_question.data()] {
            m_client->answer(question, box->clickedButton() == change ? u"convert"_s : u"stop"_s);
        });
        m_question->open();
        return;
    }
    const bool network = code == "network"_L1;
    QStringList packages;
    const QJsonArray array = data.value("packages"_L1).toArray();
    for (const QJsonValue &package : array) {
        packages.append(package.toString());
    }
    QStringList needed;
    const QJsonArray protectedArray = data.value("protected"_L1).toArray();
    for (const QJsonValue &package : protectedArray) {
        needed.append(package.toString());
    }
    const int count = data.value("count"_L1).toInt();
    const QString text = !network ? Texts::careful(ki18ncp("@info", "To finish the update, this program has to be removed. Remove it?", "To finish the update, %1 programs have to be removed. Remove them?"), packages.size())
        : count > 0               ? i18ncp("@info %2 is a size", "To finish the update, %1 file (%2) has to be downloaded, and there is no connection to the Internet.", "To finish the update, %1 files (%2) have to be downloaded, and there is no connection to the Internet.", count, KFormat().formatByteSize(data.value("bytes"_L1).toDouble()))
                                  : i18nc("@info", "To finish the update, the list of available programs is needed, and there is no connection to the Internet.");
    m_question = new QMessageBox(network ? QMessageBox::Information : QMessageBox::Warning, network ? i18nc("@title:window", "Internet Connection") : i18nc("@title:window", "Remove Programs"), text, QMessageBox::NoButton, this);
    m_question->setObjectName("repairQuestion"_L1);
    m_question->setAttribute(Qt::WA_DeleteOnClose);
    m_question->setTextFormat(Qt::PlainText);
    if (!packages.isEmpty()) {
        // Only in the advanced mode: in the simple one the helper refuses by itself.
        m_question->setInformativeText(needed.isEmpty() ? packages.join(u", "_s)
                                                        : packages.join(u", "_s) + u"\n\n"_s + Texts::careful(ki18nc("@info", "Without these, the system may not start or may lose its graphical environment: %1.").subs(needed.join(u", "_s))));
    }
    QPushButton *stop = m_question->addButton(network ? i18nc("@action:button", "Do Not Finish the Update") : i18nc("@action:button", "Do Not Remove"), QMessageBox::RejectRole);
    const QPushButton *accept = m_question->addButton(network ? i18nc("@action:button", "Try Again") : i18nc("@action:button", "Remove and Continue"), QMessageBox::AcceptRole);
    m_question->setEscapeButton(stop);
    m_question->setDefaultButton(stop);
    if (network) {
        QPushButton *settings = m_question->addButton(i18nc("@action:button", "Network Settings…"), QMessageBox::ActionRole);
        // It does not answer: the question stays open while the person connects.
        settings->disconnect();
        connect(settings, &QPushButton::clicked, this, [] {
            QProcess::startDetached(u"/usr/bin/kcmshell6"_s, {u"kcm_networkmanagement"_s});
        });
    }
    // Closing the window in any other way is a refusal.
    connect(m_question, &QMessageBox::finished, this, [this, question, accept, network, box = m_question.data()] {
        m_client->answer(question, box->clickedButton() == accept ? (network ? u"retry"_s : u"remove"_s) : u"stop"_s);
    });
    m_question->open();
}

void RepairAssistant::showResult(const QJsonObject &data)
{
    QStringList lines;
    const QJsonArray steps = data.value("steps"_L1).toArray();
    for (qsizetype index = 0; index < steps.size(); ++index) {
        // With what the plan said about it, which gives it the same name.
        QJsonObject step = m_planned.at(index).toObject();
        const QJsonObject result = steps.at(index).toObject();
        for (auto field = result.begin(); field != result.end(); ++field) {
            step.insert(field.key(), field.value());
        }
        const QString detail = step.value("detail"_L1).toString();
        if (!detail.isEmpty()) {
            qWarning("br-resgate: %s: %s: %s", qUtf8Printable(step.value("repair"_L1).toString()), qUtf8Printable(step.value("code"_L1).toString()), qUtf8Printable(detail));
        }
        lines.append(Texts::repairResult(step));
    }
    Q_EMIT finished(lines.join(u'\n'));
}

void RepairAssistant::showError(const QString &code, const QJsonObject &data)
{
    const Task task = m_task;
    setTask(Task::None);
    delete m_question;
    if (code == Protocol::Error::Mounted && !m_offeredToClose && task != Task::Undo) {
        QStringList devices;
        const QJsonArray array = data.value("devices"_L1).toArray();
        for (const QJsonValue &device : array) {
            devices.append(device.toString());
        }
        m_offeredToClose = true;
        m_text->setText(Texts::error(code));
        m_text->show();
        offerToCloseDisks(this, devices, [this](bool closed) {
            if (closed) {
                requestPlan();
            }
        });
        return;
    }
    if (task == Task::Plan) {
        m_plan.clear();
        clearPlan();
        m_warning->hide();
        m_accept->hide();
        m_text->setText(Texts::error(code));
        m_text->show();
        return;
    }
    // Even when everything was put back, the examination says how the system is now.
    Q_EMIT finished(Texts::error(code));
}
}
