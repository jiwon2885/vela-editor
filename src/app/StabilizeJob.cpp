#include "StabilizeJob.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QThread>

#include <algorithm>

namespace vela {

namespace {
const Asset* videoAssetOf(const Project& p, const Clip& c) {
    if (c.kind != ClipKind::Media) return nullptr;
    const Asset* a = p.findAsset(c.assetId);
    return a && a->info.hasVideo && !a->info.isStill ? a : nullptr;
}
}  // namespace

TimeRange stabilizeAnalysisRange(const Clip& clip) {
    const TimeRange span = clip.mediaSpan();
    const Ticks begin = std::max<Ticks>(0, span.start - kTicksPerSecond);
    return {begin, span.end() + kTicksPerSecond - begin};
}

StabilizeState stabilizeState(const Project& project, const Clip& clip, const Effect& effect, int* frames) {
    if (frames) *frames = 0;
    if (!videoAssetOf(project, clip)) return StabilizeState::NotApplicable;
    if (effect.data.empty()) return StabilizeState::NotAnalysed;
    StabilizeData d;
    if (!parseStabilizeData(effect.data, d)) return StabilizeState::Unreadable;
    if (frames) *frames = int(d.motion.size());
    if (d.assetId != clip.assetId) return StabilizeState::OtherMedia;
    const TimeRange span = clip.mediaSpan();
    // The last needed frame starts before span.end(); frameAt() covers [start, end()).
    if (d.frameAt(span.start) < 0 || d.frameAt(std::max(span.start, span.end() - 1)) < 0) return StabilizeState::Partial;
    return StabilizeState::Current;
}

QString stabilizeStateText(StabilizeState s, int frames) {
    switch (s) {
        case StabilizeState::NotApplicable: return QObject::tr("Stabilization needs a clip with video media.");
        case StabilizeState::NotAnalysed: return QObject::tr("Not analysed: click Analyze (no correction until then).");
        case StabilizeState::Unreadable: return QObject::tr("The analysis data is unreadable: analyse again.");
        case StabilizeState::OtherMedia: return QObject::tr("Analysed for different media: analyse again.");
        case StabilizeState::Partial:
            return QObject::tr("The analysis covers only part of the clip (the rest is not corrected): analyse again.");
        case StabilizeState::Current: return QObject::tr("Analysis is current (%1 frames).").arg(frames);
    }
    return {};
}

StabilizeAnalyzer::StabilizeAnalyzer(Document* doc, QObject* parent) : QObject(parent), doc_(doc) {
    timer_.setInterval(100);
    connect(&timer_, &QTimer::timeout, this, &StabilizeAnalyzer::poll);
}

StabilizeAnalyzer::~StabilizeAnalyzer() {
    cancel_ = true;
    if (worker_.joinable()) worker_.join();
}

bool StabilizeAnalyzer::start(ObjectId clipId, size_t effectIndex, QString* error) {
    auto fail = [&](const QString& m) {
        if (error) *error = m;
        return false;
    };
    if (running_) return fail(tr("A stabilization analysis is already running."));
    auto pc = doc_->timeline().find(clipId);
    if (!pc) return fail(tr("The clip is not in the open timeline."));
    const Clip& c = *pc->clip;
    if (effectIndex >= c.effects.size() || c.effects[effectIndex].type != "stabilize")
        return fail(tr("The clip has no stabilization effect at that position."));
    const Asset* a = videoAssetOf(doc_->project(), c);
    if (!a) return fail(stabilizeStateText(StabilizeState::NotApplicable, 0));
    if (!a->online) return fail(tr("The clip's media is offline."));
    clip_ = clipId;
    asset_ = a->id;
    effect_ = effectIndex;
    epoch_ = doc_->projectEpoch();
    running_ = true;
    progress_ = 0.0;
    cancel_ = false;
    done_ = false;
    const std::string path = a->path;
    const ObjectId assetId = a->id;
    const TimeRange range = stabilizeAnalysisRange(c);
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, path, assetId, range] {
        StabilizeAnalysisResult r = analyzeStabilization(path, assetId, range, [this](double f) {
            progress_ = f;
            return !cancel_.load();
        });
        result_ = std::move(r);
        done_ = true;
    });
    timer_.start();
    emit progressChanged();
    return true;
}

void StabilizeAnalyzer::cancel() {
    if (running_) cancel_ = true;
}

void StabilizeAnalyzer::poll() {
    if (!running_) {
        timer_.stop();
        return;
    }
    if (!done_) {
        emit progressChanged();
        return;
    }
    worker_.join();
    timer_.stop();
    running_ = false;
    StabilizeAnalysisResult r = std::move(result_);
    result_ = {};
    bool ok = false;
    QString message;
    if (r.cancelled) {
        message = tr("Stabilization analysis cancelled.");
    } else if (!r.ok) {
        message = tr("Stabilization analysis failed: %1").arg(QString::fromStdString(r.error));
    } else if (doc_->projectEpoch() != epoch_) {
        message = tr("Stabilization analysis discarded (the project changed).");
    } else {
        const ObjectId id = clip_, asset = asset_;
        const size_t want = effect_;
        const std::string data = r.encoded;
        EditResult er = doc_->edit(tr("Analyze Stabilization"), [&](Timeline& tl) -> EditResult {
            auto pc = tl.find(id);
            if (!pc) return EditResult::fail("The analysed clip is no longer in the open timeline");
            if (pc->clip->kind != ClipKind::Media || pc->clip->assetId != asset)
                return EditResult::fail("The clip's media changed during the analysis");
            std::vector<Effect> fx = pc->clip->effects;
            size_t idx = want;
            if (idx >= fx.size() || fx[idx].type != "stabilize") {  // reordered meanwhile: first stabilize effect
                idx = fx.size();
                for (size_t i = 0; i < fx.size(); ++i)
                    if (fx[i].type == "stabilize") {
                        idx = i;
                        break;
                    }
            }
            if (idx >= fx.size()) return EditResult::fail("The clip no longer has a stabilization effect");
            fx[idx].data = data;
            return tl.setEffects(id, std::move(fx));
        });
        ok = bool(er);
        message = ok ? tr("Stabilization analysed: %1 frames.").arg(r.data.motion.size())
                     : tr("Stabilization analysis not applied: %1").arg(QString::fromStdString(er.error));
    }
    emit progressChanged();
    emit finished(ok, message);
}

bool StabilizeAnalyzer::waitForIdle(int timeoutMs) {
    QDeadlineTimer deadline(timeoutMs);
    while (running_ && !deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(5);
    }
    return !running_;
}

}  // namespace vela
