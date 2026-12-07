#include "Shortcuts.h"

#include "Language.h"

#include <QAction>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <map>
#include <set>

namespace vela {

namespace {

constexpr const char* kSettingsKey = "shortcuts/overrides";

QString cleanText(QString t) {
    static const QRegularExpression cjkMnemonic(QStringLiteral(R"(\(&[^)]\))"));  // "파일(&F)"
    t.remove(cjkMnemonic);
    t.remove('&');
    t.remove(QStringLiteral("…"));  // "…"
    if (t.endsWith("...")) t.chop(3);
    return t.trimmed();
}

QString keyText(const QList<QKeySequence>& keys, QKeySequence::SequenceFormat f = QKeySequence::NativeText) {
    QStringList s;
    for (const auto& k : keys)
        if (!k.isEmpty()) s << k.toString(f);
    return s.join(", ");
}

QStringList portable(const QList<QKeySequence>& keys) {
    QStringList s;
    for (const auto& k : keys)
        if (!k.isEmpty()) s << k.toString(QKeySequence::PortableText);
    return s;
}

QList<QKeySequence> fromPortable(const QJsonArray& a) {
    QList<QKeySequence> keys;
    for (const QJsonValue& v : a) {
        QKeySequence k = QKeySequence::fromString(v.toString(), QKeySequence::PortableText);
        if (!k.isEmpty()) keys << k;
    }
    return keys;
}

}  // namespace

// =====================================================================================
// ShortcutManager
// =====================================================================================

ShortcutManager::ShortcutManager(QObject* parent) : QObject(parent) {}

void ShortcutManager::registerMenu(QMenu* menu, const QList<QMenu*>& skip) {
    if (!menu || skip.contains(menu)) return;
    // Menu path: titles of this menu and its parent menus, as shown and in English (ids are
    // stored in settings and shortcut files, so they must not depend on the interface language).
    QStringList path, idPath;
    for (QWidget* w = menu; w; w = w->parentWidget()) {
        auto* m = qobject_cast<QMenu*>(w);
        if (!m) break;
        path.prepend(cleanText(m->title()));
        idPath.prepend(cleanText(i18n::sourceText(m->title())));
    }
    const QString menuPath = path.join('/');
    for (QAction* a : menu->actions()) {
        if (a->isSeparator()) continue;
        if (a->menu()) {
            registerMenu(a->menu(), skip);
            continue;
        }
        registerAction(a, menuPath, idPath.join('/'));
    }
}

void ShortcutManager::registerAction(QAction* a, const QString& menuPath, const QString& idPath) {
    ShortcutEntry e;
    e.text = cleanText(a->text());
    e.menuPath = menuPath;
    const QString base = (idPath.isEmpty() ? menuPath : idPath) + "/" + cleanText(i18n::sourceText(a->text()));
    e.id = base;
    for (int n = 2; entry(e.id); ++n) e.id = base + "#" + QString::number(n);
    e.action = a;
    e.defaults = a->shortcuts();
    entries_.push_back(std::move(e));
}

const ShortcutEntry* ShortcutManager::entry(const QString& id) const {
    for (const auto& e : entries_)
        if (e.id == id) return &e;
    return nullptr;
}

ShortcutEntry* ShortcutManager::find(const QString& id) {
    for (auto& e : entries_)
        if (e.id == id) return &e;
    return nullptr;
}

QList<QKeySequence> ShortcutManager::shortcuts(const QString& id) const {
    const ShortcutEntry* e = entry(id);
    return e && e->action ? e->action->shortcuts() : QList<QKeySequence>{};
}

bool ShortcutManager::isDefault(const QString& id) const {
    const ShortcutEntry* e = entry(id);
    return !e || portable(shortcuts(id)) == portable(e->defaults);
}

QString ShortcutManager::conflictFor(const QKeySequence& key, const QString& exceptId) const {
    if (key.isEmpty()) return {};
    for (const auto& e : entries_) {
        if (e.id == exceptId || !e.action) continue;
        for (const auto& k : e.action->shortcuts())
            if (k.matches(key) == QKeySequence::ExactMatch) return e.id;
    }
    return {};
}

void ShortcutManager::apply(ShortcutEntry& e, const QList<QKeySequence>& keys) {
    if (e.action) e.action->setShortcuts(keys);
}

bool ShortcutManager::setShortcut(const QString& id, const QKeySequence& key, Conflict policy, QString* error) {
    ShortcutEntry* e = find(id);
    if (!e || !e->action) {
        if (error) *error = tr("Unknown command %1").arg(id);
        return false;
    }
    const QList<QKeySequence> before = e->action->shortcuts();
    const QString other = conflictFor(key, id);
    if (!other.isEmpty()) {
        ShortcutEntry* o = find(other);
        if (policy == Conflict::Refuse) {
            if (error)
                *error = tr("%1 is already assigned to \"%2\" (%3).")
                             .arg(key.toString(QKeySequence::NativeText), o->text, o->menuPath);
            return false;
        }
        // Swap: the other command gets this command's previous main shortcut in place of `key`.
        const QKeySequence mine = before.isEmpty() ? QKeySequence() : before.first();
        QList<QKeySequence> theirs;
        for (const auto& k : o->action->shortcuts()) {
            if (k.matches(key) == QKeySequence::ExactMatch) {
                if (!mine.isEmpty() && mine.matches(key) != QKeySequence::ExactMatch) theirs << mine;
            } else {
                theirs << k;
            }
        }
        apply(*o, theirs);
    }
    apply(*e, key.isEmpty() ? QList<QKeySequence>{} : QList<QKeySequence>{key});
    save();
    emit shortcutsChanged();
    return true;
}

void ShortcutManager::resetToDefault(const QString& id) {
    ShortcutEntry* e = find(id);
    if (!e) return;
    // Any other command currently holding one of the defaults loses it (no duplicates).
    for (const auto& k : e->defaults) {
        const QString other = conflictFor(k, id);
        if (other.isEmpty()) continue;
        ShortcutEntry* o = find(other);
        QList<QKeySequence> keep;
        for (const auto& ok : o->action->shortcuts())
            if (ok.matches(k) != QKeySequence::ExactMatch) keep << ok;
        apply(*o, keep);
    }
    apply(*e, e->defaults);
    save();
    emit shortcutsChanged();
}

void ShortcutManager::resetAll() {
    for (auto& e : entries_) apply(e, e.defaults);
    save();
    emit shortcutsChanged();
}

void ShortcutManager::save() const {
    QJsonObject o;
    for (const auto& e : entries_)
        if (e.action && !isDefault(e.id)) o.insert(e.id, QJsonArray::fromStringList(portable(e.action->shortcuts())));
    QSettings s;
    if (o.isEmpty()) s.remove(kSettingsKey);
    else s.setValue(kSettingsKey, QJsonDocument(o).toJson(QJsonDocument::Compact));
}

void ShortcutManager::loadSettings() {
    const QByteArray text = QSettings().value(kSettingsKey).toByteArray();
    if (text.isEmpty()) return;
    const QJsonDocument d = QJsonDocument::fromJson(text);
    if (!d.isObject()) return;
    const QJsonObject o = d.object();
    for (auto it = o.begin(); it != o.end(); ++it)
        if (ShortcutEntry* e = find(it.key())) apply(*e, fromPortable(it.value().toArray()));
    // A damaged or outdated file must never leave one key on two commands.
    std::set<QString> seen;
    for (const auto& e : entries_) {
        if (!e.action) continue;
        for (const auto& k : e.action->shortcuts()) {
            if (!seen.insert(k.toString(QKeySequence::PortableText)).second) {
                resetAll();
                return;
            }
        }
    }
    emit shortcutsChanged();
}

bool ShortcutManager::exportPreset(const QString& file, QString* error) const {
    QJsonObject keys;
    for (const auto& e : entries_)
        if (e.action) keys.insert(e.id, QJsonArray::fromStringList(portable(e.action->shortcuts())));
    QJsonObject root{{"format", "vela.shortcuts"}, {"version", 1}, {"shortcuts", keys}};
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(root).toJson()) < 0 || !f.commit()) {
        if (error) *error = tr("Cannot write %1").arg(file);
        return false;
    }
    return true;
}

