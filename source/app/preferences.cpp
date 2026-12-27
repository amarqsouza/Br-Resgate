#include "preferences.h"

#include <KColorSchemeManager>
#include <KColorSchemeModel>
#include <KConfigGroup>
#include <KLocalizedString>
#include <KSharedConfig>

#include <QAbstractItemModel>
#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLocale>
#include <QProcess>

#include <algorithm>
#include <clocale>

using namespace Qt::StringLiterals;

namespace Resgate
{
namespace
{
// How KI18n calls the language of the source code.
constexpr QLatin1String SourceLanguage("en_US");

// Each one in itself: who chooses may not read the current one.
QString languageName(const QString &code)
{
    if (code == SourceLanguage) {
        return u"English"_s;
    }
    if (code == "es"_L1) {
        // Qt would say that it is the one of Spain.
        return u"Español"_s;
    }
    const QLocale locale(code);
    QString name = locale.nativeLanguageName();
    if (name.isEmpty()) {
        return code;
    }
    name[0] = name.at(0).toUpper();
    return code.contains(u'_') ? u"%1 (%2)"_s.arg(name, locale.nativeTerritoryName()) : name;
}

// From fonts-noto-core and fonts-noto-cjk, which the deploy.sh installs. Empty: none in special.
QString fontFor(const QLocale &locale)
{
    switch (locale.script()) {
    case QLocale::DevanagariScript:
        return u"Noto Sans Devanagari"_s;
    case QLocale::BanglaScript:
        return u"Noto Sans Bengali"_s;
    case QLocale::JapaneseScript:
        return u"Noto Sans CJK JP"_s;
    case QLocale::SimplifiedHanScript:
        return u"Noto Sans CJK SC"_s;
    default:
        return {};
    }
}

// The files in locales/: a new language does not need a new program.
QStringList availableLanguages()
{
    QSet<QString> codes = KLocalizedString::availableApplicationTranslations();
    codes.insert(SourceLanguage);
    QStringList list = codes.values();
    std::sort(list.begin(), list.end(), [](const QString &left, const QString &right) {
        return QString::localeAwareCompare(languageName(left), languageName(right)) < 0;
    });
    return list;
}

QString currentLanguage(const QStringList &available)
{
    const QStringList wanted = KLocalizedString::languages();
    for (const QString &code : wanted) {
        if (available.contains(code)) {
            return code;
        }
    }
    return SourceLanguage;
}

// With the locales C and C.UTF-8, gettext ignores the language that was asked for.
bool translates(const char *locale)
{
    return locale && qstrcmp(locale, "C") != 0 && qstrncmp(locale, "C.", 2) != 0 && qstrcmp(locale, "POSIX") != 0;
}

// The one of the session or, if it does not translate, one that exists. Empty: none.
QString usableLocale(const QString &language)
{
    const QByteArray current = setlocale(LC_MESSAGES, nullptr);
    if (translates(current.constData())) {
        return QString::fromLatin1(current);
    }
    QString found;
    // The empty one is what the environment says.
    const QStringList names{language + ".UTF-8"_L1, u"en_US.UTF-8"_s, u"pt_BR.UTF-8"_s, QString()};
    for (const QString &name : names) {
        if (translates(setlocale(LC_MESSAGES, name.toLatin1().constData()))) {
            found = QString::fromLatin1(setlocale(LC_MESSAGES, nullptr));
            break;
        }
    }
    setlocale(LC_MESSAGES, current.constData());
    return found;
}

// The library keeps the choice of the colors by its name in the language of the moment, and
// does not find it in another one. This is the identifier, which is the same in all of them.
KConfigGroup settings()
{
    return {KSharedConfig::openConfig(), u"UiSettings"_s};
}
constexpr const char *ColorsKey = "ColorSchemeId";

QComboBox *createChoice(QWidget *parent, const QString &name, const QString &label, QHBoxLayout *layout)
{
    auto *text = new QLabel(label, parent);
    auto *choice = new QComboBox(parent);
    choice->setObjectName(name);
    choice->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    text->setBuddy(choice);
    layout->addWidget(text);
    layout->addWidget(choice);
    return choice;
}
}

Preferences::Preferences(QWidget *parent)
    : QWidget(parent)
    , m_icon(new QLabel(this))
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    // The icon says what it is to who does not read the language on the screen.
    updateIcon();
    layout->addWidget(m_icon);
    QComboBox *languages = createChoice(this, u"language"_s, i18nc("@label:listbox", "&Language:"), layout);
    const QStringList available = availableLanguages();
    for (const QString &code : available) {
        languages->addItem(languageName(code), code);
    }
    languages->setCurrentIndex(languages->findData(currentLanguage(available)));
    connect(languages, &QComboBox::activated, this, [this, languages, current = languages->currentIndex()](int index) {
        if (index != current) {
            Q_EMIT languageChosen(languages->itemData(index).toString());
        }
    });

