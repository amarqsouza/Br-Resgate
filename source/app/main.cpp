#include "helperclient.h"
#include "livesystem.h"
#include "mainwindow.h"
#include "preferences.h"
#include "widgets.h"

#include <KAboutData>
#include <KLocalizedString>

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QIcon>

using namespace Qt::StringLiterals;

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    // Before the first i18n() call: dist/ and /opt/br-resgate have locales/ next to bin/.
    KLocalizedString::setApplicationDomain(QByteArrayLiteral("br-resgate"));
    KLocalizedString::addDomainLocaleDir(QByteArrayLiteral("br-resgate"), QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../locales"_L1));
    Resgate::Preferences::applyLanguage();

    KAboutData about(u"br-resgate"_s, u"Br Resgate"_s, QStringLiteral(BR_RESGATE_VERSION), i18nc("@info application description", "Repairs an installed system"), KAboutLicense::GPL_V3);
    about.setLicense(KAboutLicense::GPL_V3, KAboutLicense::OrLaterVersions);
    about.setDesktopFileName(u"com.br_os.resgate"_s);
    KAboutData::setApplicationData(about);
    QApplication::setWindowIcon(QIcon::fromTheme(u"com.br_os.resgate"_s));

    QCommandLineParser parser;
    about.setupCommandLine(&parser);
    parser.process(app);
    about.processCommandLine(&parser);

    // specs.md, seção 3: outside the live session, explain and close.
    if (!Resgate::LiveSystem::isCurrentSystemLive()) {
        Resgate::inform(nullptr,
                        i18nc("@title:window", "Repair an Installed System"),
                        i18nc("@info", "This program only works from the Br OS USB drive. Start the computer from the USB drive and open it again."));
        return 1;
    }

    Resgate::MainWindow window(new Resgate::HelperClient);
    QObject::connect(&window, &Resgate::MainWindow::languageChosen, &window, [&window](const QString &code) {
        if (Resgate::Preferences::restart(code)) {
            window.close();
        }
    });
    window.show();
    return app.exec();
}
