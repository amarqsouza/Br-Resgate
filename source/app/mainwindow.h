#pragma once

#include "helperclient.h"

#include <QWidget>

class QCheckBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTreeWidget;

namespace Resgate
{
class CopyAssistant;
class LogView;
class Preferences;
class RepairAssistant;
class UnlockDialog;

// The assistant of specs.md, seção 4: welcome, choice of the system, diagnosis and what follows from it.
class MainWindow : public QWidget
{
    Q_OBJECT

public:
    // Takes ownership of the client.
    explicit MainWindow(HelperClient *client, QWidget *parent = nullptr);

Q_SIGNALS:
    // On the first page: the program has to start again to change it.
    void languageChosen(const QString &code);

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    QWidget *createWelcomePage();
    QWidget *createSystemsPage();
    QWidget *createDiagnosisPage();

    void scan();
    void showSystems(const QJsonObject &data);
    void updateSystemChoice();
    void diagnose();
    // Opens the encrypted disk of this system and goes on with what was asked.
    enum class Next { Diagnosis, Copy };
    void unlock(const QJsonObject &system, Next next);
    void showUnlocked(const QJsonObject &data);
    void showDiagnosis(const QJsonObject &data);
    // The last examination on the page, again when the advanced mode changes.
    void updateDiagnosis();
    void showError(const QString &code, const QJsonObject &data);
    void startCopy(const QJsonObject &system);
    void askToUndo();
    void startRepair(const QStringList &repairs);
    void setAdvanced(bool advanced);
    void askToRestart();
    void requestReport();
    void saveReport(const QString &technical);
    // One more thing that happened, in the language of the person, for the report.
    void record(const QString &title, const QStringList &lines);
    void setBusy(bool busy);

    enum class Task { None, Scan, Diagnosis, Unlock };

    HelperClient *m_client;
    Task m_task = Task::None;
    qint64 m_request = 0; // the last of this window; the copy has its own
    QJsonObject m_system; // the one under diagnosis
    bool m_offeredUnmount = false;
    Next m_next = Next::Diagnosis; // after unlock()
    QJsonObject m_diagnosis; // as the helper answered
    qint64 m_reportRequest = 0;
    QStringList m_history; // see record()
    QJsonObject m_undo; // the backup of the last repair, if there is one
    // After a repair: how it ended, and which items had a problem before it.
    QString m_outcome;
    QStringList m_problems;
    QStringList m_problemsBefore;
    QStringList m_recommended; // repairs

    QStackedWidget *m_pages;
    QCheckBox *m_advanced;
    LogView *m_log;
    CopyAssistant *m_copy;
    RepairAssistant *m_repair;
    UnlockDialog *m_unlock;
    int m_pageBeforeCopy = 0;
    Preferences *m_preferences = nullptr;
    QPushButton *m_startButton = nullptr;
    QLabel *m_welcomeStatus = nullptr;

    QListWidget *m_systems = nullptr;
    QLabel *m_systemStatus = nullptr;
    QPushButton *m_scanButton = nullptr;
    QPushButton *m_diagnoseButton = nullptr;
    QPushButton *m_lockButton = nullptr;
    QPushButton *m_copyButton = nullptr;

    QLabel *m_diagnosisTitle = nullptr;
    QLabel *m_summary = nullptr;
    QProgressBar *m_progress = nullptr;
    QTreeWidget *m_checks = nullptr;
    QPushButton *m_backButton = nullptr;
    QPushButton *m_againButton = nullptr;
    QPushButton *m_copyAfterDiagnosisButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_repairButton = nullptr;
    QPushButton *m_repairAllButton = nullptr;
    QPushButton *m_undoButton = nullptr;
    QPushButton *m_passwordButton = nullptr;
    QPushButton *m_reportButton = nullptr;
    QPushButton *m_restartButton = nullptr;
};
}
