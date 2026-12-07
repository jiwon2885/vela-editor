#include "Language.h"

#include <QApplication>
#include <QHash>
#include <QLibraryInfo>
#include <QLocale>
#include <QMutex>
#include <QSettings>
#include <QTranslator>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace vela::i18n {

namespace {

QString g_current = QStringLiteral("en");
QTranslator* g_own = nullptr;  // installed by install(), owned by the application
QTranslator* g_qt = nullptr;

// Reverse map of the strings translated in this session: translation -> English source.
QMutex g_sourceMutex;
QHash<QString, QString> g_sources;

// Wraps the app translator and remembers the source of every translation it hands out.
class RecordingTranslator : public QTranslator {
public:
    bool loadFor(const QString& code) { return inner_.load(QStringLiteral(":/i18n/chan_%1.qm").arg(code)); }
    bool isEmpty() const override { return inner_.isEmpty(); }
    QString translate(const char* context, const char* source, const char* disambiguation, int n) const override {
        QString t = inner_.translate(context, source, disambiguation, n);
        if (!t.isEmpty() && n < 0) {  // plural forms carry a count, never an id
            QMutexLocker lock(&g_sourceMutex);
            g_sources.insert(t, QString::fromUtf8(source));
        }
        return t;
    }

private:
    QTranslator inner_;
};

bool loadQtTranslation(QTranslator& t, const QString& code) {
    // Embedded at build time (CMakeLists.txt); the Qt installation's copy as a fallback.
    return t.load(QStringLiteral(":/i18n/qtbase_%1.qm").arg(code)) ||
           t.load(QStringLiteral("qtbase_%1").arg(code), QLibraryInfo::path(QLibraryInfo::TranslationsPath));
}

}  // namespace

const QStringList& languages() {
    static const QStringList codes{QStringLiteral("ko"), QStringLiteral("en"), QStringLiteral("ja")};
    return codes;
}

QString nativeName(const QString& code) {
    if (code == QLatin1String("ko")) return QStringLiteral("한국어");
    if (code == QLatin1String("ja")) return QStringLiteral("日本語");
    return QStringLiteral("English");
}

QString preferred() {
    const QString stored = QSettings().value(kSettingsKey).toString();
    if (languages().contains(stored)) return stored;
    for (const QString& ui : QLocale::system().uiLanguages()) {
        const QString code = ui.section('-', 0, 0).toLower();
        if (languages().contains(code)) return code;
    }
    return QStringLiteral("en");
}

void setPreferred(const QString& code) {
    if (languages().contains(code)) QSettings().setValue(kSettingsKey, code);
}

QString current() { return g_current; }

void prepareNativeLanguage() {
#ifdef __APPLE__
    // AppleLanguages in the app's own preferences domain overrides the system list for this app
    // only. Set only for an explicit choice; otherwise removed so the system language applies.
    const QString stored = QSettings().value(kSettingsKey).toString();
    if (languages().contains(stored)) {
        const QByteArray utf8 = stored.toUtf8();
        CFStringRef lang = CFStringCreateWithCString(nullptr, utf8.constData(), kCFStringEncodingUTF8);
        const void* values[] = {lang};
        CFArrayRef list = CFArrayCreate(nullptr, values, 1, &kCFTypeArrayCallBacks);
        CFPreferencesSetAppValue(CFSTR("AppleLanguages"), list, kCFPreferencesCurrentApplication);
        CFRelease(list);
        CFRelease(lang);
    } else {
        CFPreferencesSetAppValue(CFSTR("AppleLanguages"), nullptr, kCFPreferencesCurrentApplication);
    }
    CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
#endif
}

void install(QApplication& app) {
    uninstall(app);
    const QString code = preferred();
    if (code == QLatin1String("en")) return;
    auto* own = new RecordingTranslator;
    if (!own->loadFor(code)) {
        delete own;
        qWarning("i18n: no translation for '%s'", qPrintable(code));
        return;
    }
    own->setParent(&app);
    app.installTranslator(own);
    g_own = own;
    auto* qt = new QTranslator(&app);
    if (loadQtTranslation(*qt, code)) {
        app.installTranslator(qt);
        g_qt = qt;
    } else {
        delete qt;
    }
    g_current = code;
}

void uninstall(QApplication& app) {
    for (QTranslator** t : {&g_own, &g_qt}) {
        if (!*t) continue;
        app.removeTranslator(*t);
        delete *t;
        *t = nullptr;
    }
    QMutexLocker lock(&g_sourceMutex);
    g_sources.clear();
    g_current = QStringLiteral("en");
}

QString translateTo(const QString& code, const char* context, const char* source) {
    QTranslator t;
    if (code != QLatin1String("en") && t.load(QStringLiteral(":/i18n/chan_%1.qm").arg(code))) {
        const QString s = t.translate(context, source);
        if (!s.isEmpty()) return s;
    }
    return QString::fromUtf8(source);
}

QString sourceText(const QString& translated) {
    QMutexLocker lock(&g_sourceMutex);
    return g_sources.value(translated, translated);
}

QString errorText(const std::string& message) {
    return QCoreApplication::translate("EditError", message.c_str());
}

QString effectText(const std::string& text) {
    return QCoreApplication::translate("Effects", text.c_str());
}

}  // namespace vela::i18n
