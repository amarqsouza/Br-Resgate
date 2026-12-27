#include "mainwindow.h"
#include "texts.h"

#include <KColorSchemeManager>
#include <KLocalizedString>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>

using namespace Qt::StringLiterals;
using namespace Resgate;

// A shell script in the place of pkexec and the helper.
class TestApp : public QObject
{
    Q_OBJECT

    static HelperClient *client(const QString &script)
    {
        return new HelperClient(u"/bin/sh"_s, {u"-c"_s, script});
    }
    static QString systems(const QString &list)
    {
        return uR"(read l; echo '{"version":1,"id":1,"type":"result","data":{"systems":[)"_s + list + uR"(]}}'; )"_s;
    }
    static QString statusAfterScan(HelperClient *client)
    {
        MainWindow window(client);
        auto *button = window.findChild<QPushButton *>(u"start"_s);
        button->click();
        if (!QTest::qWaitFor([button] { return button->isEnabled(); })) {
            return u"timeout"_s;
        }
        return window.findChild<QLabel *>(u"welcomeStatus"_s)->text();
    }

    const QString BrOs = uR"({"device":"/dev/vda2","uuid":"u","name":"Br OS","version":"13","users":["ana","rui"],"size":1024,"unsupported":""})"_s;
    const QString Encrypted = uR"({"device":"/dev/vda3","name":"","size":1024,"unsupported":"encrypted"})"_s;

    // Goes from the list of systems to the plan and the copy; the script answers from the plan on.
    static QString copyScript(const QString &rest)
    {
        return uR"(read l; case "$l" in *'"type":"folders"'*) ;; *) exit 1;; esac
            echo '{"version":1,"id":2,"type":"result","data":{"homes":[{"name":"ana","folders":["Documentos","Vídeos"],"looseFiles":true},{"name":"rui","folders":["Música"]}],"destinations":[{"device":"/dev/sdb1","uuid":"p","label":"PEN","size":4096,"free":2048}]}}'
            read l; case "$l" in *'"type":"plan"'*) ;; *) exit 1;; esac
            case "$l" in *Música*|*rui*|*Vídeos*) exit 1;; esac
            case "$l" in *'"destinationUuid":"p"'*'"hidden":false'*'"folders":["Documentos"],"home":"ana","looseFiles":true'*) ;; *) exit 1;; esac
            )"_s + rest;
    }
    static void choose(MainWindow &window)
    {
        window.findChild<QPushButton *>(u"start"_s)->click();
        auto *copy = window.findChild<QPushButton *>(u"copy"_s);
        QTRY_VERIFY(copy->isEnabled());
        copy->click();
        auto *folders = window.findChild<QTreeWidget *>(u"copyFolders"_s);
        QTRY_COMPARE(folders->topLevelItemCount(), 2);
        folders->topLevelItem(0)->child(1)->setCheckState(0, Qt::Unchecked);
        folders->topLevelItem(1)->setCheckState(0, Qt::Unchecked);
        QVERIFY(window.findChild<QPushButton *>(u"copyContinue"_s)->isEnabled());
        window.findChild<QPushButton *>(u"copyContinue"_s)->click();
    }
    // Everything that the page of the plan says.
    static QString plan(const MainWindow &window)
    {
        QStringList texts;
        const QList<QLabel *> labels = window.findChild<QScrollArea *>(u"repairPlan"_s)->findChildren<QLabel *>();
        for (const QLabel *label : labels) {
            texts.append(label->text());
        }
        return texts.join(u'\n');
    }
    static QString text(const MainWindow &window, const QString &name)
    {
        return window.findChild<QLabel *>(name)->text();
    }
    const QString Plan = uR"(echo '{"version":1,"id":3,"type":"result","data":{"plan":"x1","folder":"Resgate pc","resuming":false,"files":3,"bytes":2048,"needed":3000,"free":9000,"enough":true,"linksLost":1,"skipped":{"count":2001,"items":[{"path":"ana/a:b","reason":"name"}]}}}'; )"_s;

    // checks: "D8:problem:noLoader:R5 D3:ok:ok"
    static QString diagnosis(int id, const QString &checks, const QString &recommended = {}, const QString &more = {})
    {
        QStringList items;
        const QStringList list = checks.split(u' ');
        for (const QString &check : list) {
            const QStringList parts = check.split(u':');
            items.append(uR"({"id":"%1","status":"%2","code":"%3"%4})"_s.arg(parts.at(0), parts.at(1), parts.at(2), parts.size() > 3 ? uR"(,"repair":"%1")"_s.arg(parts.at(3)) : QString()));
        }
        return uR"(read l; case "$l" in *'"type":"diagnose"'*) ;; *) exit 1;; esac; echo '{"version":1,"id":%1,"type":"result","data":{"repairsBlocked":false,%2"recommended":[%3],"checks":[%4]}}'; )"_s
            .arg(QString::number(id), more, recommended, items.join(u','));
    }
    // Waits for a request that has all the pieces, and gives the answer to it.
    static QString step(const QStringList &pieces, const QString &answer)
    {
        QString script = u"read l; "_s;
        for (const QString &piece : pieces) {
            script += uR"(case "$l" in *'%1'*) ;; *) exit 1;; esac; )"_s.arg(piece);
        }
        return script + u"echo '"_s + QString(answer).remove(u'\n') + u"'; "_s;
    }
    static void examine(MainWindow &window)
    {
        window.findChild<QPushButton *>(u"start"_s)->click();
        auto *button = window.findChild<QPushButton *>(u"diagnose"_s);
        QTRY_VERIFY(button->isEnabled());
        button->click();
    }

    QTemporaryDir m_settings;

