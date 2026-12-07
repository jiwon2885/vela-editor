#include "AngleViewer.h"

#include "Theme.h"

#include "vela/media/Media.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>

namespace vela {

namespace {
constexpr int kHeader = 34;   // header strip (mode combo, clip info)
constexpr int kGap = 6;       // between cells
constexpr int kMaxThumbW = 480;
}  // namespace

AngleViewer::AngleViewer(Document* doc, QWidget* parent) : QWidget(parent, Qt::Window), doc_(doc) {
    setObjectName("angleViewer");
    setWindowTitle(tr("Angle Viewer"));
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 220);
    resize(720, 460);
    auto* header = new QWidget(this);
    header->setObjectName("angleViewerHeader");
    auto* h = new QHBoxLayout(header);
    h->setContentsMargins(8, 4, 8, 4);
    mode_ = new QComboBox;
    mode_->setObjectName("angleMode");
    mode_->addItem(tr("Switch Video and Audio"), int(AngleSwitch::Both));
    mode_->addItem(tr("Switch Video Only"), int(AngleSwitch::Video));
    mode_->addItem(tr("Switch Audio Only"), int(AngleSwitch::Audio));
    mode_->setToolTip(tr("What clicking an angle (or pressing 1-9) switches"));
    info_ = new QLabel;
    info_->setStyleSheet("color: #a0a0a8;");
    h->addWidget(mode_);
    h->addWidget(info_, 1);
    header->setGeometry(0, 0, width(), kHeader);
    throttle_.setSingleShot(true);
    connect(&throttle_, &QTimer::timeout, this, &AngleViewer::sendRequest);
    worker_ = std::thread([this] { run(); });
    setTarget(0, 0);
}

