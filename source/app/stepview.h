#pragma once

#include <QJsonObject>
#include <QWidget>

class QCheckBox;
class QLineEdit;
class QVBoxLayout;

namespace Resgate
{
// One repair in the plan: what it does, what it cannot do now and what the person
// can choose about it (specs.md, seções 4 e 6).
class StepView : public QWidget
{
    Q_OBJECT

public:
    // step: as in "steps" or "refused" of the plan. number: 0 for the ones refused.
    // advanced: with the commands, and what only that mode offers.
    StepView(const QJsonObject &step, int number, bool advanced, QWidget *parent = nullptr);

    // Adds to the request of a new plan what is chosen here.
    void addChoices(QJsonObject &request) const;
    // Nothing is missing here to execute the plan.
    bool isComplete() const;
    // The new password, which is erased from the page. Empty in the other repairs.
    QString takePassword();

Q_SIGNALS:
    // Something else was chosen: the plan has to be made again.
    void changed();
    // isComplete() may be another.
    void completed();

private:
    void showSpace(QVBoxLayout *layout);
    void showDisks(QVBoxLayout *layout);
    void showStartup(QVBoxLayout *layout);
    void showPassword(QVBoxLayout *layout);
    void showEncryption(QVBoxLayout *layout);
    void addText(QVBoxLayout *layout, const QStringList &sentences);

    QJsonObject m_step;
    QString m_repair;
    bool m_refused;
    bool m_advanced;
    QLineEdit *m_password = nullptr;
    QLineEdit *m_repeated = nullptr;
    QCheckBox *m_allowed = nullptr;
};
}
