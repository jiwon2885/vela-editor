#include "EffectsBrowser.h"

#include "Language.h"
#include "Presets.h"

#include "vela/media/AudioEffects.h"
#include "vela/media/Effects.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <cstdlib>
#include <map>

namespace vela {

// ---------------------------------------------------------------------------------
// Shared helpers
// ---------------------------------------------------------------------------------

const std::vector<std::pair<std::string, QString>>& transitionTypes() {
    static const std::vector<std::pair<std::string, QString>> types = {
        {"cross-dissolve", QObject::tr("Cross Dissolve")},
        {"dip-to-black", QObject::tr("Dip to Black")},
        {"wipe", QObject::tr("Wipe")},
    };
    return types;
}

QString transitionName(const std::string& type) {
    for (const auto& [id, name] : transitionTypes())
        if (id == type) return name;
    return QString::fromStdString(type);
}

ObjectId transitionTarget(const Document& doc, Ticks playhead) {
    const auto& prim = doc.sequence().primary;
    if (prim.size() < 2) return 0;
    if (doc.selection().size() == 1) {
        ObjectId id = *doc.selection().begin();
        for (size_t i = 0; i + 1 < prim.size(); ++i)
            if (prim[i].id == id) return id;
    }
    ObjectId best = 0;
    Ticks bestDist = INT64_MAX;
    Ticks pos = 0;
    for (size_t i = 0; i + 1 < prim.size(); ++i) {
        pos += prim[i].duration;
        Ticks dist = std::llabs(pos - playhead);
        if (dist < bestDist) {
            bestDist = dist;
            best = prim[i].id;
        }
    }
    return best;
}

EditResult applyTransition(Document& doc, ObjectId leftId, Ticks d, const std::string& type, QString* note) {
    if (!leftId) return EditResult::fail("Select a clip in the primary storyline that is followed by another clip");
    Ticks used = d;
    EditResult r = doc.edit(d > 0 ? QObject::tr("Add Transition") : QObject::tr("Remove Transition"),
                            [&](Timeline& tl) -> EditResult {
                                EditResult first = tl.setTransition(leftId, d, type);
                                if (first || d <= 0) return first;
                                // Too long for the handles/clips: find the longest duration that fits.
                                const Ticks fd = tl.frameDuration();
                                int64_t lo = 2, hi = d / fd - 1, best = -1;
                                while (lo <= hi) {
                                    int64_t mid = (lo + hi) / 2;
                                    if (tl.setTransition(leftId, mid * fd, type)) {
                                        best = mid;
                                        lo = mid + 1;
                                    } else {
                                        hi = mid - 1;
                                    }
                                }
                                if (best < 0) return first;
                                used = best * fd;
                                return tl.setTransition(leftId, used, type);
                            });
    if (note) {
        note->clear();
        if (r && used != d) {
            const FrameRate rate = doc.sequence().format.frameRate;
            *note = QObject::tr("Transition shortened to %1 frames (not enough media handles)")
                        .arg(rate.ticksToNearestFrame(used));
        }
    }
    return r;
}

const std::vector<std::pair<QString, TitleSettings>>& titlePresets() {
    static const std::vector<std::pair<QString, TitleSettings>> presets = [] {
        std::vector<std::pair<QString, TitleSettings>> v;
        TitleSettings basic;
        basic.text = "Title";
        basic.y = 0;
        basic.size = 0.1;
        v.push_back({QObject::tr("Basic Title"), basic});
        TitleSettings lower;
        lower.text = "Name\nDescription";
        lower.size = 0.055;
        lower.align = 0;
        lower.x = -0.42;
        lower.y = -0.32;
        v.push_back({QObject::tr("Lower Third"), lower});
        TitleSettings big;
        big.text = "TITLE";
        big.size = 0.16;
        big.y = 0;
        big.outline = 0.06;
        v.push_back({QObject::tr("Large Title (outlined)"), big});
        TitleSettings caption;
        caption.text = "Caption";
        caption.size = 0.05;
        caption.bold = false;
        caption.y = -0.4;
        v.push_back({QObject::tr("Caption"), caption});
        return v;
    }();
    return presets;
}

EditResult addTitleClip(Document& doc, Ticks at, const TitleSettings& t, ObjectId* newId) {
    ObjectId id = 0;
    EditResult r = doc.edit(QObject::tr("Add Title"), [&](Timeline& tl) -> EditResult {
        Clip c = tl.makeTitle(t.text, 4 * kTicksPerSecond);
        c.title = t;
        id = c.id;
        if (tl.duration() == 0 || at >= tl.duration()) return tl.append(std::move(c));
        return tl.connect(std::move(c), at, 1);
    });
    if (r) {
        doc.setSelection({id});
        if (newId) *newId = id;
    }
    return r;
}

std::vector<ObjectId> effectTargets(const Document& doc) {
    std::vector<ObjectId> out;
    for (const auto& pc : layoutSequence(doc.sequence())) {
        if (!doc.selection().count(pc.clip->id)) continue;
        const Clip& c = *pc.clip;
        if (c.isTitle() || c.isCompound() || c.isMulticam()) {
            out.push_back(c.id);
        } else if (c.kind == ClipKind::Media) {
            const Asset* a = doc.project().findAsset(c.assetId);
            if (a && a->info.hasVideo) out.push_back(c.id);
        }
    }
    return out;
}

std::vector<ObjectId> audioEffectTargets(const Document& doc) {
    std::vector<ObjectId> out;
    for (const auto& pc : layoutSequence(doc.sequence())) {
        if (!doc.selection().count(pc.clip->id)) continue;
        if (pc.clip->isCompound() || pc.clip->isMulticam()) {
            out.push_back(pc.clip->id);
            continue;
        }
        if (pc.clip->kind != ClipKind::Media) continue;
        const Asset* a = doc.project().findAsset(pc.clip->assetId);
        if (a && a->info.hasAudio) out.push_back(pc.clip->id);
    }
    return out;
}

// ---------------------------------------------------------------------------------
// EffectsBrowser
// ---------------------------------------------------------------------------------

namespace {
constexpr int kIdRole = Qt::UserRole + 1;
const QString kAudioPrefix = QStringLiteral("audio:");  // ids of audio effect items
const QString kPresetPrefix = QStringLiteral("preset:");  // ids of user effect presets

// Effect / transition / title lists that can be dragged onto timeline clips (kEffectMime:
// "<page>:<item id>", see TimelineWidget::dropEvent).
class EffectTree : public QTreeWidget {
public:
    explicit EffectTree(int page) : page_(page) {}

protected:
    QStringList mimeTypes() const override { return {QString::fromLatin1(kEffectMime)}; }
    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override {
        if (items.isEmpty() || !items.first()->data(0, kIdRole).isValid()) return nullptr;
        auto* m = new QMimeData;
        m->setData(QString::fromLatin1(kEffectMime), (QString::number(page_) + ':' + items.first()->data(0, kIdRole).toString()).toUtf8());
        return m;
    }
    Qt::DropActions supportedDropActions() const override { return Qt::CopyAction; }

private:
    int page_;
};

QTreeWidget* makeTree(const QString& name, int page) {
    auto* t = new EffectTree(page);
    t->setObjectName(name);
    t->setHeaderHidden(true);
    t->setColumnCount(1);
    t->setRootIsDecorated(false);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setDragEnabled(true);
    t->setDragDropMode(QAbstractItemView::DragOnly);
    return t;
}
}  // namespace

EffectsBrowser::EffectsBrowser(Document* doc, std::function<Ticks()> playhead, QWidget* parent)
    : QWidget(parent), doc_(doc), playhead_(std::move(playhead)) {
    setObjectName("effectsBrowser");
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(4);
    tabs_ = new QTabWidget;
    tabs_->setDocumentMode(true);
    // Search across the current page (names and categories), like Final Cut Pro's browser.
    search_ = new QLineEdit;
    search_->setObjectName("effectsSearch");
    search_->setPlaceholderText(tr("Search effects"));
    search_->setClearButtonEnabled(true);
    auto* searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(6, 6, 6, 0);
    searchRow->addWidget(search_);
    lay->addLayout(searchRow);

    effects_ = makeTree("effectsList", EffectsPage);
    effects_->setRootIsDecorated(true);
    std::map<std::string, QTreeWidgetItem*> categories;
    for (const auto& spec : videoEffects()) {
        QTreeWidgetItem*& cat = categories[spec.category];
        if (!cat) {
            cat = new QTreeWidgetItem(effects_, {i18n::effectText(spec.category)});
            cat->setFlags(Qt::ItemIsEnabled);
            QFont f = cat->font(0);
            f.setBold(true);
            cat->setFont(0, f);
        }
        auto* it = new QTreeWidgetItem(cat, {i18n::effectText(spec.name)});
        it->setData(0, kIdRole, QString::fromStdString(spec.type));
        it->setToolTip(0, spec.needsData ? tr("%1 — choose a .cube file in the Inspector after applying").arg(i18n::effectText(spec.name))
                                          : i18n::effectText(spec.name));
    }
    // Audio effects: one "Audio" category; applied to the selected clips' audio.
    {
        auto* cat = new QTreeWidgetItem(effects_, {tr("Audio")});
        cat->setFlags(Qt::ItemIsEnabled);
        QFont f = cat->font(0);
        f.setBold(true);
        cat->setFont(0, f);
        for (const auto& spec : audioEffectSpecs()) {
            auto* it = new QTreeWidgetItem(cat, {i18n::effectText(spec.name)});
            it->setData(0, kIdRole, kAudioPrefix + QString::fromStdString(spec.type));
            it->setToolTip(0, tr("%1 (%2) — adds the audio effect to the selected clips with audio")
                                  .arg(i18n::effectText(spec.name), i18n::effectText(spec.category)));
        }
    }
    // User effect presets (saved effect chains): "Presets" category, filled by rebuildPresets().
    {
        presetsCat_ = new QTreeWidgetItem(effects_, {tr("Presets")});
        presetsCat_->setFlags(Qt::ItemIsEnabled);
        QFont f = presetsCat_->font(0);
        f.setBold(true);
        presetsCat_->setFont(0, f);
    }
    effects_->expandAll();
    effects_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(effects_, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QTreeWidgetItem* it = effects_->itemAt(pos);
        const QString id = it ? it->data(0, kIdRole).toString() : QString();
        if (!id.startsWith(kPresetPrefix)) return;
        QMenu menu(this);
        QAction* apply = menu.addAction(tr("Apply to Selected Clips"));
        apply->setEnabled(apply_->isEnabled());
        QAction* remove = menu.addAction(tr("Remove Preset"));
        QAction* chosen = menu.exec(effects_->viewport()->mapToGlobal(pos));
        if (chosen == apply) applyPreset(id.mid(kPresetPrefix.size()));
        if (chosen == remove) removePreset(id.mid(kPresetPrefix.size()));
    });
    tabs_->addTab(effects_, tr("Effects"));

