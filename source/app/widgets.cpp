#include "widgets.h"

#include <KLocalizedString>

#include <QPushButton>
#include <QStyleOptionButton>
#include <QTextLayout>

#include <memory>

namespace Resgate
{
QLabel *createText(QWidget *parent, const QString &text)
{
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    return label;
}

QLabel *createTitle(QWidget *parent, const QString &text)
{
    QLabel *label = createText(parent, text);
    QFont font = label->font();
    font.setPointSizeF(font.pointSizeF() * 1.4);
    font.setBold(true);
    label->setFont(font);
    return label;
}

QMessageBox *createMessage(QMessageBox::Icon icon, const QString &title, const QString &text, const QString &refuse, QWidget *parent)
{
    auto *box = new QMessageBox(icon, title, text, QMessageBox::NoButton, parent);
    box->setTextFormat(Qt::PlainText);
    QPushButton *button = box->addButton(refuse, QMessageBox::RejectRole);
    box->setDefaultButton(button);
    box->setEscapeButton(button);
    return box;
}

void inform(QWidget *parent, const QString &title, const QString &text)
{
    const std::unique_ptr<QMessageBox> box(createMessage(QMessageBox::Information, title, text, i18nc("@action:button closes a message", "Close"), parent));
    box->exec();
}

bool confirm(QWidget *parent, const QString &title, const QString &text, const QString &accept, const QString &refuse)
{
    const std::unique_ptr<QMessageBox> box(createMessage(QMessageBox::Question, title, text, refuse, parent));
    const QPushButton *button = box->addButton(accept, QMessageBox::AcceptRole);
    box->exec();
    return box->clickedButton() == button;
}

CheckBox::CheckBox(const QString &text, QWidget *parent)
    : QCheckBox(text, parent)
    , m_whole(text)
{
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    setAccessibleName(text);
}

// The lines as they are drawn, with the size that the style gives to the whole box.
QSize CheckBox::sizeWith(const QString &text) const
{
    QStyleOptionButton option;
    initStyleOption(&option);
    option.text = text;
    return style()->sizeFromContents(QStyle::CT_CheckBox, &option, fontMetrics().size(Qt::TextShowMnemonic, text), this);
}

QString CheckBox::wrapped(int width) const
{
    const int room = width - sizeWith({}).width();
    QTextLayout layout(m_whole, font());
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);
    QStringList lines;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(qMax(room, 1));
        lines.append(m_whole.mid(line.textStart(), line.textLength()).trimmed());
    }
    layout.endLayout();
    return lines.join(u'\n');
}

QSize CheckBox::sizeHint() const
{
    return sizeWith(m_whole);
}

QSize CheckBox::minimumSizeHint() const
{
    const QSize whole = sizeHint();
    return {qMin(whole.width(), sizeWith({}).width() + fontMetrics().averageCharWidth() * 40), whole.height()};
}

int CheckBox::heightForWidth(int width) const
{
    return sizeWith(wrapped(width)).height();
}

void CheckBox::resizeEvent(QResizeEvent *event)
{
    QCheckBox::resizeEvent(event);
    setText(wrapped(width()));
}
}
