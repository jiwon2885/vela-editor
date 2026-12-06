// Document: owns the project, the active sequence, undo history and file state.
// All edits go through Document::edit() so that undo, dirty tracking and
// change notification are uniform.
#pragma once

#include "vela/core/Model.h"
#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"

#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <set>

namespace vela {

// Immutable copy handed to background threads (playback, export, thumbnails).
struct Snapshot {
    Project project;
    size_t sequenceIndex = 0;
    uint64_t projectEpoch = 0;  // changes when a different project is loaded (asset ids are per-project)
    const Sequence& sequence() const { return project.sequences.at(sequenceIndex); }
};
using SnapshotPtr = std::shared_ptr<const Snapshot>;

class Document : public QObject {
    Q_OBJECT
public:
    explicit Document(QObject* parent = nullptr);

    Project& project() { return project_; }
    const Project& project() const { return project_; }
    Sequence& sequence() { return project_.sequences.at(seqIndex_); }
    const Sequence& sequence() const { return project_.sequences.at(seqIndex_); }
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
    // After loading an autosave: point at the original file (may be empty) and mark unsaved.
    void adoptRecovered(const QString& originalPath);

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

    bool canUndo() const { return history_.canUndo(); }
    bool canRedo() const { return history_.canRedo(); }
    QString undoLabel() const { return QString::fromStdString(history_.undoLabel()); }
    QString redoLabel() const { return QString::fromStdString(history_.redoLabel()); }
    void undo();
    void redo();

    void setSequenceFormat(const VideoFormat& f);
    MediaLimits limitsFor(const Clip& c) const;

    // Selection (clip ids) lives here so all views agree.
    const std::set<ObjectId>& selection() const { return selection_; }
    void setSelection(std::set<ObjectId> ids);

signals:
    void changed();            // model content changed
    void selectionChanged();
    void fileStateChanged();   // path or dirty flag changed
    void assetsChanged();

private:
    void touch(bool markDirty = true);
    void ensureSequence();

    Project project_;
    size_t seqIndex_ = 0;
    EditHistory history_;
    QString filePath_;
    bool dirty_ = false;
    std::set<ObjectId> selection_;
    std::unique_ptr<Sequence> gesture_;
    SnapshotPtr snapshot_;
    uint64_t projectEpoch_ = 0;
};

}  // namespace vela
