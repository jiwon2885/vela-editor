// Document: owns the project, the active sequence, undo history and file state.
// All edits go through Document::edit() so that undo, dirty tracking and
// change notification are uniform.
#pragma once

#include "vela/core/Model.h"
#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"

#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace vela {

// Immutable copy handed to background threads (playback, export, thumbnails).
struct Snapshot {
    Project project;
    size_t sequenceIndex = 0;
    uint64_t projectEpoch = 0;  // changes when a different project is loaded (asset ids are per-project)
    // Non-zero while a compound clip is open in the timeline: playback, scopes, AI and
    // export then work on that compound's storyline (what the timeline shows).
    ObjectId compoundId = 0;
    const Sequence& sequence() const {
        return compoundId ? project.compounds.at(compoundId) : project.sequences.at(sequenceIndex);
    }
};
using SnapshotPtr = std::shared_ptr<const Snapshot>;

class Document : public QObject {
    Q_OBJECT
public:
    explicit Document(QObject* parent = nullptr);

    Project& project() { return project_; }
    const Project& project() const { return project_; }
    // The timeline being shown and edited: the active sequence, or the innermost compound
    // clip opened from it (see openCompound).
    Sequence& sequence() {
        return compoundStack_.empty() ? project_.sequences.at(seqIndex_) : project_.compounds.at(compoundStack_.back());
    }
    const Sequence& sequence() const {
        return compoundStack_.empty() ? project_.sequences.at(seqIndex_) : project_.compounds.at(compoundStack_.back());
    }
    // The active top-level sequence (ignores open compound clips).
    const Sequence& rootSequence() const { return project_.sequences.at(seqIndex_); }
    Timeline timeline();
    SnapshotPtr snapshot() const { return snapshot_; }

    QString filePath() const { return filePath_; }
    bool isDirty() const { return dirty_; }
    bool isEmpty() const;

    void newProject();
    bool open(const QString& path, QString* error);
    bool save(QString* error);
    bool saveAs(const QString& path, QString* error);
    bool saveAutosave(const QString& path, QString* error) const;
    // Replaces the document with an imported project (unsaved, no file path).
    void replaceProject(Project p);
    // After loading an autosave: point at the original file (may be empty) and mark unsaved.
    void adoptRecovered(const QString& originalPath);

    // Points an asset at a different file (missing/moved media). The new file must be
    // compatible: same kinds of streams and at least as long as the clips that use it.
    bool relinkAsset(ObjectId id, const QString& path, QString* error);

    // Sets (or clears, with an empty path) an asset's proxy file. Not an undo step (like
    // relinking); marks the project modified and updates the snapshot.
    bool setAssetProxy(ObjectId id, const std::string& proxyPath);
    // Changes whenever a different project is loaded or media is relinked (asset ids or
    // their files change meaning); background jobs compare it before applying results.
    uint64_t projectEpoch() const { return projectEpoch_; }

    // Imports media files; returns ids of new assets. Errors are collected per file.
    std::vector<ObjectId> importFiles(const QStringList& paths, QStringList* errors);

    // Runs a mutating operation with undo support. Returns the operation's result.
    EditResult edit(const QString& label, const std::function<EditResult(Timeline&)>& op);
    // Live drag edits: begin() saves the base state, preview() re-applies from it,
    // commit()/cancel() finish the gesture as a single undo step.
    void beginGesture();
    EditResult previewGesture(const std::function<EditResult(Timeline&)>& op);
    void commitGesture(const QString& label);
    void cancelGesture();
    bool inGesture() const { return gesture_ != nullptr; }
    // Edit group: edit() calls between begin and end apply at once but make one undo step
    // (labelled at the end), e.g. dragging a value label in the Inspector. Nested begins are
    // ignored; an empty group leaves no undo step.
    void beginEditGroup();
    void endEditGroup(const QString& label);
    bool inEditGroup() const { return group_ != nullptr; }

    bool canUndo() const { return history().canUndo(); }
    bool canRedo() const { return history().canRedo(); }
    QString undoLabel() const { return QString::fromStdString(history().undoLabel()); }
    QString redoLabel() const { return QString::fromStdString(history().redoLabel()); }
    void undo();
    void redo();

    void setSequenceFormat(const VideoFormat& f);
    // Master-bus limiter of the active sequence (undoable, like the format).
    void setMasterLimiter(bool on);

    // ---- multiple sequences ------------------------------------------------------
    size_t sequenceIndex() const { return seqIndex_; }
    // Makes another sequence of the project the one shown and edited. Selection, range
    // and gestures are reset; each sequence keeps its own undo history.
    bool setActiveSequence(size_t index);
    // Adds a sequence (ids must be unique in the project) and makes it active.
    // Returns its index.
    size_t addSequence(Sequence s);
    // Removes a sequence (not the last one). Not undoable: the UI asks first.
    bool removeSequence(size_t index);
    MediaLimits limitsFor(const Clip& c) const;

    // ---- compound clip navigation (FCP: double-click opens a compound clip) ---------
    // Opens the compound clip `clipId` of the current timeline: the timeline and viewer
    // then show its contents; edits change the shared definition (every instance) and
    // have their own undo history. Selection and range are reset.
    bool openCompound(ObjectId clipId);
    // Returns to the parent timeline (false if none is open).
    bool closeCompound();
    void closeAllCompounds();
    bool inCompound() const { return !compoundStack_.empty(); }
    // Definition ids from the outermost opened compound to the current one.
    const std::vector<ObjectId>& compoundPath() const { return compoundStack_; }
    // "Sequence > Compound > Inner" names for a breadcrumb.
    QStringList breadcrumb() const;

    // Timeline range selection (I/O marks); duration 0 = none.
    TimeRange timelineRange() const { return range_; }
    void setTimelineRange(TimeRange r);
    // Browser In/Out on an asset (source time); duration 0 = whole clip. Not an undo step.
    void setAssetRange(ObjectId asset, TimeRange r);

    // Selection (clip ids) lives here so all views agree.
    const std::set<ObjectId>& selection() const { return selection_; }
    void setSelection(std::set<ObjectId> ids);

signals:
    void changed();            // model content changed
    void selectionChanged();
    void rangeChanged();
    void fileStateChanged();   // path or dirty flag changed
    void sequencesChanged();   // a sequence was added/removed/renamed or the active one changed
    void assetsChanged();
    void mediaRelinked();  // cached thumbnails/waveforms are stale
    void navigationChanged();  // a compound clip was opened or closed

private:
    void touch(bool markDirty = true);
    void ensureSequence();

    Project project_;
    size_t seqIndex_ = 0;
    // Undo history per sequence (keyed by sequence id): snapshots of one sequence must
    // never be restored into another.
    EditHistory& history() { return histories_[sequence().id]; }
    const EditHistory& history() const;
    std::map<ObjectId, EditHistory> histories_;
    QString filePath_;
    bool dirty_ = false;
    std::set<ObjectId> selection_;
    TimeRange range_{0, 0};
    std::unique_ptr<Sequence> gesture_;
    std::unique_ptr<Sequence> group_;  // state before the open edit group
    std::vector<ObjectId> compoundStack_;
    std::map<ObjectId, Ticks> compoundDurations_;  // last seen, for syncCompoundInstances
    SnapshotPtr snapshot_;
    uint64_t projectEpoch_ = 0;
};

}  // namespace vela
