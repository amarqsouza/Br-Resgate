#include "stepview.h"

#include "texts.h"
#include "widgets.h"

#include <KFormat>
#include <KLocalizedString>

#include <QCheckBox>
#include <QComboBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QJsonArray>
#include <QHBoxLayout>
#include <QIcon>
#include <QPushButton>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
QString sizeText(const QJsonValue &bytes)
{
    return KFormat().formatByteSize(bytes.toDouble());
}

QStringList strings(const QJsonValue &value)
{
    QStringList list;
    const QJsonArray array = value.toArray();
    for (const QJsonValue &item : array) {
        list.append(item.toString());
    }
    return list;
}

QString placeName(const QJsonObject &item)
{
    return item.value("swap"_L1).toBool() ? Texts::swap() : Texts::folder(item.value("mountPoint"_L1).toString());
}

// "Dados, 64 GiB, /dev/sdb1 (Samsung SSD)"
QString partitionName(const QJsonObject &partition)
{
    QStringList parts;
    for (const QString &part : {partition.value("label"_L1).toString(), sizeText(partition.value("size"_L1)), partition.value("device"_L1).toString(), partition.value("model"_L1).toString()}) {
        if (!part.isEmpty()) {
            parts.append(part);
        }
    }
    return parts.join(u", "_s);
}
}

StepView::StepView(const QJsonObject &step, int number, bool advanced, QWidget *parent)
    : QWidget(parent)
    , m_step(step)
    , m_repair(step.value("repair"_L1).toString())
    , m_refused(number == 0)
    , m_advanced(advanced)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    const QString name = Texts::repair(m_step);
    QLabel *title = createText(this, m_refused ? name : i18nc("@title:group number and name of a step", "%1. %2", number, name));
    QFont font = title->font();
    font.setBold(true);
    title->setFont(font);
    layout->addWidget(title);

    if (m_refused) {
        QStringList reasons;
        const QStringList blockers = strings(m_step.value("blockers"_L1));
        for (const QString &blocker : blockers) {
            reasons.append(Texts::blocker(blocker));
        }
        addText(layout, reasons);
    } else if (m_step.value("needed"_L1).toBool()) {
        addText(layout, {i18nc("@info", "The other repairs depend on this one.")});
    }

    if (m_repair == "R0"_L1 && !m_refused) {
        addText(layout, {Texts::careful(ki18nc("@info", "The session that hibernation saved is forgotten. The system will start as if it had been switched off suddenly.")),
                         Texts::careful(ki18nc("@info", "What was open and not saved is lost. It cannot be undone."))});
    } else if (m_repair == "R1"_L1) {
        QStringList sentences;
        const bool force = m_step.value("force"_L1).toBool();
        if (!m_refused && !m_step.value("folders"_L1).toArray().isEmpty()) {
            sentences.append(Texts::careful(ki18nc("@info", "The errors in: %1 are corrected, only as far as it is safe. On large disks this may take several minutes. It cannot be undone."), strings(m_step.value("folders"_L1))));
        }
        if (force) {
            sentences.append(Texts::careful(ki18nc("@info", "The serious errors in: %1 are corrected too, even if files are lost. What can be recovered without its name goes to the folder “lost+found”. It cannot be undone."), strings(m_step.value("attention"_L1))));
        } else if (!m_refused && !m_step.value("attention"_L1).toArray().isEmpty()) {
            sentences.append(Texts::careful(ki18nc("@info", "The serious errors in: %1 stay as they are. Copy those files to another disk."), strings(m_step.value("attention"_L1))));
        }
        addText(layout, sentences);
        if (m_advanced && !m_step.value("attention"_L1).toArray().isEmpty()) {
            auto *box = new CheckBox(i18nc("@option:check", "Correct the serious errors too, even if files are lost"), this);
            box->setObjectName("repairForce"_L1);
            box->setChecked(force);
            connect(box, &QCheckBox::toggled, this, &StepView::changed);
            layout->addWidget(box);
        }
    } else if (m_repair == "R2"_L1) {
        showSpace(layout);
    } else if (m_repair == "R3"_L1) {
        showDisks(layout);
    } else if (m_repair == "R4"_L1 && !m_refused) {
        QStringList sentences;
        if (m_step.value("unfinished"_L1).toBool()) {
            sentences.append(i18nc("@info", "What was being installed or updated is finished, and your settings are kept. If something has to be downloaded or removed, you will be asked."));
        }
        sentences.append(i18nc("@info", "The files that start the system are created again."));
        sentences.append(Texts::careful(ki18nc("@info", "This may take many minutes and cannot be undone.")));
        addText(layout, sentences);
    } else if (m_repair == "R5"_L1) {
        showStartup(layout);
    } else if (m_repair == "R6"_L1) {
        showPassword(layout);
    } else if (m_repair == "R8"_L1) {
        showEncryption(layout);
    }

    const QStringList commands = strings(m_step.value("commands"_L1));
    if (m_advanced && !m_refused && !commands.isEmpty()) {
        QLabel *label = createText(this, commands.join(u'\n'));
        label->setObjectName("commands-"_L1 + m_repair);
        label->setAccessibleName(i18nc("@label", "Commands"));
        label->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(label);
    }
}

