#pragma once

#include "helperclient.h"

#include <QJsonArray>
#include <QPointer>
#include <QWidget>

class QCheckBox;
class QLabel;
class QMessageBox;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QTreeWidget;
class QVBoxLayout;

namespace Resgate
{
class SleepInhibitor;
class StepView;

// Plan and execution of one or more repairs, in sequence, and the undoing of one
// (specs.md, seções 4 e 6).
class RepairAssistant : public QWidget
{
    Q_OBJECT

public:
    explicit RepairAssistant(HelperClient *client, QWidget *parent = nullptr);

    // Shows what would be done. The system must have been examined just before.
    void start(const QJsonObject &system, const QStringList &repairs);
    void setAdvanced(bool advanced);
    // Undoes the repair of that backup right away: the caller already asked.
    void undo(const QJsonObject &system, const QString &backup);
    // The disk is being changed: closing now would hide how it ended.
    bool isWriting() const
    {
        return m_task == Task::Repair || m_task == Task::Undo;
    }

Q_SIGNALS:
    void goBack();
    // Something was, or may have been, changed: the system has to be examined again.
    // message: how it ended.
    void finished(const QString &message);

private:
    enum class Task { None, Plan, Repair, Undo };

    void requestPlan();
    void updateExecute();
    void showPlan(const QJsonObject &data);
    void execute();
    void showProgress(const QString &step, const QJsonObject &data);
    void showQuestion(qint64 question, const QString &code, const QJsonObject &data);
    void showResult(const QJsonObject &data);
    void showError(const QString &code, const QJsonObject &data);
    void setTask(Task task);
    void setState(int row, const QString &icon, const QString &state);
    void clearPlan();

    HelperClient *m_client;
    SleepInhibitor *m_inhibitor;
    Task m_task = Task::None;
    qint64 m_request = 0;
    QJsonObject m_system;
    QStringList m_repairs; // what was asked for; the plan may have more
    QString m_plan;
    QJsonArray m_planned; // what the plan says about each repair
    QList<StepView *> m_views;
    bool m_offeredToClose = false;
    bool m_advanced = false;
    QPointer<QMessageBox> m_question;

    QLabel *m_title;
    QLabel *m_text;
    QProgressBar *m_progress;
    QScrollArea *m_scroll;
    QVBoxLayout *m_steps;
    QTreeWidget *m_states;
    QLabel *m_warning;
    QCheckBox *m_accept;
    QPushButton *m_back;
    QPushButton *m_stop;
    QPushButton *m_repair;
};
}
