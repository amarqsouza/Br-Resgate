#include "mainwindow.h"
#include "preferences.h"
#include "texts.h"

#include <KLocalizedString>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QHeaderView>
#include <QIcon>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QStyleFactory>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>

#include <clocale>

using namespace Qt::StringLiterals;
using namespace Resgate;

// Opens every screen in every language and looks for text that does not fit
// (specs.md, seção 11.1). The answers come from fake-helper.sh, with the cases that fill
// the screens the most. With RESGATE_SCREENSHOTS=<folder>, saves an image of each one.
class TestTranslations : public QObject
{
    Q_OBJECT

    // The smallest screen that is supported is 1024×768, with the panel and the title bar.
    static constexpr QSize Largest{1000, 690};

    QString m_language;
    QStringList m_problems;

    void screen(QWidget *window, const QString &name)
    {
        QTest::qWait(30); // the layouts settle
        const QSize least = window->minimumSizeHint();
        if (least.width() > Largest.width() || least.height() > Largest.height()) {
            m_problems.append(u"%1: needs %2×%3"_s.arg(name).arg(least.width()).arg(least.height()));
        }
        const QList<QWidget *> widgets = window->findChildren<QWidget *>();
        for (const QWidget *widget : widgets) {
            if (!widget->isVisibleTo(window) || widget->window() != window) {
                continue;
            }
            // Qt has no translation for some of the languages.
            const auto *box = qobject_cast<const QDialogButtonBox *>(widget);
            if (box && box->standardButtons() != QDialogButtonBox::NoButton) {
                m_problems.append(u"%1: a button of Qt"_s.arg(name));
            }
            QString text;
            bool cut = false;
            if (const auto *label = qobject_cast<const QLabel *>(widget)) {
                text = label->text();
                cut = label->wordWrap() ? label->height() < label->heightForWidth(label->width()) : label->width() < label->sizeHint().width();
            } else if (const auto *button = qobject_cast<const QAbstractButton *>(widget); button && !button->text().isEmpty()) {
                text = button->text();
                cut = button->sizePolicy().hasHeightForWidth() ? button->height() < button->heightForWidth(button->width())
                                                               : button->width() < button->sizeHint().width() || button->height() < button->fontMetrics().height();
            } else if (const auto *tree = qobject_cast<const QTreeWidget *>(widget)) {
                // The explanations wrap, and need a reasonable width for it.
                text = tree->objectName();
                cut = tree->columnCount() > 2 && tree->columnWidth(1) < 240;
            } else if (const auto *area = qobject_cast<const QScrollArea *>(widget)) {
                text = area->objectName();
                cut = area->widget() && area->widget()->width() > area->viewport()->width();
                if (area->viewport()->height() < 100) {
                    m_problems.append(u"%1: only %2 pixels for %3"_s.arg(name).arg(area->viewport()->height()).arg(text));
                }
            }
            if (cut) {
                m_problems.append(u"%1: cut (%2×%3): %4"_s.arg(name).arg(widget->width()).arg(widget->height()).arg(text));
            }
            if (text.contains(u"(I18N_"_s) || text.contains(u"%1"_s)) {
                m_problems.append(u"%1: argument: %2"_s.arg(name, text));
            }
        }
        if (const QString folder = qEnvironmentVariable("RESGATE_SCREENSHOTS"); !folder.isEmpty()) {
            window->grab().save(QDir(folder).filePath(m_language + u'-' + name + u".png"_s));
        }
    }
    static QPushButton *button(const MainWindow &window, const char *name)
    {
        return window.findChild<QPushButton *>(QLatin1StringView(name));
    }

private Q_SLOTS:
    void screens_data()
    {
        QTest::addColumn<QString>("language");
        const QDir folder(QStringLiteral(LOCALES_PATH));
        const QStringList languages = folder.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        if (languages.isEmpty()) {
            QSKIP("no compiled translations: run packaging/build.sh");
        }
        QTest::newRow("en_US") << u"en_US"_s;
        for (const QString &language : languages) {
            QTest::newRow(qPrintable(language)) << language;
        }
    }