void StepView::showPassword(QVBoxLayout *layout)
{
    const QStringList users = strings(m_step.value("users"_L1));
    const QString user = m_step.value("user"_L1).toString();
    auto *form = new QFormLayout;
    if (users.size() > 1) {
        auto *box = new QComboBox(this);
        box->setObjectName("passwordUser"_L1);
        box->addItem(i18nc("@item:inlistbox no person chosen yet", "Choose…"), QString());
        for (const QString &name : users) {
            box->addItem(name, name);
        }
        box->setCurrentIndex(qMax(0, box->findData(user)));
        connect(box, &QComboBox::activated, this, &StepView::changed);
        form->addRow(i18nc("@label:listbox", "&User:"), box);
    } else if (users.size() == 1) {
        form->addRow(i18nc("@label", "User:"), createText(this, users.constFirst()));
    }
    if (m_refused) {
        layout->addLayout(form);
        return;
    }
    const auto addField = [&](const QString &label, const QString &name) {
        auto *field = new QLineEdit(this);
        field->setObjectName(name);
        field->setEchoMode(QLineEdit::Password);
        field->setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
        field->setMaxLength(120);
        connect(field, &QLineEdit::textChanged, this, &StepView::completed);
        form->addRow(label, field);
        return field;
    };
    m_password = addField(i18nc("@label:textbox", "&New password:"), u"password"_s);
    m_repeated = addField(i18nc("@label:textbox", "&Repeat the password:"), u"passwordRepeated"_s);
    layout->addLayout(form);
    QLabel *mismatch = createText(this);
    mismatch->setObjectName("passwordStatus"_L1);
    connect(this, &StepView::completed, mismatch, [this, mismatch] {
        const bool different = !m_repeated->text().isEmpty() && m_repeated->text() != m_password->text();
        mismatch->setText(different ? i18nc("@info", "The two passwords are different.") : QString());
    });
    auto *show = new CheckBox(i18nc("@option:check", "Show the password"), this);
    show->setObjectName("passwordShow"_L1);
    connect(show, &QCheckBox::toggled, this, [this](bool shown) {
        for (QLineEdit *field : {m_password, m_repeated}) {
            field->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password);
        }
    });
    layout->addWidget(show);
    layout->addWidget(mismatch);
    addText(layout,
            {i18nc("@info", "Check the password before continuing: the keyboard here may be configured differently from the one of the system."),
             Texts::careful(ki18nc("@info", "The passwords saved in the KDE wallet (KWallet) stay protected by the old password, and may be out of reach without it.")),
             i18nc("@info", "The password of an encrypted disk is another one, and does not change."),
             Texts::careful(ki18nc("@info", "It cannot be undone."))});
    m_allowed = new CheckBox(i18nc("@option:check", "This computer is mine, or its owner authorized me"), this);
    m_allowed->setObjectName("passwordAllowed"_L1);
    connect(m_allowed, &QCheckBox::toggled, this, &StepView::completed);
    layout->addWidget(m_allowed);
}

bool StepView::isComplete() const
{
    return !m_password || (!m_password->text().isEmpty() && m_password->text() == m_repeated->text() && m_allowed->isChecked());
}

QString StepView::takePassword()
{
    const QString password = m_password ? m_password->text() : QString();
    for (QLineEdit *field : {m_password, m_repeated}) {
        if (field) {
            field->clear();
        }
    }
    return password;
}

void StepView::addText(QVBoxLayout *layout, const QStringList &sentences)
{
    if (!sentences.isEmpty()) {
        layout->addWidget(createText(this, sentences.join(u'\n')));
    }
}

