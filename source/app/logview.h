#pragma once

#include <QJsonObject>
#include <QPlainTextEdit>

namespace Resgate
{
// The commands that the helper runs and what they write, for the advanced mode.
class LogView : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit LogView(QWidget *parent = nullptr);

    // A "log" message of the helper.
    void add(const QJsonObject &data);

private:
    void write(const QString &text);
};
}