    transitions_ = makeTree("transitionsList", TransitionsPage);
    for (const auto& [type, name] : transitionTypes()) {
        auto* it = new QTreeWidgetItem(transitions_, {name});
        it->setData(0, kIdRole, QString::fromStdString(type));
        it->setToolTip(0, tr("Applies a 1 s %1 to the edit after the selected clip (or the edit nearest the playhead)").arg(name));
    }
    tabs_->addTab(transitions_, tr("Transitions"));

    titles_ = makeTree("titlesList", TitlesPage);
    for (size_t i = 0; i < titlePresets().size(); ++i) {
        auto* it = new QTreeWidgetItem(titles_, {titlePresets()[i].first});
        it->setData(0, kIdRole, QString::number(i));
        it->setToolTip(0, tr("Connects a 4 s title at the playhead"));
    }
    tabs_->addTab(titles_, tr("Titles"));
    lay->addWidget(tabs_, 1);

    auto* row = new QHBoxLayout;
    row->setContentsMargins(6, 0, 6, 6);
    apply_ = new QPushButton(tr("Apply"));
    apply_->setObjectName("effectsApply");
    savePreset_ = new QPushButton(tr("Save Preset…"));
    savePreset_->setObjectName("effectsSavePreset");
    savePreset_->setToolTip(tr("Save the selected clip's video and audio effects as a preset"));
    row->addWidget(savePreset_);
    row->addStretch(1);
    row->addWidget(apply_);
    rebuildPresets();
    lay->addLayout(row);