bool ShortcutManager::importPreset(const QString& file, QString* error) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = tr("Cannot read %1").arg(file);
        return false;
    }
    const QJsonDocument d = QJsonDocument::fromJson(f.readAll());
    const QJsonObject root = d.object();
    if (!d.isObject() || root.value("format").toString() != "vela.shortcuts" || root.value("version").toInt() != 1) {
        if (error) *error = tr("%1 is not a Chan shortcut preset").arg(file);
        return false;
    }
    // Resulting assignment for every command, checked for duplicates before applying.
    std::map<QString, QList<QKeySequence>> result;
    for (const auto& e : entries_)
        if (e.action) result[e.id] = e.action->shortcuts();
    const QJsonObject keys = root.value("shortcuts").toObject();
    for (auto it = keys.begin(); it != keys.end(); ++it)
        if (result.count(it.key())) result[it.key()] = fromPortable(it.value().toArray());
    std::map<QString, QString> owner;
    for (const auto& [id, list] : result)
        for (const auto& k : list) {
            const QString p = k.toString(QKeySequence::PortableText);
            if (owner.count(p)) {
                if (error)
                    *error = tr("The preset assigns %1 to two commands (%2, %3); nothing was changed.")
                                 .arg(k.toString(QKeySequence::NativeText), owner[p], id);
                return false;
            }
            owner[p] = id;
        }
    for (auto& e : entries_)
        if (e.action) apply(e, result[e.id]);
    save();
    emit shortcutsChanged();
    return true;
}

