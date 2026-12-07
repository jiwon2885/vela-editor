#include "AngleViewer.h"
#include "Language.h"
#include "MainWindow.h"
#include "Motion.h"
#include "Playback.h"
#include "Theme.h"
#include "TimelineWidget.h"
#include "TitleRenderer.h"
#include "ViewerWidget.h"

#include "vela/media/Bench.h"
#include "vela/media/Media.h"
#include "vela/media/Plugins.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <vector>

namespace {

// ---- Benchmark modes (PERFORMANCE.md) -----------------------------------------------------
// They drive the real window, PlaybackEngine and Document; results are written as JSON to
// --bench-out (and stdout when it is attached), then the app exits with code 0.

double mb(int64_t b) { return double(b) / (1024.0 * 1024.0); }

QJsonObject processJson() {
    const auto p = vela::bench::processStats();
    return {{"cpuSeconds", p.cpuSeconds}, {"rssMB", mb(p.rssBytes)}, {"peakRssMB", mb(p.peakRssBytes)},
            {"privateMB", mb(p.privateBytes)}};
}

QJsonObject summaryJson(const std::vector<double>& v) {
    const auto s = vela::bench::summarize(v);
    return {{"median", s.median}, {"min", s.min}, {"max", s.max}, {"mean", s.mean}, {"n", qint64(s.n)}};
}

void finishBench(QJsonObject result, const QString& outPath) {
    result["platform"] = QGuiApplication::platformName();
    const QByteArray json = QJsonDocument(result).toJson();
    if (!outPath.isEmpty()) {
        QFile f(outPath);
        if (f.open(QIODevice::WriteOnly)) f.write(json);
    }
    std::fwrite(json.constData(), 1, size_t(json.size()), stdout);
    std::fflush(stdout);
    QTimer::singleShot(0, qApp, [] { qApp->exit(0); });
}

// Plays `seconds` of the project through the real PlaybackEngine (audio device clock when
// there is one) after the window has settled, then reports presentation statistics.
// `rate` != 1 plays at a shuttle speed (J/K/L); `angleViewer` opens the Angle Viewer first
// and reports how often its thumbnails were updated.
void benchPlayback(vela::MainWindow& w, const QString& project, double seconds, double quality, int settleMs,
                   double rate, bool angleViewer, const QString& out) {
    QJsonObject result{{"mode", "bench-playback"}, {"project", project}, {"seconds", seconds}, {"quality", quality},
                       {"rate", rate},           {"angleViewer", angleViewer}};
    if (!w.openFile(QFileInfo(project).absoluteFilePath())) {
        result["error"] = "cannot open project";
        return finishBench(result, out);
    }
    w.setPreviewQuality(quality);
    if (angleViewer) {
        w.playbackEngine()->seek(0);
        w.showAngleViewer();
    }
    QTimer::singleShot(settleMs, &w, [&w, result, seconds, rate, angleViewer, out]() mutable {
        vela::PlaybackEngine* pb = w.playbackEngine();
        pb->seek(0);
        const auto before = vela::bench::processStats();
        auto wall = std::make_shared<vela::bench::Stopwatch>();
        w.viewerWidget()->resetPaintStats();
        w.timelineWidget()->resetPaintStats();
        const uint64_t setsBefore = angleViewer ? w.angleViewer()->framesReceived() : 0;
        const uint64_t imagesBefore = angleViewer ? w.angleViewer()->imagesReceived() : 0;
        if (rate != 1.0) pb->setRate(rate);  // starts playing at that speed
        else pb->play();                     // resets the playback statistics
        QTimer::singleShot(int(seconds * 1000), &w, [&w, result, before, wall, angleViewer, setsBefore, imagesBefore, out]() mutable {
            vela::PlaybackEngine* pb = w.playbackEngine();
            const double elapsed = wall->seconds();
            const vela::PlaybackStats s = pb->stats();
            const bool audio = pb->hasAudioOutput();
            pb->pause();
            if (angleViewer) {
                vela::AngleViewer* v = w.angleViewer();
                const double sets = double(v->framesReceived() - setsBefore), images = double(v->imagesReceived() - imagesBefore);
                result["angleCount"] = v->angleCount();
                result["angleSetsPerSecond"] = elapsed > 0 ? sets / elapsed : 0;
                result["angleImagesPerSecond"] = elapsed > 0 ? images / elapsed : 0;
                result["angleDecodersOpen"] = v->openDecoders();
            }
            const auto after = vela::bench::processStats();
            const auto vp = w.viewerWidget()->paintStats();
            const auto tp = w.timelineWidget()->paintStats();
            const QSize viewer = w.viewerWidget()->imageRect().size() * w.viewerWidget()->devicePixelRatioF();
            result["audioClock"] = audio;
            result["elapsedSeconds"] = elapsed;
            result["presentedFrames"] = s.presented;
            result["droppedFrames"] = s.dropped;
            result["effectiveFps"] = elapsed > 0 ? s.presented / elapsed : 0;
            result["avgFrameIntervalMs"] = s.intervals ? s.intervalSumMs / s.intervals : 0;
            result["maxFrameIntervalMs"] = s.intervalMaxMs;
            result["longFrameIntervals"] = s.longIntervals;
            result["minPlayScale"] = s.minPlayScale;
            result["renderedFrames"] = s.rendered;
            result["avgRenderMs"] = s.rendered ? s.renderSumMs / s.rendered : 0;
            result["maxRenderMs"] = s.renderMaxMs;
            result["ticks"] = s.ticks;
            result["clockSteps"] = s.clockSteps;
            result["clockStepMaxMs"] = s.clockStepMaxMs;
            result["clockStepsOverFrame"] = s.clockStepsOverFrame;
            result["queueEmptyTicks"] = s.queueEmptyTicks;
            result["viewerPixels"] = QJsonArray{viewer.width(), viewer.height()};
            result["viewerFramesPainted"] = vp.framesPainted;
            result["viewerAvgPaintMs"] = vp.paints ? vp.paintSumMs / vp.paints : 0;
            result["viewerMaxPaintMs"] = vp.paintMaxMs;
            result["timelinePaints"] = tp.paints;
            result["timelineAvgPaintMs"] = tp.paints ? tp.paintSumMs / tp.paints : 0;
            result["timelineMaxPaintMs"] = tp.paintMaxMs;
            result["cpuPercentOfOneCore"] = elapsed > 0 ? 100.0 * (after.cpuSeconds - before.cpuSeconds) / elapsed : 0;
            result["process"] = processJson();
            finishBench(result, out);
        });
    });
}

// Edit operations through Document::edit plus a synchronous timeline repaint (what a user
// waits for), on the project as loaded (e.g. the 1,000-clip project from bench-timeline).
void benchEdits(vela::MainWindow& w, const QString& project, int runs, const QString& out) {
    using namespace vela;
    QJsonObject result{{"mode", "bench-edits"}, {"project", project}, {"runs", runs}};
    if (!w.openFile(QFileInfo(project).absoluteFilePath())) {
        result["error"] = "cannot open project";
        return finishBench(result, out);
    }
    Document* doc = w.document();
    TimelineWidget* tl = w.timelineWidget();
    QApplication::processEvents();
    if (doc->sequence().primary.size() < 4) {
        result["error"] = "project needs at least 4 primary clips";
        return finishBench(result, out);
    }
    auto paintOnly = [&](const char* name) {
        std::vector<double> ms;
        for (int r = 0; r < runs; ++r) {
            bench::Stopwatch sw;
            tl->repaint();
            ms.push_back(sw.ms());
        }
        result[name] = summaryJson(ms);
    };
    paintOnly("paintDefaultZoomMs");
    tl->zoomToFit();
    QApplication::processEvents();
    paintOnly("paintZoomToFitMs");

    const FrameRate rate = doc->sequence().format.frameRate;
    auto midTime = [&] { return rate.floorToFrame(sequenceDuration(doc->sequence()) / 2); };
    auto midId = [&] { return doc->sequence().primary[doc->sequence().primary.size() / 2].id; };
    const ObjectId assetId = doc->project().assets.empty() ? 0 : doc->project().assets.begin()->first;
    auto measure = [&](const char* name, const std::function<EditResult(Timeline&)>& op) {
        std::vector<double> edit, total, undo;
        QString error;
        for (int r = 0; r < runs; ++r) {
            bench::Stopwatch sw;
            EditResult res = doc->edit(name, op);
            edit.push_back(sw.ms());
            tl->repaint();
            total.push_back(sw.ms());
            if (!res) {
                error = QString::fromStdString(res.error);
                break;
            }
            sw.restart();
            doc->undo();
            tl->repaint();
            undo.push_back(sw.ms());
            QApplication::processEvents();
        }
        QJsonObject o{{"editMs", summaryJson(edit)}, {"editPlusPaintMs", summaryJson(total)},
                      {"undoPlusPaintMs", summaryJson(undo)}};
        if (!error.isEmpty()) o["error"] = error;
        result[name] = o;
    };
    measure("blade", [&](Timeline& t) { return t.blade(midTime() + rate.frameToTicks(7)); });
    measure("rippleTrimEnd", [&](Timeline& t) { return t.rippleTrimEnd(midId(), -rate.frameToTicks(10)); });
    measure("insert", [&](Timeline& t) {
        const Asset* a = doc->project().findAsset(assetId);
        if (!a) return EditResult::fail("no asset");
        return t.insert(t.makeMediaClip(*a, 0, kTicksPerSecond), midTime() + rate.frameToTicks(7));
    });
    measure("rippleDelete", [&](Timeline& t) { return t.remove({midId()}); });

    // The same edits with interface animations on (automation normally turns them off): the
    // edit includes the layout diff; then every paint of the glide until the timer stops.
    {
        const bool userOn = motion::userEnabled();
        motion::setUserEnabled(true);
        motion::setAutomationOverride(true);
        QJsonObject animated;
        auto measureAnimated = [&](const char* name, const std::function<EditResult(Timeline&)>& op) {
            std::vector<double> edit, total, frame, glide;
            for (int r = 0; r < runs; ++r) {
                bench::Stopwatch sw;
                const EditResult res = doc->edit(name, op);
                edit.push_back(sw.ms());
                tl->repaint();
                total.push_back(sw.ms());
                if (!res) break;
                bench::Stopwatch g;
                while (tl->isAnimating() && g.ms() < 2000) {
                    bench::Stopwatch f;
                    tl->repaint();
                    frame.push_back(f.ms());
                    QApplication::processEvents();
                }
                glide.push_back(g.ms());
                doc->undo();
                tl->finishAnimations();
                tl->repaint();
                QApplication::processEvents();
            }
            animated[name] = QJsonObject{{"editMs", summaryJson(edit)}, {"editPlusPaintMs", summaryJson(total)},
                                         {"glideFramePaintMs", summaryJson(frame)}, {"glideMs", summaryJson(glide)}};
        };
        measureAnimated("rippleDelete", [&](Timeline& t) { return t.remove({midId()}); });
        measureAnimated("insert", [&](Timeline& t) {
            const Asset* a = doc->project().findAsset(assetId);
            if (!a) return EditResult::fail("no asset");
            return t.insert(t.makeMediaClip(*a, 0, kTicksPerSecond), midTime() + rate.frameToTicks(7));
        });
        result["animated"] = animated;
        motion::setAutomationOverride(false);
        motion::setUserEnabled(userOn);
    }
    result["clips"] = qint64(layoutSequence(doc->sequence()).size());
    result["process"] = processJson();
    w.openFile(QFileInfo(project).absoluteFilePath());  // back to the saved state: nothing to save or autosave
    finishBench(result, out);
}

}  // namespace