    connect(apply_, &QPushButton::clicked, this, [this] { applyCurrent(); });
    connect(savePreset_, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Save Effect Preset"), tr("Preset name:"), QLineEdit::Normal,
                                                   QString(), &ok);
        if (!ok) return;
        QString err;
        if (!saveSelectedAsPreset(name, &err)) QMessageBox::warning(this, tr("Save Effect Preset"), err);
    });
    for (QTreeWidget* t : {effects_, transitions_, titles_}) {
        connect(t, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* it) {
            if (it && it->data(0, kIdRole).isValid()) applyCurrent();
        });
        connect(t, &QTreeWidget::currentItemChanged, this, &EffectsBrowser::updateApply);
    }
    connect(tabs_, &QTabWidget::currentChanged, this, &EffectsBrowser::updateApply);
    connect(search_, &QLineEdit::textChanged, this, &EffectsBrowser::applyFilter);
    connect(tabs_, &QTabWidget::currentChanged, this, &EffectsBrowser::applyFilter);
    connect(doc_, &Document::selectionChanged, this, &EffectsBrowser::updateApply);
    connect(doc_, &Document::changed, this, &EffectsBrowser::updateApply);
    updateApply();
}

void EffectsBrowser::applyFilter() {
    const QString q = search_->text().trimmed();
    for (QTreeWidget* t : {effects_, transitions_, titles_}) {
        for (int i = 0; i < t->topLevelItemCount(); ++i) {
            QTreeWidgetItem* top = t->topLevelItem(i);
            const bool topMatches = q.isEmpty() || top->text(0).contains(q, Qt::CaseInsensitive);
            if (top->childCount() == 0) {  // a plain item (transitions, titles)
                top->setHidden(!topMatches);
                continue;
            }
            int visible = 0;
            for (int c = 0; c < top->childCount(); ++c) {
                QTreeWidgetItem* it = top->child(c);
                const bool show = topMatches || it->text(0).contains(q, Qt::CaseInsensitive);
                it->setHidden(!show);
                visible += show ? 1 : 0;
            }
            top->setHidden(visible == 0 && !q.isEmpty());
        }
    }
}