AngleViewer::~AngleViewer() {
    {
        std::lock_guard l(mutex_);
        quit_ = true;
        pending_.reset();
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

AngleSwitch AngleViewer::switchMode() const { return AngleSwitch(mode_->currentData().toInt()); }

void AngleViewer::setSwitchMode(AngleSwitch m) {
    const int i = mode_->findData(int(m));
    if (i >= 0) mode_->setCurrentIndex(i);
}

QImage AngleViewer::angleImage(int index) const {
    return index >= 0 && index < int(images_.size()) ? images_[size_t(index)] : QImage();
}

Ticks AngleViewer::angleImageTime(int index) const {
    return index >= 0 && index < int(imageTime_.size()) ? imageTime_[size_t(index)] : INT64_MIN;
}

void AngleViewer::setPlaying(bool playing) {
    if (playing_ == playing) return;
    playing_ = playing;
    if (!playing && throttle_.isActive()) sendRequest();  // the frame playback stopped on, now
}

void AngleViewer::setTarget(ObjectId clipId, Ticks t) {
    const Clip* clip = nullptr;
    Ticks local = 0;
    if (clipId)
        for (const auto& pc : layoutSequence(doc_->sequence()))
            if (pc.clip->id == clipId && pc.clip->isMulticam()) {
                clip = pc.clip;
                local = pc.clip->start + (std::clamp(t, pc.range.start, pc.range.end() - 1) - pc.range.start);
            }
    const Multicam* mc = clip ? doc_->project().findMulticam(clip->multicamId) : nullptr;
    if (!mc) {
        const bool changed = clipId_ != 0 || !names_.empty();
        clipId_ = multicamId_ = 0;
        angleIds_.clear();
        names_.clear();
        images_.clear();
        imageGen_.clear();
        imageTime_.clear();
        videoAngle_ = audioAngle_ = 0;
        info_->setText(tr("Move the playhead over a multicam clip (Clip > New Multicam Clip)."));
        lastMulticam_ = 0;
        if (changed) update();
        return;
    }
    const bool newClip = multicamId_ != mc->id;
    clipId_ = clip->id;
    multicamId_ = mc->id;
    local_ = local;
    videoAngle_ = clip->videoAngle;
    audioAngle_ = clip->audioAngle;
    angleIds_.clear();
    names_.clear();
    for (const auto& a : mc->angles) {
        angleIds_.push_back(a.id);
        names_.push_back(QString::fromStdString(a.name));
    }
    if (newClip || images_.size() != names_.size()) {
        images_.assign(names_.size(), QImage());
        imageGen_.assign(names_.size(), 0);
        imageTime_.assign(names_.size(), INT64_MIN);
        minGen_ = generation_ + 1;  // late images of the previous clip's requests are ignored
    }
    info_->setText(tr("%1 — %2 angles").arg(QString::fromStdString(mc->name)).arg(mc->angles.size()));
    requestFrames();
    update();
}

QSize AngleViewer::thumbSize() const {
    const QRect r = cellRect(0);
    const double dpr = devicePixelRatioF();
    int w = std::clamp(int(r.width() * dpr), 16, kMaxThumbW);
    int h = std::max(16, int(r.height() * dpr));
    return {w & ~1, h & ~1};
}

void AngleViewer::requestFrames() {
    if (!multicamId_ || names_.empty()) return;
    // While playing, at most one request per kPlayingIntervalMs; the newest position is sent
    // when the interval has passed (B-032: one request per presented frame kept the worker
    // restarting).
    if (playing_ && sinceSend_.isValid()) {
        const qint64 elapsed = sinceSend_.elapsed();
        if (elapsed < kPlayingIntervalMs) {
            if (!throttle_.isActive()) throttle_.start(int(kPlayingIntervalMs - elapsed));
            return;
        }
    }
    sendRequest();
}

void AngleViewer::sendRequest() {
    throttle_.stop();
    if (!multicamId_ || names_.empty() || !isVisible() || isMinimized()) return;  // hidden: no work
    const SnapshotPtr snap = doc_->snapshot();
    const QSize sz = thumbSize();
    if (multicamId_ == lastMulticam_ && local_ == lastLocal_ && sz == lastSize_ && snap.get() == lastSnap_) return;
    lastMulticam_ = multicamId_;
    lastLocal_ = local_;
    lastSize_ = sz;
    lastSnap_ = snap.get();
    sinceSend_.start();
    {
        std::lock_guard l(mutex_);
        pending_ = Request{snap, multicamId_, local_, sz.width(), sz.height(), ++generation_};
    }
    cv_.notify_one();
}

void AngleViewer::run() {
    // Decoders keyed by file path (original or proxy), reset when another project is loaded
    // and released when the viewer is hidden. Bounded: max(kMaxIdleDecoders, decoders the
    // current set uses) in all; decoders the current set did not use are closed first (LRU).
    struct Entry {
        std::unique_ptr<VideoDecoder> dec;
        uint64_t used = 0;  // set counter of the last use
    };
    std::map<std::string, Entry> decoders;
    std::map<std::string, bool> unusable;
    uint64_t epoch = 0, setCounter = 0;
    auto countDecoders = [&] { openDecoders_ = int(decoders.size()); };
    for (;;) {
        Request req;
        {
            std::unique_lock l(mutex_);
            cv_.wait(l, [&] { return quit_ || flush_ || pending_.has_value(); });
            if (quit_) return;
            if (flush_) {
                flush_ = false;
                l.unlock();
                decoders.clear();
                unusable.clear();
                countDecoders();
                continue;
            }
            req = std::move(*pending_);
            pending_.reset();
        }
        if (req.snap->projectEpoch != epoch) {
            decoders.clear();
            unusable.clear();
            epoch = req.snap->projectEpoch;
            countDecoders();
        }
        const Multicam* mc = req.snap->project.findMulticam(req.multicamId);
        if (!mc) continue;
        ++setCounter;
        bool abandoned = false;
        // The whole set is rendered (a newer request waits until it is done), and each angle is
        // published as soon as it is ready.
        for (size_t i = 0; i < mc->angles.size(); ++i) {
            {
                std::lock_guard l(mutex_);
                if (quit_) return;
                if (flush_) {  // hidden: nobody sees the rest
                    abandoned = true;
                    break;
                }
            }
            const MulticamAngle& ang = mc->angles[i];
            const Ticks media = req.local - ang.offset;
            QImage out;
            const Asset* a = req.snap->project.findAsset(ang.assetId);
            const bool recording = a && a->online && a->info.hasVideo && media >= 0 && (a->info.isStill || media < a->info.duration);
            if (recording) {
                // Low-resolution preview: a proxy file serves when it exists and opens.
                VideoDecoder* dec = nullptr;
                for (const std::string& path : {a->proxyPath, a->path}) {
                    if (path.empty() || unusable[path]) continue;
                    auto it = decoders.find(path);
                    if (it == decoders.end()) {
                        auto d = std::make_unique<VideoDecoder>();
                        d->setDecoderThreads(kDecoderThreads);
                        if (!d->open(path, nullptr, /*hardware=*/true)) {
                            unusable[path] = true;
                            continue;
                        }
                        it = decoders.emplace(path, Entry{std::move(d), 0}).first;
                        countDecoders();
                    }
                    it->second.used = setCounter;
                    dec = it->second.dec.get();
                    break;
                }
                if (dec)
                    if (ImagePtr img = dec->frameAt(media, req.w, req.h))
                        out = QImage(img->pixels.data(), img->width, img->height, img->width * 4, QImage::Format_RGBA8888).copy();
            }
            const uint64_t gen = req.generation;
            const ObjectId mcId = req.multicamId;
            QMetaObject::invokeMethod(
                this,
                [this, gen, mcId, i, media, out = std::move(out)]() mutable {
                    if (mcId != multicamId_ || gen < minGen_ || i >= images_.size() || gen < imageGen_[i]) return;
                    images_[i] = std::move(out);
                    imageGen_[i] = gen;
                    imageTime_[i] = media;
                    if (!images_[i].isNull()) ++imagesReceived_;
                    update(cellRect(int(i)));
                },
                Qt::QueuedConnection);
        }
        if (abandoned) continue;
        // Bound the pool: close decoders this set did not use, oldest first.
        size_t inUse = 0;
        for (const auto& [path, e] : decoders) inUse += e.used == setCounter ? 1 : 0;
        while (decoders.size() > std::max(kMaxIdleDecoders, inUse)) {
            auto oldest = decoders.end();
            for (auto it = decoders.begin(); it != decoders.end(); ++it)
                if (it->second.used != setCounter && (oldest == decoders.end() || it->second.used < oldest->second.used)) oldest = it;
            if (oldest == decoders.end()) break;
            decoders.erase(oldest);
        }
        countDecoders();
        const uint64_t gen = req.generation;
        const ObjectId mcId = req.multicamId;
        QMetaObject::invokeMethod(
            this,
            [this, gen, mcId] {
                if (mcId == multicamId_ && gen >= minGen_) ++received_;
            },
            Qt::QueuedConnection);
    }
}

QRect AngleViewer::gridRect() const { return rect().adjusted(kGap, kHeader, -kGap, -kGap); }

QRect AngleViewer::cellRect(int index) const {
    const int n = std::max(1, int(names_.size()));
    const int cols = n <= 1 ? 1 : n <= 4 ? 2 : n <= 9 ? 3 : 4;
    const int rows = (n + cols - 1) / cols;
    const QRect g = gridRect();
    const int cw = std::max(1, (g.width() - (cols - 1) * kGap) / cols);
    const int ch = std::max(1, (g.height() - (rows - 1) * kGap) / rows);
    const int c = index % cols, r = index / cols;
    return {g.left() + c * (cw + kGap), g.top() + r * (ch + kGap), cw, ch};
}

void AngleViewer::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(24, 24, 28));
    if (names_.empty()) return;
    for (int i = 0; i < int(names_.size()); ++i) {
        const QRect cell = cellRect(i);
        p.fillRect(cell, Qt::black);
        const QImage& img = images_.size() > size_t(i) ? images_[size_t(i)] : QImage();
        if (!img.isNull()) {
            QSize s = img.size().scaled(cell.size(), Qt::KeepAspectRatio);
            QRect target(QPoint(0, 0), s);
            target.moveCenter(cell.center());
            p.drawImage(target, img);
        }
        // Frame: active angles.
        const bool v = angleIds_[size_t(i)] == videoAngle_, a = angleIds_[size_t(i)] == audioAngle_;
        if (v || a) {
            const QColor c = v && a ? theme::angleBoth() : v ? theme::angleVideo() : theme::angleAudio();
            p.setPen(QPen(c, 3));
            p.setBrush(Qt::NoBrush);
            p.drawRect(cell.adjusted(1, 1, -2, -2));
        }
        // Label: number and name.
        const QString label = QString("%1  %2").arg(i + 1).arg(names_[size_t(i)]);
        const QRect lr(cell.left() + 4, cell.bottom() - p.fontMetrics().height() - 6, cell.width() - 8,
                       p.fontMetrics().height() + 4);
        p.fillRect(lr, QColor(0, 0, 0, 150));
        p.setPen(Qt::white);
        p.drawText(lr.adjusted(4, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(label, Qt::ElideRight, lr.width() - 8));
    }
}

void AngleViewer::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return QWidget::mousePressEvent(e);
    for (int i = 0; i < int(names_.size()); ++i)
        if (cellRect(i).contains(e->position().toPoint())) {
            emit angleActivated(i, !(e->modifiers() & Qt::AltModifier));
            return;
        }
}

void AngleViewer::keyPressEvent(QKeyEvent* e) {
    const int k = e->key();
    if (k >= Qt::Key_1 && k <= Qt::Key_9) {
        emit angleActivated(k - Qt::Key_1, !(e->modifiers() & Qt::AltModifier));
        return;
    }
    if (k == Qt::Key_Space) {
        emit playPauseRequested();
        return;
    }
    QWidget::keyPressEvent(e);
}

void AngleViewer::resizeEvent(QResizeEvent* e) {
    if (auto* header = findChild<QWidget*>("angleViewerHeader")) header->setGeometry(0, 0, width(), kHeader);
    QWidget::resizeEvent(e);
    requestFrames();
}

void AngleViewer::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    requestFrames();
}

void AngleViewer::hideEvent(QHideEvent* e) {
    // B-033: a closed viewer keeps no decoders (and starts no new work).
    throttle_.stop();
    {
        std::lock_guard l(mutex_);
        pending_.reset();
        flush_ = true;
    }
    cv_.notify_all();
    lastLocal_ = INT64_MIN;  // showing again requests fresh frames
    QWidget::hideEvent(e);
}

}  // namespace vela
