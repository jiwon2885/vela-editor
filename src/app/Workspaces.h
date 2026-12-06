// Workspaces: named window layouts (which panels are visible, browser tab, splitter
// sizes). Built-in: Default, Color (scopes visible, Effects tab), Audio (meters, wide
// Inspector, tall timeline). User workspaces are stored in QSettings ("workspaces/user",
// JSON) with the splitters' saved states.
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <vector>

namespace vela {

struct WorkspaceLayout {
    QString name;
    bool builtIn = false;
    bool browser = true;    // Media/Effects/AI tabs
    bool inspector = true;
    bool scopes = false;
    bool meters = true;     // audio level meter next to the viewer
    int browserTab = 0;
    // User workspaces: QSplitter::saveState of the main splitters.
    QByteArray hsplit, vsplit, centre;
    // Built-in workspaces: relative sizes applied to the current window size.
    QList<int> hRatio, vRatio, cRatio;
};

const std::vector<WorkspaceLayout>& builtInWorkspaces();
std::vector<WorkspaceLayout> userWorkspaces();
// Saves (or replaces, same name) a user workspace; built-in names are refused.
bool saveUserWorkspace(const WorkspaceLayout& w, QString* error = nullptr);
bool removeUserWorkspace(const QString& name);

}  // namespace vela