void StepView::showSpace(QVBoxLayout *layout)
{
    const QJsonArray items = m_step.value("items"_L1).toArray();
    for (const QJsonValue &value : items) {
        const QJsonObject item = value.toObject();
        const QString id = item.value("id"_L1).toString();
        const QString bytes = sizeText(item.value("bytes"_L1));
        const QStringList kernels = strings(item.value("kernels"_L1));
        const QString text = id == "packages"_L1 ? i18nc("@option:check %1 is a size", "Installation files that were already used (%1)", bytes)
            : id == "logs"_L1                    ? i18nc("@option:check %1 is a size", "Old records of the system (%1)", bytes)
            : id == "kernels"_L1                 ? i18ncp("@option:check %2 are version numbers, %3 is a size", "Old version of the core of the system: %2 (%3). The two newest stay", "Old versions of the core of the system: %2 (%3). The two newest stay", kernels.size(), QLocale().createSeparatedList(kernels), bytes)
                                                 : i18nc("@option:check %1 is a size", "Startup files that were left unfinished (%1)", bytes);
        auto *box = new CheckBox(text, this);
        box->setObjectName("item-"_L1 + id);
        box->setProperty("item", id);
        box->setChecked(item.value("selected"_L1).toBool());
        connect(box, &QCheckBox::toggled, this, &StepView::changed);
        layout->addWidget(box);
    }
    QStringList sentences;
    bool enough = true;
    const QJsonArray places = m_step.value("places"_L1).toArray();
    for (const QJsonValue &value : places) {
        const QJsonObject place = value.toObject();
        enough = enough && place.value("enough"_L1).toBool();
        sentences.append(m_refused ? i18nc("@info", "Free space in %1: %2.", Texts::folder(place.value("place"_L1).toString()), sizeText(place.value("free"_L1)))
                                   : i18nc("@info", "Free space in %1: %2 now, about %3 after.", Texts::folder(place.value("place"_L1).toString()), sizeText(place.value("free"_L1)), sizeText(place.value("after"_L1))));
    }
    if (!m_refused) {
        sentences.append(Texts::careful(ki18nc("@info", "Nothing personal is deleted. What is deleted cannot be recovered.")));
    }
    const QJsonArray largest = m_step.value("largest"_L1).toArray();
    if (!enough) {
        sentences.append(i18nc("@info", "The space will still be little. To have more, move personal files to another disk and delete them here with the file manager."));
    }
    if (!largest.isEmpty()) {
        QStringList names;
        for (const QJsonValue &value : largest) {
            names.append(i18nc("@item folder (size)", "%1 (%2)", value.toObject().value("path"_L1).toString(), sizeText(value.toObject().value("bytes"_L1))));
        }
        sentences.append(i18nc("@info", "What takes the most space among the personal files: %1.", QLocale().createSeparatedList(names)));
    }
    addText(layout, sentences);
}

void StepView::showDisks(QVBoxLayout *layout)
{
    QStringList sentences;
    const QJsonArray changes = m_step.value("changes"_L1).toArray();
    for (const QJsonValue &value : changes) {
        const QJsonObject change = value.toObject();
        if (change.value("optional"_L1).toBool()) {
            sentences.append(i18nc("@info %1 is a folder", "The system no longer waits for the disk of %1, which is not connected.", placeName(change)));
        } else {
            sentences.append(i18nc("@info place: partition", "The right partition is used for %1: %2.", placeName(change), partitionName(change.value("partition"_L1).toObject())));
        }
    }
    if (m_step.value("resume"_L1).toBool()) {
        sentences.append(i18nc("@info", "The system no longer looks for a hibernated session on a disk that does not exist."));
    }
    for (const QString &folder : strings(m_step.value("notFound"_L1))) {
        sentences.append(i18nc("@info", "The partition of %1 was not found. Check whether its disk is connected.", Texts::folder(folder)));
    }
    if (!m_refused) {
        sentences.append(i18nc("@info", "The current list is saved first, and the repair can be undone later."));
    }
    addText(layout, sentences);

    const QJsonArray choices = m_step.value("choices"_L1).toArray();
    for (const QJsonValue &value : choices) {
        const QJsonObject choice = value.toObject();
        auto *label = new QLabel(i18nc("@label:listbox %1 is a place on the disk", "Partition for %1:", placeName(choice)), this);
        label->setTextFormat(Qt::PlainText);
        auto *box = new QComboBox(this);
        box->setObjectName("choice-"_L1 + choice.value("id"_L1).toString());
        box->setProperty("choice", choice.value("id"_L1).toString());
        // Nothing is chosen for the person.
        box->addItem(i18nc("@item:inlistbox no partition chosen yet", "I do not know"), QString());
        const QJsonArray candidates = choice.value("candidates"_L1).toArray();
        for (const QJsonValue &candidate : candidates) {
            const QStringList contents = strings(candidate.toObject().value("contents"_L1));
            const QString name = partitionName(candidate.toObject());
            box->addItem(contents.isEmpty() ? name : i18nc("@item:inlistbox partition, names of files in it", "%1, with %2", name, QLocale().createSeparatedList(contents)), candidate.toObject().value("device"_L1).toString());
        }
        box->setCurrentIndex(qMax(0, box->findData(choice.value("chosen"_L1).toString())));
        connect(box, &QComboBox::activated, this, &StepView::changed);
        label->setBuddy(box);
        layout->addWidget(label);
        layout->addWidget(box);
    }
}