QTreeWidget* EffectsBrowser::currentTree() const {
    switch (tabs_->currentIndex()) {
        case EffectsPage: return effects_;
        case TransitionsPage: return transitions_;
        default: return titles_;
    }
}

bool EffectsBrowser::selectItem(Page page, const QString& id) {
    tabs_->setCurrentIndex(page);
    QTreeWidget* t = currentTree();
    for (QTreeWidgetItemIterator it(t); *it; ++it)
        if ((*it)->data(0, kIdRole).toString() == id) {
            t->setCurrentItem(*it);
            return true;
        }
    return false;
}

void EffectsBrowser::rebuildPresets() {
    const QString keep = effects_->currentItem() ? effects_->currentItem()->data(0, kIdRole).toString() : QString();
    qDeleteAll(presetsCat_->takeChildren());
    const auto presets = userEffectPresets();
    for (const auto& p : presets) {
        auto* it = new QTreeWidgetItem(presetsCat_, {p.name});
        it->setData(0, kIdRole, kPresetPrefix + p.name);
        QStringList parts;
        for (const auto& e : p.video)
            if (const EffectSpec* spec = findEffect(e.type)) parts << i18n::effectText(spec->name);
        for (const auto& e : p.audio)
            if (const AudioEffectSpec* spec = findAudioEffect(e.type)) parts << i18n::effectText(spec->name);
        it->setToolTip(0, tr("Preset: %1 — adds these effects to the selected clips").arg(parts.join(", ")));
        if (keep == kPresetPrefix + p.name) effects_->setCurrentItem(it);
    }
    if (presets.empty()) {
        auto* hint = new QTreeWidgetItem(presetsCat_, {tr("(select a clip with effects, then Save Preset…)")});
        hint->setFlags(Qt::NoItemFlags);
    }
    presetsCat_->setExpanded(true);
}

const Clip* EffectsBrowser::presetSource() const {
    if (doc_->selection().size() != 1) return nullptr;
    const ObjectId id = *doc_->selection().begin();
    for (const auto& pc : layoutSequence(doc_->sequence()))
        if (pc.clip->id == id) return pc.clip->effects.empty() && pc.clip->audioEffects.empty() ? nullptr : pc.clip;
    return nullptr;
}

bool EffectsBrowser::saveSelectedAsPreset(const QString& name, QString* error) {
    const Clip* c = presetSource();
    if (!c) {
        if (error) *error = tr("Select one clip that has effects.");
        return false;
    }
    if (!saveEffectPreset(name, *c, error)) return false;
    rebuildPresets();
    selectItem(EffectsPage, kPresetPrefix + name.trimmed());
    emit statusMessage(tr("Saved effect preset %1").arg(name.trimmed()));
    return true;
}

bool EffectsBrowser::removePreset(const QString& name) {
    if (!removeEffectPreset(name)) return false;
    rebuildPresets();
    updateApply();
    return true;
}

bool EffectsBrowser::applyPreset(const QString& name) {
    const auto all = userEffectPresets();
    const EffectPreset* p = findEffectPreset(all, name);
    if (!p) return false;
    EditResult r = applyEffectPreset(*doc_, *p, effectTargets(*doc_), audioEffectTargets(*doc_));
    if (!r) {
        emit statusMessage(i18n::errorText(r.error));
        return false;
    }
    emit statusMessage(tr("Applied preset %1").arg(name));
    return true;
}