private Q_SLOTS:
    void initTestCase()
    {
        // Not the settings of who runs the test.
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_settings.path()));
    }

    void preferences()
    {
        // One more language is only one more file.
        QTemporaryDir locales;
        QVERIFY(QDir(locales.path()).mkpath(u"pt_BR/LC_MESSAGES"_s));
        QFile catalog(locales.filePath(u"pt_BR/LC_MESSAGES/br-resgate.mo"_s));
        QVERIFY(catalog.open(QIODevice::WriteOnly));
        catalog.close();
        KLocalizedString::setApplicationDomain(QByteArrayLiteral("br-resgate"));
        KLocalizedString::addDomainLocaleDir(QByteArrayLiteral("br-resgate"), locales.path());
        // Not the one of the computer that runs the test.
        KLocalizedString::setLanguages({u"en_US"_s});
        const auto restore = qScopeGuard([] {
            KLocalizedString::clearLanguages();
        });
        KColorSchemeManager::instance()->setAutosaveChanges(false);

        MainWindow window(client(u"read l; read l"_s));
        auto *languages = window.findChild<QComboBox *>(u"language"_s);
        QCOMPARE(languages->currentText(), u"English"_s);
        const int portuguese = languages->findData(u"pt_BR"_s);
        QVERIFY(portuguese >= 0);
        QVERIFY(languages->itemText(portuguese).startsWith(u"Portugu"_s));
        QSignalSpy chosen(&window, &MainWindow::languageChosen);
        Q_EMIT languages->activated(languages->currentIndex());
        QCOMPARE(chosen.count(), 0);
        Q_EMIT languages->activated(portuguese);
        QCOMPARE(chosen.count(), 1);
        QCOMPARE(chosen.first().first().toString(), u"pt_BR"_s);

        // Who opens the program can start with Enter.
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        QCOMPARE(window.focusWidget(), window.findChild<QPushButton *>(u"start"_s));

        auto *colors = window.findChild<QComboBox *>(u"colors"_s);
        const auto lightness = [colors](const QString &scheme) {
            Q_EMIT colors->activated(colors->findData(scheme));
            return qApp->palette().color(QPalette::Window).lightness();
        };
        if (colors->count() < 3) {
            QSKIP("no Breeze colors on this computer");
        }
        QVERIFY(lightness(u"BreezeDark"_s) < 100);
        QVERIFY(lightness(u"BreezeLight"_s) > 150);
        // In another language, the library does not know the name that it saved.
        lightness(u"BreezeDark"_s);
        KColorSchemeManager::instance()->activateScheme(KColorSchemeManager::instance()->indexForSchemeId(QString()));
        QVERIFY(KColorSchemeManager::instance()->activeSchemeId().isEmpty());
        const MainWindow another(client(u"read l"_s));
        QCOMPARE(another.findChild<QComboBox *>(u"colors"_s)->currentData().toString(), u"BreezeDark"_s);
        QCOMPARE(KColorSchemeManager::instance()->activeSchemeId(), u"BreezeDark"_s);
        lightness(QString());

        // Not in the middle of something: the program would close.
        QTest::keyClick(window.focusWidget(), Qt::Key_Return);
        QVERIFY(!languages->isEnabled());
    }

    void choice()
    {
        MainWindow window(client(systems(BrOs + u',' + Encrypted) + u"read l"_s));
        window.findChild<QPushButton *>(u"start"_s)->click();
        auto *list = window.findChild<QListWidget *>(u"systems"_s);
        QTRY_COMPARE(list->count(), 2);
        auto *examine = window.findChild<QPushButton *>(u"diagnose"_s);
        // The only supported system is already selected.
        QCOMPARE(list->currentRow(), 0);
        QVERIFY(examine->isEnabled());
        QVERIFY(list->item(0)->text().contains(u"ana"_s));
        list->setCurrentRow(1);
        QVERIFY(list->item(1)->text().contains(u"Encrypted"_s));
        // The password is asked when it is examined.
        QVERIFY(examine->isEnabled());
        QVERIFY(window.findChild<QPushButton *>(u"lock"_s)->isHidden());
    }

    void unlock()
    {
        const QString opened = uR"({"device":"/dev/mapper/luks-x","uuid":"i","name":"Br OS","version":"13","users":["ana"],"size":1000,"unsupported":"","unlocked":true})"_s;
        const auto question = [](int number, const QString &wrong) {
            return uR"(echo '{"version":1,"id":2,"type":"question","question":%1,"code":"unlock","options":[],"data":{"device":"/dev/vda3","size":1024,"model":"SSD","folder":"","wrong":%2}}'; )"_s.arg(QString::number(number), wrong);
        };
        MainWindow window(client(systems(Encrypted) + step({u"\"type\":\"unlock\""_s, u"/dev/vda3"_s}, {}) + question(1, u"false"_s) + step({u"\"type\":\"answer\""_s, u"\"question\":1"_s, u"errada"_s}, {})
                                 + question(2, u"true"_s) + step({u"\"question\":2"_s, u"a senha"_s}, {})
                                 + uR"(echo '{"version":1,"id":2,"type":"result","data":{"systems":[%1],"opened":"/dev/mapper/luks-x"}}'; )"_s.arg(opened)
                                 + diagnosis(5, u"D11:ok:ok D12:problem:noEntry:R8 D15:ok:keyboard"_s, uR"("R8")"_s) + systems(Encrypted).replace("\"id\":1"_L1, "\"id\":6"_L1) + u"read l"_s));
        window.show();
        window.findChild<QPushButton *>(u"start"_s)->click();
        auto *examineButton = window.findChild<QPushButton *>(u"diagnose"_s);
        // The only one: already chosen.
        QTRY_VERIFY(examineButton->isEnabled());
        examineButton->click();
        auto *dialog = window.findChild<QDialog *>(u"unlockDialog"_s);
        auto *password = dialog->findChild<QLineEdit *>(u"unlockPassword"_s);
        auto *accept = dialog->findChild<QPushButton *>(u"unlockAccept"_s);
        QTRY_VERIFY(dialog->isVisible());
        QVERIFY(!accept->isEnabled());
        QCOMPARE(password->echoMode(), QLineEdit::Password);
        password->setText(u"errada"_s);
        accept->click();
        // It leaves the page at once.
        QVERIFY(password->text().isEmpty() && !password->isEnabled());
        QTRY_VERIFY(dialog->findChild<QLabel *>(u"unlockStatus"_s)->text().contains(u"did not open"_s));
        password->setText(u"a senha"_s);
        QTest::keyClick(password, Qt::Key_Return);
        auto *checks = window.findChild<QTreeWidget *>(u"checks"_s);
        QTRY_COMPARE(checks->topLevelItemCount(), 3);
        QVERIFY(!dialog->isVisible());
        QVERIFY(checks->findItems(u"Settings of the encrypted disk"_s, Qt::MatchExactly).size() == 1);
        QVERIFY(checks->topLevelItem(2)->text(1).contains(u"American"_s) || checks->topLevelItem(1)->text(1).contains(u"American"_s));
        // Back in the list, it can be locked again.
        window.findChild<QPushButton *>(u"back"_s)->click();
        auto *lock = window.findChild<QPushButton *>(u"lock"_s);
        QVERIFY(lock->isVisible());
        lock->click();
        QTRY_VERIFY(lock->isHidden());
        QVERIFY(window.findChild<QListWidget *>(u"systems"_s)->item(0)->text().contains(u"Encrypted"_s));
    }

    void unlockCancelled()
    {
        MainWindow window(client(systems(Encrypted) + step({u"\"type\":\"unlock\""_s}, uR"({"version":1,"id":2,"type":"question","question":1,"code":"unlock","options":[],"data":{"wrong":false}})"_s)
                                 + step({u"\"type\":\"cancel\""_s}, uR"({"version":1,"id":2,"type":"error","code":"E_CANCELLED"})"_s) + u"read l"_s));
        window.show();
        window.findChild<QPushButton *>(u"start"_s)->click();
        QTRY_VERIFY(window.findChild<QPushButton *>(u"diagnose"_s)->isEnabled());
        window.findChild<QPushButton *>(u"diagnose"_s)->click();
        auto *dialog = window.findChild<QDialog *>(u"unlockDialog"_s);
        QTRY_VERIFY(dialog->isVisible());
        dialog->reject();
        QTRY_VERIFY(text(window, u"systemStatus"_s).contains(u"stays locked"_s));
        QVERIFY(window.findChild<QPushButton *>(u"diagnose"_s)->isEnabled());
    }

    // R8: the USB drive for the safety copy, the way out without it, and the question.
    void encryption()
    {
        const auto planned = [](int id, const QString &more, const QString &field, const QString &blockers) {
            return uR"({"version":1,"id":%1,"type":"result","data":{"plan":"%6","warnings":[],"%3":[{"repair":"R8","needed":false,"blockers":[%4],"commands":[],"header":true,"key":true,"convert":true,"keyOptional":true,"destinations":[{"device":"/dev/sdb1","label":"PEN","size":1024,"model":"USB"}],"notFound":[]%2}],"%5":[]}})"_s
                .arg(QString::number(id), more, field, blockers, field == "steps"_L1 ? u"refused"_s : u"steps"_s, field == "steps"_L1 ? u"x"_s : QString());
        };
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D15:problem:argon2:R8"_s, uR"("R8")"_s)
                                 + step({u"\"repairs\":[\"R8\"]"_s}, planned(3, {}, u"refused"_s, uR"("chooseBackupDisk")"_s))
                                 + step({u"\"encryption\":{\"backup\":\"/dev/sdb1\",\"withoutKey\":false}"_s}, planned(4, uR"(,"backup":"/dev/sdb1")"_s, u"steps"_s, {}))
                                 + step({u"\"type\":\"execute\""_s}, uR"({"version":1,"id":5,"type":"question","question":1,"code":"convertKey","options":["convert","stop"],"data":{}})"_s)
                                 + step({u"\"answer\":\"stop\""_s}, uR"({"version":1,"id":5,"type":"result","data":{"steps":[{"repair":"R8","state":"failed","code":"E_KEY_REFUSED"}]}})"_s)
                                 + diagnosis(7, u"D15:problem:argon2:R8"_s) + u"read l"_s));
        window.show();
        examine(window);
        auto *button = window.findChild<QPushButton *>(u"repairAll"_s);
        QTRY_VERIFY(button->isVisible());
        button->click();
        QTRY_VERIFY(plan(window).contains(u"Choose the USB drive"_s));
        auto *execute = window.findChild<QPushButton *>(u"repairExecute"_s);
        QVERIFY(!execute->isEnabled());
        auto *drives = window.findChild<QComboBox *>(u"repairHeader"_s);
        QCOMPARE(drives->count(), 2);
        QVERIFY(drives->currentData().toString().isEmpty());
        QVERIFY(!window.findChild<QCheckBox *>(u"repairWithoutKey"_s)->isChecked());
        drives->setCurrentIndex(1);
        Q_EMIT drives->activated(1);
        QTRY_VERIFY(execute->isEnabled());
        QVERIFY(plan(window).contains(u"easier to discover"_s) && plan(window).contains(u"safety copy"_s));
        execute->click();
        const auto question = [&window] {
            return window.findChild<QMessageBox *>(u"repairQuestion"_s);
        };
        QTRY_VERIFY(question());
        question()->reject();
        QTRY_VERIFY(text(window, u"summary"_s).contains(u"chose not to change"_s));
    }

    // Without the Internet, R4 did not install what opens the disk: nothing says that it was repaired.
    void encryptionNotCompleted()
    {
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D13:problem:noPackage:R8"_s, uR"("R8")"_s)
                                 + step({u"\"repairs\":[\"R8\"]"_s}, uR"({"version":1,"id":3,"type":"result","data":{"plan":"p","warnings":[],"refused":[],"steps":[
                                    {"repair":"R8","needed":false,"blockers":[],"commands":[],"packages":["cryptsetup-initramfs"]},{"repair":"R4","needed":true,"blockers":[],"unfinished":false}]}})"_s)
                                 + step({u"\"type\":\"execute\""_s}, uR"({"version":1,"id":4,"type":"result","data":{"steps":[
                                    {"repair":"R8","state":"failed","code":"E_BLOCKED","blocker":"depends","headers":["br-resgate-a.luks"]},{"repair":"R4","state":"failed","code":"E_NETWORK"}]}})"_s)
                                 + diagnosis(5, u"D13:problem:noPackage:R8"_s, uR"("R8")"_s) + u"read l"_s));
        window.show();
        examine(window);
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repairAll"_s)->isVisible());
        window.findChild<QPushButton *>(u"repairAll"_s)->click();
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repairExecute"_s)->isEnabled());
        window.findChild<QPushButton *>(u"repairExecute"_s)->click();
        QTRY_VERIFY(text(window, u"summary"_s).contains(u"no connection to the Internet"_s));
        const QString summary = text(window, u"summary"_s);
        QVERIFY2(!summary.contains(u"was repaired"_s) && summary.contains(u"Not completed: Repair the opening of the encrypted disk. It depends on another repair"_s), qPrintable(summary));
        // The copy was made all the same.
        QVERIFY(summary.contains(u"br-resgate-a.luks"_s));
    }

    void diagnosis()
    {
        // The script answers only if the request names the chosen system.
        MainWindow window(client(systems(BrOs)
                                 + uR"(read l; case "$l" in *'"device":"/dev/vda2"'*'"uuid":"u"'*) ;; *) exit 1;; esac
            echo '{"version":1,"id":2,"type":"progress","step":"filesystem"}'
            echo '{"version":1,"id":2,"type":"result","data":{"repairsBlocked":false,"checks":[
              {"id":"D1","status":"unknown","code":"unavailable"},{"id":"D3","status":"ok","code":"ok"},
              {"id":"D8","status":"problem","code":"noLoader"},{"id":"D5","status":"problem","code":"missing","data":{"entries":[{"mountPoint":"/home"}]}}]}}' | tr -d '\n'; echo; read l)"_s));
        window.findChild<QPushButton *>(u"start"_s)->click();
        auto *examine = window.findChild<QPushButton *>(u"diagnose"_s);
        QTRY_VERIFY(examine->isEnabled());
        examine->click();
        auto *checks = window.findChild<QTreeWidget *>(u"checks"_s);
        QTRY_COMPARE(checks->topLevelItemCount(), 4);
        // Problems in the order of repair, then unknown, then what is right.
        QCOMPARE(checks->topLevelItem(0)->text(0), u"Disks used by the system"_s);
        QVERIFY(checks->topLevelItem(0)->text(1).contains(u"personal files"_s));
        QCOMPARE(checks->topLevelItem(1)->text(0), u"Startup menu"_s);
        QVERIFY(checks->topLevelItem(2)->text(1).startsWith(u"Could not be checked"_s));
        QVERIFY(checks->topLevelItem(3)->text(1).startsWith(u"All right"_s));
        // A long explanation wraps instead of being cut, and shrinks back with a wider window.
        window.show();
        checks->topLevelItem(1)->setText(1, QString(u"word "_s).repeated(80));
        window.resize(500, 600);
        QTRY_VERIFY(checks->visualItemRect(checks->topLevelItem(1)).height() > 4 * checks->fontMetrics().height());
        const int narrow = checks->visualItemRect(checks->topLevelItem(1)).height();
        window.resize(1400, 600);
        QTRY_VERIFY(checks->visualItemRect(checks->topLevelItem(1)).height() < narrow);
        const QString summary = window.findChild<QLabel *>(u"summary"_s)->text();
        QVERIFY(summary.contains(u"2 problems were found."_s));
        QVERIFY(summary.contains(u"1 item could not be checked."_s));
    }

    void cancel()
    {
        MainWindow window(client(systems(BrOs) + uR"(read l; read l; case "$l" in *'"type":"cancel"'*) echo '{"version":1,"id":2,"type":"error","code":"E_CANCELLED"}';; esac; read l)"_s));
        window.findChild<QPushButton *>(u"start"_s)->click();
        auto *examine = window.findChild<QPushButton *>(u"diagnose"_s);
        QTRY_VERIFY(examine->isEnabled());
        examine->click();
        window.findChild<QPushButton *>(u"cancel"_s)->click();
        QTRY_VERIFY(window.findChild<QLabel *>(u"summary"_s)->text().contains(u"cancelled"_s));
        QVERIFY(window.findChild<QPushButton *>(u"back"_s)->isEnabled());
    }

    void mountedDiskAsksFirst()
    {
        MainWindow window(client(systems(BrOs) + uR"(read l; echo '{"version":1,"id":2,"type":"error","code":"E_MOUNTED","data":{"devices":["/dev/nonexistent"]}}'; read l)"_s));
        window.findChild<QPushButton *>(u"start"_s)->click();
        auto *examine = window.findChild<QPushButton *>(u"diagnose"_s);
        QTRY_VERIFY(examine->isEnabled());
        examine->click();
        QTRY_VERIFY(window.findChild<QMessageBox *>(u"unmountQuestion"_s));
        window.findChild<QMessageBox *>(u"unmountQuestion"_s)->reject();
        QVERIFY(window.findChild<QLabel *>(u"summary"_s)->text().contains(u"in use"_s));
    }

    void copy()
    {
        MainWindow window(client(systems(BrOs) + copyScript(Plan + uR"(read l; case "$l" in *'"plan":"x1"'*) ;; *) exit 1;; esac
            echo '{"version":1,"id":4,"type":"progress","step":"copy","data":{"done":1024,"total":2048}}'; sleep 0.5
            echo '{"version":1,"id":4,"type":"result","data":{"folder":"Resgate pc","bytes":2048,"failed":{"count":1,"items":[{"path":"ana/ruim","reason":"error"}]}}}'; read l)"_s)));
        choose(window);
        auto *go = window.findChild<QPushButton *>(u"planCopy"_s);
        QTRY_VERIFY(text(window, u"planText"_s).contains(u"3 files will be copied"_s));
        QVERIFY(text(window, u"planWarning"_s).contains(u"2,001 files or folders will NOT"_s));
        QCOMPARE(window.findChild<QListWidget *>(u"planSkipped"_s)->count(), 2); // one listed, "and 2,000 more"
        go->click();
        QTRY_VERIFY(text(window, u"copyText"_s).contains(u"1.0 KiB of 2.0 KiB"_s));
        QTRY_VERIFY(text(window, u"copyText"_s).contains(u"can be removed now"_s));
        QCOMPARE(window.findChild<QListWidget *>(u"copyFailed"_s)->count(), 1);
    }

    void copyWithoutSpace()
    {
        MainWindow window(client(systems(BrOs) + copyScript(uR"(echo '{"version":1,"id":3,"type":"result","data":{"plan":"","files":3,"bytes":2048,"needed":3000,"free":900,"enough":false}}'; read l)"_s)));
        choose(window);
        QTRY_VERIFY(text(window, u"planText"_s).contains(u"not enough space"_s));
        QVERIFY(!window.findChild<QPushButton *>(u"planCopy"_s)->isEnabled());
    }

    void copyInterrupted()
    {
        // The helper disappears in the middle: never "finished".
        MainWindow window(client(systems(BrOs) + copyScript(Plan + u"read l; exit 1"_s)));
        choose(window);
        auto *go = window.findChild<QPushButton *>(u"planCopy"_s);
        QTRY_VERIFY(text(window, u"planText"_s).contains(u"3 files"_s));
        go->click();
        QTRY_VERIFY(text(window, u"copyText"_s).contains(u"stopped before the end"_s));
        QVERIFY(!window.findChild<QPushButton *>(u"copyRetry"_s)->isHidden());
    }

    void repair()
    {
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D8:problem:noLoader:R5"_s, uR"("R5")"_s)
                                 + step({uR"("repairs":["R5"])"_s}, uR"({"version":1,"id":3,"type":"result","data":{"plan":"p1","warnings":["diskFailing"],"refused":[],
                                    "steps":[{"repair":"R5","blockers":[],"uefi":true,"efi":"/dev/vda1","entry":true,"windows":true}]}})"_s)
                                 + step({uR"("plan":"p1")"_s}, uR"({"version":1,"id":4,"type":"progress","step":"grubInstall"})"_s)
                                 + uR"(sleep 0.5; echo '{"version":1,"id":4,"type":"result","data":{"steps":[{"repair":"R5","state":"done","entryFailed":false}]}}'; )"_s
                                 + diagnosis(5, u"D8:ok:ok"_s, {}, uR"("undo":{"name":"20260102-030405","repair":"R5","date":"2026-01-02T03:04:05Z","state":"done"},)"_s) + u"read l"_s));
        examine(window);
        auto *execute = window.findChild<QPushButton *>(u"repairExecute"_s);
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repair-D8"_s));
        // The one of the list is enough.
        QVERIFY(window.findChild<QPushButton *>(u"repair"_s)->isHidden());
        QVERIFY(window.findChild<QPushButton *>(u"undo"_s)->isHidden());
        window.findChild<QPushButton *>(u"repair-D8"_s)->click();
        QTRY_VERIFY(plan(window).contains(u"/dev/vda1"_s));
        QVERIFY(plan(window).contains(u"Windows"_s));
        // A failing disk: only after the extra confirmation.
        QVERIFY(text(window, u"repairWarning"_s).contains(u"signs of failure"_s));
        QVERIFY(!execute->isEnabled());
        window.findChild<QCheckBox *>(u"repairAccept"_s)->setChecked(true);
        QVERIFY(execute->isEnabled());
        execute->click();
        QTRY_VERIFY(text(window, u"repairText"_s).contains(u"Installing the program that starts"_s));
        QVERIFY(window.findChild<QPushButton *>(u"repairBack"_s)->isHidden());
        QVERIFY(window.findChild<QPushButton *>(u"repairStop"_s)->isHidden()); // there is no other to stop before
        // Examined again, with the before and the after.
        auto *checks = window.findChild<QTreeWidget *>(u"checks"_s);
        QTRY_VERIFY(checks->topLevelItemCount() == 1 && checks->topLevelItem(0)->text(1).startsWith(u"Repaired"_s));
        QVERIFY(text(window, u"summary"_s).contains(u"was repaired"_s));
        QVERIFY(!text(window, u"summary"_s).contains(u"Nothing on the disk was changed"_s));
        QVERIFY(!window.findChild<QPushButton *>(u"undo"_s)->isHidden());
        QVERIFY(!window.findChild<QPushButton *>(u"restart"_s)->isHidden());
        // The startup can be repaired even without a problem.
        QVERIFY(!window.findChild<QPushButton *>(u"repair"_s)->isHidden());
        QVERIFY(window.findChild<QPushButton *>(u"repairAll"_s)->isHidden());
    }

    void repairBlocked()
    {
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D8:problem:noLoader:R5"_s, uR"("R5")"_s)
                                 + step({}, uR"({"version":1,"id":3,"type":"result","data":{"plan":"","steps":[],"refused":[{"repair":"R5","blockers":["biosSession"],"uefi":true}]}})"_s)
                                 + step({uR"("fallback":true)"_s}, uR"({"version":1,"id":4,"type":"result","data":{"plan":"p","refused":[],"steps":[{"repair":"R5","blockers":[],"uefi":true,"fallback":true}]}})"_s) + u"read l"_s));
        examine(window);
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repair-D8"_s));
        window.findChild<QPushButton *>(u"repair-D8"_s)->click();
        QTRY_VERIFY(window.findChild<QCheckBox *>(u"repairFallback"_s));
        QVERIFY(plan(window).contains(u"mentions UEFI"_s));
        QVERIFY(!window.findChild<QPushButton *>(u"repairExecute"_s)->isEnabled());
        window.findChild<QCheckBox *>(u"repairFallback"_s)->setChecked(true);
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repairExecute"_s)->isEnabled());
        QVERIFY(window.findChild<QCheckBox *>(u"repairFallback"_s)->isChecked());
    }

    void sequence()
    {
        const QString Steps = uR"("refused":[{"repair":"R5","blockers":["biosSession"],"uefi":true}],"steps":[
            {"repair":"R1","blockers":[],"folders":["/","/home"],"attention":[]},
            {"repair":"R2","blockers":[],"items":[{"id":"packages","bytes":1048576,"selected":true,"kernels":[]},{"id":"kernels","bytes":2097152,"selected":%1,"kernels":["6.1","6.2"]}],
              "places":[{"place":"/","free":1024,"after":4194304,"enough":false}],"largest":[{"path":"ana/Vídeos","bytes":1073741824}]},
            {"repair":"R3","blockers":[],"changes":[{"mountPoint":"none","swap":true,"optional":false,"partition":{"device":"/dev/vda5","size":1024,"label":"","model":""}},{"mountPoint":"/dados","optional":true}],"notFound":[],"resume":true,
              "choices":[{"id":"4","mountPoint":"/home","chosen":"%2","candidates":[{"device":"/dev/vda4","label":"casa","size":1024,"model":"","contents":["ana"]},{"device":"/dev/vda6","label":"","size":1024,"model":"","contents":[]}]}]},
            {"repair":"R4","blockers":[],"unfinished":true,"needed":true,"packages":3,"kernels":[]}])"_s;
        const auto planned = [&](int id, const QString &kernels, const QString &chosen) {
            return uR"({"version":1,"id":%1,"type":"result","data":{"plan":"p%1","warnings":[],)"_s.arg(id) + Steps.arg(kernels, chosen) + u"}}"_s;
        };
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D3:problem:fixable:R1 D4:problem:full:R2 D5:problem:missing:R3 D6:problem:incomplete:R4 D8:ok:ok"_s, uR"("R1","R2","R3","R4")"_s)
                                 + step({uR"("repairs":["R1","R2","R3","R4"])"_s}, planned(3, u"true"_s, {}))
                                 + step({uR"("items":["packages"])"_s, uR"("choices":{"4":""})"_s}, planned(4, u"false"_s, {}))
                                 + step({uR"("items":["packages"])"_s, uR"("choices":{"4":"/dev/vda6"})"_s}, planned(5, u"false"_s, u"/dev/vda6"_s))
                                 + step({uR"("plan":"p5")"_s}, uR"({"version":1,"id":6,"type":"progress","step":"repair","data":{"repair":"R1","index":0}})"_s)
                                 + uR"(echo '{"version":1,"id":6,"type":"progress","step":"diskErrors","data":{"folder":"/home"}}'; sleep 0.3
                                    echo '{"version":1,"id":6,"type":"progress","step":"repaired","data":{"repair":"R1","index":0,"ok":true}}'
                                    echo '{"version":1,"id":6,"type":"progress","step":"repair","data":{"repair":"R2","index":1}}'; sleep 0.3; )"_s
                                 + step({uR"("type":"cancel")"_s}, uR"({"version":1,"id":7,"type":"result","data":{}})"_s)
                                 + uR"(echo '{"version":1,"id":6,"type":"result","data":{"steps":[{"repair":"R1","state":"done"},{"repair":"R2","state":"done","freed":1048576},
                                    {"repair":"R3","state":"notDone"},{"repair":"R4","state":"failed","code":"E_PACKAGES","packages":["a","b"]}]}}' | tr -d '\n'; echo; )"_s
                                 + diagnosis(8, u"D3:ok:ok D4:problem:full:R2"_s, uR"("R2")"_s) + u"read l"_s));
        examine(window);
        auto *all = window.findChild<QPushButton *>(u"repairAll"_s);
        QTRY_VERIFY(!all->isHidden());
        QVERIFY(window.findChild<QPushButton *>(u"repair-D3"_s) && window.findChild<QPushButton *>(u"repair-D6"_s) && !window.findChild<QPushButton *>(u"repair-D8"_s));
        all->click();
        QTRY_VERIFY(plan(window).contains(u"1. Correct the organization of the files"_s));
        const QString text = plan(window);
        // The first repair writes to the disk of the personal files.
        QVERIFY(window.findChild<QLabel *>(u"repairText"_s)->isHidden());
        QVERIFY2(text.contains(u"main system area"_s) && text.contains(u"personal files are corrected"_s), qPrintable(text));
        QVERIFY(text.contains(u"ana/Vídeos (1.0 GiB)"_s) && text.contains(u"still be little"_s));
        QVERIFY(text.contains(u"no longer waits for the disk of /dados"_s) && text.contains(u"swap space: 1.0 KiB, /dev/vda5"_s));
        QVERIFY(text.contains(u"4. Finish the interrupted update"_s) && text.contains(u"The other repairs depend on this one."_s));
        QVERIFY(text.contains(u"What Cannot Be Repaired Now"_s) && text.contains(u"mentions UEFI"_s));
        // Each choice makes a new plan.
        window.findChild<QCheckBox *>(u"item-kernels"_s)->setChecked(false);
        QCoreApplication::processEvents();
        QTRY_VERIFY(window.findChild<QCheckBox *>(u"item-kernels"_s) && !window.findChild<QCheckBox *>(u"item-kernels"_s)->isChecked() && window.findChild<QPushButton *>(u"repairExecute"_s)->isEnabled());
        auto *home = window.findChild<QComboBox *>(u"choice-4"_s);
        QCOMPARE(home->currentIndex(), 0); // nothing is chosen for the person
        QVERIFY(home->itemText(1).contains(u"casa"_s) && home->itemText(1).contains(u"with ana"_s));
        home->setCurrentIndex(2);
        Q_EMIT home->activated(2);
        // The old plan is no longer valid as soon as something else is chosen.
        QCoreApplication::processEvents();
        QVERIFY(!window.findChild<QPushButton *>(u"repairExecute"_s)->isEnabled());
        QTRY_COMPARE(window.findChild<QComboBox *>(u"choice-4"_s)->currentIndex(), 2);
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repairExecute"_s)->isEnabled());
        window.findChild<QPushButton *>(u"repairExecute"_s)->click();
        auto *states = window.findChild<QTreeWidget *>(u"repairStates"_s);
        QCOMPARE(states->topLevelItemCount(), 4);
        QTRY_COMPARE(states->topLevelItem(0)->text(1), u"In progress"_s);
        QCOMPARE(states->topLevelItem(3)->text(1), u"Waiting"_s);
        QTRY_VERIFY(this->text(window, u"repairText"_s).contains(u"personal files"_s));
        QTRY_COMPARE(states->topLevelItem(1)->text(1), u"In progress"_s);
        QCOMPARE(states->topLevelItem(0)->text(1), u"Done"_s);
        auto *stop = window.findChild<QPushButton *>(u"repairStop"_s);
        QVERIFY(!stop->isHidden() && stop->isEnabled());
        stop->click();
        QVERIFY(!stop->isEnabled());
        QTRY_VERIFY(this->text(window, u"summary"_s).contains(u"1.0 MiB of space was freed"_s));
        const QString summary = this->text(window, u"summary"_s);
        QVERIFY(summary.contains(u"Not done: Correct the list of disks."_s));
        QVERIFY(summary.contains(u"Not completed: Finish the interrupted update. These programs could not be finished: a, b."_s));
        auto *checks = window.findChild<QTreeWidget *>(u"checks"_s);
        QVERIFY(checks->topLevelItem(1)->text(1).startsWith(u"Repaired"_s));
        QVERIFY(checks->topLevelItem(0)->text(1).startsWith(u"Problem"_s));
    }

    void questions()
    {
        const QString Ask = uR"({"version":1,"id":4,"type":"question","question":%1,"code":"%2","data":%3,"options":["a","b"]})"_s;
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D6:problem:incomplete:R4"_s, uR"("R4")"_s)
                                 + step({uR"("repairs":["R4"])"_s}, uR"({"version":1,"id":3,"type":"result","data":{"plan":"p","refused":[],"steps":[{"repair":"R4","blockers":[],"unfinished":true}]}})"_s)
                                 + step({uR"("type":"execute")"_s}, Ask.arg(u"1"_s, u"network"_s, uR"({"count":3,"bytes":2048})"_s))
                                 + step({uR"("question":1)"_s, uR"("answer":"retry")"_s}, Ask.arg(u"2"_s, u"removePackages"_s, uR"({"packages":["x","y"]})"_s))
                                 + step({uR"("question":2)"_s, uR"("answer":"stop")"_s}, uR"({"version":1,"id":4,"type":"result","data":{"steps":[{"repair":"R4","state":"failed","code":"E_PACKAGES_REFUSED"}]}})"_s)
                                 + diagnosis(7, u"D6:problem:incomplete:R4"_s, uR"("R4")"_s) + u"read l"_s));
        examine(window);
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repair-D6"_s));
        window.findChild<QPushButton *>(u"repair-D6"_s)->click();
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repairExecute"_s)->isEnabled());
        window.findChild<QPushButton *>(u"repairExecute"_s)->click();
        const auto question = [&window] {
            return window.findChild<QMessageBox *>(u"repairQuestion"_s);
        };
        QTRY_VERIFY(question());
        QVERIFY(question()->text().contains(u"3 files (2.0 KiB)"_s));
        // The safe answer is the one of the Enter key.
        QCOMPARE(question()->buttonRole(question()->defaultButton()), QMessageBox::RejectRole);
        const auto press = [&question](QMessageBox::ButtonRole role) {
            const QList<QAbstractButton *> buttons = question()->buttons();
            for (QAbstractButton *button : buttons) {
                if (question()->buttonRole(button) == role) {
                    button->click();
                    return;
                }
            }
        };
        press(QMessageBox::AcceptRole);
        QTRY_VERIFY(question() && question()->informativeText() == "x, y"_L1);
        // Closing the window is a refusal.
        question()->close();
        QTRY_VERIFY(text(window, u"summary"_s).contains(u"removal of programs was refused"_s));
    }

    void password()
    {
        const auto planned = [](int id, const QString &user, const QString &list) {
            return uR"({"version":1,"id":%1,"type":"result","data":{"plan":"%2","warnings":[],"steps":[%3],"refused":[%4]}})"_s
                .arg(QString::number(id), user.isEmpty() ? QString() : u"p"_s, user.isEmpty() ? QString() : list, user.isEmpty() ? list : QString());
        };
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D8:ok:ok"_s)
                                 + step({uR"("repairs":["R6"])"_s}, planned(3, {}, uR"({"repair":"R6","blockers":["chooseUser"],"users":["ana","rui"],"user":""})"_s))
                                 + step({uR"("user":"rui")"_s}, planned(4, u"rui"_s, uR"({"repair":"R6","blockers":[],"users":["ana","rui"],"user":"rui","commands":["chroot: /usr/sbin/chpasswd"]})"_s))
                                 // The password is in none of the requests, only in the answer.
                                 + uR"(read l; case "$l" in *novasenha*) exit 1;; *'"plan":"p"'*) ;; *) exit 1;; esac; )"_s
                                 + uR"(echo '{"version":1,"id":5,"type":"question","question":1,"code":"newPassword","data":{"user":"rui"},"options":[],"secret":true}'; )"_s
                                 + step({uR"("answer":"novasenha")"_s}, uR"({"version":1,"id":5,"type":"result","data":{"steps":[{"repair":"R6","state":"done","expired":false}]}})"_s)
                                 + diagnosis(7, u"D8:ok:ok"_s) + u"read l"_s));
        examine(window);
        QTRY_VERIFY(!window.findChild<QPushButton *>(u"password-reset"_s)->isHidden());
        window.findChild<QPushButton *>(u"password-reset"_s)->click();
        QTRY_VERIFY(window.findChild<QComboBox *>(u"passwordUser"_s));
        QVERIFY(!window.findChild<QLineEdit *>(u"password"_s));
        auto *user = window.findChild<QComboBox *>(u"passwordUser"_s);
        user->setCurrentIndex(2);
        Q_EMIT user->activated(2);
        QTRY_VERIFY(window.findChild<QLineEdit *>(u"password"_s));
        auto *execute = window.findChild<QPushButton *>(u"repairExecute"_s);
        auto *first = window.findChild<QLineEdit *>(u"password"_s);
        auto *second = window.findChild<QLineEdit *>(u"passwordRepeated"_s);
        QCOMPARE(first->echoMode(), QLineEdit::Password);
        QVERIFY(plan(window).contains(u"KWallet"_s));
        QVERIFY(!plan(window).contains(u"chpasswd"_s)); // only in the advanced mode
        first->setText(u"novasenha"_s);
        second->setText(u"novasenh"_s);
        window.findChild<QCheckBox *>(u"passwordAllowed"_s)->setChecked(true);
        QVERIFY(!execute->isEnabled());
        QVERIFY(text(window, u"passwordStatus"_s).contains(u"different"_s));
        second->setText(u"novasenha"_s);
        QVERIFY(execute->isEnabled() && text(window, u"passwordStatus"_s).isEmpty());
        window.findChild<QCheckBox *>(u"passwordAllowed"_s)->setChecked(false);
        QVERIFY(!execute->isEnabled());
        window.findChild<QCheckBox *>(u"passwordAllowed"_s)->setChecked(true);
        window.findChild<QCheckBox *>(u"passwordShow"_s)->setChecked(true);
        QCOMPARE(second->echoMode(), QLineEdit::Normal);
        execute->click();
        QTRY_VERIFY(text(window, u"summary"_s).contains(u"The password was changed."_s));
        QVERIFY(!window.findChild<QLineEdit *>(u"password"_s) || window.findChild<QLineEdit *>(u"password"_s)->text().isEmpty());
    }

    void advancedMode()
    {
        MainWindow window(client(systems(BrOs) + uR"(echo '{"version":1,"id":1,"type":"log","data":{"kind":"command","number":1,"text":"/usr/bin/lsblk","inside":false}}'; )"_s
                                 + uR"(read l; echo '{"version":1,"id":2,"type":"log","data":{"kind":"command","number":2,"text":"/usr/sbin/update-grub","inside":true}}'
                                    echo '{"version":1,"id":2,"type":"log","data":{"kind":"output","number":2,"text":"Found linux"}}'; echo '{"version":1,"id":2,"type":"log","data":{"kind":"end","number":2,"exitCode":4,"failure":""}}'
                                    echo '{"version":1,"id":2,"type":"result","data":{"repairsBlocked":false,"recommended":[],"checks":[{"id":"D3","status":"problem","code":"needsAttention","data":{"folders":["/"]},"advancedRepair":"R1"}]}}'; )"_s
                                 + step({uR"("repairs":["R1"])"_s, uR"("advanced":true)"_s}, uR"({"version":1,"id":3,"type":"result","data":{"plan":"","warnings":[],"steps":[],"refused":[{"repair":"R1","blockers":["needsAttention"],"folders":[],"attention":["/"],"force":false}]}})"_s)
                                 + step({uR"("force":true)"_s}, uR"({"version":1,"id":4,"type":"result","data":{"plan":"p","warnings":["mayLoseFiles"],"refused":[],"steps":[{"repair":"R1","blockers":[],"folders":[],"attention":["/"],"force":true,"commands":["/usr/sbin/e2fsck -f -y /dev/vda2"]}]}})"_s)
                                 + uR"(read l; case "$l" in *force*|*advanced*) exit 1;; esac; echo '{"version":1,"id":5,"type":"result","data":{"plan":"","warnings":[],"steps":[],"refused":[{"repair":"R1","blockers":["needsAttention"],"attention":["/"]}]}}'; read l)"_s));
        window.show();
        auto *log = window.findChild<QPlainTextEdit *>(u"log"_s);
        QVERIFY(log->isHidden());
        examine(window);
        auto *checks = window.findChild<QTreeWidget *>(u"checks"_s);
        QTRY_COMPARE(checks->topLevelItemCount(), 1);
        QVERIFY(!window.findChild<QPushButton *>(u"repair-D3"_s));
        QVERIFY(!checks->topLevelItem(0)->text(1).contains(u"needsAttention"_s));
        window.findChild<QCheckBox *>(u"advanced"_s)->setChecked(true);
        // What happened before choosing the mode is there too.
        QVERIFY(!log->isHidden());
        QCOMPARE(log->toPlainText().trimmed(), u"# /usr/bin/lsblk\nchroot# /usr/sbin/update-grub\nFound linux\n→ 4"_s);
        QVERIFY(checks->topLevelItem(0)->text(1).contains(uR"(D3: needsAttention {"folders":["/"]})"_s));
        QVERIFY(window.findChild<QPushButton *>(u"repair-D3"_s));
        window.findChild<QPushButton *>(u"repair-D3"_s)->click();
        QTRY_VERIFY(window.findChild<QCheckBox *>(u"repairForce"_s));
        auto *execute = window.findChild<QPushButton *>(u"repairExecute"_s);
        QVERIFY(!execute->isEnabled());
        window.findChild<QCheckBox *>(u"repairForce"_s)->setChecked(true);
        QTRY_VERIFY(plan(window).contains(u"e2fsck -f -y /dev/vda2"_s));
        QVERIFY(plan(window).contains(u"lost+found"_s));
        // The risk has to be accepted.
        QVERIFY(text(window, u"repairWarning"_s).contains(u"files disappear"_s) && !execute->isEnabled());
        window.findChild<QCheckBox *>(u"repairAccept"_s)->setChecked(true);
        QVERIFY(execute->isEnabled());
        // Leaving the mode takes away what only it offers.
        window.findChild<QCheckBox *>(u"advanced"_s)->setChecked(false);
        QTRY_VERIFY(!window.findChild<QCheckBox *>(u"repairForce"_s) && !execute->isEnabled());
        QVERIFY(log->isHidden() && !plan(window).contains(u"e2fsck"_s));
    }

    void report()
    {
        QTemporaryDir folder;
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D8:problem:noLoader:R5"_s, uR"("R5")"_s)
                                 + step({uR"("type":"report")"_s}, uR"({"version":1,"id":3,"type":"result","data":{"text":"technical part"}})"_s)
                                 + step({uR"("type":"report")"_s}, uR"({"version":1,"id":4,"type":"error","code":"E_BUSY"})"_s) + u"read l"_s));
        examine(window);
        auto *button = window.findChild<QPushButton *>(u"report"_s);
        QTRY_VERIFY(!button->isHidden() && button->isEnabled() && window.findChild<QTreeWidget *>(u"checks"_s)->topLevelItemCount() == 1);
        // Nothing was repaired: there is no reason to restart.
        QVERIFY(window.findChild<QPushButton *>(u"restart"_s)->isHidden());
        for (const QString &name : {u"a.txt"_s, u"b.txt"_s}) {
            button->click();
            QTRY_VERIFY(window.findChild<QFileDialog *>(u"reportDialog"_s));
            auto *dialog = window.findChild<QFileDialog *>(u"reportDialog"_s);
            QVERIFY(dialog->selectedFiles().constFirst().endsWith(u".txt"_s));
            Q_EMIT dialog->fileSelected(folder.filePath(name));
            delete dialog;
            delete window.findChild<QMessageBox *>(u"reportMessage"_s);
        }
        QFile file(folder.filePath(u"a.txt"_s));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray saved = file.readAll();
        QVERIFY2(saved.contains("Examination of Br OS 13") && saved.contains("Startup menu: Problem found. The program that shows") && saved.contains("technical part"), saved.constData());
        // Without the helper, what the window knows is saved all the same.
        QFile second(folder.filePath(u"b.txt"_s));
        QVERIFY(second.open(QIODevice::ReadOnly) && second.readAll().contains("Startup menu: Problem found"));
        button->click();
    }

    void repairFailed()
    {
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D8:problem:noLoader:R5"_s, uR"("R5")"_s)
                                 + step({}, uR"({"version":1,"id":3,"type":"result","data":{"plan":"p","refused":[],"steps":[{"repair":"R5","blockers":[],"uefi":true}]}})"_s)
                                 + step({}, uR"({"version":1,"id":4,"type":"result","data":{"steps":[{"repair":"R5","state":"failed","code":"E_REPAIR_FAILED"}]}})"_s)
                                 + diagnosis(5, u"D8:problem:noLoader:R5"_s, uR"("R5")"_s) + u"read l"_s));
        examine(window);
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repair-D8"_s));
        window.findChild<QPushButton *>(u"repair-D8"_s)->click();
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repairExecute"_s)->isEnabled());
        window.findChild<QPushButton *>(u"repairExecute"_s)->click();
        QTRY_VERIFY(text(window, u"summary"_s).contains(u"put back as it was"_s));
        QVERIFY(text(window, u"summary"_s).contains(u"1 problem"_s));
    }

    void helperDisappears()
    {
        // In the middle of a repair: never "finished", and what can be done is said.
        MainWindow window(client(systems(BrOs) + diagnosis(2, u"D8:problem:noLoader:R5"_s, uR"("R5")"_s)
                                 + step({}, uR"({"version":1,"id":3,"type":"result","data":{"plan":"p","refused":[],"steps":[{"repair":"R5","blockers":[],"uefi":true}]}})"_s) + u"read l; exit 1"_s));
        examine(window);
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repair-D8"_s));
        window.findChild<QPushButton *>(u"repair-D8"_s)->click();
        QTRY_VERIFY(window.findChild<QPushButton *>(u"repairExecute"_s)->isEnabled());
        window.findChild<QPushButton *>(u"repairExecute"_s)->click();
        // The new examination starts the helper again, which here is the same script.
        QTRY_VERIFY(window.findChild<QStackedWidget *>()->currentIndex() == 2);
        QVERIFY(!text(window, u"summary"_s).contains(u"was repaired"_s));
    }

    void failures()
    {
        const QString denied = u"Permission to examine the disks was not granted."_s;
        const QString generic = u"The disks could not be examined. Nothing was changed."_s;
        QCOMPARE(statusAfterScan(client(u"exit 126"_s)), denied);
        QCOMPARE(statusAfterScan(client(u"exit 127"_s)), denied);
        QCOMPARE(statusAfterScan(client(u"exit 1"_s)), generic);
        QCOMPARE(statusAfterScan(new HelperClient(u"/nonexistent"_s, {})), generic);
        QCOMPARE(statusAfterScan(client(uR"(read l; echo '{"version":1,"id":1,"type":"error","code":"E_NOT_LIVE"}'; read l)"_s)),
                 u"This program only works from the Br OS USB drive."_s);
    }

    void startsAgainAfterFailure()
    {
        HelperClient *helper = client(u"exit 126"_s);
        QSignalSpy failed(helper, &HelperClient::failed);
        helper->request(u"scan"_s);
        QTRY_COMPARE(failed.count(), 1);
        helper->request(u"scan"_s);
        QTRY_COMPARE(failed.count(), 2);
        delete helper;
    }
};

QTEST_MAIN(TestApp)
#include "tst_app.moc"