void StepView::showStartup(QVBoxLayout *layout)
{
    const bool fallback = m_step.value("fallback"_L1).toBool();
    if (!m_refused) {
        QStringList sentences;
        if (m_step.value("uefi"_L1).toBool()) {
            sentences.append(i18nc("@info", "The program that starts the system is installed again in the startup partition %1. What belongs to other systems is kept.", m_step.value("efi"_L1).toString()));
        } else {
            const QString model = m_step.value("diskModel"_L1).toString();
            sentences.append(i18nc("@info", "The program that starts the system is installed again at the beginning of this disk: %1. The partitions are not changed. If another system is started from there, it will be started by the new menu.",
                                   i18nc("@item disk model or device (size)", "%1 (%2)", model.isEmpty() ? m_step.value("disk"_L1).toString() : model, sizeText(m_step.value("diskSize"_L1)))));
        }
        sentences.append(m_step.value("windows"_L1).toBool() ? i18nc("@info", "The startup menu is created again, with Windows and the other systems found on the disks.")
                                                             : i18nc("@info", "The startup menu is created again, with the systems found on the disks."));
        if (m_step.value("entry"_L1).toBool()) {
            sentences.append(i18nc("@info", "The list of systems of the computer is checked, and this one is included if it is missing."));
        }
        if (fallback) {
            sentences.append(i18nc("@info", "The USB drive was started in BIOS mode, and this system uses UEFI. The system will be installed in the place that the computer tries when it has nothing else in its list. It may be necessary to choose the disk in the startup menu of the computer."));
        }
        sentences.append(i18nc("@info", "The current files are saved first, and the repair can be undone later."));
        addText(layout, sentences);
    }

    // More than one possible partition: the person confirms, or chooses.
    const QJsonArray choices = m_step.value("efiChoices"_L1).toArray();
    if (choices.size() > 1) {
        auto *label = new QLabel(i18nc("@label:listbox", "&Startup partition:"), this);
        auto *box = new QComboBox(this);
        box->setObjectName("repairEfi"_L1);
        for (const QJsonValue &value : choices) {
            const QJsonObject choice = value.toObject();
            const QString name = partitionName(choice);
            box->addItem(choice.value("windows"_L1).toBool() ? i18nc("@item:inlistbox partition", "%1, with Windows", name) : name, choice.value("device"_L1).toString());
        }
        box->setCurrentIndex(box->findData(m_step.value("efi"_L1).toString()));
        connect(box, &QComboBox::activated, this, &StepView::changed);
        label->setBuddy(box);
        layout->addWidget(label);
        layout->addWidget(box);
    }
    // Offered only where it is the way out.
    if (fallback || strings(m_step.value("blockers"_L1)).contains("biosSession"_L1)) {
        auto *box = new CheckBox(i18nc("@option:check", "I could not start the USB drive in UEFI mode. Repair without it"), this);
        box->setObjectName("repairFallback"_L1);
        box->setChecked(fallback);
        connect(box, &QCheckBox::toggled, this, &StepView::changed);
        layout->addWidget(box);
    }
}

