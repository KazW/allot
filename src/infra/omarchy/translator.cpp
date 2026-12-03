#include "infra/omarchy/translator.h"

#include <algorithm>
#include <chrono>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <utility>
#include <vector>

Translator::Translator(const QString &languageFile, QString catalogDirectory, QObject *parent)
    : QTranslator(parent),
      m_languageFile(languageFile.isEmpty() ? QDir::homePath() + "/.config/omarchy/language" : languageFile),
      m_catalogDirectory(std::move(catalogDirectory)) {
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(std::chrono::milliseconds{80});
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_debounce.start(); });
    connect(&m_debounce, &QTimer::timeout, this, &Translator::reload);
    reload();
}

// One registry code on the first line; anything else, or no file, is English.
QString Translator::readLanguage(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return "en";
    const QString code = QString::fromUtf8(file.readLine()).trimmed();
    static const QRegularExpression valid("^[a-z]{2,3}(-[A-Za-z]{2})?$");
    return valid.match(code).hasMatch() ? code : "en";
}

namespace {

// The digits of a count the plural rules ask about.
struct PluralCounts {
    long long n = 0;
    long long n10 = 0;
    long long n100 = 0;
    bool millions = false;
    bool teens = false;
};

// The languages sharing one rule, as space-separated codes, and the rule.
struct PluralRule {
    const char *codes;
    const char *(*category)(const PluralCounts &);
};

const char *noPlural(const PluralCounts & /*counts*/) { return "other"; }

const char *zeroOrOne(const PluralCounts &c) { return c.n <= 1 ? "one" : "other"; }

const char *frenchPlural(const PluralCounts &c) { return c.n <= 1 ? "one" : c.millions ? "many" : "other"; }

const char *romancePlural(const PluralCounts &c) { return c.n == 1 ? "one" : c.millions ? "many" : "other"; }

const char *filipinoPlural(const PluralCounts &c) { return (c.n10 == 4 || c.n10 == 6 || c.n10 == 9) ? "other" : "one"; }

const char *icelandicPlural(const PluralCounts &c) { return c.n10 == 1 && c.n100 != 11 ? "one" : "other"; }

const char *czechPlural(const PluralCounts &c) { return c.n == 1 ? "one" : c.n >= 2 && c.n <= 4 ? "few" : "other"; }

const char *polishPlural(const PluralCounts &c) {
    return c.n == 1 ? "one" : c.n10 >= 2 && c.n10 <= 4 && !c.teens ? "few" : "many";
}

const char *russianPlural(const PluralCounts &c) {
    return c.n10 == 1 && c.n100 != 11 ? "one" : c.n10 >= 2 && c.n10 <= 4 && !c.teens ? "few" : "many";
}

const char *croatianPlural(const PluralCounts &c) {
    return c.n10 == 1 && c.n100 != 11 ? "one" : c.n10 >= 2 && c.n10 <= 4 && !c.teens ? "few" : "other";
}

const char *slovenianPlural(const PluralCounts &c) {
    return c.n100 == 1 ? "one" : c.n100 == 2 ? "two" : c.n100 >= 3 && c.n100 <= 4 ? "few" : "other";
}

const char *lithuanianPlural(const PluralCounts &c) {
    return c.n100 >= 11 && c.n100 <= 19 ? "other" : c.n10 == 1 ? "one" : c.n10 >= 2 ? "few" : "other";
}

const char *latvianPlural(const PluralCounts &c) {
    return c.n10 == 0 || (c.n100 >= 11 && c.n100 <= 19) ? "zero" : c.n10 == 1 ? "one" : "other";
}

const char *romanianPlural(const PluralCounts &c) {
    return c.n == 1 ? "one" : c.n == 0 || (c.n100 >= 1 && c.n100 <= 19) ? "few" : "other";
}

const char *arabicPlural(const PluralCounts &c) {
    if (c.n <= 2)
        return c.n == 0 ? "zero" : c.n == 1 ? "one" : "two";
    return c.n100 >= 3 && c.n100 <= 10 ? "few" : c.n100 >= 11 ? "many" : "other";
}

const char *hebrewPlural(const PluralCounts &c) { return c.n == 1 ? "one" : c.n == 2 ? "two" : "other"; }

const char *irishPlural(const PluralCounts &c) {
    return c.n == 1                ? "one"
           : c.n == 2              ? "two"
           : c.n >= 3 && c.n <= 6  ? "few"
           : c.n >= 7 && c.n <= 10 ? "many"
                                   : "other";
}

const std::vector<PluralRule> &pluralRules() {
    static const std::vector<PluralRule> rules{
        {"ja ko zh-CN zh-TW th vi id ms", noPlural},
        {"hi bn fa si", zeroOrOne},
        {"fr pt-BR", frenchPlural},
        {"ca es-MX it pt", romancePlural},
        {"fil", filipinoPlural},
        {"is", icelandicPlural},
        {"cs sk", czechPlural},
        {"pl", polishPlural},
        {"ru uk", russianPlural},
        {"hr sr", croatianPlural},
        {"sl", slovenianPlural},
        {"lt", lithuanianPlural},
        {"lv", latvianPlural},
        {"ro", romanianPlural},
        {"ar", arabicPlural},
        {"he", hebrewPlural},
        {"ga", irishPlural},
    };
    return rules;
}

}  // namespace

