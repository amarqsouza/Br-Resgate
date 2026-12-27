#pragma once

#include <QDialog>
#include <QJsonObject>

class QLabel;
class QLineEdit;
class QPushButton;

namespace Resgate
{
// Asks the password of an encrypted disk, as many times as needed (specs.md, seção 5.4).
class UnlockDialog : public QDialog
{
    Q_OBJECT

public:
    explicit UnlockDialog(QWidget *parent = nullptr);

    // data: of the question of the helper. Can be called again on the open dialog.
    void ask(const QJsonObject &data);

Q_SIGNALS:
    // The dialog keeps no copy. It stays open until the disk opens, or the person gives up.
    void answered(const QString &password);

private Q_SLOTS:
    // The person may change it while the dialog is open.
    void updateLayout();

private:
    void setWaiting(bool waiting);

    QLabel *m_text;
    QLineEdit *m_password;
    QLabel *m_layout;
    QLabel *m_status;
    QPushButton *m_accept;
};
}
