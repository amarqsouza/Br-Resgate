#include "logview.h"

#include <KLocalizedString>

#include <QFontDatabase>
#include <QScrollBar>

using namespace Qt::StringLiterals;

namespace Resgate
{
LogView::LogView(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setObjectName("log"_L1);
    setAccessibleName(i18nc("@label", "Commands and their output"));
    setReadOnly(true);
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    setLineWrapMode(NoWrap);
    // An update of the system writes thousands of lines.
    setMaximumBlockCount(5000);
}

void LogView::add(const QJsonObject &data)
{
    const QString kind = data.value("kind"_L1).toString();
    const QString text = data.value("text"_L1).toString();
    if (kind == "command"_L1) {
        write((data.value("inside"_L1).toBool() ? u"chroot# "_s : u"# "_s) + text + u'\n');
    } else if (kind == "output"_L1) {
        write(text.endsWith(u'\n') ? text : text + u'\n');
    } else if (kind == "end"_L1) {
        const QString failure = data.value("failure"_L1).toString();
        const int exitCode = data.value("exitCode"_L1).toInt();
        if (!failure.isEmpty() || exitCode != 0) {
            write(u"→ "_s + (failure.isEmpty() ? QString::number(exitCode) : failure) + u'\n');
        }
    }
}

void LogView::write(const QString &text)
{
    // Follows the end, unless the person went back to read something.
    const bool following = verticalScrollBar()->value() >= verticalScrollBar()->maximum() - 2;
    QTextCursor cursor(document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(text);
    if (following) {
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    }
}
}