// CLDR cardinal plural categories for whole counts, for Omarchy's languages
// (the same rules as Omarchy's shell/Commons/Plural.js).
QString Translator::pluralCategory(const QString &language, long long count) {
    PluralCounts c;
    c.n = count < 0 ? -count : count;
    c.n10 = c.n % 10;
    c.n100 = c.n % 100;
    c.millions = c.n != 0 && c.n % 1000000 == 0;
    c.teens = c.n100 >= 12 && c.n100 <= 14;
    const auto &rules = pluralRules();
    const auto rule = std::find_if(rules.begin(), rules.end(), [&language](PluralRule r) {
        return QString::fromLatin1(r.codes).split(' ').contains(language);
    });
    if (rule != rules.end())
        return rule->category(c);
    return c.n == 1 ? "one" : "other";
}

// The locale Omarchy formats this language with, from its registry, so the
// app's numbers and dates match the desktop's (Arabic there uses Western
// digits); without Omarchy, Qt's own locale for the code.
QLocale Translator::formatLocale(const QString &language) {
    QFile registry(qEnvironmentVariable("OMARCHY_PATH") + "/default/i18n/locales.json");
    if (registry.open(QIODevice::ReadOnly)) {
        const QString name = QJsonDocument::fromJson(registry.readAll())
                                 .object()
                                 .value(language)
                                 .toObject()
                                 .value("formatLocale")
                                 .toString();
        if (!name.isEmpty())
            return QLocale(name);
    }
    return QLocale(language);
}

QString Translator::translate(const char * /*context*/, const char *sourceText, const char * /*disambiguation*/,
                              int n) const {
    // A null string tells Qt there is no translation, so it shows the English.
    const QJsonValue value = m_strings.value(QString::fromUtf8(sourceText));
    if (value.isString())
        return value.toString();
    if (value.isObject()) {
        const QJsonObject forms = value.toObject();
        const QString form = forms.value(n < 0 ? "other" : pluralCategory(m_language, n)).toString();
        return form.isEmpty() ? forms.value("other").toString() : form;
    }
    return {};
}

void Translator::reload() {
    const auto paths = m_watcher.files() + m_watcher.directories();
    if (!paths.isEmpty())
        m_watcher.removePaths(paths);

    // omarchy-language replaces the file, which drops it from the watch, and a
    // first pick creates it; watch its directory too and re-arm every time.
    const QString directory = QFileInfo(m_languageFile).absolutePath();
    if (QFileInfo::exists(directory))
        m_watcher.addPath(directory);
    if (QFileInfo::exists(m_languageFile))
        m_watcher.addPath(m_languageFile);

    // Catalogs are compiled in, so only a different language needs a reload.
    const QString current = readLanguage(m_languageFile);
    if (current == m_language)
        return;

    // English first (it carries the plural forms of counted strings), then
    // the base current and the regional file over it (pt, then pt-BR), so a
    // missing string falls back toward English one step at a time.
    QHash<QString, QJsonValue> strings;
    QStringList codes{"en", current.section('-', 0, 0), current};
    codes.removeDuplicates();
    for (const auto &code : codes) {
        QFile catalog(m_catalogDirectory + "/" + code + ".json");
        if (!catalog.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject object = QJsonDocument::fromJson(catalog.readAll()).object();
        for (auto it = object.begin(); it != object.end(); ++it)
            if ((it.value().isString() && !it.value().toString().isEmpty()) || it.value().isObject())
                strings.insert(it.key(), it.value());
    }

    m_language = current;
    m_strings = std::move(strings);
    // Dates, numbers, and Qt's own day and month names follow the current
    // too, and right-to-left languages mirror the window.
    const QLocale locale = formatLocale(current);
    QLocale::setDefault(locale);
    // The CLI and daemon run without a GUI application; only a window mirrors.
    if (qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        QGuiApplication::setLayoutDirection(locale.textDirection());
    Q_EMIT changed();
}