void EffectsBrowser::updateApply() {
    savePreset_->setEnabled(presetSource() != nullptr);
    QTreeWidgetItem* it = currentTree()->currentItem();
    bool ok = it && it->data(0, kIdRole).isValid();
    switch (tabs_->currentIndex()) {
        case EffectsPage:
            if (ok && it->data(0, kIdRole).toString().startsWith(kPresetPrefix)) {
                ok = !effectTargets(*doc_).empty() || !audioEffectTargets(*doc_).empty();
                apply_->setToolTip(tr("Add the preset's effects to the selected clips"));
            } else if (ok && it->data(0, kIdRole).toString().startsWith(kAudioPrefix)) {
                ok = !audioEffectTargets(*doc_).empty();
                apply_->setToolTip(tr("Add the audio effect to the selected clips"));
            } else {
                ok = ok && !effectTargets(*doc_).empty();
                apply_->setToolTip(tr("Add the effect to the selected clips"));
            }
            break;
        case TransitionsPage:
            ok = ok && doc_->sequence().primary.size() >= 2;
            apply_->setToolTip(tr("Add the transition to the edit after the selected clip"));
            break;
        default:
            apply_->setToolTip(tr("Add the title at the playhead"));
            break;
    }
    apply_->setEnabled(ok);
}

bool EffectsBrowser::applyCurrent() {
    QTreeWidgetItem* it = currentTree()->currentItem();
    if (!it || !it->data(0, kIdRole).isValid()) return false;
    const QString id = it->data(0, kIdRole).toString();
    switch (tabs_->currentIndex()) {
        case EffectsPage:
            if (id.startsWith(kPresetPrefix)) return applyPreset(id.mid(kPresetPrefix.size()));
            return id.startsWith(kAudioPrefix) ? applyAudioEffect(id.mid(kAudioPrefix.size()).toStdString())
                                               : applyEffect(id.toStdString());
        case TransitionsPage: return applyTransitionType(id.toStdString());
        default: return applyTitle(id.toInt());
    }
}

bool EffectsBrowser::applyEffect(const std::string& type) {
    const EffectSpec* spec = findEffect(type);
    auto ids = effectTargets(*doc_);
    if (!spec || ids.empty()) {
        emit statusMessage(tr("Select one or more video clips or titles first"));
        return false;
    }
    EditResult r = doc_->edit(tr("Add %1").arg(i18n::effectText(spec->name)), [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids) {
            auto pc = tl.find(id);
            if (!pc) continue;
            std::vector<Effect> fx = pc->clip->effects;
            fx.push_back(makeEffect(type));
            if (auto e = tl.setEffects(id, std::move(fx)); !e) return e;
        }
        return {};
    });
    if (!r) {
        emit statusMessage(i18n::errorText(r.error));
        return false;
    }
    emit statusMessage(spec->needsData ? tr("Added %1 — choose a .cube file in the Inspector").arg(i18n::effectText(spec->name))
                                       : tr("Added %1").arg(i18n::effectText(spec->name)));
    return true;
}

bool EffectsBrowser::applyAudioEffect(const std::string& type) {
    const AudioEffectSpec* spec = findAudioEffect(type);
    auto ids = audioEffectTargets(*doc_);
    if (!spec || ids.empty()) {
        emit statusMessage(tr("Select one or more clips with audio first"));
        return false;
    }
    EditResult r = doc_->edit(tr("Add %1").arg(i18n::effectText(spec->name)), [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids) {
            auto pc = tl.find(id);
            if (!pc) continue;
            std::vector<Effect> fx = pc->clip->audioEffects;
            fx.push_back(makeAudioEffect(type));
            if (auto e = tl.setAudioEffects(id, std::move(fx)); !e) return e;
        }
        return {};
    });
    if (!r) {
        emit statusMessage(i18n::errorText(r.error));
        return false;
    }
    emit statusMessage(tr("Added %1").arg(i18n::effectText(spec->name)));
    return true;
}

bool EffectsBrowser::applyTransitionType(const std::string& type) {
    ObjectId left = transitionTarget(*doc_, playhead_ ? playhead_() : 0);
    QString note;
    EditResult r = applyTransition(*doc_, left, kTicksPerSecond, type, &note);
    if (!r) {
        emit statusMessage(i18n::errorText(r.error));
        return false;
    }
    emit statusMessage(note.isEmpty() ? tr("Added %1").arg(transitionName(type)) : note);
    return true;
}

bool EffectsBrowser::applyTitle(int preset) {
    if (preset < 0 || preset >= int(titlePresets().size())) return false;
    EditResult r = addTitleClip(*doc_, playhead_ ? playhead_() : 0, titlePresets()[size_t(preset)].second);
    if (!r) {
        emit statusMessage(i18n::errorText(r.error));
        return false;
    }
    return true;
}

}  // namespace vela
