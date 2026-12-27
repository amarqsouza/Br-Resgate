#pragma once

#include "helperclient.h"

#include <QStackedWidget>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QTreeWidget;

namespace Resgate
{
class SleepInhibitor;

// "Copy My Files" (specs.md, R7): choice of folders and disk, plan, copy and result.
class CopyAssistant : public QStackedWidget
{
    Q_OBJECT

public:
    explicit CopyAssistant(HelperClient *client, QWidget *parent = nullptr);

    void start(const QJsonObject &system, const QString &systemName);
    bool isCopying() const
    {
        return m_task == Task::Copy;
    }

Q_SIGNALS:
    void finished();

private:
    enum class Task { None, Folders, Plan, Copy };

    QWidget *createChoicePage();
    QWidget *createPlanPage();
    QWidget *createCopyPage();

    void loadFolders();
    void showFolders(const QJsonObject &data);
    void updateChoice();
    QJsonArray selection() const;
    void requestPlan();
    void showPlan(const QJsonObject &data);
    void copy();
    void showProgress(const QJsonObject &data);
    void showResult(const QJsonObject &data);
    void showError(const QString &code, const QJsonObject &data);
    void setTask(Task task);

    HelperClient *m_client;
    SleepInhibitor *m_inhibitor;
    Task m_task = Task::None;
    qint64 m_request = 0;
    // Disks already closed for this plan: one that is mounted again is not asked twice.
    QStringList m_closedDisks;
    QJsonObject m_system;
    QString m_plan;
    QString m_destinationName;

    QLabel *m_choiceTitle = nullptr;
    QTreeWidget *m_folders = nullptr;
    QCheckBox *m_hidden = nullptr;
    QCheckBox *m_caches = nullptr;
    QComboBox *m_destination = nullptr;
    QLabel *m_choiceStatus = nullptr;
    QPushButton *m_choiceBack = nullptr;
    QPushButton *m_refresh = nullptr;
    QPushButton *m_choiceCancel = nullptr;
    QPushButton *m_continue = nullptr;

    QLabel *m_planText = nullptr;
    QLabel *m_planWarning = nullptr;
    QListWidget *m_skipped = nullptr;
    QPushButton *m_copyButton = nullptr;

    QLabel *m_copyTitle = nullptr;
    QLabel *m_copyText = nullptr;
    QProgressBar *m_progress = nullptr;
    QListWidget *m_failed = nullptr;
    QPushButton *m_copyList = nullptr;
    QPushButton *m_copyCancel = nullptr;
    QPushButton *m_retry = nullptr;
    QPushButton *m_done = nullptr;
};
}