// =====================================================================================
// ShortcutsDialog
// =====================================================================================

namespace {
constexpr int kIdRole = Qt::UserRole + 1;
}

ShortcutsDialog::ShortcutsDialog(ShortcutManager* mgr, QWidget* parent) : QDialog(parent), mgr_(mgr) {
    setObjectName("shortcutsDialog");
    setWindowTitle(tr("Customize Shortcuts"));
    resize(720, 560);
    auto* lay = new QVBoxLayout(this);
    search_ = new QLineEdit;
    search_->setObjectName("shortcutSearch");
    search_->setPlaceholderText(tr("Search commands, menus or keys"));
    search_->setClearButtonEnabled(true);
    lay->addWidget(search_);
    tree_ = new QTreeWidget;
    tree_->setObjectName("shortcutTable");
    tree_->setColumnCount(3);
    tree_->setHeaderLabels({tr("Command"), tr("Menu"), tr("Shortcut")});
    tree_->setRootIsDecorated(false);
    tree_->setUniformRowHeights(true);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    lay->addWidget(tree_, 1);

    auto* editRow = new QHBoxLayout;
    editRow->addWidget(new QLabel(tr("Shortcut:")));
    edit_ = new QKeySequenceEdit;
    edit_->setObjectName("shortcutEdit");
    edit_->setMaximumSequenceLength(1);
    edit_->setClearButtonEnabled(true);
    editRow->addWidget(edit_, 1);
    assign_ = new QPushButton(tr("Assign"));
    assign_->setObjectName("shortcutAssign");
    clear_ = new QPushButton(tr("Clear"));
    clear_->setObjectName("shortcutClear");
    reset_ = new QPushButton(tr("Reset to Default"));
    reset_->setObjectName("shortcutReset");
    editRow->addWidget(assign_);
    editRow->addWidget(clear_);
    editRow->addWidget(reset_);
    lay->addLayout(editRow);
    status_ = new QLabel;
    status_->setObjectName("shortcutStatus");
    status_->setWordWrap(true);
    lay->addWidget(status_);

    auto* bottom = new QHBoxLayout;
    auto* resetAll = new QPushButton(tr("Reset All"));
    resetAll->setObjectName("shortcutResetAll");
    auto* importBtn = new QPushButton(tr("Import…"));
    importBtn->setObjectName("shortcutImport");
    auto* exportBtn = new QPushButton(tr("Export…"));
    exportBtn->setObjectName("shortcutExport");
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
    bottom->addWidget(resetAll);
    bottom->addWidget(importBtn);
    bottom->addWidget(exportBtn);
    bottom->addStretch(1);
    bottom->addWidget(close);
    lay->addLayout(bottom);

    connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(search_, &QLineEdit::textChanged, this, &ShortcutsDialog::filter);
    connect(tree_, &QTreeWidget::currentItemChanged, this, &ShortcutsDialog::updateEditor);
    connect(assign_, &QPushButton::clicked, this, [this] { assignToSelected(edit_->keySequence()); });
    connect(clear_, &QPushButton::clicked, this, [this] { assignToSelected(QKeySequence()); });
    connect(reset_, &QPushButton::clicked, this, [this] {
        const QString id = selectedId();
        if (id.isEmpty()) return;
        mgr_->resetToDefault(id);
        status_->setText(tr("Restored the default shortcut."));
    });
    connect(resetAll, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, tr("Reset All Shortcuts"), tr("Restore the default shortcut of every command?")) ==
            QMessageBox::Yes)
            mgr_->resetAll();
    });
    connect(exportBtn, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getSaveFileName(
            this, tr("Export Shortcuts"), QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/vela-shortcuts.json",
            tr("Shortcut preset (*.json)"));
        if (f.isEmpty()) return;
        QString err;
        if (!mgr_->exportPreset(f, &err)) QMessageBox::warning(this, tr("Export Shortcuts"), err);
        else status_->setText(tr("Exported to %1").arg(f));
    });
    connect(importBtn, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, tr("Import Shortcuts"),
                                                       QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
                                                       tr("Shortcut preset (*.json)"));
        if (f.isEmpty()) return;
        QString err;
        if (!mgr_->importPreset(f, &err)) QMessageBox::warning(this, tr("Import Shortcuts"), err);
        else status_->setText(tr("Imported %1").arg(f));
    });
    connect(mgr_, &ShortcutManager::shortcutsChanged, this, &ShortcutsDialog::rebuild);
    rebuild();
}

