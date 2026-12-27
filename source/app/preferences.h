#pragma once

#include <QWidget>

class QLabel;

namespace Resgate
{
// The language and the colours, chosen on the first page (specs.md, seções 9 e 9.1).
class Preferences : public QWidget
{
    Q_OBJECT

public:
    explicit Preferences(QWidget *parent = nullptr);

    // Dates, numbers and lists in the language of the texts, when it is not the one of
    // the session. To be called before the first window.
    static void applyLanguage();
    // Opens the program again in this language; the one running should close.
    static bool restart(const QString &language);

Q_SIGNALS:
    void languageChosen(const QString &code);

protected:
    void changeEvent(QEvent *event) override;

private:
    void updateIcon();

    QLabel *m_icon;
};
}