int main(int argc, char** argv) {
    const double atMain = vela::bench::secondsSinceProcessStart();
    QApplication::setApplicationName("Chan");
    QApplication::setOrganizationName("Chan");
    vela::i18n::prepareNativeLanguage();  // before the platform UI initialises
    QApplication app(argc, argv);
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/chan-256.png")));
    QApplication::setApplicationVersion(VELA_VERSION);
    vela::i18n::install(app);  // View > Language (needs the settings names above)
    vela::initMediaLibrary();
    vela::installTitleRasterizer();
    vela::theme::apply(app);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument("files", "Project (.vela) or media files to open");
    QCommandLineOption smoke("smoke-test", "Start, show the main window, then quit after the given milliseconds.", "ms");
    QCommandLineOption benchStartup("bench-startup",
                                    "Report the time from process creation to the first paint of the main window and the "
                                    "idle memory after --idle-ms, as JSON, then quit.");
    QCommandLineOption idleMs("idle-ms", "Idle time before the memory sample of --bench-startup.", "ms", "3000");
    QCommandLineOption benchPlay("bench-playback", "Play a project for --seconds and report frame statistics as JSON.",
                                 "project");
    QCommandLineOption seconds("seconds", "Playback benchmark duration.", "N", "10");
    QCommandLineOption quality("quality", "Preview quality for --bench-playback: full, half or quarter.", "q", "full");
    QCommandLineOption settle("settle-ms", "Wait before starting the playback benchmark.", "ms", "2000");
    QCommandLineOption benchEdit("bench-edits", "Time edit operations plus timeline repaint on a project.", "project");
    QCommandLineOption runs("runs", "Repetitions for --bench-edits.", "N", "10");
    QCommandLineOption benchOut("bench-out", "Also write benchmark JSON to this file.", "file");
    QCommandLineOption maximized("maximized", "Show the main window maximized (benchmarks).");
    QCommandLineOption playRate("rate", "Playback speed for --bench-playback (shuttle, e.g. 2 or 8).", "r", "1");
    QCommandLineOption benchAngles("angle-viewer", "Open the Angle Viewer during --bench-playback.");
    QCommandLineOption screenshot("screenshot", "Save a PNG of the main window after it settles, then quit (UI checks).", "file");
    QCommandLineOption windowSize("window-size", "Initial window size, e.g. 1512x945.", "WxH");
    for (const auto* o : {&smoke, &benchStartup, &idleMs, &benchPlay, &seconds, &quality, &settle, &benchEdit, &runs, &benchOut,
                          &maximized, &playRate, &benchAngles, &screenshot, &windowSize})
        parser.addOption(*o);
    parser.process(app);
    // Automated modes must never block on a modal dialog (missing media, recovery prompt).
    if (parser.isSet(smoke) || parser.isSet(benchStartup) || parser.isSet(benchPlay) || parser.isSet(benchEdit) ||
        parser.isSet(screenshot))
        app.setProperty("vela.nonInteractive", true);

    // Video effect plug-ins (docs/plugins.md): loaded once, before any window or renderer
    // exists, from "plugins" next to the executable and in the per-user app data folder.
    vela::PluginLoadReport plugins;
    for (const QString& dir : {QCoreApplication::applicationDirPath() + "/plugins",
                               QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/plugins"})
        vela::loadPluginsFrom(dir.toUtf8().toStdString(), plugins);
    for (const auto& e : plugins.errors) qWarning("plug-in: %s", e.c_str());

    vela::MainWindow w;
    if (!plugins.errors.empty())
        w.statusBar()->showMessage(QObject::tr("%n plug-in problem(s); see the log. First: %1", nullptr, int(plugins.errors.size()))
                                       .arg(QString::fromStdString(plugins.errors.front())),
                                   15000);
    if (parser.isSet(windowSize)) {
        const QStringList wh = parser.value(windowSize).split('x');
        if (wh.size() == 2) w.resize(wh[0].toInt(), wh[1].toInt());
    }
    if (parser.isSet(maximized)) w.showMaximized();
    else w.show();
    const QString out = parser.value(benchOut);
    if (parser.isSet(benchStartup)) {
        // The first paint of any widget of the main window marks "window shown".
        struct FirstPaint : QObject {
            QWidget* window = nullptr;
            double at = -1;
            bool eventFilter(QObject* o, QEvent* e) override {
                if (at < 0 && e->type() == QEvent::Paint)
                    if (auto* wd = qobject_cast<QWidget*>(o); wd && wd->window() == window)
                        at = vela::bench::secondsSinceProcessStart();
                return false;
            }
        };
        auto* fp = new FirstPaint;
        fp->window = &w;
        app.installEventFilter(fp);
        const int idle = parser.value(idleMs).toInt();
        QTimer::singleShot(0, &w, [fp, atMain, idle, out] {
            const double shown = vela::bench::secondsSinceProcessStart();
            const QJsonObject atShow = processJson();
            QTimer::singleShot(idle, qApp, [fp, atMain, shown, atShow, idle, out] {
                QJsonObject r{{"mode", "bench-startup"},
                              {"processStartToMainSeconds", atMain},
                              {"processStartToFirstPaintSeconds", fp->at},
                              {"processStartToEventLoopSeconds", shown},
                              {"processAtShow", atShow},
                              {"idleMs", idle},
                              {"processAfterIdle", processJson()}};
                qApp->removeEventFilter(fp);
                finishBench(r, out);
            });
        });
        return app.exec();
    }
    if (parser.isSet(benchPlay)) {
        const QString q = parser.value(quality);
        const double factor = q == "quarter" ? 0.25 : q == "half" ? 0.5 : 1.0;
        const double r = parser.value(playRate).toDouble();
        benchPlayback(w, parser.value(benchPlay), parser.value(seconds).toDouble(), factor, parser.value(settle).toInt(),
                      r != 0 ? r : 1.0, parser.isSet(benchAngles), out);
        return app.exec();
    }
    if (parser.isSet(benchEdit)) {
        QTimer::singleShot(500, &w, [&w, &parser, &benchEdit, &runs, out] {
            benchEdits(w, parser.value(benchEdit), std::max(1, parser.value(runs).toInt()), out);
        });
        return app.exec();
    }
    QStringList media;
    for (const QString& f : parser.positionalArguments()) {
        if (f.endsWith(".vela", Qt::CaseInsensitive)) w.openFile(QFileInfo(f).absoluteFilePath());
        else media << f;
    }
    if (!media.isEmpty()) w.importPaths(media);
    if (parser.isSet(smoke)) QTimer::singleShot(parser.value(smoke).toInt(), &app, [&] { app.exit(0); });
    if (parser.isSet(screenshot))
        QTimer::singleShot(2500, &w, [&w, file = parser.value(screenshot)] {
            const bool ok = w.grab().save(file);
            std::fprintf(stderr, ok ? "screenshot: %s\n" : "screenshot failed: %s\n", qPrintable(file));
            qApp->exit(ok ? 0 : 1);
        });
    return app.exec();
}
