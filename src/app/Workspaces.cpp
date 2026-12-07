#include "Workspaces.h"

#include "MainWindow.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QSettings>

namespace vela {

namespace {

constexpr const char* kKey = "workspaces/user";

QJsonArray readAll() {
    const QJsonDocument d = QJsonDocument::fromJson(QSettings().value(kKey).toByteArray());
    return d.isArray() ? d.array() : QJsonArray{};
}

}  // namespace

const std::vector<WorkspaceLayout>& builtInWorkspaces() {
    static const std::vector<WorkspaceLayout> w = [] {
        std::vector<WorkspaceLayout> v;
        WorkspaceLayout def;
        def.name = QObject::tr("Default");
        def.builtIn = true;
        def.hRatio = {kBrowserWidth, 820, kInspectorWidth};  // MainWindow.h
        def.vRatio = {11, 9};
        def.cRatio = {2, 5};
        v.push_back(def);
        WorkspaceLayout color;
        color.name = QObject::tr("Color");
        color.builtIn = true;
        color.scopes = true;
        color.meters = false;
        color.browserTab = 1;  // Effects
        color.hRatio = {300, 1000, 330};
        color.vRatio = {3, 2};
        color.cRatio = {2, 3};
        v.push_back(color);
        WorkspaceLayout audio;
        audio.name = QObject::tr("Audio");
        audio.builtIn = true;
        audio.meters = true;
        audio.hRatio = {300, 800, 420};
        audio.vRatio = {1, 1};
        audio.cRatio = {2, 5};
        v.push_back(audio);
        return v;
    }();
    return w;
}

std::vector<WorkspaceLayout> userWorkspaces() {
    std::vector<WorkspaceLayout> out;
    for (const QJsonValue& v : readAll()) {
        const QJsonObject o = v.toObject();
        WorkspaceLayout w;
        w.name = o.value("name").toString();
        if (w.name.isEmpty()) continue;
        w.browser = o.value("browser").toBool(true);
        w.inspector = o.value("inspector").toBool(true);
        w.scopes = o.value("scopes").toBool(false);
        w.meters = o.value("meters").toBool(true);
        w.browserTab = o.value("browserTab").toInt(0);
        w.hsplit = QByteArray::fromBase64(o.value("hsplit").toString().toLatin1());
        w.vsplit = QByteArray::fromBase64(o.value("vsplit").toString().toLatin1());
        w.centre = QByteArray::fromBase64(o.value("centre").toString().toLatin1());
        out.push_back(std::move(w));
    }
    return out;
}

bool saveUserWorkspace(const WorkspaceLayout& w, QString* error) {
    const QString name = w.name.trimmed();
    if (name.isEmpty()) {
        if (error) *error = QObject::tr("Enter a name for the workspace.");
        return false;
    }
    for (const auto& b : builtInWorkspaces())
        if (b.name.compare(name, Qt::CaseInsensitive) == 0) {
            if (error) *error = QObject::tr("\"%1\" is a built-in workspace; choose another name.").arg(name);
            return false;
        }
    QJsonArray out;
    for (const QJsonValue& v : readAll())
        if (v.toObject().value("name").toString() != name) out.append(v);
    out.append(QJsonObject{{"name", name},
                           {"browser", w.browser},
                           {"inspector", w.inspector},
                           {"scopes", w.scopes},
                           {"meters", w.meters},
                           {"browserTab", w.browserTab},
                           {"hsplit", QString::fromLatin1(w.hsplit.toBase64())},
                           {"vsplit", QString::fromLatin1(w.vsplit.toBase64())},
                           {"centre", QString::fromLatin1(w.centre.toBase64())}});
    QSettings().setValue(kKey, QJsonDocument(out).toJson(QJsonDocument::Compact));
    return true;
}

bool removeUserWorkspace(const QString& name) {
    QJsonArray out;
    bool removed = false;
    for (const QJsonValue& v : readAll()) {
        if (v.toObject().value("name").toString() == name) removed = true;
        else out.append(v);
    }
    if (removed) QSettings().setValue(kKey, QJsonDocument(out).toJson(QJsonDocument::Compact));
    return removed;
}

}  // namespace vela
