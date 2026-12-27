#pragma once

#include <QCheckBox>
#include <QLabel>
#include <QMessageBox>

namespace Resgate
{
// Texts with data of the examined disks, such as names, are never read as HTML.
QLabel *createText(QWidget *parent, const QString &text = {});
QLabel *createTitle(QWidget *parent, const QString &text = {});

// The buttons of Qt are only translated into some languages, and by a package that the live
// session may not have. These have the texts of the program. Enter gives the safe answer.
QMessageBox *createMessage(QMessageBox::Icon icon, const QString &title, const QString &text, const QString &refuse, QWidget *parent);
void inform(QWidget *parent, const QString &title, const QString &text);
bool confirm(QWidget *parent, const QString &title, const QString &text, const QString &accept, const QString &refuse);

// Its text breaks into lines when there is no room for it. The one of QCheckBox is cut,
// and the length changes a lot from one language to another.
class CheckBox : public QCheckBox
{
public:
    explicit CheckBox(const QString &text, QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    int heightForWidth(int width) const override;

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    QString wrapped(int width) const;
    QSize sizeWith(const QString &text) const;

    const QString m_whole;
};
}
