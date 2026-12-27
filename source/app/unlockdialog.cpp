#include "unlockdialog.h"

#include "texts.h"
#include "widgets.h"

#include <KFormat>
#include <KLocalizedString>

#include <QCheckBox>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
const QString Service = u"org.kde.keyboard"_s;
const QString Path = u"/Layouts"_s;
const QString Interface = u"org.kde.KeyboardLayouts"_s;

// The name of the keyboard layout in use, in the language of the session; empty outside Plasma.
QString keyboardLayout()
{
    const auto ask = [](const QString &method) {
        const QDBusMessage call = QDBusMessage::createMethodCall(Service, Path, Interface, method);
        return QDBusConnection::sessionBus().call(call, QDBus::Block, 500).arguments();
    };
    const QVariantList list = ask(u"getLayoutsList"_s);
    const QVariantList current = ask(u"getLayout"_s);
    if (list.isEmpty() || current.isEmpty()) {
        return {};
    }
    QStringList names;
    const QDBusArgument argument = list.constFirst().value<QDBusArgument>();
    if (argument.currentType() != QDBusArgument::ArrayType) {
        return {};
    }
    argument.beginArray();
    while (!argument.atEnd()) {
        QString code;
        QString shown;
        QString name;
        argument.beginStructure();
        argument >> code >> shown >> name;
        argument.endStructure();
        names.append(name.isEmpty() ? code : name);
    }
    argument.endArray();
    return names.value(current.constFirst().toInt());
}
}

UnlockDialog::UnlockDialog(QWidget *parent)
    : QDialog(parent)
    , m_text(createText(this))
    , m_password(new QLineEdit(this))
    , m_layout(createText(this))
    , m_status(createText(this))
{
    setObjectName("unlockDialog"_L1);
    setWindowTitle(i18nc("@title:window", "Encrypted Disk"));
    m_password->setObjectName("unlockPassword"_L1);
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    m_password->setMaxLength(120);
    m_status->setObjectName("unlockStatus"_L1);
    m_layout->setObjectName("unlockLayout"_L1);
    auto *show = new QCheckBox(i18nc("@option:check", "Show the password"), this);
    connect(show, &QCheckBox::toggled, this, [this](bool shown) {
        m_password->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password);
    });

    auto *buttons = new QDialogButtonBox(this);
    // Not the one of Qt: see createMessage().
    QPushButton *cancel = buttons->addButton(i18nc("@action:button", "Cancel"), QDialogButtonBox::RejectRole);
    cancel->setIcon(QIcon::fromTheme(u"dialog-cancel"_s));
    m_accept = buttons->addButton(i18nc("@action:button", "Open the Disk"), QDialogButtonBox::AcceptRole);
    m_accept->setObjectName("unlockAccept"_L1);
    m_accept->setDefault(true);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_accept, &QPushButton::clicked, this, [this] {
        QString password = m_password->text();
        m_password->clear();
        setWaiting(true);
        Q_EMIT answered(password);
        password.fill(QChar::Null);
    });
    connect(m_password, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_accept->setEnabled(!text.isEmpty());
    });

    auto *form = new QFormLayout;
    form->addRow(i18nc("@label:textbox", "&Password:"), m_password);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_text);
    layout->addLayout(form);
    layout->addWidget(show);
    layout->addWidget(m_layout);
    layout->addWidget(m_status);
    layout->addWidget(buttons);
    setMinimumWidth(480);
    QDBusConnection::sessionBus().connect(Service, Path, Interface, u"layoutChanged"_s, this, SLOT(updateLayout()));
}

void UnlockDialog::updateLayout()
{
    const QString name = keyboardLayout();
    m_layout->setText(name.isEmpty() ? QString() : i18nc("@info %1 is the name of a keyboard layout", "Keyboard in use here: %1.", name));
    m_layout->setVisible(!name.isEmpty());
}

void UnlockDialog::ask(const QJsonObject &data)
{
    const QString folder = data.value("folder"_L1).toString();
    QStringList parts{data.value("device"_L1).toString(), KFormat().formatByteSize(data.value("size"_L1).toDouble())};
    if (const QString model = data.value("model"_L1).toString(); !model.isEmpty()) {
        parts.prepend(model);
    }
    const QString disk = parts.join(u", "_s);
    m_text->setText(folder.isEmpty()
                        ? i18nc("@info %1 is a disk: model, name, size", "Type the password that the computer asks to open this disk when it starts: %1.\nFor now, the disk is opened only for reading.", disk)
                        : i18nc("@info %1 is a folder, %2 is a disk: model, name, size", "This system has another encrypted disk, with another password, for: %1. Type the password of: %2.", Texts::folder(folder), disk));
    m_status->setText(data.value("wrong"_L1).toBool() ? i18nc("@info", "The disk did not open with this password. Check the capital letters and the keyboard, and try again.") : QString());
    setWaiting(false);
    updateLayout();
    m_accept->setEnabled(!m_password->text().isEmpty());
    if (!isVisible()) {
        open();
    }
    m_password->setFocus();
}

void UnlockDialog::setWaiting(bool waiting)
{
    m_password->setEnabled(!waiting);
    m_accept->setEnabled(!waiting);
    if (waiting) {
        m_status->setText(Texts::progress(u"unlock"_s));
    }
}
}