void StepView::showEncryption(QVBoxLayout *layout)
{
    const auto is = [this](QLatin1StringView key) {
        return m_step.value(key).toBool();
    };
    const bool header = is("header"_L1);
    QStringList sentences;
    if (!m_refused || header) {
        if (is("exposed"_L1)) {
            sentences.append(i18nc("@info", "The key that was in the part without encryption is taken away from there, and the password will be asked every time."));
        } else if (is("asksTwice"_L1)) {
            sentences.append(i18nc("@info", "No key is used after the password: the computer will ask it more than once each time that it starts."));
        } else if (is("table"_L1)) {
            sentences.append(i18nc("@info", "The instructions to open the disk are corrected."));
        }
        if (is("key"_L1)) {
            sentences.append(i18nc("@info", "A key is registered in the disk, so that the password is asked only once. Your password stays the same."));
        }
        if (is("convert"_L1)) {
            sentences.append(Texts::careful(ki18nc("@info", "Your password gets a kind of protection that the startup menu understands. It stays the same, but it becomes easier to discover for someone who has the disk and tries many. You will be asked before.")));
        }
        if (is("cryptodisk"_L1)) {
            sentences.append(i18nc("@info", "The startup menu is configured to open the encrypted disk."));
        }
        if (!m_step.value("packages"_L1).toArray().isEmpty()) {
            sentences.append(i18nc("@info", "The program that opens the disk is installed again. A connection to the Internet is needed."));
        }
        if (header) {
            sentences.append(Texts::careful(ki18nc("@info", "Before that, a safety copy of what protects the disk is saved to a USB drive. Keep it in a safe place: together with an old password, it opens the disk even after the password is changed.")));
        }
        if (!m_refused && (is("table"_L1) || is("cryptodisk"_L1) || is("exposed"_L1))) {
            sentences.append(i18nc("@info", "The current settings are saved first, and can be put back later."));
        }
    }
    for (const QString &folder : strings(m_step.value("notFound"_L1))) {
        sentences.append(i18nc("@info", "The encrypted disk of %1 was not found. Check whether it is connected.", Texts::folder(folder)));
    }
    addText(layout, sentences);

    if (header) {
        auto *label = new QLabel(i18nc("@label:listbox", "&USB drive for the safety copy:"), this);
        auto *box = new QComboBox(this);
        box->setObjectName("repairHeader"_L1);
        // Nothing is chosen for the person.
        box->addItem(i18nc("@item:inlistbox no disk chosen yet", "Choose…"), QString());
        const QJsonArray destinations = m_step.value("destinations"_L1).toArray();
        for (const QJsonValue &destination : destinations) {
            box->addItem(partitionName(destination.toObject()), destination.toObject().value("device"_L1).toString());
        }
        box->setCurrentIndex(qMax(0, box->findData(m_step.value("backup"_L1).toString())));
        connect(box, &QComboBox::activated, this, &StepView::changed);
        label->setBuddy(box);
        auto *again = new QPushButton(QIcon::fromTheme(u"view-refresh"_s), i18nc("@action:button", "Look for Disks Again"), this);
        again->setObjectName("repairHeaderAgain"_L1);
        connect(again, &QPushButton::clicked, this, &StepView::changed);
        auto *row = new QHBoxLayout;
        row->addWidget(box, 1);
        row->addWidget(again);
        layout->addWidget(label);
        layout->addLayout(row);
    }
    // The way out for who has no other USB drive.
    if (is("keyOptional"_L1)) {
        auto *box = new CheckBox(i18nc("@option:check", "Do not register a key. The password will be asked more than once at every start"), this);
        box->setObjectName("repairWithoutKey"_L1);
        box->setChecked(is("withoutKey"_L1));
        connect(box, &QCheckBox::toggled, this, &StepView::changed);
        layout->addWidget(box);
    }
}

void StepView::addChoices(QJsonObject &request) const
{
    if (m_repair == "R1"_L1) {
        const auto *force = findChild<QCheckBox *>();
        request.insert(u"force"_s, force && force->isChecked());
    } else if (m_repair == "R8"_L1) {
        const auto *backup = findChild<QComboBox *>();
        const auto *withoutKey = findChild<QCheckBox *>();
        request.insert(u"encryption"_s, QJsonObject{{u"backup"_s, backup ? backup->currentData().toString() : QString()}, {u"withoutKey"_s, withoutKey && withoutKey->isChecked()}});
    } else if (m_repair == "R6"_L1) {
        if (const auto *user = findChild<QComboBox *>()) {
            request.insert(u"user"_s, user->currentData().toString());
        }
    } else if (m_repair == "R2"_L1) {
        QJsonArray items;
        const QList<QCheckBox *> boxes = findChildren<QCheckBox *>();
        for (const QCheckBox *box : boxes) {
            if (box->isChecked()) {
                items.append(box->property("item").toString());
            }
        }
        if (!boxes.isEmpty()) {
            request.insert(u"items"_s, items);
        }
    } else if (m_repair == "R3"_L1) {
        QJsonObject choices;
        const QList<QComboBox *> boxes = findChildren<QComboBox *>();
        for (const QComboBox *box : boxes) {
            choices.insert(box->property("choice").toString(), box->currentData().toString());
        }
        request.insert(u"choices"_s, choices);
    } else if (m_repair == "R5"_L1) {
        if (const auto *efi = findChild<QComboBox *>(); efi && efi->currentIndex() >= 0) {
            request.insert(u"efi"_s, efi->currentData().toString());
        }
        if (const auto *fallback = findChild<QCheckBox *>()) {
            request.insert(u"fallback"_s, fallback->isChecked());
        }
    }
}
}
