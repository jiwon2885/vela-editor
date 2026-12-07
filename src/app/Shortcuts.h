// Keyboard shortcut customization.
//
// ShortcutManager knows every menu action (id = "Menu/Submenu/Command", the command text
// without '&' and '…', fixed when the action is registered so dynamic texts such as
// "Undo Blade" keep their id), its default shortcuts and the user's overrides. Overrides
// persist in QSettings ("shortcuts/overrides", JSON {id: ["Ctrl+B", ...]}); only actions
// that differ from their defaults are stored. A key sequence is never assigned to two
// actions (Qt would treat both as ambiguous and fire neither): a conflicting change is
// refused, or the other action gets this action's previous shortcut (swap).
// Presets export/import as JSON {"format":"vela.shortcuts","version":1,"shortcuts":{...}}.
#pragma once

#include <QDialog>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>
#include <vector>

class QAction;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QTreeWidget;

namespace vela {

struct ShortcutEntry {
    QString id;        // "Clip/Blade" (English in every interface language)
    QString menuPath;  // "Clip" or "Clip/Retime"
    QString text;      // "Blade"
    QPointer<QAction> action;
    QList<QKeySequence> defaults;
};

class ShortcutManager : public QObject {
    Q_OBJECT
public:
    explicit ShortcutManager(QObject* parent = nullptr);

    // Registers every action of `menu` and its submenus (recursively) with its current
    // shortcuts as the defaults. Separators, submenu actions and `skip` menus are ignored.
    void registerMenu(QMenu* menu, const QList<QMenu*>& skip = {});
    // `idPath` is the English menu path used for the id (defaults to `menuPath`).
    void registerAction(QAction* a, const QString& menuPath, const QString& idPath = {});
    // Applies the overrides stored in QSettings (call once after registering).
    void loadSettings();

    const std::vector<ShortcutEntry>& entries() const { return entries_; }
    const ShortcutEntry* entry(const QString& id) const;
    QList<QKeySequence> shortcuts(const QString& id) const;
    bool isDefault(const QString& id) const;
    // Id of the action (other than `exceptId`) that uses `key`, or empty.
    QString conflictFor(const QKeySequence& key, const QString& exceptId = {}) const;

    enum class Conflict { Refuse, Swap };
    // Gives action `id` the single shortcut `key` (empty = none). On a conflict: Refuse
    // fails with `error`; Swap moves this action's previous main shortcut (or nothing) to
    // the other action in place of `key`. Persists on success.
    bool setShortcut(const QString& id, const QKeySequence& key, Conflict policy, QString* error = nullptr);
    void resetToDefault(const QString& id);
    void resetAll();

    bool exportPreset(const QString& file, QString* error = nullptr) const;
    // Applies the file's shortcuts to the known ids (others keep theirs). Refused without
    // any change when the result would give one key to two actions.
    bool importPreset(const QString& file, QString* error = nullptr);

signals:
    void shortcutsChanged();

private:
    ShortcutEntry* find(const QString& id);
    void apply(ShortcutEntry& e, const QList<QKeySequence>& keys);
    void save() const;

    std::vector<ShortcutEntry> entries_;
};

// "Customize Shortcuts" dialog: every command with its menu and shortcut, a search field,
// a key editor (QKeySequenceEdit), Assign / Clear / Reset / Reset All, Import / Export.
class ShortcutsDialog : public QDialog {
    Q_OBJECT
public:
    explicit ShortcutsDialog(ShortcutManager* mgr, QWidget* parent = nullptr);
    // Asked when an assignment conflicts: return true to swap, false to cancel. Default:
    // a message box. Tests install their own.
    void setConflictHandler(std::function<bool(const QString& key, const QString& otherCommand)> h) { conflict_ = std::move(h); }
    // Selects the row of a command id (tests).
    bool selectCommand(const QString& id);
    // Assigns `key` to the selected command (same as editing + Assign).
    bool assignToSelected(const QKeySequence& key);
    int visibleRows() const;

private:
    void rebuild();
    void filter(const QString& text);
    void updateEditor();
    QString selectedId() const;

    ShortcutManager* mgr_;
    QLineEdit* search_;
    QTreeWidget* tree_;
    QKeySequenceEdit* edit_;
    QLabel* status_;
    QPushButton* assign_;
    QPushButton* clear_;
    QPushButton* reset_;
    std::function<bool(const QString&, const QString&)> conflict_;
};

}  // namespace vela