    void screens()
    {
        QFETCH(QString, language);
        m_language = language;
        m_problems.clear();
        KLocalizedString::setLanguages({language});
        QApplication::setFont(QFont(u"Noto Sans"_s, 10));
        Preferences::applyLanguage();
        if (language != "en_US"_L1) {
            QVERIFY2(i18nc("@action:button", "Cancel") != "Cancel"_L1, "the translation is not in use");
        }

        // Until a native speaker checks them, the warnings have the English text too.
        const QString warning = Texts::repairWarning(u"diskFailing"_s);
        const bool bilingual = !Texts::reviewNotice().isEmpty();
        QCOMPARE(warning.contains(u"signs of failure"_s), bilingual || language == "en_US"_L1);
        QCOMPARE(warning.count(u'\n'), bilingual ? 1 : 0);

        // Nothing of one language in the other, not even the names of the places.
        const QStringList errors = Texts::check({{u"id"_s, u"D3"_s}, {u"code"_s, u"needsAttention"_s}, {u"data"_s, QJsonObject{{u"folders"_s, QJsonArray{u"/"_s, u"/home"_s}}}}}).explanation.split(u'\n');
        const QString original = u"There are serious errors in: main system area and personal files. Copy your files to another disk before repairing."_s;
        QCOMPARE(errors.contains(original), bilingual || language == "en_US"_L1);
        const QString count = Texts::careful(ki18ncp("@info", "Attention: %1 file or folder will NOT be copied:", "Attention: %1 files or folders will NOT be copied:"), 2001);
        QCOMPARE(count.contains(u"Attention: 2,001 files or folders will NOT be copied:"_s), bilingual || language == "en_US"_L1);
        QVERIFY(errors.constFirst() == original || !errors.constFirst().contains(u"personal files"_s));

        MainWindow window(new HelperClient(u"/bin/sh"_s, {QStringLiteral(FAKE_HELPER)}));
        window.show();
        QCOMPARE(window.findChild<QLabel *>(u"translationState"_s) != nullptr, bilingual);
        screen(&window, u"01-welcome"_s);

        button(window, "start")->click();
        auto *systems = window.findChild<QListWidget *>(u"systems"_s);
        QTRY_COMPARE(systems->count(), 3);
        screen(&window, u"02-systems"_s);

        button(window, "copy")->click();
        QTRY_VERIFY(button(window, "copyContinue")->isEnabled());
        screen(&window, u"03-copy"_s);
        button(window, "copyContinue")->click();
        QTRY_VERIFY(button(window, "planCopy")->isEnabled() && button(window, "planCopy")->isVisible());
        screen(&window, u"04-copy-plan"_s);
        button(window, "planCopy")->click();
        QTRY_VERIFY(button(window, "copyDone")->isVisible());
        screen(&window, u"05-copy-end"_s);
        button(window, "copyDone")->click();

        systems->setCurrentRow(1);
        button(window, "diagnose")->click();
        auto *dialog = window.findChild<QDialog *>(u"unlockDialog"_s);
        QTRY_VERIFY(dialog->isVisible());
        screen(dialog, u"06-unlock"_s);
        dialog->findChild<QLineEdit *>(u"unlockPassword"_s)->setText(u"x"_s);
        dialog->findChild<QPushButton *>(u"unlockAccept"_s)->click();
        QTRY_VERIFY(!dialog->findChild<QLabel *>(u"unlockStatus"_s)->text().isEmpty() && dialog->findChild<QLineEdit *>(u"unlockPassword"_s)->isEnabled());
        screen(dialog, u"07-unlock-again"_s);

        // The unlocking has no end in the script: another window goes on.
        MainWindow second(new HelperClient(u"/bin/sh"_s, {QStringLiteral(FAKE_HELPER)}));
        second.show();
        button(second, "start")->click();
        QTRY_VERIFY(button(second, "diagnose")->isEnabled());
        button(second, "diagnose")->click();
        QTRY_COMPARE(second.findChild<QTreeWidget *>(u"checks"_s)->topLevelItemCount(), 15);
        screen(&second, u"08-diagnosis"_s);

        button(second, "repairAll")->click();
        auto *accept = second.findChild<QCheckBox *>(u"repairAccept"_s);
        QTRY_VERIFY(accept->isVisible());
        screen(&second, u"09-plan"_s);
        auto *area = second.findChild<QScrollArea *>(u"repairPlan"_s);
        if (qEnvironmentVariableIsSet("RESGATE_SCREENSHOTS")) {
            area->widget()->grab().save(QDir(qEnvironmentVariable("RESGATE_SCREENSHOTS")).filePath(language + u"-10-plan-whole.png"_s));
        }

        accept->setChecked(true);
        for (const QString &name : {u"password"_s, u"passwordRepeated"_s}) {
            second.findChild<QLineEdit *>(name)->setText(u"x"_s);
        }
        second.findChild<QCheckBox *>(u"passwordAllowed"_s)->setChecked(true);
        QVERIFY(button(second, "repairExecute")->isEnabled());
        button(second, "repairExecute")->click();
        for (int number = 1; number <= 3; ++number) {
            QMessageBox *question = nullptr;
            QTRY_VERIFY((question = second.findChild<QMessageBox *>(u"repairQuestion"_s)));
            if (number == 1) {
                screen(&second, u"11-repairing"_s);
            }
            screen(question, u"12-question-%1"_s.arg(number));
            question->reject();
            QTRY_VERIFY(second.findChild<QMessageBox *>(u"repairQuestion"_s) != question);
        }
        QTRY_VERIFY(button(second, "restart")->isVisible() && button(second, "repairAll")->isVisible());
        screen(&second, u"13-result"_s);

        // These two stop the program until they are answered.
        bool asked = false;
        const auto refuse = [this, &asked](const QString &name) {
            QTimer::singleShot(100, this, [this, &asked, name] {
                auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                asked = question && question->buttonRole(question->defaultButton()) == QMessageBox::RejectRole;
                if (question) {
                    screen(question, name);
                    question->reject();
                }
            });
        };
        refuse(u"14-undo"_s);
        button(second, "undo")->click();
        QVERIFY(asked && button(second, "restart")->isVisible());
        button(second, "restart")->click();
        auto *restart = second.findChild<QMessageBox *>(u"restartQuestion"_s);
        QVERIFY(restart);
        screen(restart, u"15-restart"_s);
        restart->reject();

        MainWindow third(new HelperClient(u"/bin/sh"_s, {QStringLiteral(FAKE_HELPER)}));
        third.show();
        button(third, "start")->click();
        QTRY_VERIFY(button(third, "copy")->isEnabled());
        button(third, "copy")->click();
        QTRY_VERIFY(button(third, "copyContinue")->isEnabled());
        button(third, "copyContinue")->click();
        QTRY_VERIFY(button(third, "planCopy")->isEnabled() && button(third, "planCopy")->isVisible());
        button(third, "planCopy")->click();
        asked = false;
        refuse(u"16-stop-copy"_s);
        QVERIFY(!third.close() && asked); // refused: it goes on
        QTRY_VERIFY(button(third, "copyDone")->isVisible());

        QVERIFY2(m_problems.isEmpty(), qPrintable(u'\n' + m_problems.join(u'\n')));
    }
};

int main(int argc, char *argv[])
{
    // gettext gives no translation in the C locale. Any other one does.
    for (const char *locale : {"en_US.UTF-8", "pt_BR.UTF-8"}) {
        if (std::setlocale(LC_ALL, locale)) {
            qputenv("LC_ALL", locale);
        }
    }
    qunsetenv("LANGUAGE");
    QApplication app(argc, argv);
    KLocalizedString::setApplicationDomain(QByteArrayLiteral("br-resgate"));
    KLocalizedString::addDomainLocaleDir(QByteArrayLiteral("br-resgate"), QStringLiteral(LOCALES_PATH));
    // As in the live session, where the margins are larger than the ones of Qt.
    if (QStyleFactory::keys().contains(u"breeze"_s, Qt::CaseInsensitive)) {
        QApplication::setStyle(u"breeze"_s);
    }
    QIcon::setThemeName(u"breeze"_s);
    TestTranslations test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_translations.moc"
