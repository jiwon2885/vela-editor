#include "Document.h"

#include "Language.h"

#include "vela/media/Media.h"

#include <QFileInfo>

#include <algorithm>

namespace vela {

Document::Document(QObject* parent) : QObject(parent) { newProject(); }

Timeline Document::timeline() {
    return Timeline(sequence(), project_.nextId, [this](const Clip& c) { return limitsFor(c); }, &project_.compounds,
                    &project_.multicams);
}

MediaLimits Document::limitsFor(const Clip& c) const {
    if (c.isCompound()) {
        const Sequence* def = project_.findCompound(c.compoundId);
        return def ? MediaLimits{0, compoundDuration(*def)} : MediaLimits{};
    }
    if (c.isMulticam()) {
        const Multicam* def = project_.findMulticam(c.multicamId);
        return def ? MediaLimits{0, def->duration} : MediaLimits{};
    }
    const Asset* a = project_.findAsset(c.assetId);
    if (!a || a->info.isStill) return {};
    return {0, a->info.duration};
}

bool Document::isEmpty() const { return project_.assets.empty() && sequence().primary.empty(); }

void Document::ensureSequence() {
    if (project_.sequences.empty()) {
        Sequence s;
        s.id = project_.allocateId();
        s.name = "Sequence 1";
        project_.sequences.push_back(s);
    }
    seqIndex_ = 0;
}

void Document::touch(bool markDirty) {
    // Instances follow their definitions' length (edits inside a compound clip, undo).
    syncCompoundInstances(project_, compoundDurations_);
    auto snap = std::make_shared<Snapshot>();
    snap->project = project_;
    snap->sequenceIndex = seqIndex_;
    snap->compoundId = compoundStack_.empty() ? 0 : compoundStack_.back();
    snap->projectEpoch = projectEpoch_;
    snapshot_ = std::move(snap);
    if (markDirty && !dirty_) {
        dirty_ = true;
        emit fileStateChanged();
    }
    emit changed();
}

void Document::newProject() {
    ++projectEpoch_;
    project_ = Project{};
    ensureSequence();
    pruneUnusedCompounds(project_);  // no undo history can refer to them any more
    pruneUnusedMulticams(project_);
    compoundStack_.clear();
    compoundDurations_.clear();
    histories_.clear();
    selection_.clear();
    range_ = {0, 0};
    gesture_.reset();
    filePath_.clear();
    dirty_ = false;
    touch(false);
    emit assetsChanged();
    emit selectionChanged();
    emit fileStateChanged();
    emit sequencesChanged();
}

bool Document::open(const QString& path, QString* error) {
    Project p;
    auto r = loadProject(pathFromUtf8(path.toStdString()), p);
    if (!r) {
        if (error) *error = i18n::errorText(r.error);
        return false;
    }
    ++projectEpoch_;
    project_ = std::move(p);
    ensureSequence();
    pruneUnusedCompounds(project_);  // no undo history can refer to them any more
    pruneUnusedMulticams(project_);
    compoundStack_.clear();
    compoundDurations_.clear();
    histories_.clear();
    selection_.clear();
    range_ = {0, 0};
    gesture_.reset();
    filePath_ = path;
    dirty_ = false;
    touch(false);
    emit assetsChanged();
    emit selectionChanged();
    emit fileStateChanged();
    emit sequencesChanged();
    return true;
}

bool Document::save(QString* error) {
    if (filePath_.isEmpty()) {
        if (error) *error = "No file name";
        return false;
    }
    return saveAs(filePath_, error);
}

bool Document::saveAs(const QString& path, QString* error) {
    if (project_.name == "Untitled Project") project_.name = QFileInfo(path).completeBaseName().toStdString();
    auto r = saveProject(project_, pathFromUtf8(path.toStdString()));
    if (!r) {
        if (error) *error = i18n::errorText(r.error);
        return false;
    }
    filePath_ = path;
    dirty_ = false;
    emit fileStateChanged();
    return true;
}

bool Document::saveAutosave(const QString& path, QString* error) const {
    auto r = writeFileAtomic(pathFromUtf8(path.toStdString()), projectToJson(project_));
    if (!r && error) *error = i18n::errorText(r.error);
    return r.ok;
}

void Document::replaceProject(Project p) {
    ++projectEpoch_;
    project_ = std::move(p);
    ensureSequence();
    pruneUnusedCompounds(project_);  // no undo history can refer to them any more
    pruneUnusedMulticams(project_);
    compoundStack_.clear();
    compoundDurations_.clear();
    histories_.clear();
    selection_.clear();
    range_ = {0, 0};
    gesture_.reset();
    filePath_.clear();
    dirty_ = true;
    touch(false);
    emit assetsChanged();
    emit selectionChanged();
    emit fileStateChanged();
    emit sequencesChanged();
}
void Document::adoptRecovered(const QString& originalPath) {
    filePath_ = originalPath;
    dirty_ = true;
    emit fileStateChanged();
}

bool Document::relinkAsset(ObjectId id, const QString& path, QString* error) {
    auto it = project_.assets.find(id);
    if (it == project_.assets.end()) return false;
    auto r = probeMedia(QFileInfo(path).absoluteFilePath().toStdString());
    if (!r.ok) {
        if (error) *error = i18n::errorText(r.error);
        return false;
    }
    const MediaInfo& old = it->second.info;
    if (r.info.hasVideo != old.hasVideo || r.info.hasAudio != old.hasAudio) {
        if (error) *error = tr("The file has different streams (video/audio) than the original.");
        return false;
    }
    // Every clip using this asset must still fit inside the new media.
    Ticks needed = 0;
    auto scan = [&](const Sequence& seq) {
        for (const auto& pc : layoutSequence(seq))
            if (pc.clip->kind == ClipKind::Media && pc.clip->assetId == id) needed = std::max(needed, pc.clip->mediaSpan().end());
    };
    for (const auto& seq : project_.sequences) scan(seq);
    for (const auto& [cid, def] : project_.compounds) scan(def);
    // Multicam angles play the asset for its whole length (sync offsets are fixed). B-036:
    // only multicams some clip uses (an undone New Multicam Clip leaves its definition).
    const std::set<ObjectId> usedMulticams = referencedMulticams(project_);
    for (const auto& [mid, mc] : project_.multicams)
        if (usedMulticams.count(mid))
            for (const auto& ang : mc.angles)
                if (ang.assetId == id) needed = std::max(needed, old.isStill ? Ticks(0) : old.duration);
    if (!r.info.isStill && r.info.duration + r.info.frameRate.frameDuration() < needed) {
        if (error) *error = tr("The file is shorter than the clips that use it.");
        return false;
    }
    it->second.path = QFileInfo(path).absoluteFilePath().toStdString();
    it->second.info = r.info;
    it->second.online = true;
    // A proxy was made from the previous file and may not match the new one: drop the
    // reference (the file stays on disk; Create Proxy Media makes a new one).
    it->second.proxyPath.clear();
    ++projectEpoch_;  // decoders keyed by asset id must reopen the new file
    touch();
    emit mediaRelinked();
    emit assetsChanged();
    return true;
}

bool Document::setAssetProxy(ObjectId id, const std::string& proxyPath) {
    auto it = project_.assets.find(id);
    if (it == project_.assets.end()) return false;
    if (it->second.proxyPath == proxyPath) return true;
    it->second.proxyPath = proxyPath;
    touch();
    emit assetsChanged();
    return true;
}

std::vector<ObjectId> Document::importFiles(const QStringList& paths, QStringList* errors) {
    std::vector<ObjectId> ids;
    for (const auto& path : paths) {
        std::string p = QFileInfo(path).absoluteFilePath().toStdString();
        bool duplicate = false;
        for (const auto& [id, a] : project_.assets)
            if (a.path == p) {
                ids.push_back(id);
                duplicate = true;
            }
        if (duplicate) continue;
        auto r = probeMedia(p);
        if (!r.ok) {
            if (errors) *errors << QString("%1: %2").arg(QFileInfo(path).fileName(), i18n::errorText(r.error));
            continue;
        }
        Asset a;
        a.id = project_.allocateId();
        a.path = p;
        a.name = QFileInfo(path).fileName().toStdString();
        a.info = r.info;
        bool firstVideo = r.info.hasVideo && !r.info.isStill && sequence().primary.empty() &&
                          std::none_of(project_.assets.begin(), project_.assets.end(),
                                       [](const auto& kv) { return kv.second.info.hasVideo; });
        project_.assets[a.id] = a;
        ids.push_back(a.id);
        // Like FCP's automatic project settings: the first video defines the format
        // while the timeline is still empty.
        if (firstVideo && r.info.width > 0 && r.info.frameRate.isExact()) {
            sequence().format.width = r.info.width & ~1;
            sequence().format.height = r.info.height & ~1;
            sequence().format.frameRate = r.info.frameRate;
        }
    }
    if (!ids.empty()) {
        touch();
        emit assetsChanged();
    }
    return ids;
}

EditResult Document::edit(const QString& label, const std::function<EditResult(Timeline&)>& op) {
    if (gesture_) cancelGesture();
    Sequence before = sequence();
    Timeline tl = timeline();
    EditResult r = op(tl);
    if (r) tl.finish();
    if (!r) {
        sequence() = std::move(before);  // operations are atomic; restore defensively
        return r;
    }
    if (before == sequence()) return r;
    if (!group_) history().push(before, label.toStdString());  // a group pushes once, at its end
    // Drop selections that no longer exist.
    std::set<ObjectId> sel;
    auto placed = layoutSequence(sequence());
    for (ObjectId id : selection_)
        for (const auto& pc : placed)
            if (pc.clip->id == id) sel.insert(id);
    bool selChanged = sel != selection_;
    selection_ = std::move(sel);
    touch();
    if (selChanged) emit selectionChanged();
    return r;
}

void Document::beginGesture() { gesture_ = std::make_unique<Sequence>(sequence()); }

void Document::beginEditGroup() {
    if (!group_) group_ = std::make_unique<Sequence>(sequence());
}

void Document::endEditGroup(const QString& label) {
    if (!group_) return;
    std::unique_ptr<Sequence> before = std::move(group_);
    if (!(*before == sequence())) {
        history().push(*before, label.toStdString());
        touch();
    }
}

EditResult Document::previewGesture(const std::function<EditResult(Timeline&)>& op) {
    if (!gesture_) return EditResult::fail("No gesture");
    Sequence backup = sequence();
    sequence() = *gesture_;
    Timeline tl = timeline();
    EditResult r = op(tl);
    if (r) tl.finish();
    if (!r) {
        sequence() = std::move(backup);  // keep the last valid preview
        return r;
    }
    touch(false);
    return r;
}

void Document::commitGesture(const QString& label) {
    if (!gesture_) return;
    if (!(*gesture_ == sequence())) {
        history().push(*gesture_, label.toStdString());
        gesture_.reset();
        touch();
    } else {
        gesture_.reset();
    }
}

void Document::cancelGesture() {
    if (!gesture_) return;
    sequence() = *gesture_;
    gesture_.reset();
    touch(false);
}

void Document::undo() {
    if (gesture_) cancelGesture();
    if (history().undo(sequence())) touch();
}

void Document::redo() {
    if (gesture_) cancelGesture();
    if (history().redo(sequence())) touch();
}

void Document::setSequenceFormat(const VideoFormat& f) {
    if (sequence().format == f) return;
    history().push(sequence(), "Sequence Settings");
    sequence().format = f;
    touch();
}

void Document::setMasterLimiter(bool on) {
    if (sequence().masterLimiter == on) return;
    history().push(sequence(), on ? "Enable Master Limiter" : "Disable Master Limiter");
    sequence().masterLimiter = on;
    touch();
}

const EditHistory& Document::history() const {
    static const EditHistory empty;
    auto it = histories_.find(sequence().id);
    return it == histories_.end() ? empty : it->second;
}

bool Document::setActiveSequence(size_t index) {
    if (index >= project_.sequences.size()) return false;
    if (index == seqIndex_ && compoundStack_.empty()) return true;
    if (gesture_) cancelGesture();
    seqIndex_ = index;
    compoundStack_.clear();
    selection_.clear();
    range_ = {0, 0};
    touch(false);
    emit selectionChanged();
    emit rangeChanged();
    emit sequencesChanged();
    return true;
}

size_t Document::addSequence(Sequence s) {
    if (gesture_) cancelGesture();
    if (s.id == 0) s.id = project_.allocateId();
    project_.sequences.push_back(std::move(s));
    seqIndex_ = project_.sequences.size() - 1;
    compoundStack_.clear();
    selection_.clear();
    range_ = {0, 0};
    touch();
    emit selectionChanged();
    emit rangeChanged();
    emit sequencesChanged();
    return seqIndex_;
}

bool Document::removeSequence(size_t index) {
    if (index >= project_.sequences.size() || project_.sequences.size() < 2) return false;
    if (gesture_) cancelGesture();
    histories_.erase(project_.sequences[index].id);
    if (seqIndex_ > index) --seqIndex_;  // the active sequence moves down one slot
    project_.sequences.erase(project_.sequences.begin() + std::ptrdiff_t(index));
    compoundStack_.clear();
    seqIndex_ = std::min(seqIndex_, project_.sequences.size() - 1);  // removed the active one: its neighbour
    selection_.clear();
    range_ = {0, 0};
    touch();
    emit selectionChanged();
    emit rangeChanged();
    emit sequencesChanged();
    return true;
}

bool Document::openCompound(ObjectId clipId) {
    const Clip* clip = nullptr;
    for (const auto& pc : layoutSequence(sequence()))
        if (pc.clip->id == clipId) clip = pc.clip;
    if (!clip || !clip->isCompound() || !project_.findCompound(clip->compoundId)) return false;
    if (gesture_) cancelGesture();
    compoundStack_.push_back(clip->compoundId);
    selection_.clear();
    range_ = {0, 0};
    touch(false);
    emit selectionChanged();
    emit rangeChanged();
    emit navigationChanged();
    return true;
}

bool Document::closeCompound() {
    if (compoundStack_.empty()) return false;
    if (gesture_) cancelGesture();
    compoundStack_.pop_back();
    selection_.clear();
    range_ = {0, 0};
    touch(false);
    emit selectionChanged();
    emit rangeChanged();
    emit navigationChanged();
    return true;
}

void Document::closeAllCompounds() {
    while (closeCompound()) {
    }
}

QStringList Document::breadcrumb() const {
    QStringList names{QString::fromStdString(rootSequence().name)};
    for (ObjectId id : compoundStack_)
        if (const Sequence* def = project_.findCompound(id)) names << QString::fromStdString(def->name);
    return names;
}

void Document::setTimelineRange(TimeRange r) {
    if (r.duration < 0) r = {r.start + r.duration, -r.duration};
    if (r == range_) return;
    range_ = r;
    emit rangeChanged();
}

void Document::setAssetRange(ObjectId asset, TimeRange r) {
    auto it = project_.assets.find(asset);
    if (it == project_.assets.end() || it->second.marked == r) return;
    it->second.marked = r;
    touch();
    emit assetsChanged();
}

void Document::setSelection(std::set<ObjectId> ids) {
    if (ids == selection_) return;
    selection_ = std::move(ids);
    emit selectionChanged();
}

}  // namespace vela
