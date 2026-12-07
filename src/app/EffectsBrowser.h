// Effects browser: video effects by category, audio effects (category "Audio"),
// transitions and title presets.
// Applying an item performs a real, undoable edit through Document::edit.
#pragma once

#include "Document.h"

#include <QWidget>

#include <functional>
#include <string>
#include <utility>
#include <vector>

class QLineEdit;
class QPushButton;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace vela {

// ---- Shared edit helpers (also used by MainWindow menu actions and the Inspector) ----

// Transition types the renderer implements: (type id, UI name).
const std::vector<std::pair<std::string, QString>>& transitionTypes();
QString transitionName(const std::string& type);

// The primary-storyline clip whose following edit point a transition command targets:
// the selected primary clip if exactly one is selected (and it has a right neighbour),
// otherwise the clip ending at the primary edit point nearest to `playhead`. 0 if none.
ObjectId transitionTarget(const Document& doc, Ticks playhead);

// Sets a transition of duration `d` on the edit after `leftId` (d == 0 removes it).
// When media handles or clip lengths are too short, the longest duration that fits
// (at least two frames) is used and `note` explains it.
EditResult applyTransition(Document& doc, ObjectId leftId, Ticks d, const std::string& type, QString* note = nullptr);

// Title presets offered in the browser: (UI name, settings).
const std::vector<std::pair<QString, TitleSettings>>& titlePresets();

// Adds a 4 s title at `at`: connected above the primary storyline (lane 1), or appended
// when `at` is at/after the end of the timeline. Selects the new clip.
EditResult addTitleClip(Document& doc, Ticks at, const TitleSettings& t, ObjectId* newId = nullptr);

// Clips the selection-based effect commands apply to (media with video, titles).
std::vector<ObjectId> effectTargets(const Document& doc);
// Selected clips audio effects apply to (media clips whose asset has audio).
std::vector<ObjectId> audioEffectTargets(const Document& doc);

// Drag-and-drop format of effects browser items: "<Page>:<item id>" (UTF-8).
inline constexpr const char* kEffectMime = "application/x-chan-effect";

class EffectsBrowser : public QWidget {
    Q_OBJECT
public:
    EffectsBrowser(Document* doc, std::function<Ticks()> playhead, QWidget* parent = nullptr);

    enum Page { EffectsPage = 0, TransitionsPage = 1, TitlesPage = 2 };
    // Selects the item with this id (effect type, "audio:" + audio effect type, transition
    // type or title preset index) on the given page; returns false if not found. Used by
    // tests and keyboard focus.
    bool selectItem(Page page, const QString& id);
    // Applies the current item of the current page (same as the Apply button).
    bool applyCurrent();
    // Saves the selected clip's video and audio effects as a user preset (Effects page,
    // "Presets" category, id "preset:" + name). Exactly one clip with effects must be selected.
    bool saveSelectedAsPreset(const QString& name, QString* error = nullptr);
    bool removePreset(const QString& name);

signals:
    void statusMessage(const QString& msg);

private:
    void updateApply();
    void applyFilter();  // search field: hide items whose name (or category) does not match
    bool applyEffect(const std::string& type);
    bool applyAudioEffect(const std::string& type);
    bool applyTransitionType(const std::string& type);
    bool applyTitle(int preset);
    bool applyPreset(const QString& name);
    void rebuildPresets();
    const Clip* presetSource() const;  // the single selected clip with effects, if any
    QTreeWidget* currentTree() const;

    Document* doc_;
    std::function<Ticks()> playhead_;
    QTabWidget* tabs_;
    QLineEdit* search_;
    QTreeWidget* effects_;
    QTreeWidget* transitions_;
    QTreeWidget* titles_;
    QPushButton* apply_;
    QPushButton* savePreset_;
    QTreeWidgetItem* presetsCat_ = nullptr;
};

}  // namespace vela