    layout->addSpacing(12);
    QComboBox *colors = createChoice(this, u"colors"_s, i18nc("@label:listbox", "&Colors:"), layout);
    KColorSchemeManager *manager = KColorSchemeManager::instance();
    colors->addItem(i18nc("@item:inlistbox colors of the program", "Same as the system"), QString());
    if (manager->indexForSchemeId(u"BreezeLight"_s).isValid()) {
        colors->addItem(i18nc("@item:inlistbox colors of the program", "Light"), u"BreezeLight"_s);
    }
    if (manager->indexForSchemeId(u"BreezeDark"_s).isValid()) {
        colors->addItem(i18nc("@item:inlistbox colors of the program", "Dark"), u"BreezeDark"_s);
    }
    const QString saved = settings().readEntry(ColorsKey, QString());
    if (saved != manager->activeSchemeId() && colors->findData(saved) > 0) {
        manager->activateScheme(manager->indexForSchemeId(saved));
    }
    colors->setCurrentIndex(std::max(0, colors->findData(manager->activeSchemeId())));
    connect(colors, &QComboBox::activated, this, [colors, manager](int index) {
        // It also remembers the choice, for the next time in this session.
        const QString id = colors->itemData(index).toString();
        manager->activateScheme(manager->indexForSchemeId(id));
        KConfigGroup group = settings();
        group.writeEntry(ColorsKey, id);
        group.sync();
    });
    layout->addStretch();
}

void Preferences::updateIcon()
{
    m_icon->setPixmap(QIcon::fromTheme(u"set-language"_s).pixmap(22));
}

void Preferences::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    // The picture is drawn in the colour of the text at the time.
    if (event->type() == QEvent::PaletteChange) {
        updateIcon();
    }
}

void Preferences::applyLanguage()
{
    const QLocale chosen(currentLanguage(availableLanguages()));
    if (chosen.language() != QLocale().language()) {
        QLocale::setDefault(chosen);
    }
    // For what the font of the session does not have, the choice of Qt may be a font that is
    // cut at the top, or that has the characters of another country.
    if (const QString family = fontFor(chosen); !family.isEmpty()) {
        QFont font = QApplication::font();
        font.setFamilies(font.families() + QStringList{family});
        QApplication::setFont(font);
    }
}

bool Preferences::restart(const QString &language)
{
    // Qt and the KDE libraries only read the language at the start. LANGUAGE is enough
    // with the locale of the session, which stays: the live may not have another one.
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(u"LANGUAGE"_s, language);
    if (const QString locale = usableLocale(language); !locale.isEmpty()) {
        environment.remove(u"LC_ALL"_s);
        environment.insert(u"LC_MESSAGES"_s, locale);
    }
    process.setProcessEnvironment(environment);
    process.setProgram(QCoreApplication::applicationFilePath());
    process.setArguments(QCoreApplication::arguments().mid(1));
    return process.startDetached();
}
}
