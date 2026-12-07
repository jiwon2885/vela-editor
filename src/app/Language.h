#pragma once
// Interface language (Korean, English, Japanese). The choice is stored in QSettings and
// applied at startup (install()); changing it takes effect after a restart. English is the
// source language of every tr() string, so it needs no translation file.

#include <QString>
#include <QStringList>

#include <string>

class QApplication;

namespace vela::i18n {

inline constexpr const char* kSettingsKey = "ui/language";

// Supported language codes in menu order: "ko", "en", "ja".
const QStringList& languages();
// The language's own name ("한국어", "English", "日本語").
QString nativeName(const QString& code);
// Stored choice, or the first supported system UI language, or "en".
QString preferred();
void setPreferred(const QString& code);
// The language installed by install() ("en" before that).
QString current();

// macOS: makes the system's own UI (file panels, the app menu's system items) use the chosen
// language. Call before the QApplication exists (needs the application/organisation names).
// Elsewhere a no-op.
void prepareNativeLanguage();
// Installs the app and Qt translations for preferred() (call before creating windows).
void install(QApplication& app);
// Removes what install() added: back to English (tests).
void uninstall(QApplication& app);
// `context`/`source` translated into `code` without installing it (e.g. a prompt shown in
// the newly chosen language).
QString translateTo(const QString& code, const char* context, const char* source);

// English source text of a string returned by tr() in this session (identity for English or
// unknown text). Keeps saved settings such as shortcut ids independent of the language.
QString sourceText(const QString& translated);
// Messages that come from the UI-free libraries (edit errors, effect names and parameter
// labels), translated when listed in i18n/LibraryStrings.cpp and unchanged otherwise.
QString errorText(const std::string& message);
QString effectText(const std::string& text);

}  // namespace vela::i18n