void ShortcutsDialog::rebuild() {
    const QString keep = selectedId();
    tree_->clear();
    for (const auto& e : mgr_->entries()) {
        if (!e.action) continue;
        auto* it = new QTreeWidgetItem(tree_, {e.text, e.menuPath, keyText(e.action->shortcuts())});
        it->setData(0, kIdRole, e.id);
        if (!mgr_->isDefault(e.id)) {
            QFont f = it->font(2);
            f.setBold(true);
            it->setFont(2, f);
            it->setToolTip(2, tr("Default: %1").arg(keyText(e.defaults).isEmpty() ? tr("none") : keyText(e.defaults)));
        }
    }
    filter(search_->text());
    if (!keep.isEmpty()) selectCommand(keep);
    updateEditor();
}

void ShortcutsDialog::filter(const QString& text) {
    const QString q = text.trimmed();
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        QTreeWidgetItem* it = tree_->topLevelItem(i);
        const bool match = q.isEmpty() || it->text(0).contains(q, Qt::CaseInsensitive) ||
                           it->text(1).contains(q, Qt::CaseInsensitive) || it->text(2).contains(q, Qt::CaseInsensitive);
        it->setHidden(!match);
    }
}

int ShortcutsDialog::visibleRows() const {
    int n = 0;
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) n += tree_->topLevelItem(i)->isHidden() ? 0 : 1;
    return n;
}

QString ShortcutsDialog::selectedId() const {
    QTreeWidgetItem* it = tree_->currentItem();
    return it ? it->data(0, kIdRole).toString() : QString();
}

bool ShortcutsDialog::selectCommand(const QString& id) {
    for (int i = 0; i < tree_->topLevelItemCount(); ++i)
        if (tree_->topLevelItem(i)->data(0, kIdRole).toString() == id) {
            tree_->setCurrentItem(tree_->topLevelItem(i));
            return true;
        }
    return false;
}

void ShortcutsDialog::updateEditor() {
    const QString id = selectedId();
    const bool has = !id.isEmpty();
    for (QWidget* w : {static_cast<QWidget*>(edit_), static_cast<QWidget*>(assign_), static_cast<QWidget*>(clear_)})
        w->setEnabled(has);
    reset_->setEnabled(has && !mgr_->isDefault(id));
    const auto keys = mgr_->shortcuts(id);
    edit_->setKeySequence(keys.isEmpty() ? QKeySequence() : keys.first());
}

bool ShortcutsDialog::assignToSelected(const QKeySequence& key) {
    const QString id = selectedId();
    if (id.isEmpty()) return false;
    QString err;
    if (mgr_->setShortcut(id, key, ShortcutManager::Conflict::Refuse, &err)) {
        status_->setText(key.isEmpty() ? tr("Shortcut removed.") : tr("Assigned %1.").arg(key.toString(QKeySequence::NativeText)));
        return true;
    }
    const QString other = mgr_->conflictFor(key, id);
    if (other.isEmpty()) {
        status_->setText(err);
        return false;
    }
    const ShortcutEntry* o = mgr_->entry(other);
    const QString otherName = o ? o->text + " (" + o->menuPath + ")" : other;
    const QString keyName = key.toString(QKeySequence::NativeText);
    const bool swap = conflict_ ? conflict_(keyName, otherName)
                                : QMessageBox::question(this, tr("Shortcut in Use"),
                                                        tr("%1 is assigned to \"%2\".\n\nReassign it? \"%2\" gets this "
                                                           "command's previous shortcut instead.")
                                                            .arg(keyName, otherName)) == QMessageBox::Yes;
    if (!swap) {
        status_->setText(tr("Not changed: %1 stays with \"%2\".").arg(keyName, otherName));
        return false;
    }
    mgr_->setShortcut(id, key, ShortcutManager::Conflict::Swap, &err);
    status_->setText(tr("Assigned %1; \"%2\" now uses %3.")
                         .arg(keyName, otherName,
                              keyText(mgr_->shortcuts(other)).isEmpty() ? tr("no shortcut") : keyText(mgr_->shortcuts(other))));
    return true;
}

}  // namespace vela
