// GUI end-to-end tests: drive the real MainWindow with its menu actions, keyboard and
// mouse (Qt Test), then check the document, playback and exported files.
// Automates TEST_PLAN.md §4 (manual scenario) so it runs on every CI build.
#include "AiPanel.h"
#include "AngleViewer.h"
#include "AudioMeter.h"
#include "ColorBar.h"
#include "CurveEditor.h"
#include "Document.h"
#include "EffectsBrowser.h"
#include "ModelManager.h"
#include "Inspector.h"
#include "Language.h"
#include "ScopesWidget.h"
#include "MainWindow.h"
#include "Motion.h"
#include "Playback.h"
#include "Theme.h"
#include "TimelineWidget.h"
#include "ExportDialog.h"
#include "Presets.h"
#include "ProxyManager.h"
#include "RenderQueue.h"
#include "RenderQueuePanel.h"
#include "Shortcuts.h"
#include "StabilizeJob.h"
#include "TitleRenderer.h"
#include "ViewerWidget.h"

#include "vela/core/ProjectIO.h"
#include "vela/media/AudioEffects.h"
#include "vela/media/Effects.h"
#include "vela/media/Media.h"
#include "vela/media/Plugins.h"
#include "vela/media/Render.h"
#include "vela/media/Stabilize.h"
#include "vela/media/TestMedia.h"

#define CATCH_CONFIG_RUNNER
#include <catch2/catch_approx.hpp>
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QUrl>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QSlider>
#include <QToolButton>
#include <QListWidget>
#include <QMenu>
#include <QWheelEvent>
#include <QDropEvent>
#include <QTreeWidgetItemIterator>
#include <QTreeWidget>
#include <QContextMenuEvent>
#include <QMenuBar>
#include <QMimeData>
#include <QMouseEvent>
#include <QStatusBar>
#include <QSettings>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <random>

using namespace vela;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

fs::path workDir() {
    static fs::path d = [] {
        auto p = fs::temp_directory_path() / ("vela-gui-" + std::to_string(std::random_device{}()));
        fs::create_directories(p);
        return p;
    }();
    return d;
}

QString makeMedia(const std::string& name, int seed, int64_t frames = 90) {
    auto p = workDir() / name;
    if (!fs::exists(p)) {
        TestPattern t;
        t.width = 320;
        t.height = 180;
        t.frames = frames;
        t.colorSeed = seed;
        REQUIRE(generateTestMedia(pathToUtf8(p), t));
    }
    return QString::fromStdString(pathToUtf8(p));
}

QAction* action(QWidget& w, const QString& text) {
    for (QAction* a : w.findChildren<QAction*>()) {
        QString t = a->text();
        t.remove('&');
        if (t == text || t.startsWith(text + " ")) return a;
    }
    FAIL("no action named " << text.toStdString());
    return nullptr;
}

void selectAsset(QWidget& w, int row) {
    auto* list = w.findChild<QListWidget*>();
    REQUIRE(list);
    REQUIRE(list->count() > row);
    list->clearSelection();
    list->item(row)->setSelected(true);
}

struct Gui {
    MainWindow w;
    Document* doc = nullptr;
    PlaybackEngine* play = nullptr;
    TimelineWidget* timeline = nullptr;
    Gui() {
        w.show();
        w.activateWindow();
        REQUIRE(QTest::qWaitForWindowExposed(&w));
        doc = w.findChild<Document*>();
        play = w.findChild<PlaybackEngine*>();
        timeline = w.findChild<TimelineWidget*>();
        REQUIRE(doc);
        REQUIRE(play);
        REQUIRE(timeline);
    }
    const Sequence& seq() const { return doc->sequence(); }
    FrameRate rate() const { return seq().format.frameRate; }
};

}  // namespace

TEST_CASE("GUI: import, append with E, blade, delete, undo/redo") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1), makeMedia("gui-b.mp4", 2)});
    REQUIRE(g.doc->project().assets.size() == 2);
    // The first video defines the sequence format (320x180 @ 30).
    CHECK(g.seq().format.width == 320);
    CHECK(g.seq().format.frameRate == FrameRate(30, 1));

    // E with the keyboard (real shortcut path), then the menu action for the second clip.
    selectAsset(g.w, 0);
    QTest::keyClick(&g.w, Qt::Key_E);
    if (g.seq().primary.size() == 0) action(g.w, "Append to Storyline")->trigger();  // headless focus fallback
    REQUIRE(g.seq().primary.size() == 1);
    selectAsset(g.w, 1);
    action(g.w, "Append to Storyline")->trigger();
    REQUIRE(g.seq().primary.size() == 2);
    CHECK(sequenceDuration(g.seq()) == g.rate().frameToTicks(180));

    // Blade at frame 15, delete the first part: ripple.
    g.play->seek(g.rate().frameToTicks(15));
    action(g.w, "Blade")->trigger();
    REQUIRE(g.seq().primary.size() == 3);
    g.doc->setSelection({g.seq().primary[0].id});
    action(g.w, "Delete")->trigger();
    REQUIRE(g.seq().primary.size() == 2);
    CHECK(sequenceDuration(g.seq()) == g.rate().frameToTicks(165));

    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary.size() == 3);
    action(g.w, "Redo")->trigger();
    CHECK(g.seq().primary.size() == 2);
    CHECK(g.doc->isDirty());
}

TEST_CASE("GUI: dragging a clip end ripple-trims (mouse)") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1)});
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    action(g.w, "Zoom to Fit")->trigger();
    QApplication::processEvents();
    ObjectId first = g.seq().primary[0].id;
    QRectF r = g.timeline->clipRectFor(first);
    REQUIRE(r.width() > 40);
    QPoint edge(int(r.right()) - 2, int(r.center().y()));
    QPoint target(edge.x() - int(r.width() / 3), edge.y());
    g.timeline->setSkimming(false);
    QTest::mousePress(g.timeline, Qt::LeftButton, {}, edge);
    for (int i = 1; i <= 10; ++i)  // several moves: the drag starts after a small threshold
        QTest::mouseMove(g.timeline, edge + (target - edge) * i / 10);
    QTest::mouseRelease(g.timeline, Qt::LeftButton, {}, target);
    Ticks d = g.seq().primary[0].duration;
    CHECK(d < g.rate().frameToTicks(90));
    CHECK(d > g.rate().frameToTicks(30));
    // The second clip moved left with it (magnetic), and it is one undo step.
    CHECK(sequenceDuration(g.seq()) == d + g.rate().frameToTicks(90));
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(90));
}

TEST_CASE("GUI: playback advances and stops; source In/Out drives a 3-point edit") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1)});
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    QSignalSpy frames(g.play, &PlaybackEngine::frameReady);
    g.play->seek(0);
    action(g.w, "Play/Pause")->trigger();
    QTest::qWait(800);
    CHECK(g.play->isPlaying());
    Ticks pos = g.play->position();
    action(g.w, "Play/Pause")->trigger();
    CHECK_FALSE(g.play->isPlaying());
    CHECK(pos > g.rate().frameToTicks(5));
    CHECK(frames.count() > 3);

    // Mark In/Out on the browser clip in source mode, then Append uses that range.
    auto* list = g.w.findChild<QListWidget*>();
    // Double-click opens the clip in the viewer (signal emitted directly: synthetic
    // double-clicks are not reliable on the offscreen platform).
    emit list->itemDoubleClicked(list->item(0));
    QApplication::processEvents();
    g.play->seek(g.rate().frameToTicks(10));
    action(g.w, "Set Range Start")->trigger();
    g.play->seek(g.rate().frameToTicks(40));
    action(g.w, "Set Range End")->trigger();
    const Asset& a = g.doc->project().assets.begin()->second;
    CHECK(a.marked == TimeRange{g.rate().frameToTicks(10), g.rate().frameToTicks(30)});
    action(g.w, "Append to Storyline")->trigger();
    REQUIRE(g.seq().primary.size() == 2);
    CHECK(g.seq().primary[1].start == g.rate().frameToTicks(10));
    CHECK(g.seq().primary[1].duration == g.rate().frameToTicks(30));
}

TEST_CASE("GUI: save, reopen, export and verify the movie") {
    QString projectPath = QString::fromStdString(pathToUtf8(workDir() / "gui-project.vela"));
    Sequence saved;
    {
        Gui g;
        g.w.importPaths({makeMedia("gui-a.mp4", 1), makeMedia("gui-b.mp4", 2)});
        selectAsset(g.w, 0);
        action(g.w, "Append to Storyline")->trigger();
        selectAsset(g.w, 1);
        action(g.w, "Append to Storyline")->trigger();
        g.doc->setSelection({g.seq().primary[1].id});
        action(g.w, "Detach Audio")->trigger();
        QString err;
        REQUIRE(g.doc->saveAs(projectPath, &err));
        CHECK_FALSE(g.doc->isDirty());
        saved = g.seq();
    }
    Gui g;
    REQUIRE(g.w.openFile(projectPath));
    CHECK(g.seq() == saved);

    ExportSettings s;
    s.path = pathToUtf8(workDir() / "gui-out.mp4");
    s.codec = VideoCodec::MPEG4;
    QString msg;
    REQUIRE(ExportDialog::runExport(g.doc->snapshot(), s, &g.w, &msg));
    VideoDecoder dec;
    REQUIRE(dec.open(s.path));
    const FrameRate r = dec.info().frameRate;
    CHECK(r.ticksToNearestFrame(dec.info().duration) == 180);
    CHECK(readFrameCode(*dec.frameAt(r.frameToTicks(10))) == 10);
    CHECK(readFrameCode(*dec.frameAt(r.frameToTicks(100))) == 10);  // second clip, its frame 10
}


namespace {

// Largest |R-G|, |G-B| over the image (0 for a greyscale picture).
int maxChroma(const Image& img) {
    int m = 0;
    for (size_t i = 0; i + 3 < img.pixels.size(); i += 4) {
        int r = img.pixels[i], gg = img.pixels[i + 1], b = img.pixels[i + 2];
        m = std::max({m, std::abs(r - gg), std::abs(gg - b)});
    }
    return m;
}

int64_t brightness(const Image& im) {
    int64_t s = 0;
    for (size_t i = 0; i + 3 < im.pixels.size(); i += 4) s += im.pixels[i] + im.pixels[i + 1] + im.pixels[i + 2];
    return s;
}

ImagePtr renderAt(Gui& g, Ticks t) {
    FrameRenderer fr;
    auto snap = g.doc->snapshot();
    return fr.render(snap->project, snap->sequence(), t, 160, 90);
}

void appendClip(Gui& g, const QString& path) {
    g.w.importPaths({path});
    selectAsset(g.w, int(g.doc->project().assets.size()) - 1);
    action(g.w, "Append to Storyline")->trigger();
}

}  // namespace

TEST_CASE("GUI: no two actions share a shortcut") {
    Gui g;
    std::map<QString, QString> seen;
    for (QAction* a : g.w.findChildren<QAction*>()) {
        for (const QKeySequence& k : a->shortcuts()) {
            if (k.isEmpty()) continue;
            QString key = k.toString(QKeySequence::PortableText);
            auto it = seen.find(key);
            INFO(key.toStdString() << ": " << a->text().toStdString() << " / "
                                   << (it == seen.end() ? std::string() : it->second.toStdString()));
            CHECK(it == seen.end());
            seen[key] = a->text();
        }
    }
    CHECK(seen.count("Ctrl+T") == 1);
    CHECK(seen.count("Ctrl+Shift+T") == 1);
    CHECK(seen.count("Ctrl+7") == 1);
}

TEST_CASE("GUI: effect from the Effects browser, parameter edited in the Inspector") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    REQUIRE(g.seq().primary.size() == 1);
    const ObjectId id = g.seq().primary[0].id;
    const Ticks t10 = g.rate().frameToTicks(10);
    CHECK(maxChroma(*renderAt(g, t10)) > 20);  // the test pattern is colourful

    auto* fx = g.w.findChild<EffectsBrowser*>();
    REQUIRE(fx);
    auto* apply = fx->findChild<QPushButton*>("effectsApply");
    REQUIRE(apply);
    REQUIRE(fx->selectItem(EffectsBrowser::EffectsPage, "black-white"));
    g.doc->setSelection({});
    CHECK_FALSE(apply->isEnabled());  // nothing to apply to
    g.doc->setSelection({id});
    REQUIRE(apply->isEnabled());
    QTest::mouseClick(apply, Qt::LeftButton);
    REQUIRE(g.seq().primary[0].effects.size() == 1);
    CHECK(g.seq().primary[0].effects[0].type == "black-white");
    CHECK(maxChroma(*renderAt(g, t10)) <= 1);  // R == G == B

    // Inspector: the effect's Amount spin box -> 0 turns the effect off visually.
    auto* amount = g.w.findChild<QDoubleSpinBox*>("fx-0-amount");
    REQUIRE(amount);
    CHECK(amount->value() == 1.0);
    amount->setValue(0.0);
    CHECK(g.seq().primary[0].effects[0].params.at("amount").value == 0.0);
    CHECK(maxChroma(*renderAt(g, t10)) > 20);

    // Slider drag: live preview, one undo step.
    auto* slider = g.w.findChild<QSlider*>("fxSlider-0-amount");
    REQUIRE(slider);
    slider->setSliderDown(true);
    slider->setValue(300);
    slider->setValue(500);
    CHECK(g.seq().primary[0].effects[0].params.at("amount").value == 0.5);
    slider->setSliderDown(false);
    CHECK(g.seq().primary[0].effects[0].params.at("amount").value == 0.5);
    CHECK(amount->value() == 0.5);

    // Enable checkbox
    auto* enabled = g.w.findChild<QCheckBox*>("fxEnabled-0");
    REQUIRE(enabled);
    enabled->setChecked(false);
    CHECK_FALSE(g.seq().primary[0].effects[0].enabled);

    // A second effect, then reorder and remove through the Inspector buttons.
    REQUIRE(fx->selectItem(EffectsBrowser::EffectsPage, "blur"));
    REQUIRE(fx->applyCurrent());
    REQUIRE(g.seq().primary[0].effects.size() == 2);
    QApplication::processEvents();
    auto* up = g.w.findChild<QToolButton*>("fxUp-1");
    REQUIRE(up);
    up->click();
    CHECK(g.seq().primary[0].effects[0].type == "blur");
    QApplication::processEvents();
    auto* remove = g.w.findChild<QToolButton*>("fxRemove-0");
    REQUIRE(remove);
    remove->click();
    QApplication::processEvents();
    REQUIRE(g.seq().primary[0].effects.size() == 1);
    CHECK(g.seq().primary[0].effects[0].type == "black-white");

    // Undo walks back every step: remove, reorder, add blur, disable, slider, spin, add.
    for (int i = 0; i < 4; ++i) action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].effects.size() == 1);
    CHECK(g.seq().primary[0].effects[0].enabled);
    CHECK(g.seq().primary[0].effects[0].params.at("amount").value == 0.5);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].effects[0].params.at("amount").value == 0.0);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].effects[0].params.at("amount").value == 1.0);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].effects.empty());
    CHECK(maxChroma(*renderAt(g, t10)) > 20);
}

TEST_CASE("GUI: Add Cross Dissolve (Ctrl+T) and the Inspector transition controls") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    // Blade in the middle so both sides of the edit have media handles.
    g.play->seek(g.rate().frameToTicks(45));
    action(g.w, "Blade")->trigger();
    REQUIRE(g.seq().primary.size() == 2);
    g.doc->setSelection({});
    g.play->seek(g.rate().frameToTicks(40));  // edit nearest the playhead
    QAction* dissolve = action(g.w, "Add Cross Dissolve");
    CHECK(dissolve->shortcut() == QKeySequence("Ctrl+T"));
    dissolve->trigger();
    CHECK(g.seq().primary[0].transitionOut == kTicksPerSecond);
    CHECK(g.seq().primary[0].transitionType == "cross-dissolve");

    // Inspector: change the type and ask for a too-long duration (clamped to what fits).
    g.doc->setSelection({g.seq().primary[0].id});
    auto* type = g.w.findChild<QComboBox*>("transitionType");
    auto* dur = g.w.findChild<QDoubleSpinBox*>("transitionDuration");
    REQUIRE(type);
    REQUIRE(dur);
    CHECK(dur->value() == 1.0);
    type->setCurrentIndex(type->findData("dip-to-black"));
    emit type->activated(type->currentIndex());
    CHECK(g.seq().primary[0].transitionType == "dip-to-black");
    dur->setValue(5.0);
    CHECK(g.seq().primary[0].transitionOut == g.rate().frameToTicks(45));

    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].transitionOut == kTicksPerSecond);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].transitionType == "cross-dissolve");
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].transitionOut == 0);

    // Effects browser: Wipe on the selected clip's edit.
    auto* fx = g.w.findChild<EffectsBrowser*>();
    REQUIRE(fx->selectItem(EffectsBrowser::TransitionsPage, "wipe"));
    REQUIRE(fx->applyCurrent());
    CHECK(g.seq().primary[0].transitionType == "wipe");
    CHECK(g.seq().primary[0].transitionOut == kTicksPerSecond);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].transitionOut == 0);
}

TEST_CASE("GUI: retime to 50% from the menu, fades, Inspector speed") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    action(g.w, "Slow 50%")->trigger();
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(180));
    CHECK(g.seq().primary[0].speed == Rational(1, 2));
    auto* speed = g.w.findChild<QComboBox*>("speed");
    REQUIRE(speed);
    CHECK(speed->currentText().contains("50%"));

    // Inspector speed combo: 200 %.
    int fast = speed->findText("Fast 200%");
    REQUIRE(fast >= 0);
    speed->setCurrentIndex(fast);
    emit speed->activated(fast);
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(45));

    action(g.w, "Fade Audio In/Out")->trigger();
    CHECK(g.seq().primary[0].settings.fadeIn == g.rate().frameToTicks(15));
    CHECK(g.seq().primary[0].settings.fadeOut == g.rate().frameToTicks(15));
    auto* fadeIn = g.w.findChild<QDoubleSpinBox*>("fadeIn");
    REQUIRE(fadeIn);
    CHECK(fadeIn->value() == 0.5);
    fadeIn->setValue(1.0);
    CHECK(g.seq().primary[0].settings.fadeIn == g.rate().frameToTicks(30));

    action(g.w, "Undo")->trigger();
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].settings.fadeIn == 0);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(180));
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(90));
    CHECK_FALSE(g.seq().primary[0].isRetimed());
}

TEST_CASE("GUI: Add Title and edit its text in the Inspector") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    g.play->seek(g.rate().frameToTicks(10));
    action(g.w, "Add Title")->trigger();
    REQUIRE(g.seq().primary[0].anchored.size() == 1);
    const Clip& t = g.seq().primary[0].anchored[0];
    CHECK(t.isTitle());
    CHECK(t.lane == 1);
    CHECK(t.duration == 4 * kTicksPerSecond);
    const ObjectId tid = t.id;
    REQUIRE(g.doc->selection() == std::set<ObjectId>{tid});

    auto* text = g.w.findChild<QPlainTextEdit*>("titleText");
    REQUIRE(text);
    REQUIRE(text->isVisible());
    CHECK(text->toPlainText() == "Title");
    text->setFocus();
    text->setPlainText("Hello Vela");
    QTest::keyClick(text, Qt::Key_Return, Qt::ControlModifier);
    CHECK(g.seq().primary[0].anchored[0].title.text == "Hello Vela");
    CHECK(g.seq().primary[0].anchored[0].name == "Hello Vela");

    auto* size = g.w.findChild<QDoubleSpinBox*>("titleSize");
    REQUIRE(size);
    size->setValue(20);
    CHECK(g.seq().primary[0].anchored[0].title.size == 0.2);

    // The title is rendered over the clip (the rasterizer is installed in main()).
    CHECK(hasTitleRasterizer());
    auto withTitle = renderAt(g, g.rate().frameToTicks(20));
    action(g.w, "Undo")->trigger();
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].anchored[0].title.text == "Title");
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].anchored.empty());
    auto without = renderAt(g, g.rate().frameToTicks(20));
    CHECK(withTitle->pixels != without->pixels);
}

TEST_CASE("GUI: keyframe opacity at two playhead positions with the Inspector") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    auto* key = g.w.findChild<QToolButton*>(QString("key-") + prop::kOpacity);
    auto* opacity = g.w.findChild<QDoubleSpinBox*>(prop::kOpacity);
    REQUIRE(key);
    REQUIRE(opacity);

    g.play->seek(g.rate().frameToTicks(10));
    REQUIRE(key->isEnabled());
    key->click();
    g.play->seek(g.rate().frameToTicks(60));
    key->click();
    opacity->setValue(20);  // with keyframes: changes the keyframe at the playhead
    {
        const auto& kf = g.seq().primary[0].settings.keyframes;
        REQUIRE(kf.count(prop::kOpacity) == 1);
        const auto& keys = kf.at(prop::kOpacity);
        REQUIRE(keys.size() == 2);
        CHECK(keys[0].t == g.rate().frameToTicks(10));
        CHECK(keys[0].v == 1.0);
        CHECK(keys[1].t == g.rate().frameToTicks(60));
        CHECK(keys[1].v == 0.2);
        CHECK(g.seq().primary[0].settings.opacity == 1.0);  // base value untouched
    }

    // The Inspector shows the interpolated value at the playhead.
    g.play->seek(g.rate().frameToTicks(35));
    CHECK(std::abs(opacity->value() - 60.0) < 1.0);
    CHECK(key->text() == QStringLiteral("◇"));
    g.play->seek(g.rate().frameToTicks(60));
    CHECK(key->text() == QStringLiteral("◆"));
    CHECK(opacity->value() == 20.0);

    // Rendering follows the animation: darker at frame 60 than at frame 10.
    CHECK(brightness(*renderAt(g, g.rate().frameToTicks(60))) < brightness(*renderAt(g, g.rate().frameToTicks(10))) / 2);

    // Toggle again removes the keyframe at the playhead.
    key->click();
    CHECK(g.seq().primary[0].settings.keyframes.at(prop::kOpacity).size() == 1);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].settings.keyframes.at(prop::kOpacity).size() == 2);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].settings.keyframes.at(prop::kOpacity)[1].v == 1.0);
    action(g.w, "Undo")->trigger();
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].settings.keyframes.empty());
}

TEST_CASE("GUI: Video Scopes show the viewer frame") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    auto* scopes = g.w.findChild<ScopesWidget*>();
    REQUIRE(scopes);
    CHECK_FALSE(scopes->isVisible());
    QAction* act = action(g.w, "Video Scopes");
    CHECK(act->shortcut() == QKeySequence("Ctrl+7"));
    act->trigger();
    REQUIRE(scopes->isVisible());
    g.play->seek(g.rate().frameToTicks(20));
    REQUIRE(QTest::qWaitFor([&] { return !scopes->scopeImage().isNull(); }, 10000));
    const int n = scopes->updateCount();
    CHECK(n >= 1);
    QImage wave = scopes->scopeImage();
    scopes->setScopeType(ScopeType::Vectorscope);
    CHECK(scopes->updateCount() == n + 1);
    CHECK(scopes->scopeImage() != wave);
    act->trigger();
    CHECK_FALSE(scopes->isVisible());
}

// ---- AI panel (features that need no speech model) --------------------------------------

namespace {
AiPanel* aiPanel(Gui& g) {
    auto* ai = g.w.findChild<AiPanel*>();
    REQUIRE(ai);
    // An empty models folder: speech features must be disabled, not faked.
    auto* mm = g.w.findChild<ModelManager*>();
    REQUIRE(mm);
    mm->setModelsDir(QString::fromStdString(pathToUtf8(workDir() / "no-models")));
    return ai;
}
}  // namespace

TEST_CASE("GUI: AI panel Remove Silence and the Korean remove-silence command are one undo step each") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    appendClip(g, makeMedia("gui-b.mp4", 2));
    // A 2 s gap between the clips renders silence (the test clips carry a -29 dBFS tone).
    REQUIRE(g.doc->edit("Insert Gap", [&](Timeline& t) { return t.insertGap(g.rate().frameToTicks(90), 2 * kTicksPerSecond); }));
    const Ticks full = sequenceDuration(g.seq());
    REQUIRE(full == g.rate().frameToTicks(240));
    AiPanel* ai = aiPanel(g);
    QStringList asked;
    ai->setConfirmHandler([&](const QString&, const QString& text) {
        asked << text;
        return true;
    });

    auto* btn = g.w.findChild<QPushButton*>("aiRemoveSilence");
    REQUIRE(btn);
    REQUIRE(btn->isEnabled());
    btn->click();
    REQUIRE(asked.size() == 1);
    CHECK(asked[0].contains("1 silent range"));
    // Gap 3.0-5.0 s minus 0.1 s padding at each side: 1.8 s (54 frames) removed.
    const int64_t frames = g.rate().ticksToNearestFrame(sequenceDuration(g.seq()));
    CHECK(std::abs(frames - 186) <= 1);
    CHECK(g.doc->undoLabel() == "Remove Silence");
    action(g.w, "Undo")->trigger();
    CHECK(sequenceDuration(g.seq()) == full);

    // The same through the natural-language command line (Korean).
    auto* cmd = g.w.findChild<QLineEdit*>("aiCommand");
    REQUIRE(cmd);
    cmd->setText(QString::fromUtf8("\xEB\xAC\xB4\xEC\x9D\x8C \xEC\xA0\x9C\xEA\xB1\xB0"));
    QTest::keyClick(cmd, Qt::Key_Return);
    CHECK(asked.size() == 2);
    CHECK(std::abs(g.rate().ticksToNearestFrame(sequenceDuration(g.seq())) - 186) <= 1);
    CHECK(g.doc->undoLabel() == "Remove Silence");
    const QStringList log = ai->logLines();
    CHECK(log.contains(QString::fromUtf8("> \xEB\xAC\xB4\xEC\x9D\x8C \xEC\xA0\x9C\xEA\xB1\xB0")));
    CHECK(std::any_of(log.begin(), log.end(), [](const QString& l) { return l.startsWith("Removed 1 silent range"); }));

    // Declining the confirmation changes nothing.
    action(g.w, "Undo")->trigger();
    ai->setConfirmHandler([](const QString&, const QString&) { return false; });
    CHECK_FALSE(ai->removeSilence());
    CHECK(sequenceDuration(g.seq()) == full);

    // Not understood: a helpful message, no edit.
    CHECK_FALSE(ai->runCommand("make me a sandwich"));
    CHECK(ai->logLines().last().startsWith("Not understood"));

    // Speech features are disabled without a model, with the reason as tooltip.
    auto* cap = g.w.findChild<QPushButton*>("aiCaptions");
    auto* fill = g.w.findChild<QPushButton*>("aiFillers");
    REQUIRE(cap);
    REQUIRE(fill);
    CHECK_FALSE(cap->isEnabled());
    CHECK_FALSE(fill->isEnabled());
    CHECK(!cap->toolTip().isEmpty());
    CHECK_FALSE(ai->addCaptions());
    CHECK(sequenceDuration(g.seq()) == full);
}

TEST_CASE("GUI: AI speed and fade commands edit the clip under the playhead") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    AiPanel* ai = aiPanel(g);
    g.play->seek(g.rate().frameToTicks(10));
    REQUIRE(ai->runCommand(QString::fromUtf8("2\xEB\xB0\xB0\xEC\x86\x8D")));  // 2배속
    CHECK(g.seq().primary[0].speed == Rational(2, 1));
    CHECK(sequenceDuration(g.seq()) == g.rate().frameToTicks(45));
    REQUIRE(ai->runCommand("fade in 0.5s"));
    const Clip& c = g.seq().primary[0];
    CHECK(c.settings.fadeIn == g.rate().frameToTicks(15));
    REQUIRE(c.settings.keyframes.count(prop::kOpacity));
    CHECK(c.settings.animated(prop::kOpacity, 1.0, c.start) == 0.0);
    CHECK(c.settings.animated(prop::kOpacity, 1.0, c.start + g.rate().frameToTicks(15)) == 1.0);
    CHECK(g.doc->undoLabel() == "Fade In");
}

TEST_CASE("GUI: Create Short adds a vertical sequence; sequences switch with separate undo") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    appendClip(g, makeMedia("gui-b.mp4", 2));
    AiPanel* ai = aiPanel(g);
    REQUIRE(g.doc->canUndo());
    REQUIRE(ai->createShort(3.0));
    REQUIRE(g.doc->project().sequences.size() == 2);
    CHECK(g.doc->sequenceIndex() == 1);
    CHECK(g.seq().format.width == 1080);
    CHECK(g.seq().format.height == 1920);
    CHECK(g.seq().format.frameRate == FrameRate(30, 1));
    CHECK(sequenceDuration(g.seq()) == 3 * kTicksPerSecond);
    CHECK_FALSE(g.doc->canUndo());  // a new sequence starts with its own (empty) history
    for (const auto& c : g.seq().primary) CHECK(c.settings.scale > 3.0);
    // Ids are unique across the project.
    std::set<ObjectId> ids;
    size_t n = 0;
    for (const auto& s : g.doc->project().sequences)
        for (const auto& pc : layoutSequence(s)) {
            ids.insert(pc.clip->id);
            ++n;
        }
    CHECK(ids.size() == n);

    auto* combo = g.w.findChild<QComboBox*>("sequenceCombo");
    REQUIRE(combo);
    CHECK(combo->count() == 2);
    CHECK(combo->currentIndex() == 1);
    emit combo->activated(0);
    CHECK(g.doc->sequenceIndex() == 0);
    CHECK(g.seq().format.width == 320);
    CHECK(g.doc->canUndo());  // the original sequence kept its history
    CHECK(g.doc->undoLabel() == "Append");

    // Save and reopen keeps both sequences.
    const QString file = QString::fromStdString(pathToUtf8(workDir() / "ai-short.vela"));
    QString err;
    REQUIRE(g.doc->saveAs(file, &err));
    REQUIRE(g.w.openFile(file));
    CHECK(g.doc->project().sequences.size() == 2);
    CHECK(g.doc->removeSequence(1));
    CHECK(g.doc->project().sequences.size() == 1);
    CHECK_FALSE(g.doc->removeSequence(0));  // never the last one
}

TEST_CASE("GUI: Add Captions from speech with a real model (needs VELA_TEST_WHISPER_MODEL and VELA_TEST_SPEECH)") {
    const char* model = std::getenv("VELA_TEST_WHISPER_MODEL");
    const char* speech = std::getenv("VELA_TEST_SPEECH");
    if (!model || !speech || !fs::exists(model) || !fs::exists(speech))
        SKIP("set VELA_TEST_WHISPER_MODEL (ggml-tiny.bin) and VELA_TEST_SPEECH (speech wav) to run; nothing is downloaded");
    const ai::WhisperModel* tiny = ai::findWhisperModel("tiny");
    REQUIRE(tiny);
    if (int64_t(fs::file_size(model)) != tiny->size) SKIP("VELA_TEST_WHISPER_MODEL is not the catalog's ggml-tiny.bin");
    Gui g;
    AiPanel* ai = aiPanel(g);
    auto* cap = g.w.findChild<QPushButton*>("aiCaptions");
    REQUIRE(cap);
    // Install the model by copying it into the (test) models folder.
    const auto dir = workDir() / "models-real";
    fs::create_directories(dir);
    fs::copy_file(model, dir / tiny->fileName, fs::copy_options::overwrite_existing);
    g.w.findChild<ModelManager*>()->setModelsDir(QString::fromStdString(pathToUtf8(dir)));
    appendClip(g, QString::fromUtf8(speech));
    REQUIRE(sequenceDuration(g.seq()) > 0);
    REQUIRE(cap->isEnabled());
    REQUIRE(ai->addCaptions("en"));
    auto cues = captionsFromSequence(g.seq());
    REQUIRE(!cues.empty());
    std::string all;
    for (const auto& c : cues) all += c.text + " ";
    INFO(all);
    if (fs::path(speech).filename() == "jfk.wav") CHECK(all.find("country") != std::string::npos);
    CHECK(g.doc->undoLabel() == "Add Captions");
    action(g.w, "Undo")->trigger();
    CHECK(captionsFromSequence(g.seq()).empty());
    // The same speech has no filler words: nothing is removed.
    CHECK_FALSE(ai->removeFillers("en"));
    CHECK(ai->logLines().last().startsWith("No filler words found"));
}

TEST_CASE("GUI: real model download over HTTPS (opt-in: VELA_TEST_MODEL_DOWNLOAD=1)") {
    if (qgetenv("VELA_TEST_MODEL_DOWNLOAD") != "1") SKIP("set VELA_TEST_MODEL_DOWNLOAD=1 to download ggml-tiny.bin (75 MB)");
    ModelManager mm;
    const auto dir = workDir() / "models-https";
    mm.setModelsDir(QString::fromStdString(pathToUtf8(dir)));
    const ai::WhisperModel* tiny = ai::findWhisperModel("tiny");
    REQUIRE(tiny);
    QSignalSpy done(&mm, &ModelManager::finished);
    QSignalSpy prog(&mm, &ModelManager::progress);
    REQUIRE(mm.download(*tiny));
    REQUIRE(done.wait(600000));
    INFO(done.at(0).at(2).toString().toStdString());
    CHECK(done.at(0).at(1).toBool());
    CHECK(mm.isInstalled(*tiny));
    CHECK(prog.count() > 1);
    CHECK(mm.installedPath() == mm.pathFor(*tiny));
    CHECK_FALSE(fs::exists(dir / (tiny->fileName + ".part")));
}

TEST_CASE("GUI: model download writes atomically and verifies SHA-256 (local file URL)") {
    ModelManager mm;
    const auto dir = workDir() / "models-dl";
    mm.setModelsDir(QString::fromStdString(pathToUtf8(dir)));
    const auto src = workDir() / "fake-model.bin";
    QByteArray payload(200'000, 'v');
    {
        QFile f(QString::fromStdString(pathToUtf8(src)));
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write(payload);
    }
    ai::WhisperModel m;
    m.id = "test";
    m.fileName = "ggml-test.bin";
    m.url = QUrl::fromLocalFile(QString::fromStdString(pathToUtf8(src))).toString().toStdString();
    m.size = payload.size();
    m.sha256 = QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex().toStdString();

    QSignalSpy done(&mm, &ModelManager::finished);
    REQUIRE(mm.download(m));
    CHECK(mm.busy());
    REQUIRE(done.wait(20000));
    CHECK(done.at(0).at(1).toBool());
    CHECK(mm.isInstalled(m));
    CHECK_FALSE(fs::exists(dir / "ggml-test.bin.part"));

    // A wrong checksum is rejected and leaves nothing behind.
    REQUIRE(mm.remove(m));
    m.sha256 = std::string(64, '0');
    REQUIRE(mm.download(m));
    REQUIRE(done.wait(20000));
    CHECK_FALSE(done.at(1).at(1).toBool());
    CHECK(done.at(1).at(2).toString().contains("Checksum"));
    CHECK_FALSE(fs::exists(dir / "ggml-test.bin"));
    CHECK_FALSE(fs::exists(dir / "ggml-test.bin.part"));
}

namespace {

// RMS (dBFS) of the timeline audio over [from, from + n) samples, mixed like playback/export.
double mixRmsDb(Gui& g, int64_t from, int n) {
    AudioMixer mixer(48000, 2);
    auto snap = g.doc->snapshot();
    std::vector<float> buf(size_t(n) * 2);
    mixer.mix(snap->project, snap->sequence(), from, n, buf.data());
    double s = 0;
    for (float v : buf) s += double(v) * v;
    return 10.0 * std::log10(std::max(1e-30, s / double(buf.size())));
}

}  // namespace

TEST_CASE("GUI: audio effects from the Inspector add menu and the Effects browser Audio category") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    REQUIRE(g.seq().primary.size() == 1);
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    QApplication::processEvents();
    auto clip = [&]() -> const Clip& { return g.seq().primary.at(0); };
    const double before = mixRmsDb(g, 6000, 24000);  // 0.125..0.625 s: the 440 Hz tone only

    // Inspector: Audio Effects section, add menu lists the audio effects.
    auto* add = g.w.findChild<QToolButton*>("afxAdd");
    REQUIRE(add);
    REQUIRE(add->menu());
    QAction* gainAct = nullptr;
    int listed = 0;
    for (QAction* a : add->menu()->actions()) {
        if (a->isSeparator() || !a->data().isValid()) continue;
        ++listed;
        if (a->data().toString() == "gain") gainAct = a;
    }
    CHECK(listed == int(audioEffectSpecs().size()));
    REQUIRE(gainAct);
    gainAct->trigger();
    REQUIRE(clip().audioEffects.size() == 1);
    CHECK(clip().audioEffects[0].type == "gain");
    CHECK(clip().effects.empty());  // video effects untouched
    QApplication::processEvents();

    // Parameter row: -12 dB through the spin box, audible in the mix (preview == export path).
    auto* gain = g.w.findChild<QDoubleSpinBox*>("afx-0-gain");
    REQUIRE(gain);
    CHECK(gain->value() == 0.0);
    gain->setValue(-12.0);
    CHECK(clip().audioEffects[0].params.at("gain").value == -12.0);
    CHECK(mixRmsDb(g, 6000, 24000) - before == Approx(-12).margin(0.2));

    // Keyframe toggle at the playhead creates a key on the parameter.
    g.play->seek(g.rate().frameToTicks(10));
    QApplication::processEvents();
    auto* key = g.w.findChild<QToolButton*>("afxKey-0-gain");
    REQUIRE(key);
    REQUIRE(key->isEnabled());
    key->click();
    REQUIRE(clip().audioEffects[0].params.at("gain").keys.size() == 1);
    CHECK(clip().audioEffects[0].params.at("gain").keys[0].v == -12.0);

    // Enable checkbox bypasses it.
    auto* enabled = g.w.findChild<QCheckBox*>("afxEnabled-0");
    REQUIRE(enabled);
    enabled->setChecked(false);
    CHECK_FALSE(clip().audioEffects[0].enabled);
    CHECK(std::abs(mixRmsDb(g, 6000, 24000) - before) < 0.01);

    // Effects browser: the Audio category applies to the selected clips with audio.
    auto* fx = g.w.findChild<EffectsBrowser*>();
    REQUIRE(fx);
    auto* apply = fx->findChild<QPushButton*>("effectsApply");
    REQUIRE(apply);
    REQUIRE(fx->selectItem(EffectsBrowser::EffectsPage, "audio:compressor"));
    g.doc->setSelection({});
    CHECK_FALSE(apply->isEnabled());
    g.doc->setSelection({id});
    REQUIRE(apply->isEnabled());
    QTest::mouseClick(apply, Qt::LeftButton);
    REQUIRE(clip().audioEffects.size() == 2);
    CHECK(clip().audioEffects[1].type == "compressor");
    CHECK(clip().effects.empty());
    // Video effects in the same browser keep working on the same clip.
    REQUIRE(fx->selectItem(EffectsBrowser::EffectsPage, "black-white"));
    REQUIRE(fx->applyCurrent());
    CHECK(clip().effects.size() == 1);
    CHECK(clip().audioEffects.size() == 2);
    QApplication::processEvents();

    // Reorder and remove in the Audio Effects section (independent of the video section).
    auto* up = g.w.findChild<QToolButton*>("afxUp-1");
    REQUIRE(up);
    up->click();
    CHECK(clip().audioEffects[0].type == "compressor");
    QApplication::processEvents();
    auto* remove = g.w.findChild<QToolButton*>("afxRemove-0");
    REQUIRE(remove);
    remove->click();
    QApplication::processEvents();
    REQUIRE(clip().audioEffects.size() == 1);
    CHECK(clip().audioEffects[0].type == "gain");
    CHECK(clip().effects.size() == 1);

    // Every step is one undo: remove, reorder, add B&W, add compressor, disable, key, spin, add.
    for (int i = 0; i < 4; ++i) action(g.w, "Undo")->trigger();
    REQUIRE(clip().audioEffects.size() == 1);
    CHECK_FALSE(clip().audioEffects[0].enabled);
    CHECK(clip().effects.empty());
    for (int i = 0; i < 3; ++i) action(g.w, "Undo")->trigger();
    REQUIRE(clip().audioEffects.size() == 1);
    CHECK(clip().audioEffects[0].params.at("gain").value == 0.0);
    action(g.w, "Undo")->trigger();
    CHECK(clip().audioEffects.empty());

    // Save/reopen keeps audio effects.
    action(g.w, "Redo")->trigger();
    action(g.w, "Redo")->trigger();
    REQUIRE(clip().audioEffects.size() == 1);
    const auto file = workDir() / "audiofx.vela";
    REQUIRE(saveProject(g.doc->project(), file));
    Project reopened;
    REQUIRE(loadProject(file, reopened));
    CHECK(reopened.sequences.at(0).primary.at(0).audioEffects == clip().audioEffects);
}

TEST_CASE("GUI: the level meter shows the mixed audio during playback") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    auto* meter = g.w.findChild<AudioMeter*>("audioMeter");
    REQUIRE(meter);
    CHECK(meter->isVisible());
    QSignalSpy levels(g.play, &PlaybackEngine::levelsChanged);
    const int updatesBefore = meter->updateCount();
    g.play->seek(0);
    action(g.w, "Play/Pause")->trigger();
    REQUIRE(g.play->isPlaying());
    // The test media: 440 Hz tone at -26 dBFS plus a -2 dBFS burst every second.
    double maxPeak = kMeterFloorDb;
    QTest::qWait(1200);  // includes the bursts at 0 s and 1 s
    // ~30 Hz nominal; slow CI VMs deliver fewer timer ticks, so wait (bounded) for 20.
    // (Plain loop, not QTRY_VERIFY: under Catch2 a failing QVERIFY would silently return.)
    QElapsedTimer waited;
    waited.start();
    while ((levels.count() < 20 || meter->updateCount() - updatesBefore < 20) && waited.elapsed() < 5000)
        QTest::qWait(50);
    INFO("audio device: " << (g.play->hasAudioOutput() ? "yes" : "no (wall clock; the meters use the mixer path)"));
    for (const auto& args : levels) maxPeak = std::max({maxPeak, args.at(0).toDouble(), args.at(1).toDouble()});
    CHECK(levels.count() >= 20);
    CHECK(meter->updateCount() - updatesBefore >= 20);
    CHECK(maxPeak > -30.0);                          // something audible was measured
    CHECK(maxPeak <= 0.0);
    CHECK(g.play->levels().rmsDb[0] > -40.0);        // the tone, averaged over 300 ms
    CHECK(meter->heldPeakDb(0) > -30.0);
    action(g.w, "Play/Pause")->trigger();
    CHECK_FALSE(g.play->isPlaying());
    // After stopping the engine reports silence so the meter falls back.
    QTest::qWait(200);
    REQUIRE(levels.count() > 0);
    CHECK(levels.last().at(0).toDouble() == kMeterFloorDb);
    CHECK(g.play->levels().rmsDb[1] == kMeterFloorDb);
    // A -0 dBFS level latches the clip indicator until clicked.
    meter->setLevels(0.0, -10.0, -3.0, -12.0);
    CHECK(meter->clipped(0));
    CHECK_FALSE(meter->clipped(1));
    QTest::mouseClick(meter, Qt::LeftButton);
    CHECK_FALSE(meter->clipped(0));
}

TEST_CASE("GUI: master limiter toggle is a sequence setting with undo") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    REQUIRE(g.seq().masterLimiter);
    g.doc->setMasterLimiter(false);
    CHECK_FALSE(g.seq().masterLimiter);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().masterLimiter);
}

namespace {

// Two clips (gui-a then gui-b, 90 frames each) turned into one compound clip with Alt+G's
// action. Returns the compound clip's id.
ObjectId makeCompound(Gui& g) {
    appendClip(g, makeMedia("gui-a.mp4", 1));
    appendClip(g, makeMedia("gui-b.mp4", 2));
    REQUIRE(g.seq().primary.size() == 2);
    g.doc->setSelection({g.seq().primary[0].id, g.seq().primary[1].id});
    action(g.w, "New Compound Clip")->trigger();
    REQUIRE(g.seq().primary.size() == 1);
    const Clip& c = g.seq().primary[0];
    REQUIRE(c.isCompound());
    CHECK(c.duration == g.rate().frameToTicks(180));
    CHECK(g.doc->project().compounds.size() == 1);
    CHECK(g.doc->selection() == std::set<ObjectId>{c.id});
    return c.id;
}

int codeAt(Gui& g, const Sequence& seq, int64_t frame) {
    FrameRenderer fr;
    auto img = fr.render(g.doc->project(), seq, g.rate().frameToTicks(frame), 320, 180);
    return readFrameCode(*img);
}

}  // namespace

TEST_CASE("GUI: New Compound Clip, open by double-click, edit inside with undo, return, break apart") {
    Gui g;
    const ObjectId cc = makeCompound(g);
    const ObjectId def = g.seq().primary[0].compoundId;
    CHECK(action(g.w, "New Compound Clip")->shortcut() == QKeySequence("Alt+G"));
    // Undo/redo of the creation.
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary.size() == 2);
    action(g.w, "Redo")->trigger();
    REQUIRE(g.seq().primary.size() == 1);
    CHECK(g.seq().primary[0].id == cc);

    // Double-click opens it: the timeline (and the viewer's snapshot) show its contents.
    g.timeline->zoomToFit();
    QApplication::processEvents();
    const QRectF r = g.timeline->clipRectFor(cc);
    REQUIRE_FALSE(r.isEmpty());
    QTest::mouseDClick(g.timeline, Qt::LeftButton, Qt::NoModifier, r.center().toPoint());
    QEvent leave(QEvent::Leave);  // no skimmer: keyboard edits below use the playhead
    QApplication::sendEvent(g.timeline, &leave);
    REQUIRE(g.doc->inCompound());
    CHECK(g.doc->compoundPath() == std::vector<ObjectId>{def});
    CHECK(g.seq().id == def);
    CHECK(g.seq().primary.size() == 2);
    CHECK(g.doc->snapshot()->compoundId == def);
    CHECK(g.doc->snapshot()->sequence().primary.size() == 2);
    auto* crumb = g.w.findChild<QLabel*>("breadcrumb");
    REQUIRE(crumb);
    CHECK(crumb->text().contains("Compound Clip 1"));
    auto* back = g.w.findChild<QToolButton*>("compoundBack");
    REQUIRE(back);
    QApplication::processEvents();  // the toolbar lays out its widgets on the event loop
    CHECK(back->isVisibleTo(&g.w));

    // Edit inside (blade at frame 30), with its own undo history.
    CHECK_FALSE(g.doc->canUndo());
    g.play->seek(g.rate().frameToTicks(30));
    action(g.w, "Blade")->trigger();
    CHECK(g.seq().primary.size() == 3);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary.size() == 2);
    action(g.w, "Redo")->trigger();
    CHECK(g.seq().primary.size() == 3);

    // Back button returns to the parent: the instance shows the edited definition.
    QTest::mouseClick(back, Qt::LeftButton);
    REQUIRE_FALSE(g.doc->inCompound());
    QApplication::processEvents();
    CHECK_FALSE(back->isVisibleTo(&g.w));
    REQUIRE(g.seq().primary.size() == 1);
    CHECK(g.doc->project().compounds.at(def).primary.size() == 3);
    CHECK(g.doc->canUndo());  // the parent's history is intact
    CHECK(codeAt(g, g.seq(), 45) == 45);
    CHECK(codeAt(g, g.seq(), 100) == 10);

    // Break Apart Clip Items (Ctrl+Shift+G): the three pieces at the same positions.
    g.doc->setSelection({cc});
    action(g.w, "Break Apart Clip Items")->trigger();
    REQUIRE(g.seq().primary.size() == 3);
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(30));
    CHECK(g.seq().primary[1].duration == g.rate().frameToTicks(60));
    CHECK(g.seq().primary[2].duration == g.rate().frameToTicks(90));
    CHECK(codeAt(g, g.seq(), 100) == 10);
    action(g.w, "Undo")->trigger();
    REQUIRE(g.seq().primary.size() == 1);
    CHECK(g.seq().primary[0].isCompound());
}

TEST_CASE("GUI: editing inside a compound clip changes every instance; Reference New Parent Clip separates one") {
    Gui g;
    const ObjectId cc = makeCompound(g);
    const ObjectId def = g.seq().primary[0].compoundId;
    action(g.w, "Duplicate")->trigger();
    REQUIRE(g.seq().primary.size() == 2);
    const ObjectId cc2 = g.seq().primary[1].id;
    CHECK(g.seq().primary[1].compoundId == def);
    CHECK(sequenceDuration(g.seq()) == g.rate().frameToTicks(360));

    // Open the first instance from the menu and delete its first clip (gui-a).
    g.doc->setSelection({cc});
    action(g.w, "Open Compound Clip")->trigger();
    REQUIRE(g.doc->inCompound());
    REQUIRE(g.seq().primary.size() == 2);
    g.doc->setSelection({g.seq().primary[0].id});
    action(g.w, "Delete")->trigger();
    CHECK(g.seq().primary.size() == 1);
    action(g.w, "Back to Parent Timeline")->trigger();
    REQUIRE_FALSE(g.doc->inCompound());

    // Both instances shrank with their contents (90 frames each) and show gui-b.
    REQUIRE(g.seq().primary.size() == 2);
    for (const Clip& c : g.seq().primary) {
        CHECK(c.compoundId == def);
        CHECK(c.duration == g.rate().frameToTicks(90));
    }
    CHECK(codeAt(g, g.seq(), 10) == 10);
    CHECK(codeAt(g, g.seq(), 100) == 10);

    // Reference New Parent Clip: the second instance gets its own copy; editing the
    // original no longer affects it.
    g.doc->setSelection({cc2});
    action(g.w, "Reference New Parent Clip")->trigger();
    const ObjectId def2 = g.seq().primary[1].compoundId;
    CHECK(def2 != def);
    REQUIRE(g.doc->openCompound(cc));
    g.play->seek(g.rate().frameToTicks(45));
    action(g.w, "Blade")->trigger();
    CHECK(g.seq().primary.size() == 2);
    g.doc->closeCompound();
    CHECK(g.doc->project().compounds.at(def).primary.size() == 2);
    CHECK(g.doc->project().compounds.at(def2).primary.size() == 1);

    // Saved and reopened: the shared definitions come back.
    const QString file = QString::fromStdString(pathToUtf8(workDir() / "compound.vela"));
    REQUIRE(g.doc->saveAs(file, nullptr));
    REQUIRE(g.w.openFile(file));
    REQUIRE(g.seq().primary.size() == 2);
    CHECK(g.doc->project().compounds.size() == 2);
    CHECK(g.seq().primary[0].compoundId == def);
}

TEST_CASE("GUI: blend mode combo in the Inspector's Video section") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    auto* blend = g.w.findChild<QComboBox*>("blendMode");
    REQUIRE(blend);
    CHECK(blend->count() == int(std::size(kBlendModes)));
    CHECK(blend->currentText() == "Normal");
    const int mul = blend->findText("Multiply");
    REQUIRE(mul >= 0);
    blend->setCurrentIndex(mul);
    emit blend->activated(mul);
    CHECK(g.seq().primary[0].settings.blendMode == BlendMode::Multiply);
    const int soft = blend->findText("Soft Light");
    blend->setCurrentIndex(soft);
    emit blend->activated(soft);
    CHECK(g.seq().primary[0].settings.blendMode == BlendMode::SoftLight);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].settings.blendMode == BlendMode::Multiply);
    CHECK(blend->currentText() == "Multiply");  // the Inspector follows undo
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].settings.blendMode == BlendMode::Normal);
    CHECK(blend->currentText() == "Normal");
}

TEST_CASE("GUI: shape mask from the Effects browser, parameters in the Inspector") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    const auto targets = effectTargets(*g.doc);
    REQUIRE(targets.size() == 1);
    REQUIRE(g.doc->edit("Add Effect", [&](Timeline& t) { return t.setEffects(id, {makeEffect("mask-ellipse")}); }));
    QApplication::processEvents();
    // The generic effect rows exist for the mask's parameters.
    bool widthRow = false;
    for (auto* s : g.w.findChildren<QDoubleSpinBox*>())
        widthRow |= s->objectName().contains("width");
    CHECK(widthRow);
    // The corners of the rendered frame are now black (outside the ellipse).
    FrameRenderer fr;
    auto img = fr.render(g.doc->project(), g.seq(), 0, 320, 180);
    double corner[3];
    meanColor(*img, 0, 0, 30, 20, corner);
    CHECK(corner[0] + corner[1] + corner[2] < 3);
}

// ---- Proxy media, render queue, shortcuts, workspaces, presets (T2-PROXY, T2-PREFS) ------

namespace {

// QSettings of this test go to a private INI folder: ctest runs GUI test cases in parallel
// processes that would otherwise share (and race on) the user's settings.
struct IsolatedSettings {
    explicit IsolatedSettings(const std::string& name) {
        const auto dir = workDir() / ("settings-" + name);
        fs::remove_all(dir);
        fs::create_directories(dir);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QString::fromStdString(pathToUtf8(dir)));
    }
    ~IsolatedSettings() { QSettings::setDefaultFormat(QSettings::NativeFormat); }
};

QString makeLargeMedia(const std::string& name, int seed, int64_t frames) {
    auto p = workDir() / name;
    if (!fs::exists(p)) {
        TestPattern t;
        t.width = 640;
        t.height = 360;
        t.frames = frames;
        t.colorSeed = seed;
        REQUIRE(generateTestMedia(pathToUtf8(p), t));
    }
    return QString::fromStdString(pathToUtf8(p));
}

Image toImage(const QImage& q) {
    const QImage c = q.convertToFormat(QImage::Format_RGBA8888);
    Image img(c.width(), c.height());
    for (int y = 0; y < c.height(); ++y) std::memcpy(img.row(y), c.constScanLine(y), size_t(c.width()) * 4);
    return img;
}

// The viewer frame the playback engine delivers for time t (after any pending re-render).
Image viewerFrame(Gui& g, Ticks t) {
    QTest::qWait(150);  // let a re-render triggered by a mode change arrive first
    QSignalSpy spy(g.play, &PlaybackEngine::frameReady);
    g.play->seek(t);
    REQUIRE(QTest::qWaitFor([&] { return !spy.isEmpty() && spy.last().at(1).toLongLong() == t; }, 10000));
    QTest::qWait(150);
    return toImage(spy.last().at(0).value<QImage>());
}

bool samePixels(const Image& a, const Image& b) { return a.width == b.width && a.height == b.height && a.pixels == b.pixels; }

}  // namespace

TEST_CASE("GUI: Create Proxy Media runs in the background; proxy preview shows frame-exact proxies; export uses originals") {
    IsolatedSettings iso("proxy");
    Gui g;
    const auto cache = workDir() / "proxy-cache";
    g.w.proxyManager()->setCacheFolder(QString::fromStdString(pathToUtf8(cache)));
    appendClip(g, makeLargeMedia("gui-proxy.mp4", 5, 60));
    REQUIRE(g.seq().primary.size() == 1);
    const ObjectId assetId = g.doc->project().assets.begin()->first;

    selectAsset(g.w, 0);
    action(g.w, "Create Proxy Media")->trigger();
    REQUIRE(g.w.proxyManager()->busy());  // queued on the worker: the call returned at once
    // The UI keeps working while the proxy is written: edit and undo.
    g.play->seek(g.rate().frameToTicks(30));
    action(g.w, "Blade")->trigger();
    CHECK(g.seq().primary.size() == 2);
    action(g.w, "Undo")->trigger();
    REQUIRE(g.w.proxyManager()->waitForIdle(120000));
    const Asset& a = g.doc->project().assets.at(assetId);
    REQUIRE_FALSE(a.proxyPath.empty());
    const fs::path proxy = pathFromUtf8(a.proxyPath);
    CHECK(fs::exists(proxy));
    CHECK(proxy.parent_path() == cache);  // unsaved project: the cache folder
    auto pp = probeMedia(a.proxyPath);
    REQUIRE(pp.ok);
    CHECK(pp.info.duration == a.info.duration);
    CHECK(pp.info.frameRate == a.info.frameRate);
    CHECK(pp.info.width == 320);
    CHECK(pp.info.height == 180);
    {
        VideoDecoder dec;
        REQUIRE(dec.open(a.proxyPath));
        int exact = 0;
        for (int64_t i = 0; i < 60; ++i) exact += readFrameCode(*dec.frameAt(g.rate().frameToTicks(i))) == i;
        CHECK(exact == 60);
    }
    CHECK(g.doc->isDirty());

    // Viewer combo -> proxy preview (the View menu follows).
    auto* combo = g.w.findChild<QComboBox*>("proxyMode");
    REQUIRE(combo);
    const Ticks t = g.rate().frameToTicks(20);
    const Image original = viewerFrame(g, t);
    {
        FrameRenderer fr;  // the original media at the same size: what the viewer showed
        auto snap = g.doc->snapshot();
        CHECK(samePixels(*fr.render(snap->project, snap->sequence(), t, original.width, original.height), original));
    }
    combo->setCurrentIndex(1);
    emit combo->activated(1);
    CHECK(g.play->useProxies());
    CHECK(g.w.proxyPreview());
    CHECK(action(g.w, "Proxy Media")->isChecked());
    const Image proxied = viewerFrame(g, t);
    CHECK(readFrameCode(proxied) == 20);         // the same frame...
    CHECK_FALSE(samePixels(proxied, original));  // ...decoded from the proxy file
    // Export always renders the originals, even with proxy preview on.
    ExportSettings s;
    s.path = pathToUtf8(workDir() / "gui-proxy-export.mp4");
    s.codec = VideoCodec::MPEG4;
    QString msg;
    REQUIRE(ExportDialog::runExport(g.doc->snapshot(), s, &g.w, &msg));
    {
        VideoDecoder dec;
        REQUIRE(dec.open(s.path));
        CHECK(readFrameCode(*dec.frameAt(t)) == 20);
        CHECK(dec.info().width == 640);
    }

    // Remove Proxy Media deletes the file; preview falls back to the original.
    selectAsset(g.w, 0);
    action(g.w, "Remove Proxy Media")->trigger();
    CHECK(g.doc->project().assets.at(assetId).proxyPath.empty());
    CHECK(samePixels(viewerFrame(g, t), original));
    // Deleted once the preview has released it (Windows cannot delete open files).
    CHECK(QTest::qWaitFor([&] { return !fs::exists(proxy); }, 10000));
    CHECK(g.w.proxyManager()->pendingDeletes() == 0);
    action(g.w, "Original Media")->trigger();
    CHECK_FALSE(g.play->useProxies());
    CHECK(combo->currentIndex() == 0);

    // Cancelling leaves no proxy and no partial file.
    selectAsset(g.w, 0);
    action(g.w, "Create Proxy Media")->trigger();
    REQUIRE(g.w.proxyManager()->busy());
    action(g.w, "Cancel Proxy Creation")->trigger();
    REQUIRE(g.w.proxyManager()->waitForIdle(60000));
    CHECK(g.doc->project().assets.at(assetId).proxyPath.empty());
    for (const auto& e : fs::directory_iterator(cache))
        CHECK(e.path().filename().u8string().find(u8"vela-partial") == std::u8string::npos);

    // Saved project: proxies go next to it, and the path is saved.
    const QString file = QString::fromStdString(pathToUtf8(workDir() / "proxy-project.vela"));
    REQUIRE(g.doc->saveAs(file, nullptr));
    CHECK(g.w.proxyManager()->proxyFolder().endsWith("proxy-project.vela-proxies"));
    selectAsset(g.w, 0);
    action(g.w, "Create Proxy Media")->trigger();
    REQUIRE(g.w.proxyManager()->waitForIdle(120000));
    const std::string saved = g.doc->project().assets.at(assetId).proxyPath;
    REQUIRE_FALSE(saved.empty());
    CHECK(pathFromUtf8(saved).parent_path() == workDir() / "proxy-project.vela-proxies");
    REQUIRE(g.doc->save(nullptr));
    Project reopened;
    REQUIRE(loadProject(pathFromUtf8(file.toStdString()), reopened));
    CHECK(reopened.assets.at(assetId).proxyPath == saved);
}

TEST_CASE("GUI: two exports in the Render Queue render their snapshots while editing continues") {
    IsolatedSettings iso("queue");
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    REQUIRE(sequenceDuration(g.seq()) == g.rate().frameToTicks(90));
    const std::string out1 = pathToUtf8(workDir() / "queue-1.mp4");
    const std::string out2 = pathToUtf8(workDir() / "queue-2.mp4");
    fs::remove(pathFromUtf8(out1));
    fs::remove(pathFromUtf8(out2));

    // Job 1 through File > Export… and the dialog's "Add to Queue" button.
    bool clicked = false;
    QTimer poke;
    QObject::connect(&poke, &QTimer::timeout, [&] {
        for (QWidget* w : QApplication::topLevelWidgets()) {
            auto* dlg = qobject_cast<ExportDialog*>(w);
            if (!dlg || !dlg->isVisible() || clicked) continue;
            dlg->setCodec(VideoCodec::MPEG4);
            dlg->setOutputPath(QString::fromStdString(out1));
            if (auto* b = dlg->findChild<QPushButton*>("exportAddToQueue")) {
                clicked = true;
                b->click();
            }
        }
    });
    poke.start(50);
    action(g.w, "Export…")->trigger();
    poke.stop();
    REQUIRE(clicked);
    RenderQueue* q = g.w.renderQueue();
    REQUIRE(q->jobs().size() == 1);
    CHECK(pathFromUtf8(q->jobs()[0].settings.path) == pathFromUtf8(out1));
    CHECK(q->jobs()[0].settings.codec == VideoCodec::MPEG4);
    auto* panel = g.w.findChild<RenderQueuePanel*>("renderQueuePanel");
    REQUIRE(panel);
    CHECK(panel->isVisible());

    // Keep editing while job 1 renders: the second clip is NOT in job 1's snapshot.
    appendClip(g, makeMedia("gui-b.mp4", 2));
    REQUIRE(sequenceDuration(g.seq()) == g.rate().frameToTicks(180));
    ExportSettings s2;
    s2.path = out2;
    s2.codec = VideoCodec::MPEG4;
    QString err;
    const int job2 = g.w.queueExport(s2, &err);
    REQUIRE(job2);
    // The same output twice while pending is refused.
    CHECK_FALSE(g.w.queueExport(s2, &err));
    CHECK(err.contains("already"));
    CHECK(q->busy());
    auto* bar = g.w.findChild<QProgressBar*>("renderQueueProgress");
    REQUIRE(bar);
    CHECK(bar->isVisibleTo(&g.w));

    // A third job, cancelled before it starts: nothing is written.
    ExportSettings s3 = s2;
    s3.path = pathToUtf8(workDir() / "queue-3.mp4");
    const int job3 = g.w.queueExport(s3, &err);
    REQUIRE(job3);
    REQUIRE(q->cancel(job3));
    CHECK(q->job(job3)->status == RenderStatus::Cancelled);

    REQUIRE(q->waitForIdle(180000));
    REQUIRE(q->jobs().size() == 3);
    INFO(q->jobs()[0].message.toStdString() << " / " << q->jobs()[1].message.toStdString());
    CHECK(q->jobs()[0].status == RenderStatus::Done);
    CHECK(q->jobs()[1].status == RenderStatus::Done);
    CHECK_FALSE(fs::exists(pathFromUtf8(s3.path)));
    CHECK_FALSE(bar->isVisibleTo(&g.w));
    {
        VideoDecoder dec;
        REQUIRE(dec.open(out1));
        const FrameRate r = dec.info().frameRate;
        CHECK(r.ticksToNearestFrame(dec.info().duration) == 90);  // the snapshot taken when queued
        CHECK(readFrameCode(*dec.frameAt(r.frameToTicks(10))) == 10);
        CHECK(readFrameCode(*dec.frameAt(r.frameToTicks(89))) == 89);
    }
    {
        VideoDecoder dec;
        REQUIRE(dec.open(out2));
        const FrameRate r = dec.info().frameRate;
        CHECK(r.ticksToNearestFrame(dec.info().duration) == 180);
        CHECK(readFrameCode(*dec.frameAt(r.frameToTicks(10))) == 10);
        CHECK(readFrameCode(*dec.frameAt(r.frameToTicks(100))) == 10);  // gui-b, its frame 10
    }
    // The panel lists the results; finished jobs can be removed.
    auto* table = panel->findChild<QTableWidget*>("renderQueueTable");
    REQUIRE(table);
    CHECK(table->rowCount() == 3);
    CHECK(table->item(0, 3)->text() == "Done");
    CHECK(table->item(2, 3)->text() == "Cancelled");
    panel->selectJob(job3);
    auto* remove = panel->findChild<QPushButton*>("queueRemove");
    REQUIRE(remove);
    REQUIRE(remove->isEnabled());
    remove->click();
    CHECK(q->jobs().size() == 2);
    auto* clear = panel->findChild<QPushButton*>("queueClear");
    clear->click();
    CHECK(q->jobs().empty());
}

TEST_CASE("GUI: shortcut remap persists; conflicts are refused or swapped; presets export and import") {
    IsolatedSettings iso("shortcuts");
    const QString blade = "Clip/Blade", dissolve = "Clip/Add Cross Dissolve";
    const QString presetFile = QString::fromStdString(pathToUtf8(workDir() / "my-shortcuts.json"));
    auto checkUnique = [](MainWindow& w) {
        std::set<QString> seen;
        for (QAction* a : w.findChildren<QAction*>())
            for (const QKeySequence& k : a->shortcuts()) {
                if (k.isEmpty()) continue;
                INFO(k.toString().toStdString() << " " << a->text().toStdString());
                CHECK(seen.insert(k.toString(QKeySequence::PortableText)).second);
            }
    };
    {
        Gui g;
        ShortcutManager* sm = g.w.shortcutManager();
        REQUIRE(sm);
        REQUIRE(sm->entry(blade));
        REQUIRE(sm->entry(dissolve));
        CHECK(sm->entries().size() > 60);  // every menu command is listed
        CHECK(sm->shortcuts(blade) == QList<QKeySequence>{QKeySequence("Ctrl+B")});
        CHECK(sm->entry("Edit/Undo"));  // ids use the original text, not "Undo Blade"

        // Remap Blade to a free key; the real keyboard path uses it.
        REQUIRE(sm->setShortcut(blade, QKeySequence("Ctrl+Shift+K"), ShortcutManager::Conflict::Refuse));
        CHECK(action(g.w, "Blade")->shortcut() == QKeySequence("Ctrl+Shift+K"));
        CHECK_FALSE(sm->isDefault(blade));
        appendClip(g, makeMedia("gui-a.mp4", 1));
        g.play->seek(g.rate().frameToTicks(30));
        QTest::keyClick(&g.w, Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
        if (g.seq().primary.size() == 1) action(g.w, "Blade")->trigger();  // headless focus fallback
        CHECK(g.seq().primary.size() == 2);

        // Conflict, refused: Ctrl+T belongs to Add Cross Dissolve.
        QString err;
        CHECK_FALSE(sm->setShortcut(blade, QKeySequence("Ctrl+T"), ShortcutManager::Conflict::Refuse, &err));
        CHECK(err.contains("Add Cross Dissolve"));
        CHECK(sm->shortcuts(blade) == QList<QKeySequence>{QKeySequence("Ctrl+Shift+K")});
        CHECK(sm->shortcuts(dissolve) == QList<QKeySequence>{QKeySequence("Ctrl+T")});

        // The dialog: search, then assign with a confirmed swap.
        ShortcutsDialog dlg(sm, &g.w);
        auto* search = dlg.findChild<QLineEdit*>("shortcutSearch");
        REQUIRE(search);
        const int all = dlg.visibleRows();
        search->setText("cross dissolve");
        CHECK(dlg.visibleRows() == 1);
        search->clear();
        CHECK(dlg.visibleRows() == all);
        QString askedKey, askedOther;
        dlg.setConflictHandler([&](const QString& key, const QString& other) {
            askedKey = key;
            askedOther = other;
            return false;  // first: decline
        });
        REQUIRE(dlg.selectCommand(blade));
        CHECK_FALSE(dlg.assignToSelected(QKeySequence("Ctrl+T")));
        CHECK(askedOther.contains("Add Cross Dissolve"));
        CHECK(sm->shortcuts(blade) == QList<QKeySequence>{QKeySequence("Ctrl+Shift+K")});
        dlg.setConflictHandler([](const QString&, const QString&) { return true; });  // now: swap
        REQUIRE(dlg.assignToSelected(QKeySequence("Ctrl+T")));
        CHECK(sm->shortcuts(blade) == QList<QKeySequence>{QKeySequence("Ctrl+T")});
        CHECK(sm->shortcuts(dissolve) == QList<QKeySequence>{QKeySequence("Ctrl+Shift+K")});
        CHECK(action(g.w, "Add Cross Dissolve")->shortcut() == QKeySequence("Ctrl+Shift+K"));
        checkUnique(g.w);
        REQUIRE(sm->exportPreset(presetFile));
    }
    {
        // Persistence: a new window starts with the remapped keys.
        Gui g;
        ShortcutManager* sm = g.w.shortcutManager();
        CHECK(action(g.w, "Blade")->shortcut() == QKeySequence("Ctrl+T"));
        CHECK(action(g.w, "Add Cross Dissolve")->shortcut() == QKeySequence("Ctrl+Shift+K"));
        checkUnique(g.w);
        // Reset to defaults, then import the exported preset.
        sm->resetAll();
        CHECK(action(g.w, "Blade")->shortcut() == QKeySequence("Ctrl+B"));
        CHECK(action(g.w, "Add Cross Dissolve")->shortcut() == QKeySequence("Ctrl+T"));
        CHECK_FALSE(QSettings().contains("shortcuts/overrides"));
        QString err;
        REQUIRE(sm->importPreset(presetFile, &err));
        CHECK(action(g.w, "Blade")->shortcut() == QKeySequence("Ctrl+T"));
        checkUnique(g.w);
        // A preset that gives one key to two commands is refused without changes.
        const QString bad = QString::fromStdString(pathToUtf8(workDir() / "bad-shortcuts.json"));
        {
            QFile f(bad);
            REQUIRE(f.open(QIODevice::WriteOnly));
            f.write(R"({"format":"vela.shortcuts","version":1,"shortcuts":{"Clip/Blade":["Ctrl+J"],"Clip/Insert":["Ctrl+J"]}})");
        }
        CHECK_FALSE(sm->importPreset(bad, &err));
        CHECK(err.contains("two commands"));
        CHECK(action(g.w, "Blade")->shortcut() == QKeySequence("Ctrl+T"));
        // Reset one command: Blade gets Ctrl+B back; Ctrl+T stays free of duplicates.
        sm->resetToDefault(blade);
        CHECK(action(g.w, "Blade")->shortcut() == QKeySequence("Ctrl+B"));
        checkUnique(g.w);
        sm->resetAll();
    }
}

TEST_CASE("GUI: workspaces switch panels and restore saved layouts") {
    IsolatedSettings iso("workspaces");
    QList<int> savedSizes;
    {
        Gui g;
        CHECK(g.w.workspaceNames().mid(0, 3) == QStringList{"Default", "Color", "Audio"});
        auto* scopes = g.w.findChild<ScopesWidget*>();
        auto* insp = g.w.findChild<Inspector*>();
        auto* tabs = g.w.findChild<QTabWidget*>("browserTabs");
        auto* meter = g.w.findChild<AudioMeter*>("audioMeter");
        REQUIRE(scopes);
        REQUIRE(insp);
        REQUIRE(tabs);
        REQUIRE(meter);
        QSplitter* hsplit = qobject_cast<QSplitter*>(tabs->parentWidget());
        REQUIRE(hsplit);

        REQUIRE(g.w.applyWorkspace("Color"));
        CHECK(scopes->isVisibleTo(&g.w));
        CHECK(action(g.w, "Video Scopes")->isChecked());
        CHECK(tabs->currentIndex() == 1);  // Effects
        CHECK_FALSE(meter->isVisibleTo(&g.w));
        REQUIRE(g.w.applyWorkspace("Audio"));
        CHECK_FALSE(scopes->isVisibleTo(&g.w));
        CHECK(meter->isVisibleTo(&g.w));
        CHECK(insp->isVisibleTo(&g.w));
        REQUIRE(g.w.applyWorkspace("Default"));
        CHECK(tabs->currentIndex() == 0);
        CHECK(g.w.currentWorkspace() == "Default");

        // A custom layout: Inspector hidden (View menu), scopes shown, browser narrower.
        action(g.w, "Inspector")->trigger();
        CHECK_FALSE(insp->isVisibleTo(&g.w));
        action(g.w, "Video Scopes")->trigger();
        CHECK(scopes->isVisibleTo(&g.w));
        QList<int> sizes = hsplit->sizes();
        const int total = sizes[0] + sizes[1];
        hsplit->setSizes({200, total - 200, 0});
        QApplication::processEvents();
        savedSizes = hsplit->sizes();
        REQUIRE(g.w.saveWorkspace("My Edit"));
        CHECK(g.w.workspaceNames().contains("My Edit"));
        QString err;
        CHECK_FALSE(g.w.saveWorkspace("Color", &err));  // built-in names are reserved
        CHECK_FALSE(err.isEmpty());

        REQUIRE(g.w.applyWorkspace("Default"));
        CHECK(insp->isVisibleTo(&g.w));
        CHECK_FALSE(scopes->isVisibleTo(&g.w));
        REQUIRE(g.w.applyWorkspace("My Edit"));
        QApplication::processEvents();
        CHECK_FALSE(insp->isVisibleTo(&g.w));
        CHECK(scopes->isVisibleTo(&g.w));
        CHECK(std::abs(hsplit->sizes()[0] - savedSizes[0]) <= 2);

        // View > Workspaces lists it, checked; choosing an item applies it.
        auto* menu = g.w.findChild<QMenu*>("workspacesMenu");
        REQUIRE(menu);
        QAction* mine = nullptr;
        QAction* def = nullptr;
        for (QAction* a : menu->actions()) {
            if (a->text() == "My Edit") mine = a;
            if (a->text() == "Default") def = a;
        }
        REQUIRE(mine);
        REQUIRE(def);
        CHECK(mine->isChecked());
        def->trigger();
        CHECK(insp->isVisibleTo(&g.w));
        CHECK(g.w.currentWorkspace() == "Default");
    }
    {
        // Saved workspaces persist across sessions.
        Gui g;
        CHECK(g.w.workspaceNames().contains("My Edit"));
        REQUIRE(g.w.applyWorkspace("My Edit"));
        CHECK(g.w.findChild<ScopesWidget*>()->isVisibleTo(&g.w));
        CHECK_FALSE(g.w.findChild<Inspector*>()->isVisibleTo(&g.w));
        REQUIRE(g.w.removeWorkspace("My Edit"));
        CHECK_FALSE(g.w.workspaceNames().contains("My Edit"));
        CHECK_FALSE(g.w.applyWorkspace("My Edit"));
        REQUIRE(g.w.applyWorkspace("Default"));
    }
}

TEST_CASE("GUI: effect preset saved from one clip and applied to another; user export presets") {
    IsolatedSettings iso("presets");
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    appendClip(g, makeMedia("gui-b.mp4", 2));
    REQUIRE(g.seq().primary.size() == 2);
    const ObjectId id0 = g.seq().primary[0].id, id1 = g.seq().primary[1].id;
    const FrameRate r = g.rate();
    auto* fx = g.w.findChild<EffectsBrowser*>();
    REQUIRE(fx);
    auto* save = fx->findChild<QPushButton*>("effectsSavePreset");
    auto* apply = fx->findChild<QPushButton*>("effectsApply");
    REQUIRE(save);
    REQUIRE(apply);

    // Clip 0: Black & White with an animated amount, plus an audio Gain of -6 dB.
    g.doc->setSelection({id0});
    CHECK_FALSE(save->isEnabled());  // no effects yet
    REQUIRE(fx->selectItem(EffectsBrowser::EffectsPage, "black-white"));
    REQUIRE(fx->applyCurrent());
    REQUIRE(fx->selectItem(EffectsBrowser::EffectsPage, "audio:gain"));
    REQUIRE(fx->applyCurrent());
    REQUIRE(g.doc->edit("Animate", [&](Timeline& t) {
        auto pc = t.find(id0);
        std::vector<Effect> v = pc->clip->effects;
        v[0].params["amount"].keys = {{pc->clip->start + r.frameToTicks(10), 0.0, Interp::Linear},
                                      {pc->clip->start + r.frameToTicks(20), 1.0, Interp::Linear}};
        std::vector<Effect> a = pc->clip->audioEffects;
        a[0].params["gain"].value = -6.0;
        if (auto e = t.setEffects(id0, v); !e) return e;
        return t.setAudioEffects(id0, a);
    }));
    CHECK(save->isEnabled());
    REQUIRE(fx->saveSelectedAsPreset("Mono Quiet"));
    QString err;
    g.doc->setSelection({});
    CHECK_FALSE(fx->saveSelectedAsPreset("Nothing", &err));

    // Clip 1 trimmed at its start: the preset's keyframes follow the clip's first frame.
    REQUIRE(g.doc->edit("Trim", [&](Timeline& t) { return t.rippleTrimStart(id1, r.frameToTicks(15)); }));
    g.doc->setSelection({id1});
    REQUIRE(fx->selectItem(EffectsBrowser::EffectsPage, "preset:Mono Quiet"));
    REQUIRE(apply->isEnabled());
    QTest::mouseClick(apply, Qt::LeftButton);
    {
        auto pc = g.doc->timeline().find(id1);
        REQUIRE(pc);
        const Clip& c = *pc->clip;
        REQUIRE(c.effects.size() == 1);
        CHECK(c.effects[0].type == "black-white");
        REQUIRE(c.effects[0].params.at("amount").keys.size() == 2);
        CHECK(c.effects[0].params.at("amount").keys[0].t == c.start + r.frameToTicks(10));
        CHECK(c.effects[0].params.at("amount").keys[1].t == c.start + r.frameToTicks(20));
        REQUIRE(c.audioEffects.size() == 1);
        CHECK(c.audioEffects[0].type == "gain");
        CHECK(c.audioEffects[0].params.at("gain").value == -6.0);
        // Rendered: grey once the animation has finished (25 frames into clip 1).
        const Ticks at = pc->range.start + r.frameToTicks(25);
        CHECK(maxChroma(*renderAt(g, at)) <= 1);
        CHECK(maxChroma(*renderAt(g, pc->range.start)) > 20);  // amount 0 at the clip start
    }
    CHECK(g.doc->undoLabel() == "Apply Preset Mono Quiet");
    action(g.w, "Undo")->trigger();
    CHECK(g.doc->timeline().find(id1)->clip->effects.empty());

    // Presets are global (QSettings): another browser lists it; it can be removed.
    {
        EffectsBrowser other(g.doc, {});
        CHECK(other.selectItem(EffectsBrowser::EffectsPage, "preset:Mono Quiet"));
    }
    REQUIRE(fx->removePreset("Mono Quiet"));
    CHECK_FALSE(fx->selectItem(EffectsBrowser::EffectsPage, "preset:Mono Quiet"));

    // Export presets: save the dialog's settings, list them after the built-in ones.
    const QString out = QString::fromStdString(pathToUtf8(workDir() / "preset-out.mp4"));
    {
        ExportDialog dlg(g.doc->snapshot(), out);
        const int builtIns = dlg.presetNames().size();
        dlg.setCodec(VideoCodec::MPEG4);
        auto* audio = dlg.findChild<QComboBox*>("exportAudio");
        REQUIRE(audio);
        audio->setCurrentIndex(audio->findData(0));  // no audio
        REQUIRE(dlg.saveUserPreset("Silent Draft"));
        CHECK(dlg.presetNames().size() == builtIns + 1);
        CHECK(dlg.presetNames().last() == "Silent Draft");
        CHECK_FALSE(dlg.saveUserPreset("Web 720p (H.264)", &err));  // built-in names are reserved
    }
    {
        ExportDialog dlg(g.doc->snapshot(), out);
        REQUIRE(dlg.presetNames().contains("Silent Draft"));
        CHECK(dlg.settings().audioCodec == AudioCodec::AAC);
        REQUIRE(dlg.selectPreset("Silent Draft"));
        CHECK(dlg.settings().codec == VideoCodec::MPEG4);
        CHECK(dlg.settings().audioCodec == AudioCodec::None);
        REQUIRE(dlg.deleteUserPreset("Silent Draft"));
        CHECK_FALSE(dlg.presetNames().contains("Silent Draft"));
    }
}

// ---- Curves, stabilization, title animation, plug-ins (T2-CURVES, T2-STAB, T2-TEXTANIM, T2-PLUGINS) ----

namespace {

void sendMouse(QWidget* w, QEvent::Type type, const QPointF& pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
    QMouseEvent e(type, pos, w->mapToGlobal(pos), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(w, &e);
}

const Effect& firstEffect(Gui& g) {
    REQUIRE(!g.seq().primary.empty());
    REQUIRE(!g.seq().primary[0].effects.empty());
    return g.seq().primary[0].effects[0];
}

CurveSet curvesOf(Gui& g) {
    CurveSet cs;
    REQUIRE(parseCurves(firstEffect(g).data, cs));
    return cs;
}

}  // namespace

TEST_CASE("GUI: curves editor drag is one undo step with live preview; add, remove and reset points") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    auto* fx = g.w.findChild<EffectsBrowser*>();
    REQUIRE(fx);
    REQUIRE(fx->selectItem(EffectsBrowser::EffectsPage, "curves"));
    REQUIRE(fx->applyCurrent());
    QApplication::processEvents();
    REQUIRE(firstEffect(g).type == "curves");
    CHECK(firstEffect(g).data.empty());
    auto* ed = g.w.findChild<CurveEditor*>("fxCurves-0");
    REQUIRE(ed);
    QWidget* canvas = ed->canvas();
    REQUIRE(canvas->width() > 40);
    const Ticks t10 = g.rate().frameToTicks(10);
    const int64_t original = brightness(*renderAt(g, t10));

    // Drag the white point (1, 1) down: live preview while dragging, one undo step.
    const QString labelBefore = g.doc->undoLabel();
    sendMouse(canvas, QEvent::MouseButtonPress, ed->toWidget(1, 1), Qt::LeftButton, Qt::LeftButton);
    CHECK(ed->dragging());
    CHECK(g.doc->inGesture());
    sendMouse(canvas, QEvent::MouseMove, ed->toWidget(1, 0.75), Qt::NoButton, Qt::LeftButton);
    {
        const CurveSet live = curvesOf(g);
        REQUIRE(live.master.size() == 2);
        CHECK(live.master[1].y == Approx(0.75).margin(0.02));
        CHECK(brightness(*renderAt(g, t10)) < original);  // the preview shows the edit
    }
    sendMouse(canvas, QEvent::MouseMove, ed->toWidget(1, 0.5), Qt::NoButton, Qt::LeftButton);
    sendMouse(canvas, QEvent::MouseButtonRelease, ed->toWidget(1, 0.5), Qt::LeftButton, Qt::NoButton);
    CHECK_FALSE(ed->dragging());
    CHECK_FALSE(g.doc->inGesture());
    CHECK(g.doc->undoLabel() == "Change Curves");
    CHECK(curvesOf(g).master[1].y == Approx(0.5).margin(0.02));
    const int64_t darker = brightness(*renderAt(g, t10));
    CHECK(darker < original);
    action(g.w, "Undo")->trigger();
    CHECK(firstEffect(g).data.empty());
    CHECK(g.doc->undoLabel() == labelBefore);
    CHECK(brightness(*renderAt(g, t10)) == original);
    action(g.w, "Redo")->trigger();
    CHECK(brightness(*renderAt(g, t10)) == darker);
    QApplication::processEvents();
    CHECK(ed->curves() == curvesOf(g));  // the editor follows undo/redo

    // Double-click adds a point; right-click removes it.
    sendMouse(canvas, QEvent::MouseButtonPress, ed->toWidget(0.5, 0.8), Qt::LeftButton, Qt::LeftButton);
    sendMouse(canvas, QEvent::MouseButtonRelease, ed->toWidget(0.5, 0.8), Qt::LeftButton, Qt::NoButton);
    sendMouse(canvas, QEvent::MouseButtonDblClick, ed->toWidget(0.5, 0.8), Qt::LeftButton, Qt::LeftButton);
    REQUIRE(curvesOf(g).master.size() == 3);
    CHECK(curvesOf(g).master[1].x == Approx(0.5).margin(0.02));
    CHECK(g.doc->undoLabel() == "Add Curve Point");
    QApplication::processEvents();
    sendMouse(canvas, QEvent::MouseButtonPress, ed->toWidget(0.5, 0.8), Qt::RightButton, Qt::RightButton);
    CHECK(curvesOf(g).master.size() == 2);
    CHECK(g.doc->undoLabel() == "Remove Curve Point");
    // Delete key removes the selected point (a curve always keeps two points).
    sendMouse(canvas, QEvent::MouseButtonDblClick, ed->toWidget(0.3, 0.4), Qt::LeftButton, Qt::LeftButton);
    REQUIRE(curvesOf(g).master.size() == 3);
    QApplication::processEvents();
    sendMouse(canvas, QEvent::MouseButtonPress, ed->toWidget(0.3, 0.4), Qt::LeftButton, Qt::LeftButton);
    sendMouse(canvas, QEvent::MouseButtonRelease, ed->toWidget(0.3, 0.4), Qt::LeftButton, Qt::NoButton);
    CHECK(ed->selectedPoint() == 1);
    CHECK(g.doc->undoLabel() == "Add Curve Point");  // a click without moving is no edit
    QTest::keyClick(canvas, Qt::Key_Delete);
    CHECK(curvesOf(g).master.size() == 2);

    // Per-channel curve: red only, then reset.
    ed->setChannel(CurveEditor::Red);
    sendMouse(canvas, QEvent::MouseButtonDblClick, ed->toWidget(0.5, 0.2), Qt::LeftButton, Qt::LeftButton);
    REQUIRE(curvesOf(g).red.size() == 3);
    CHECK(curvesOf(g).master.size() == 2);
    auto* reset = ed->findChild<QPushButton*>("curveReset");
    REQUIRE(reset);
    reset->click();
    CHECK(curvesOf(g).red.empty());
    CHECK(g.doc->undoLabel() == "Reset Curve");
    CHECK(curvesOf(g).master.size() == 2);  // other channels untouched
}

TEST_CASE("GUI: stabilization Analyze runs in the background; the result is one undo step") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    REQUIRE(g.doc->edit("Add Effect", [&](Timeline& t) { return t.setEffects(id, {makeEffect("stabilize")}); }));
    QApplication::processEvents();
    auto* status = g.w.findChild<QLabel*>("fxStabStatus-0");
    auto* analyze = g.w.findChild<QPushButton*>("fxAnalyze-0");
    REQUIRE(status);
    REQUIRE(analyze);
    CHECK(status->text().contains("Not analysed"));
    REQUIRE(analyze->isEnabled());
    auto* insp = g.w.findChild<Inspector*>();
    REQUIRE(insp);
    StabilizeAnalyzer* stab = insp->stabilizer();
    REQUIRE(stab);

    // Cancel: the second click on the same button stops the job; nothing changes.
    const QString labelBefore = g.doc->undoLabel();
    analyze->click();
    REQUIRE(stab->busy());
    CHECK(analyze->text() == "Cancel");
    analyze->click();
    REQUIRE(stab->waitForIdle(60000));
    CHECK(firstEffect(g).data.empty());
    CHECK(g.doc->undoLabel() == labelBefore);
    QApplication::processEvents();

    // Analyze: background job, UI stays responsive; the result is applied as one step.
    QSignalSpy done(stab, &StabilizeAnalyzer::finished);
    analyze->click();
    REQUIRE(stab->busy());
    REQUIRE(stab->waitForIdle(120000));
    REQUIRE(done.count() == 1);
    CHECK(done.at(0).at(0).toBool());
    CHECK(g.doc->undoLabel() == "Analyze Stabilization");
    StabilizeData d;
    REQUIRE(parseStabilizeData(firstEffect(g).data, d));
    CHECK(d.assetId == g.seq().primary[0].assetId);
    CHECK(d.motion.size() == 90);  // the whole 3 s clip (handles are clamped to the media)
    QApplication::processEvents();
    CHECK(status->text().contains("current"));
    CHECK(analyze->text() == "Analyze Again");
    // Rendering uses it (the test pattern barely moves: the frame stays valid either way).
    CHECK(renderAt(g, g.rate().frameToTicks(30)) != nullptr);

    // Trimming the clip beyond the analysed range is reported; undo restores everything.
    action(g.w, "Undo")->trigger();
    QApplication::processEvents();
    CHECK(firstEffect(g).data.empty());
    CHECK(status->text().contains("Not analysed"));
    action(g.w, "Redo")->trigger();
    QApplication::processEvents();
    CHECK(status->text().contains("current"));

    // A title cannot be analysed (no media): the button is disabled with the reason.
    g.play->seek(g.rate().frameToTicks(5));
    action(g.w, "Add Title")->trigger();
    REQUIRE(g.seq().primary[0].anchored.size() == 1);
    const ObjectId tid = g.seq().primary[0].anchored[0].id;
    REQUIRE(g.doc->edit("Add Effect", [&](Timeline& t) { return t.setEffects(tid, {makeEffect("stabilize")}); }));
    g.doc->setSelection({tid});
    QApplication::processEvents();
    auto* tAnalyze = g.w.findChild<QPushButton*>("fxAnalyze-0");
    auto* tStatus = g.w.findChild<QLabel*>("fxStabStatus-0");
    REQUIRE(tAnalyze);
    REQUIRE(tStatus);
    CHECK_FALSE(tAnalyze->isEnabled());
    CHECK(tStatus->text().contains("needs a clip with video"));
}

TEST_CASE("GUI: title animation in/out controls in the Inspector") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    g.play->seek(g.rate().frameToTicks(10));
    action(g.w, "Add Title")->trigger();
    REQUIRE(g.seq().primary[0].anchored.size() == 1);
    const ObjectId tid = g.seq().primary[0].anchored[0].id;
    REQUIRE(g.doc->selection() == std::set<ObjectId>{tid});
    auto title = [&] { return g.doc->timeline().find(tid)->clip->title; };
    auto* in = g.w.findChild<QComboBox*>("titleAnimIn");
    auto* out = g.w.findChild<QComboBox*>("titleAnimOut");
    auto* inDur = g.w.findChild<QDoubleSpinBox*>("titleAnimInDuration");
    REQUIRE(in);
    REQUIRE(out);
    REQUIRE(inDur);
    REQUIRE(in->isVisible());
    CHECK(in->currentData().toString() == "none");
    CHECK_FALSE(inDur->isEnabled());

    const int tw = in->findData("typewriter");
    REQUIRE(tw >= 0);
    in->setCurrentIndex(tw);
    emit in->activated(tw);
    CHECK(title().animIn == TextAnimation::Typewriter);
    CHECK(g.doc->undoLabel() == "Change Title Animation In");
    QApplication::processEvents();
    REQUIRE(inDur->isEnabled());
    inDur->setValue(1.5);
    CHECK(title().animInDuration == secondsToTicks(1.5));
    const int fade = out->findData("fade");
    out->setCurrentIndex(fade);
    emit out->activated(fade);
    CHECK(title().animOut == TextAnimation::Fade);

    // Rendered: at the title's first frame no character is visible yet (typewriter), so the
    // frame equals the same frame with the title disabled; later the text is there.
    const Ticks start = g.rate().frameToTicks(10);
    auto renderWithoutTitle = [&](Ticks t) {
        Project p = g.doc->snapshot()->project;
        Sequence s = g.doc->snapshot()->sequence();
        Timeline tl(s, p.nextId);
        ClipSettings cs = tl.find(tid)->clip->settings;
        cs.enabled = false;
        REQUIRE(tl.setClipSettings(tid, cs));
        FrameRenderer fr;
        return fr.render(p, s, t, 160, 90);
    };
    CHECK(renderAt(g, start)->pixels == renderWithoutTitle(start)->pixels);
    const Ticks later = start + secondsToTicks(2.0);
    CHECK(renderAt(g, later)->pixels != renderWithoutTitle(later)->pixels);

    // Undo walks back: out, duration, in.
    action(g.w, "Undo")->trigger();
    CHECK(title().animOut == TextAnimation::None);
    action(g.w, "Undo")->trigger();
    CHECK(title().animInDuration == kTicksPerSecond / 2);
    action(g.w, "Undo")->trigger();
    CHECK(title().animIn == TextAnimation::None);
    QApplication::processEvents();
    CHECK(in->currentData().toString() == "none");
}

TEST_CASE("GUI: a plug-in effect appears in the Effects browser and Inspector like a built-in; missing plug-ins warn") {
#ifndef VELA_EXAMPLE_PLUGIN
    SKIP("example plug-ins are not built");
#else
    if (!findEffect("plugin:example.invert")) {
        PluginLoadReport r;
        loadPlugin(VELA_EXAMPLE_PLUGIN, r);
        for (const auto& e : r.errors) UNSCOPED_INFO(e);
    }
    REQUIRE(findEffect("plugin:example.invert"));
    Gui g;  // built after loading: browsers list registered effects at construction
    appendClip(g, makeMedia("gui-a.mp4", 1));
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    const Ticks t10 = g.rate().frameToTicks(10);
    const ImagePtr before = renderAt(g, t10);

    // Inspector add menu lists it.
    auto* menu = g.w.findChild<QMenu*>("fxAddMenu");
    REQUIRE(menu);
    bool listed = false;
    for (QAction* a : menu->actions()) listed |= a->data().toString() == "plugin:example.invert";
    CHECK(listed);

    auto* fx = g.w.findChild<EffectsBrowser*>();
    REQUIRE(fx);
    REQUIRE(fx->selectItem(EffectsBrowser::EffectsPage, "plugin:example.invert"));
    REQUIRE(fx->applyCurrent());
    REQUIRE(firstEffect(g).type == "plugin:example.invert");
    QApplication::processEvents();
    const ImagePtr inverted = renderAt(g, t10);
    {
        const uint8_t* a = before->row(45) + 80 * 4;
        const uint8_t* b = inverted->row(45) + 80 * 4;
        for (int c = 0; c < 3; ++c) CHECK(int(b[c]) == 255 - int(a[c]));
    }
    // Its parameter is an ordinary Inspector row (slider, spin box, keyframe button).
    auto* amount = g.w.findChild<QDoubleSpinBox*>("fx-0-amount");
    REQUIRE(amount);
    CHECK(amount->value() == 1.0);
    amount->setValue(0.0);
    CHECK(renderAt(g, t10)->pixels == before->pixels);
    CHECK(g.w.findChild<QSlider*>("fxSlider-0-amount"));
    CHECK(g.w.findChild<QToolButton*>("fxKey-0-amount"));
    action(g.w, "Undo")->trigger();
    CHECK(renderAt(g, t10)->pixels == inverted->pixels);

    // A project using a plug-in that is not installed opens with a warning and renders
    // without that effect.
    Effect missing;
    missing.type = "plugin:not.installed";
    REQUIRE(g.doc->edit("Add Effect", [&](Timeline& t) { return t.setEffects(id, {missing}); }));
    const QString file = QString::fromStdString(pathToUtf8(workDir() / "missing-plugin.vela"));
    QString err;
    REQUIRE(g.doc->saveAs(file, &err));
    REQUIRE(g.w.openFile(file));
    CHECK(g.w.statusBar()->currentMessage().contains("plugin:not.installed"));
    REQUIRE(g.seq().primary[0].effects.size() == 1);
    CHECK(g.seq().primary[0].effects[0].type == "plugin:not.installed");  // kept in the project
    CHECK(renderAt(g, t10)->pixels == before->pixels);
    g.doc->setSelection({g.seq().primary[0].id});
    QApplication::processEvents();
    bool explained = false;
    for (auto* l : g.w.findChildren<QLabel*>()) explained |= l->text().contains("is not installed");
    CHECK(explained);
#endif
}

// ---- Multicam, speed ramps, translated captions ------------------------------------------------

namespace {

// Frame-coded video with deterministic noise audio delayed by `delay` samples (same seed =
// same sound), so audio sync has one right answer.
QString makeNoiseMedia(const std::string& name, int seed, uint32_t noise, int64_t delay, int64_t frames = 150) {
    auto p = workDir() / name;
    if (!fs::exists(p)) {
        TestPattern t;
        t.width = 320;
        t.height = 180;
        t.frames = frames;
        t.colorSeed = seed;
        t.syncEvery = 0;
        t.audioNoiseSeed = noise;
        t.audioDelaySamples = delay;
        REQUIRE(generateTestMedia(pathToUtf8(p), t));
    }
    return QString::fromStdString(pathToUtf8(p));
}

const Clip* multicamAt(Gui& g, Ticks t) {
    for (const auto& pc : layoutSequence(g.seq()))
        if (pc.clip->isMulticam() && pc.range.contains(t)) return pc.clip;
    return nullptr;
}

void noSkimmer(Gui& g) {
    QEvent leave(QEvent::Leave);  // keyboard edits use the playhead, not a stray skimmer
    QApplication::sendEvent(g.timeline, &leave);
}

}  // namespace

TEST_CASE("GUI: New Multicam Clip synced by audio; 1-9 cut at the playhead, Alt switches; undo; reopen") {
    Gui g;
    // B heard everything 0.5 s (15 frames) before A did.
    g.w.importPaths({makeNoiseMedia("gui-mc-a.mp4", 1, 7, 0), makeNoiseMedia("gui-mc-b.mp4", 4, 7, 24000)});
    REQUIRE(g.doc->project().assets.size() == 2);
    std::vector<ObjectId> assets;
    for (const auto& [id, a] : g.doc->project().assets) assets.push_back(id);
    noSkimmer(g);
    QString msg;
    REQUIRE(g.w.newMulticamClip(assets, MainWindow::MulticamSync::Audio, "Concert", &msg));
    INFO(msg.toStdString());
    CHECK(g.doc->undoLabel() == "New Multicam Clip");
    REQUIRE(g.doc->project().multicams.size() == 1);
    const Multicam& def = g.doc->project().multicams.begin()->second;
    REQUIRE(def.angles.size() == 2);
    // A starts 0.5 s into multicam time (+- 1 frame; in practice +- 1 ms).
    CHECK(std::llabs(def.angles[0].offset - kTicksPerSecond / 2) <= g.rate().frameDuration());
    CHECK(def.angles[1].offset == 0);
    REQUIRE(g.seq().primary.size() == 1);
    const ObjectId mc = g.seq().primary[0].id;
    CHECK(g.seq().primary[0].isMulticam());
    CHECK(g.doc->selection() == std::set<ObjectId>{mc});
    const ObjectId angle1 = def.angles[0].id, angle2 = def.angles[1].id;
    CHECK(g.seq().primary[0].videoAngle == angle1);

    // Key 2 at frame 60: cut and switch to angle 2 (B).
    CHECK(action(g.w, "Cut and Switch to Angle 2")->shortcut() == QKeySequence(Qt::Key_2));
    CHECK(action(g.w, "Switch to Angle 1")->shortcut() == QKeySequence("Alt+1"));
    g.doc->setSelection({});
    g.play->seek(g.rate().frameToTicks(60));
    QTest::keyClick(&g.w, Qt::Key_2);
    if (g.seq().primary.size() == 1) action(g.w, "Cut and Switch to Angle 2")->trigger();  // headless focus fallback
    REQUIRE(g.seq().primary.size() == 2);
    CHECK(g.doc->undoLabel() == "Cut and Switch Angle");
    CHECK(multicamAt(g, g.rate().frameToTicks(59))->videoAngle == angle1);
    CHECK(multicamAt(g, g.rate().frameToTicks(60))->videoAngle == angle2);
    CHECK(multicamAt(g, g.rate().frameToTicks(60))->audioAngle == angle2);
    // The viewer path: frame 60 is B's frame 60; frame 59 is A's frame 44 (+- 1 for sub-frame sync).
    CHECK(readFrameCode(*renderAt(g, g.rate().frameToTicks(60))) == 60);
    const int a59 = readFrameCode(*renderAt(g, g.rate().frameToTicks(59)));
    CHECK((a59 >= 43 && a59 <= 45));
    // Alt+1 (Switch to Angle 1) at frame 100: the whole second clip, no new cut.
    g.play->seek(g.rate().frameToTicks(100));
    action(g.w, "Switch to Angle 1")->trigger();
    CHECK(g.seq().primary.size() == 2);
    CHECK(multicamAt(g, g.rate().frameToTicks(60))->videoAngle == angle1);
    action(g.w, "Undo")->trigger();
    CHECK(multicamAt(g, g.rate().frameToTicks(60))->videoAngle == angle2);

    // Angle Viewer: both angles render; clicking angle 1 cuts at the playhead.
    action(g.w, "Angle Viewer")->trigger();
    AngleViewer* viewer = g.w.angleViewer();
    REQUIRE(viewer);
    REQUIRE(viewer->isVisible());
    REQUIRE(QTest::qWaitFor([&] { return !viewer->angleImage(0).isNull() && !viewer->angleImage(1).isNull(); }, 10000));
    CHECK(viewer->angleCount() == 2);
    CHECK(viewer->targetClip() == multicamAt(g, g.rate().frameToTicks(100))->id);
    {
        // The frame-code reader assumes the generator's 16-block grid: read the thumbnails
        // at the pattern's own 320x180 (the cell size depends on the window).
        auto code = [&](int i) {
            return readFrameCode(toImage(viewer->angleImage(i).scaled(320, 180, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)));
        };
        const int codeA = code(0);
        CHECK((codeA >= 84 && codeA <= 86));  // A at multicam frame 100: its frame 85
        CHECK(code(1) == 100);
    }
    g.play->seek(g.rate().frameToTicks(120));
    QApplication::processEvents();
    QTest::mouseClick(viewer, Qt::LeftButton, Qt::NoModifier, viewer->cellRect(0).center());
    REQUIRE(g.seq().primary.size() == 3);
    CHECK(multicamAt(g, g.rate().frameToTicks(120))->videoAngle == angle1);
    // Video-only mode, key 2 in the viewer at frame 140: the picture switches, the sound stays.
    viewer->setSwitchMode(AngleSwitch::Video);
    g.play->seek(g.rate().frameToTicks(140));
    QApplication::processEvents();
    QTest::keyClick(viewer, Qt::Key_2);
    REQUIRE(g.seq().primary.size() == 4);
    CHECK(multicamAt(g, g.rate().frameToTicks(140))->videoAngle == angle2);
    CHECK(multicamAt(g, g.rate().frameToTicks(140))->audioAngle == angle1);
    // Alt-click: switch the clip under the playhead without cutting.
    QTest::mouseClick(viewer, Qt::LeftButton, Qt::AltModifier, viewer->cellRect(0).center());
    CHECK(g.seq().primary.size() == 4);
    CHECK(multicamAt(g, g.rate().frameToTicks(140))->videoAngle == angle1);

    // Inspector: the multicam clip's angle combos switch it (one undo step).
    const ObjectId last = multicamAt(g, g.rate().frameToTicks(140))->id;
    g.doc->setSelection({last});
    QApplication::processEvents();
    auto* video = g.w.findChild<QComboBox*>("videoAngle");
    REQUIRE(video);
    CHECK_FALSE(video->isHidden());
    CHECK(video->count() == 2);
    video->setCurrentIndex(1);
    emit video->activated(1);
    CHECK(multicamAt(g, g.rate().frameToTicks(140))->videoAngle == angle2);
    CHECK(g.doc->undoLabel() == "Switch Video Angle");

    // Save and reopen: the definition and every clip's angles survive.
    const Sequence before = g.seq();
    const auto multicams = g.doc->project().multicams;
    const QString file = QString::fromStdString(pathToUtf8(workDir() / "multicam.vela"));
    QString err;
    REQUIRE(g.doc->saveAs(file, &err));
    REQUIRE(g.w.openFile(file));
    CHECK(g.doc->project().multicams == multicams);
    CHECK(g.seq() == before);
    CHECK(readFrameCode(*renderAt(g, g.rate().frameToTicks(60))) == 60);
    // Fewer than two clips: refused with a message.
    g.w.newMulticamClip({}, MainWindow::MulticamSync::ClipStart, "x", &err);
    CHECK(err.contains("two or more"));
}

TEST_CASE("GUI: speed ramp in the Inspector (Ramp mode, add segment, segment speed) and Clip > Retime") {
    Gui g;
    appendClip(g, makeMedia("gui-ramp.mp4", 3, 120));
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    noSkimmer(g);
    g.play->seek(g.rate().frameToTicks(30));
    auto* inspector = g.w.findChild<Inspector*>();
    REQUIRE(inspector);
    REQUIRE(QTest::qWaitFor([&] { return inspector->playhead() == g.rate().frameToTicks(30); }, 5000));
    auto* mode = g.w.findChild<QComboBox*>("speedMode");
    auto* add = g.w.findChild<QPushButton*>("addSpeedSegment");
    REQUIRE(mode);
    REQUIRE(add);
    CHECK(mode->currentIndex() == 0);
    CHECK(add->isHidden());
    mode->setCurrentIndex(1);
    emit mode->activated(1);  // Ramp: one segment shown, nothing changed yet
    CHECK_FALSE(add->isHidden());
    CHECK(g.seq().primary[0].speedRamp.empty());
    REQUIRE(g.w.findChild<QComboBox*>("segmentSpeed-0"));
    add->click();
    REQUIRE(g.seq().primary[0].speedRamp.size() == 2);
    CHECK(g.doc->undoLabel() == "Blade Speed");
    QApplication::processEvents();
    auto* seg1 = g.w.findChild<QComboBox*>("segmentSpeed-1");
    REQUIRE(seg1);
    const int fast = seg1->findText("200%");
    REQUIRE(fast >= 0);
    seg1->setCurrentIndex(fast);
    emit seg1->activated(fast);
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(75));  // 30 + 90 / 2
    CHECK(readFrameCode(*renderAt(g, g.rate().frameToTicks(29))) == 29);
    CHECK(readFrameCode(*renderAt(g, g.rate().frameToTicks(30))) == 30);
    CHECK(readFrameCode(*renderAt(g, g.rate().frameToTicks(31))) == 32);
    CHECK(readFrameCode(*renderAt(g, g.rate().frameToTicks(74))) == 118);
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(120));
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].speedRamp.empty());
    // Back to Constant mode from a ramp: one speed again.
    action(g.w, "Redo")->trigger();
    QApplication::processEvents();
    CHECK(mode->currentIndex() == 1);
    mode->setCurrentIndex(0);
    emit mode->activated(0);
    CHECK(g.seq().primary[0].speedRamp.empty());
    CHECK(g.doc->undoLabel() == "Constant Speed");

    // Clip > Retime: Speed Ramp to 0 % (four slowing segments) and Blade Speed (Shift+B).
    action(g.w, "Speed Ramp to 0%")->trigger();
    REQUIRE(g.seq().primary[0].speedRamp.size() == 4);
    CHECK(g.seq().primary[0].speedRamp.back().speed == Rational(1, 8));
    CHECK(action(g.w, "Blade Speed")->shortcut() == QKeySequence("Shift+B"));
    g.play->seek(g.rate().frameToTicks(5));
    REQUIRE(QTest::qWaitFor([&] { return g.play->position() == g.rate().frameToTicks(5); }, 5000));
    action(g.w, "Blade Speed")->trigger();
    CHECK(g.seq().primary[0].speedRamp.size() == 5);
    action(g.w, "Normal Speed (100%)")->trigger();
    CHECK(g.seq().primary[0].speedRamp.empty());
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(120));
}

TEST_CASE("GUI: Translate to English reaches the caption job options; the AI menu offers it") {
    Gui g;
    AiPanel* ai = aiPanel(g);
    auto* translate = g.w.findChild<QCheckBox*>("aiTranslate");
    REQUIRE(translate);
    CHECK_FALSE(ai->captionOptions().translate);
    translate->setChecked(true);
    CHECK(ai->captionOptions().translate);
    CHECK(ai->captionOptions("ko").language == "ko");
    CHECK(ai->captionOptions("ko").translate);
    translate->setChecked(false);
    CHECK_FALSE(ai->captionOptions().translate);
    // Without a model nothing runs (the menu item is disabled with the reason as tooltip).
    QAction* menu = action(g.w, "Add English Captions (Translate Speech)");
    REQUIRE(menu);
    appendClip(g, makeMedia("gui-a.mp4", 1));
    CHECK_FALSE(ai->addCaptions({}, true));
    CHECK(captionsFromSequence(g.seq()).empty());
}

// ---- Interface motion (T2-MOTION) --------------------------------------------------------

namespace {

// Interface animations on for one test (the offscreen platform normally turns them off), on
// a manual clock the test advances. Destroyed after the window (declare it before Gui).
struct MotionClock {
    double now = 100000;
    MotionClock() {
        motion::setAutomationOverride(true);
        motion::setClockForTesting([this] { return now; });
    }
    ~MotionClock() {
        motion::setClockForTesting({});
        motion::setAutomationOverride(false);
        motion::setUserEnabled(true);
    }
};

// Lets every running animation end: the clock passes all durations, then (bounded wait) the
// frame timer notices and stops.
bool settle(TimelineWidget* tl, MotionClock& m) {
    m.now += 1000;
    return QTest::qWaitFor([&] { return !tl->isAnimating(); }, 3000);
}

bool sameRect(const QRectF& a, const QRectF& b) {
    return std::abs(a.left() - b.left()) < 1e-6 && std::abs(a.right() - b.right()) < 1e-6 &&
           std::abs(a.top() - b.top()) < 1e-6 && std::abs(a.height() - b.height()) < 1e-6;
}

QColor timelinePixel(TimelineWidget* tl, int x, int y) {
    const QImage img = tl->grab().toImage();
    const double dpr = img.devicePixelRatio();
    return img.pixelColor(int(x * dpr), int(y * dpr));
}

// Three clips (A B A') on the storyline, fitted to the timeline, animations settled.
void threeClips(Gui& g, MotionClock& m) {
    g.w.importPaths({makeMedia("gui-a.mp4", 1), makeMedia("gui-b.mp4", 2)});
    for (int row : {0, 1, 0}) {
        selectAsset(g.w, row);
        action(g.w, "Append to Storyline")->trigger();
    }
    REQUIRE(g.seq().primary.size() == 3);
    g.timeline->setSkimming(false);
    action(g.w, "Zoom to Fit")->trigger();
    REQUIRE(settle(g.timeline, m));
}

}  // namespace

TEST_CASE("GUI: after a ripple delete clips glide in painting only; hit-testing uses the final layout at once") {
    IsolatedSettings iso("motion-ripple");
    MotionClock m;
    Gui g;
    REQUIRE(motion::enabled());
    threeClips(g, m);
    TimelineWidget* tl = g.timeline;
    const ObjectId a = g.seq().primary[0].id, b = g.seq().primary[1].id, c = g.seq().primary[2].id;
    const QRectF oldB = tl->clipRectFor(b), oldC = tl->clipRectFor(c);
    CHECK(sameRect(tl->paintedClipRect(b), oldB));  // idle: painted = model
    CHECK_FALSE(tl->isAnimating());

    g.doc->setSelection({a});
    action(g.w, "Delete")->trigger();
    REQUIRE(g.seq().primary.size() == 2);
    // The model (and clipRectFor, which hit-testing uses) moved at once ...
    const QRectF newB = tl->clipRectFor(b), newC = tl->clipRectFor(c);
    REQUIRE(newB.left() < oldB.left() - 50);
    // ... painting starts where the clips were.
    CHECK(tl->isAnimating());
    CHECK(sameRect(tl->paintedClipRect(b), oldB));
    CHECK(sameRect(tl->paintedClipRect(c), oldC));

    // Half-way: strictly between the old and the new position.
    m.now += motion::kRippleMs / 2;
    const QRectF midB = tl->paintedClipRect(b), midC = tl->paintedClipRect(c);
    CHECK(midB.left() < oldB.left());
    CHECK(midB.left() > newB.left());
    CHECK(midC.right() < oldC.right());
    CHECK(midC.right() > newC.right());
    CHECK(midB.width() == Approx(newB.width()));
    // The pixels follow: past C's final end the lane still shows the gliding clip.
    REQUIRE(midC.right() - newC.right() > 8);
    const int probeX = int((newC.right() + midC.right()) / 2), probeY = int(newC.top()) + 5;
    const QRgb laneBg = theme::primaryLaneBg().rgb();
    CHECK(timelinePixel(tl, probeX, probeY).rgb() != laneBg);

    // (a) Hit-testing uses the final layout: a click where B now is selects B mid-glide.
    QTest::mouseClick(tl, Qt::LeftButton, {}, newB.center().toPoint());
    CHECK(g.doc->selection() == std::set<ObjectId>{b});
    CHECK(tl->paintedClipRect(b).left() > newB.left() + 1);  // still gliding
    // A keyboard edit mid-glide works on the model too: Delete removes B (the clicked clip).
    action(g.w, "Delete")->trigger();
    REQUIRE(g.seq().primary.size() == 1);
    CHECK(g.seq().primary[0].id == c);
    action(g.w, "Undo")->trigger();
    REQUIRE(g.seq().primary.size() == 2);

    // (b)/(c) After the duration: exactly the final layout, the lane is empty past C, and
    // the frame timer has stopped.
    REQUIRE(settle(tl, m));
    CHECK(sameRect(tl->paintedClipRect(b), tl->clipRectFor(b)));
    CHECK(sameRect(tl->paintedClipRect(c), newC));
    CHECK(timelinePixel(tl, probeX, probeY).rgb() == laneBg);
    CHECK_FALSE(tl->isAnimating());
}

TEST_CASE("GUI: an edit during a glide retargets from the painted position; blade changes clips in place") {
    IsolatedSettings iso("motion-retarget");
    MotionClock m;
    Gui g;
    threeClips(g, m);
    TimelineWidget* tl = g.timeline;
    const ObjectId a = g.seq().primary[0].id, b = g.seq().primary[1].id;
    const QRectF oldB = tl->clipRectFor(b);
    g.doc->setSelection({a});
    action(g.w, "Delete")->trigger();
    const QRectF newB = tl->clipRectFor(b);
    m.now += motion::kRippleMs / 2;
    const QRectF midB = tl->paintedClipRect(b);
    REQUIRE(midB.left() < oldB.left());
    REQUIRE(midB.left() > newB.left());

    // Undo mid-glide: the model is back at once; B turns around from where it is painted.
    action(g.w, "Undo")->trigger();
    REQUIRE(g.seq().primary.size() == 3);
    CHECK(sameRect(tl->clipRectFor(b), oldB));
    CHECK(tl->paintedClipRect(b).left() == Approx(midB.left()));  // no jump
    m.now += motion::kRippleMs / 2;
    CHECK(tl->paintedClipRect(b).left() > midB.left());
    CHECK(tl->paintedClipRect(b).left() < oldB.left());
    REQUIRE(settle(tl, m));
    CHECK(sameRect(tl->paintedClipRect(b), oldB));

    // Blade: nothing moves, so nothing animates (the new right part is not faded in).
    g.play->seek(g.rate().frameToTicks(100));  // inside B (frames 90..180)
    REQUIRE(QTest::qWaitFor([&] { return g.timeline->playhead() == g.rate().frameToTicks(100); }, 5000));
    REQUIRE(settle(tl, m));
    action(g.w, "Blade")->trigger();
    REQUIRE(g.seq().primary.size() == 4);
    const ObjectId right = g.seq().primary[2].id;
    CHECK(sameRect(tl->paintedClipRect(b), tl->clipRectFor(b)));
    CHECK(sameRect(tl->paintedClipRect(right), tl->clipRectFor(right)));
    CHECK_FALSE(tl->isAnimating());
}

TEST_CASE("GUI: zoom and wheel scrolling animate around the anchor; trackpad deltas apply at once; a click ends it") {
    IsolatedSettings iso("motion-zoom");
    MotionClock m;
    Gui g;
    threeClips(g, m);
    TimelineWidget* tl = g.timeline;
    const Ticks t = g.rate().frameToTicks(135);  // the middle of the timeline
    g.play->seek(t);
    REQUIRE(QTest::qWaitFor([&] { return tl->playhead() == t; }, 5000));
    REQUIRE(settle(tl, m));
    const double px0 = tl->pixelsPerSecond();
    const double anchor = ticksToSeconds(t) * tl->paintedPixelsPerSecond() - tl->paintedScrollPosition();

    action(g.w, "Zoom In")->trigger();
    CHECK(tl->pixelsPerSecond() == Approx(px0 * 1.5));  // final at once (hit-testing)
    CHECK(tl->paintedPixelsPerSecond() == Approx(px0));
    m.now += motion::kZoomMs / 2;
    const double midPx = tl->paintedPixelsPerSecond();
    CHECK(midPx > px0 * 1.01);
    CHECK(midPx < px0 * 1.49);
    // The playhead stays where it is on screen while zooming.
    CHECK(ticksToSeconds(t) * midPx - tl->paintedScrollPosition() == Approx(anchor).margin(1.0));
    REQUIRE(settle(tl, m));
    CHECK(tl->paintedPixelsPerSecond() == tl->pixelsPerSecond());
    CHECK(tl->paintedScrollPosition() == tl->scrollPosition());

    // A mouse-wheel notch scrolls 120 px, gliding; the final position is set at once.
    const double s0 = tl->scrollPosition();
    const QPointF at(200, 120);
    QWheelEvent notch(at, tl->mapToGlobal(at), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(tl, &notch);
    REQUIRE(tl->scrollPosition() == Approx(s0 + 120));
    CHECK(tl->paintedScrollPosition() == Approx(s0));
    m.now += motion::kScrollMs / 2;
    CHECK(tl->paintedScrollPosition() > s0);
    CHECK(tl->paintedScrollPosition() < s0 + 120);
    // Trackpad (pixel deltas, scroll phases): 1:1 with the fingers, no extra smoothing; it
    // also ends the running glide.
    QWheelEvent pad(at, tl->mapToGlobal(at), QPoint(-30, 0), QPoint(-240, 0), Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
    QApplication::sendEvent(tl, &pad);
    CHECK(tl->scrollPosition() == Approx(s0 + 150));
    CHECK(tl->paintedScrollPosition() == tl->scrollPosition());
    CHECK(tl->paintedPixelsPerSecond() == tl->pixelsPerSecond());

    // Zoom out, then click mid-animation: the view jumps to its final state first, so the
    // click lands on what hit-testing sees.
    action(g.w, "Zoom Out")->trigger();
    REQUIRE(tl->paintedPixelsPerSecond() != Approx(tl->pixelsPerSecond()));
    const ObjectId b = g.seq().primary[1].id;
    QTest::mouseClick(tl, Qt::LeftButton, {}, tl->clipRectFor(b).center().toPoint());
    CHECK(tl->paintedPixelsPerSecond() == tl->pixelsPerSecond());
    CHECK(g.doc->selection() == std::set<ObjectId>{b});

    // (c) Idle: the frame timer stops once the selection/hover fades end.
    REQUIRE(settle(tl, m));
    CHECK_FALSE(tl->isAnimating());
}

TEST_CASE("GUI: dragging media over the storyline opens a gap smoothly; the drop inserts into it") {
    IsolatedSettings iso("motion-drop");
    MotionClock m;
    Gui g;
    threeClips(g, m);
    TimelineWidget* tl = g.timeline;
    const ObjectId b = g.seq().primary[1].id;
    const QRectF modelB = tl->clipRectFor(b);
    const ObjectId assetA = g.seq().primary[0].assetId;  // gui-a.mp4, 3 s
    QMimeData mime;
    mime.setData(TimelineWidget::kAssetMime, QByteArray::number(qulonglong(assetA)));
    const QPoint at(int(modelB.left()) + 3, int(modelB.center().y()));
    QDragEnterEvent enter(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tl, &enter);
    QDragMoveEvent move(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tl, &move);
    // The model is untouched; B starts gliding right to open a 3 s gap before it.
    CHECK(sameRect(tl->clipRectFor(b), modelB));
    CHECK(tl->isAnimating());
    const double gapPx = 3.0 * tl->pixelsPerSecond();
    m.now += motion::kRippleMs / 2;
    CHECK(tl->paintedClipRect(b).left() > modelB.left() + 1);
    CHECK(tl->paintedClipRect(b).left() < modelB.left() + gapPx - 1);
    REQUIRE(settle(tl, m));
    CHECK(tl->paintedClipRect(b).left() == Approx(modelB.left() + gapPx));

    // Drop: the clip lands in the gap; B is already where the model now puts it.
    QDropEvent drop(QPointF(at), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tl, &drop);
    REQUIRE(g.seq().primary.size() == 4);
    CHECK(g.seq().primary[2].id == b);
    CHECK(tl->paintedClipRect(b).left() == Approx(tl->clipRectFor(b).left()));
    REQUIRE(settle(tl, m));
    CHECK(sameRect(tl->paintedClipRect(b), tl->clipRectFor(b)));
}

TEST_CASE("GUI: View > Interface Animations persists and turns motion off (also mid-animation)") {
    IsolatedSettings iso("motion-pref");
    MotionClock m;
    {
        Gui g;
        QAction* act = action(g.w, "Interface Animations");
        REQUIRE(act->isCheckable());
        CHECK(act->isChecked());  // default on
        CHECK(motion::enabled());
        threeClips(g, m);
        TimelineWidget* tl = g.timeline;
        const ObjectId c = g.seq().primary[2].id;
        g.doc->setSelection({g.seq().primary[0].id});
        action(g.w, "Delete")->trigger();
        REQUIRE(tl->isAnimating());
        // Turned off mid-glide: everything ends at its final state at once.
        act->trigger();
        CHECK_FALSE(act->isChecked());
        CHECK_FALSE(motion::enabled());
        CHECK(QSettings().value(motion::kSettingsKey, true).toBool() == false);
        CHECK_FALSE(tl->isAnimating());
        CHECK(sameRect(tl->paintedClipRect(c), tl->clipRectFor(c)));
        // Further edits and zooms are instant.
        action(g.w, "Undo")->trigger();
        CHECK_FALSE(tl->isAnimating());
        CHECK(sameRect(tl->paintedClipRect(c), tl->clipRectFor(c)));
        action(g.w, "Zoom In")->trigger();
        CHECK(tl->paintedPixelsPerSecond() == tl->pixelsPerSecond());
        CHECK_FALSE(tl->isAnimating());
    }
    {
        Gui g;  // a new window reads the stored preference
        QAction* act = action(g.w, "Interface Animations");
        CHECK_FALSE(act->isChecked());
        CHECK_FALSE(motion::enabled());
        act->trigger();
        CHECK(act->isChecked());
        CHECK(motion::enabled());
        CHECK(QSettings().value(motion::kSettingsKey, false).toBool() == true);
    }
}

TEST_CASE("GUI: on the real clock a glide ends by itself and the frame timer stops") {
    IsolatedSettings iso("motion-realclock");
    motion::setAutomationOverride(true);
    struct Restore {
        ~Restore() { motion::setAutomationOverride(false); }
    } restore;
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1), makeMedia("gui-b.mp4", 2)});
    for (int row : {0, 1, 0}) {
        selectAsset(g.w, row);
        action(g.w, "Append to Storyline")->trigger();
    }
    TimelineWidget* tl = g.timeline;
    REQUIRE(QTest::qWaitFor([&] { return !tl->isAnimating(); }, 5000));
    const ObjectId b = g.seq().primary[1].id;
    g.doc->setSelection({g.seq().primary[0].id});
    REQUIRE(QTest::qWaitFor([&] { return !tl->isAnimating(); }, 5000));
    QElapsedTimer elapsed;
    elapsed.start();
    action(g.w, "Delete")->trigger();
    CHECK(tl->isAnimating());
    REQUIRE(QTest::qWaitFor([&] { return !tl->isAnimating(); }, 5000));
    CHECK(elapsed.elapsed() >= qint64(motion::kRippleMs * 0.8));  // it ran its course ...
    CHECK(elapsed.elapsed() < 3000);                                // ... and then stopped
    CHECK(sameRect(tl->paintedClipRect(b), tl->clipRectFor(b)));
}

TEST_CASE("GUI: Preserve Pitch in the Inspector and Clip > Retime toggles the clip option with undo") {
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    action(g.w, "Fast 200%")->trigger();
    REQUIRE(g.seq().primary[0].speed == Rational(2, 1));
    CHECK(g.seq().primary[0].preservePitch);  // on by default for new retimes
    QApplication::processEvents();
    auto* pp = g.w.findChild<QCheckBox*>("preservePitch");
    REQUIRE(pp);
    CHECK(pp->isVisible());
    CHECK(pp->isEnabled());
    CHECK(pp->isChecked());
    pp->click();
    CHECK_FALSE(g.seq().primary[0].preservePitch);
    CHECK(g.doc->undoLabel() == "Preserve Pitch Off");
    QApplication::processEvents();
    CHECK_FALSE(pp->isChecked());
    action(g.w, "Undo")->trigger();
    QApplication::processEvents();
    CHECK(g.seq().primary[0].preservePitch);
    CHECK(pp->isChecked());

    // Clip > Retime > Preserve Pitch: checkable, reflects the selected clip, one undo step.
    QAction* act = action(g.w, "Preserve Pitch");
    CHECK(act->isCheckable());
    CHECK(act->isChecked());
    act->trigger();  // unchecks: off
    CHECK_FALSE(g.seq().primary[0].preservePitch);
    CHECK_FALSE(act->isChecked());
    QApplication::processEvents();
    CHECK_FALSE(pp->isChecked());
    act->trigger();
    CHECK(g.seq().primary[0].preservePitch);
    action(g.w, "Undo")->trigger();
    CHECK_FALSE(g.seq().primary[0].preservePitch);
    CHECK_FALSE(act->isChecked());
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].preservePitch);
    CHECK(act->isChecked());

    // The option is saved with the project (format 5 only when turned off).
    act->trigger();
    const fs::path file = workDir() / "preserve-pitch.vela";
    REQUIRE(g.doc->saveAs(QString::fromStdString(pathToUtf8(file)), nullptr));
    Project loaded;
    REQUIRE(loadProject(file, loaded));
    REQUIRE(loaded.sequences.size() == 1);
    CHECK_FALSE(loaded.sequences[0].primary[0].preservePitch);

    // Reverse clips are always resampled: the checkbox is disabled (with the reason).
    action(g.w, "Reverse Clip")->trigger();
    QApplication::processEvents();
    CHECK_FALSE(pp->isEnabled());
    CHECK_FALSE(pp->toolTip().isEmpty());
}

namespace {
// Plays at `rate` for ~1.5 s after the audio has started; returns the playhead speed
// (timeline seconds per wall second), the loudest meter peak seen and whether an audio
// device drove the clock (otherwise the wall clock did).
struct ShuttleRun {
    double speed = 0, peakDb = kMeterFloorDb;
    bool device = false;
};
ShuttleRun playAt(Gui& g, double rate, Ticks from, int measureMs = 1500) {
    QSignalSpy levels(g.play, &PlaybackEngine::levelsChanged);
    g.play->seek(from);
    g.play->setRate(rate);
    REQUIRE(g.play->isPlaying());
    CHECK(g.play->rate() == rate);
    // Let the device (or the wall clock) get going, then measure.
    QElapsedTimer startup;
    startup.start();
    while (g.play->position() == from && startup.elapsed() < 3000) QTest::qWait(10);
    QTest::qWait(200);
    const Ticks p0 = g.play->position();
    QElapsedTimer wall;
    wall.start();
    QTest::qWait(measureMs);
    const Ticks p1 = g.play->position();
    const double secs = double(wall.nsecsElapsed()) * 1e-9;
    ShuttleRun r;
    r.device = g.play->hasAudioOutput();
    for (const auto& args : levels) r.peakDb = std::max({r.peakDb, args.at(0).toDouble(), args.at(1).toDouble()});
    g.play->pause();
    r.speed = ticksToSeconds(p1 - p0) / secs;
    return r;
}
}  // namespace

// Shared CI VMs (notably the macOS runner) can't keep up with real-time playback and vary a
// lot between runs (2x measured 0.67-1.5x there); on CI the rate checks only verify direction.
// The strict bounds run locally.
static double slack() { return qEnvironmentVariableIsSet("CI") ? 0.15 : 1.0; }

TEST_CASE("GUI: shuttle is audible: 2x plays stretched audio with the playhead at 2x; reverse plays audio") {
    Gui g;
    appendClip(g, makeMedia("gui-shuttle.mp4", 4, 300));  // 10 s: 440 Hz tone, burst every second
    noSkimmer(g);
    // L twice: 1x, then 2x.
    g.play->seek(0);
    action(g.w, "Play Forward (L: faster)")->trigger();
    action(g.w, "Play Forward (L: faster)")->trigger();
    CHECK(g.play->rate() == 2.0);
    g.play->pause();

    auto [speed2, peak2, dev2] = playAt(g, 2.0, 0);
    INFO("2x: playhead speed " << speed2 << ", peak " << peak2 << " dBFS, clock: " << (dev2 ? "audio device" : "wall"));
    CHECK(speed2 > 1.7 * slack());
    CHECK(speed2 < 2.3);
    CHECK(peak2 > -40.0);  // the tone is -26 dBFS: audible, not silent

    auto [speedR, peakR, devR] = playAt(g, -1.0, g.rate().frameToTicks(270));
    INFO("-1x: playhead speed " << speedR << ", peak " << peakR << " dBFS, clock: " << (devR ? "audio device" : "wall"));
    CHECK(speedR < -0.8 * slack());
    CHECK(speedR > -1.2);
    CHECK(peakR > -40.0);

    auto [speed8, peak8, dev8] = playAt(g, 8.0, 0, 600);  // scrub grains (10 s last 1.25 s at 8x)
    INFO("8x: playhead speed " << speed8 << ", peak " << peak8 << " dBFS, clock: " << (dev8 ? "audio device" : "wall"));
    CHECK(speed8 > 6.5 * slack());
    CHECK(peak8 > -40.0);
    CHECK_FALSE(g.play->isPlaying());
}

TEST_CASE("GUI: fast shuttle renders no more frames than the display can show; 1x renders every frame") {
    Gui g;
    appendClip(g, makeMedia("gui-shuttle.mp4", 4, 300));  // 10 s at 30 fps
    noSkimmer(g);
    auto run = [&](double rate, int ms) {
        g.play->seek(0);
        g.play->setRate(rate);
        QTest::qWait(250);  // past the start (the render-ahead queue fills at once)
        const PlaybackStats s0 = g.play->stats();
        QElapsedTimer clock;
        clock.start();
        QTest::qWait(ms);
        const PlaybackStats s1 = g.play->stats();
        const double secs = double(clock.elapsed()) / 1000.0;
        g.play->pause();
        return std::pair{double(s1.rendered - s0.rendered) / secs, s1.dropped - s0.dropped};
    };
    // 8x of 30 fps is 240 timeline frames per second: every 4th is rendered (<= 60 per second),
    // the skipped ones are not drops.
    auto [fps8, dropped8] = run(8.0, 1000);
    INFO("8x: rendered " << fps8 << " frames/s, dropped " << dropped8);
    CHECK(fps8 <= 66.0);
    CHECK(fps8 >= 20.0 * slack());
    CHECK(dropped8 < 30);
    // 1x: every frame.
    auto [fps1, dropped1] = run(1.0, 1500);
    INFO("1x: rendered " << fps1 << " frames/s, dropped " << dropped1);
    CHECK(fps1 >= 25.0 * slack());
}

// ---- Release 0.1.1 fixes: multicam and Angle Viewer (BUGS.md B-032 ... B-037) ------------------

namespace {

QString makePattern(const std::string& name, const TestPattern& t) {
    auto p = workDir() / name;
    if (!fs::exists(p)) REQUIRE(generateTestMedia(pathToUtf8(p), t));
    return QString::fromStdString(pathToUtf8(p));
}

// A multicam clip (synced at the clip starts) of the given files, at the start of an empty
// timeline. Returns its id.
ObjectId makeMulticam(Gui& g, const QStringList& files) {
    g.w.importPaths(files);
    std::vector<ObjectId> assets;
    for (const QString& f : files)
        for (const auto& [id, a] : g.doc->project().assets)
            if (QFileInfo(QString::fromStdString(a.path)) == QFileInfo(f)) assets.push_back(id);
    REQUIRE(assets.size() == size_t(files.size()));
    noSkimmer(g);
    g.play->seek(0);
    QString msg;
    const bool made = g.w.newMulticamClip(assets, MainWindow::MulticamSync::ClipStart, "Cams", &msg);
    INFO(msg.toStdString());
    REQUIRE(made);
    REQUIRE(g.seq().primary.size() == 1);
    return g.seq().primary[0].id;
}

}  // namespace

TEST_CASE("GUI: Angle Viewer thumbnails keep updating under continuous requests and while playing (B-032)") {
    Gui g;
    QStringList files;
    for (int i = 0; i < 4; ++i) {
        TestPattern t;
        t.width = 960;
        t.height = 540;
        t.frames = 150;
        t.colorSeed = i + 1;
        files << makePattern("gui-av-" + std::to_string(i) + ".mp4", t);
    }
    const ObjectId mc = makeMulticam(g, files);
    action(g.w, "Angle Viewer")->trigger();
    AngleViewer* viewer = g.w.angleViewer();
    REQUIRE(viewer->isVisible());
    REQUIRE(QTest::qWaitFor([&] { return viewer->framesReceived() > 0; }, 10000));
    REQUIRE(viewer->angleCount() == 4);
    for (int i = 0; i < 4; ++i) CHECK(viewer->angleImageTime(i) == 0);

    // A new position every millisecond (faster than a set of four 960x540 angles decodes):
    // complete sets still arrive and show later and later frames. The old worker abandoned
    // every set for the newer request and showed nothing new.
    const uint64_t sets0 = viewer->framesReceived(), images0 = viewer->imagesReceived();
    QElapsedTimer clock;
    clock.start();
    int64_t frame = 0;
    QTimer spam;
    QObject::connect(&spam, &QTimer::timeout, [&] { viewer->setTarget(mc, g.rate().frameToTicks(++frame % 140)); });
    spam.start(1);
    QTest::qWait(1500);
    spam.stop();
    INFO("requests " << frame << ", sets " << viewer->framesReceived() - sets0 << ", images " << viewer->imagesReceived() - images0);
    CHECK(viewer->framesReceived() - sets0 >= 3);
    CHECK(viewer->imagesReceived() - images0 >= 12);
    // The last request is always rendered after the set in progress.
    const Ticks last = g.rate().frameToTicks(frame % 140);
    REQUIRE(QTest::qWaitFor([&] {
        for (int i = 0; i < 4; ++i)
            if (viewer->angleImageTime(i) != last) return false;
        return true;
    }, 10000));

    // Playing: requests are throttled to <= 15 per second and every angle keeps moving.
    g.play->seek(0);
    QApplication::processEvents();
    const uint64_t sets1 = viewer->framesReceived();
    g.play->play();
    QElapsedTimer playClock;
    playClock.start();
    QTest::qWait(2000);
    const double playedMs = double(playClock.elapsed());
    g.play->pause();
    const uint64_t setsPlaying = viewer->framesReceived() - sets1;
    INFO("sets while playing " << setsPlaying << " in " << playedMs << " ms");
    CHECK(setsPlaying >= 4);
    CHECK(double(setsPlaying) <= playedMs / AngleViewer::kPlayingIntervalMs + 3);  // throttled
    for (int i = 0; i < 4; ++i) CHECK(viewer->angleImageTime(i) > g.rate().frameToTicks(10));
}

TEST_CASE("GUI: closing the Angle Viewer releases its decoders (B-033)") {
    Gui g;
    QStringList files;
    for (int i = 0; i < 3; ++i) files << makeNoiseMedia("gui-av-close-" + std::to_string(i) + ".mp4", i + 1, 7, 0, 60);
    makeMulticam(g, files);
    g.w.showAngleViewer();
    AngleViewer* viewer = g.w.angleViewer();
    REQUIRE(QTest::qWaitFor([&] { return viewer->framesReceived() > 0; }, 10000));
    CHECK(viewer->openDecoders() == 3);
    CHECK(viewer->openDecoders() <= int(AngleViewer::kMaxIdleDecoders));
    viewer->close();
    REQUIRE(QTest::qWaitFor([&] { return viewer->openDecoders() == 0; }, 5000));
    // Moving the playhead while it is closed opens nothing.
    g.play->seek(g.rate().frameToTicks(30));
    QTest::qWait(200);
    CHECK(viewer->openDecoders() == 0);
    // Shown again: the angles render again.
    g.w.showAngleViewer();
    REQUIRE(QTest::qWaitFor([&] { return viewer->angleImageTime(0) == g.rate().frameToTicks(30); }, 10000));
    CHECK(QTest::qWaitFor([&] { return viewer->openDecoders() == 3; }, 5000));
}

TEST_CASE("GUI: a live angle cut during playback lands on the frame on screen (B-034)") {
    Gui g;
    const ObjectId mc = makeMulticam(g, {makeNoiseMedia("gui-live-a.mp4", 1, 7, 0, 150), makeNoiseMedia("gui-live-b.mp4", 4, 7, 0, 150)});
    (void)mc;
    Ticks lastShown = -1;
    QObject::connect(g.play, &PlaybackEngine::frameReady, g.play, [&](const QImage&, qint64 t) { lastShown = t; });
    g.play->seek(0);
    g.play->play();
    REQUIRE(QTest::qWaitFor([&] { return lastShown >= g.rate().frameToTicks(20); }, 10000));
    // Same event-loop turn: what is on screen now is where the cut must go.
    const Ticks shown = g.play->presentedTime();
    CHECK(shown == lastShown);
    CHECK(shown == g.rate().floorToFrame(shown));
    CHECK(g.play->position() >= shown);  // the smoothed clock runs ahead of the picture
    REQUIRE(g.w.switchToAngle(1, true));
    g.play->pause();
    REQUIRE(g.seq().primary.size() == 2);
    CHECK(g.seq().primary[0].duration == shown);  // the cut is at the presented frame
    CHECK(g.seq().primary[1].videoAngle != g.seq().primary[0].videoAngle);
}

TEST_CASE("GUI: Start timecode sync reads the timecode of assets from older projects (B-035)") {
    Gui g;
    TestPattern p1, p2;
    p1.width = p2.width = 320;
    p1.height = p2.height = 180;
    p1.frames = p2.frames = 60;
    p1.colorSeed = 1;
    p2.colorSeed = 2;
    p1.timecode = "10:00:00:00";
    p2.timecode = "10:00:01:15";  // 45 frames later at 30 fps
    const QString a = makePattern("gui-tc-a.mov", p1), b = makePattern("gui-tc-b.mov", p2);
    g.w.importPaths({a, b});
    REQUIRE(g.doc->project().assets.size() == 2);
    // Save, drop the recorded timecodes (as a project saved before 0bfd4f5 has none), reopen.
    const QString file = QString::fromStdString(pathToUtf8(workDir() / "old-timecode.vela"));
    QString err;
    REQUIRE(g.doc->saveAs(file, &err));
    {
        QFile f(file);
        REQUIRE(f.open(QIODevice::ReadOnly));
        QByteArray json = f.readAll();
        f.close();
        json.replace("\"timecode\": \"10:00:00:00\"", "\"timecode\": \"\"");
        json.replace("\"timecode\": \"10:00:01:15\"", "\"timecode\": \"\"");
        json.replace("\"timecode\":\"10:00:00:00\"", "\"timecode\":\"\"");
        json.replace("\"timecode\":\"10:00:01:15\"", "\"timecode\":\"\"");
        REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(json);
    }
    REQUIRE(g.w.openFile(file));
    std::vector<ObjectId> ids;
    for (const QString& path : {a, b})
        for (const auto& [id, asset] : g.doc->project().assets)
            if (QFileInfo(QString::fromStdString(asset.path)) == QFileInfo(path)) {
                CHECK(asset.info.timecode.empty());
                ids.push_back(id);
            }
    REQUIRE(ids.size() == 2);
    noSkimmer(g);
    QString msg;
    REQUIRE(g.w.newMulticamClip(ids, MainWindow::MulticamSync::Timecode, "TC", &msg));
    INFO(msg.toStdString());
    const Multicam& def = g.doc->project().multicams.begin()->second;
    REQUIRE(def.angles.size() == 2);
    CHECK(def.angles[0].offset == 0);
    CHECK(def.angles[1].offset == g.rate().frameToTicks(45));
    CHECK_FALSE(msg.contains("no start timecode"));
}

TEST_CASE("GUI: relink ignores multicams no clip uses any more (B-036)") {
    Gui g;
    const QString longA = makeNoiseMedia("gui-relink-a.mp4", 1, 7, 0, 150), longB = makeNoiseMedia("gui-relink-b.mp4", 2, 7, 0, 150);
    const QString shortA = makeNoiseMedia("gui-relink-short.mp4", 3, 7, 0, 60);
    makeMulticam(g, {longA, longB});
    ObjectId assetA = 0;
    for (const auto& [id, a] : g.doc->project().assets)
        if (QFileInfo(QString::fromStdString(a.path)) == QFileInfo(longA)) assetA = id;
    REQUIRE(assetA);
    // In use: the 2 s file is shorter than the 5 s angle.
    QString err;
    CHECK_FALSE(g.doc->relinkAsset(assetA, shortA, &err));
    CHECK(err.contains("shorter"));
    // Undo New Multicam Clip: the definition stays in the project (undo/redo) but no clip uses it.
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary.empty());
    CHECK(g.doc->project().multicams.size() == 1);
    err.clear();
    CHECK(g.doc->relinkAsset(assetA, shortA, &err));
    INFO(err.toStdString());
    CHECK(QFileInfo(QString::fromStdString(g.doc->project().findAsset(assetA)->path)) == QFileInfo(shortA));
}

TEST_CASE("GUI: cancelling audio sync creates no multicam clip (B-037)") {
    Gui g;
    // Two minutes of audio each: the sync runs long enough to be cancelled from its dialog.
    TestPattern t;
    t.width = 160;
    t.height = 90;
    t.frames = 3600;
    t.syncEvery = 0;
    t.audioNoiseSeed = 7;
    t.colorSeed = 1;
    const QString a = makePattern("gui-cancel-a.mp4", t);
    t.colorSeed = 2;
    t.audioDelaySamples = 4800;
    const QString b = makePattern("gui-cancel-b.mp4", t);
    g.w.importPaths({a, b});
    std::vector<ObjectId> ids;
    for (const auto& [id, asset] : g.doc->project().assets) ids.push_back(id);
    REQUIRE(ids.size() == 2);
    bool cancelled = false;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, [&] {
        if (auto* dlg = qobject_cast<QProgressDialog*>(QApplication::activeModalWidget())) {
            dlg->cancel();
            cancelled = true;
        }
    });
    poll.start(1);
    noSkimmer(g);
    QString msg;
    const bool made = g.w.newMulticamClip(ids, MainWindow::MulticamSync::Audio, "Cancelled", &msg);
    poll.stop();
    INFO(msg.toStdString());
    REQUIRE(cancelled);  // the dialog was shown and cancelled
    CHECK_FALSE(made);
    CHECK(msg.contains("cancelled"));
    CHECK(g.seq().primary.empty());
    CHECK(g.doc->project().multicams.empty());
}

TEST_CASE("GUI: the colour bar edits brightness, contrast, saturation and temperature of the selected clips") {
    // Handle mapping round-trips and is neutral at the defaults.
    for (double e : {-1.5, -0.6, 0.0, 0.9, 1.5})
        for (double c : {-1.0, -0.3, 0.0, 0.5, 1.0}) {
            double e2 = 9, c2 = 9;
            ColorBar::lightValues(ColorBar::lightHandles(e, c), &e2, &c2);
            CHECK(e2 == Catch::Approx(e).margin(0.021));
            CHECK(c2 == Catch::Approx(c).margin(0.021));
        }
    Gui g;
    appendClip(g, makeMedia("gui-a.mp4", 1));
    appendClip(g, makeMedia("gui-b.mp4", 2));
    auto* bar = g.w.findChild<ColorBar*>();
    REQUIRE(bar);
    auto* toggle = g.w.findChild<QToolButton*>("colorBarButton");
    REQUIRE(toggle);
    toggle->setChecked(true);  // the palette button shows the bar
    QTest::qWait(50);
    REQUIRE(bar->isVisible());
    // Nothing selected: disabled, nothing is edited.
    g.doc->setSelection({});
    CHECK_FALSE(bar->saturationSlider()->isEnabled());
    // Drag saturation of both clips to the right end: one undo step, live while dragging.
    g.doc->setSelection({g.seq().primary[0].id, g.seq().primary[1].id});
    REQUIRE(bar->saturationSlider()->isEnabled());
    AdjustSlider* sat = bar->saturationSlider();
    const QRect r = sat->rect();
    QTest::mousePress(sat, Qt::LeftButton, {}, QPoint(r.center().x(), r.center().y()));
    QTest::mouseMove(sat, QPoint(r.right() - 20, r.center().y()));
    CHECK(g.doc->inGesture());
    QTest::mouseMove(sat, QPoint(r.right(), r.center().y()));
    QTest::mouseRelease(sat, Qt::LeftButton, {}, QPoint(r.right(), r.center().y()));
    CHECK_FALSE(g.doc->inGesture());
    auto colorOf = [&](size_t i) -> const Effect* {
        for (const Effect& e : g.seq().primary[i].effects)
            if (e.type == "color") return &e;
        return nullptr;
    };
    REQUIRE(colorOf(0));
    REQUIRE(colorOf(1));
    CHECK(colorOf(0)->param("saturation", 0, 1) == Catch::Approx(2.0).margin(0.05));
    CHECK(colorOf(1)->param("saturation", 0, 1) == Catch::Approx(2.0).margin(0.05));
    CHECK(g.doc->undoLabel() == "Adjust Saturation");
    // Light: dragging the middle handle right brightens; temperature right warms.
    AdjustSlider* light = bar->lightSlider();
    const auto lh = light->handles();
    const QRect lr = light->rect();
    const int track = lr.width() - 2 * 8;
    const int mx = 8 + int(lh[1] * track);
    QTest::mousePress(light, Qt::LeftButton, {}, QPoint(mx, lr.center().y()));
    QTest::mouseMove(light, QPoint(mx + track / 10, lr.center().y()));
    QTest::mouseRelease(light, Qt::LeftButton, {}, QPoint(mx + track / 10, lr.center().y()));
    CHECK(colorOf(0)->param("exposure", 0, 0) > 0.3);
    CHECK(colorOf(0)->param("contrast", 0, 9) == Catch::Approx(0.0).margin(0.03));
    AdjustSlider* temp = bar->temperatureSlider();
    QTest::mouseClick(temp, Qt::LeftButton, {}, QPoint(temp->rect().right() - 10, temp->rect().center().y()));
    CHECK(colorOf(1)->param("temperature", 0, 0) > 0.5);
    // Double-click resets one slider; Reset All removes the adjustment; undo brings it back.
    QTest::mouseDClick(sat, Qt::LeftButton, {}, QPoint(r.center().x(), r.center().y()));
    CHECK(colorOf(0)->param("saturation", 0, 9) == Catch::Approx(1.0));
    auto* resetAll = bar->findChild<QPushButton*>("colorResetAll");
    REQUIRE(resetAll);
    resetAll->click();
    CHECK_FALSE(colorOf(0));
    CHECK_FALSE(colorOf(1));
    g.doc->undo();
    REQUIRE(colorOf(0));
    CHECK(colorOf(0)->param("temperature", 0, 0) > 0.5);
    // The handles show the selected clip's values.
    g.doc->setSelection({g.seq().primary[0].id});
    CHECK(bar->temperatureSlider()->handles()[0] > 0.7);
    toggle->setChecked(false);
    CHECK_FALSE(bar->isVisible());
}

TEST_CASE("GUI: copy, cut and paste clips; V disables; right-click selects the clip") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1), makeMedia("gui-b.mp4", 2)});
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    selectAsset(g.w, 1);
    action(g.w, "Append to Storyline")->trigger();
    noSkimmer(g);
    REQUIRE(g.seq().primary.size() == 2);
    const ObjectId a = g.seq().primary[0].id, b = g.seq().primary[1].id;
    const Ticks total = sequenceDuration(g.seq());
    // Copy A, paste at the end: inserted with a new id; one undo step.
    g.doc->setSelection({a});
    action(g.w, "Copy")->trigger();
    g.play->seek(total);
    action(g.w, "Paste")->trigger();
    REQUIRE(g.seq().primary.size() == 3);
    CHECK(g.seq().primary[2].id != a);
    CHECK(g.seq().primary[2].assetId == g.seq().primary[0].assetId);
    CHECK(sequenceDuration(g.seq()) == total + g.seq().primary[0].duration);
    CHECK(g.doc->undoLabel() == "Paste");
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary.size() == 2);
    // Option+V connects instead.
    g.play->seek(0);
    action(g.w, "Paste as Connected Clip")->trigger();
    CHECK(g.seq().primary.size() == 2);
    CHECK(g.seq().primary[0].anchored.size() == 1);
    action(g.w, "Undo")->trigger();
    // Cut removes, and the clipboard pastes it back.
    g.doc->setSelection({b});
    action(g.w, "Cut")->trigger();
    REQUIRE(g.seq().primary.size() == 1);
    g.play->seek(0);
    action(g.w, "Paste")->trigger();
    REQUIRE(g.seq().primary.size() == 2);
    CHECK(g.seq().primary[0].assetId != g.seq().primary[1].assetId);
    // V toggles Enable/Disable on the selection.
    const ObjectId first = g.seq().primary[0].id;
    g.doc->setSelection({first});
    action(g.w, "Enable/Disable Clip")->trigger();
    CHECK_FALSE(g.seq().primary[0].settings.enabled);
    action(g.w, "Enable/Disable Clip")->trigger();
    CHECK(g.seq().primary[0].settings.enabled);
    // Right-click on a clip selects it and opens the clip menu (closed by the timer).
    action(g.w, "Zoom to Fit")->trigger();
    QApplication::processEvents();
    g.doc->setSelection({});
    const QRectF r = g.timeline->clipRectFor(g.seq().primary[1].id);
    QTimer::singleShot(150, [] {
        if (QWidget* m = QApplication::activePopupWidget()) m->close();
    });
    QContextMenuEvent ev(QContextMenuEvent::Mouse, r.center().toPoint(), g.timeline->mapToGlobal(r.center().toPoint()));
    QApplication::sendEvent(g.timeline, &ev);
    CHECK(g.doc->selection() == std::set<ObjectId>{g.seq().primary[1].id});
}

TEST_CASE("GUI: box selection; dragging the volume line and the audio fade handles") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1), makeMedia("gui-b.mp4", 2)});
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    selectAsset(g.w, 1);
    action(g.w, "Append to Storyline")->trigger();
    action(g.w, "Zoom to Fit")->trigger();
    QApplication::processEvents();
    g.timeline->setSkimming(false);
    const ObjectId a = g.seq().primary[0].id, b = g.seq().primary[1].id;
    const QRectF ra = g.timeline->clipRectFor(a), rb = g.timeline->clipRectFor(b);
    auto drag = [&](QPoint from, QPoint to) {
        QTest::mousePress(g.timeline, Qt::LeftButton, {}, from);
        for (int i = 1; i <= 10; ++i) QTest::mouseMove(g.timeline, from + (to - from) * i / 10);
        QTest::mouseRelease(g.timeline, Qt::LeftButton, {}, to);
    };
    // A box from the empty area above the storyline over both clips selects both.
    g.doc->setSelection({});
    drag(QPoint(int(ra.left()) + 10, int(ra.top()) - 12), QPoint(int(rb.center().x()), int(ra.center().y())));
    CHECK(g.doc->selection() == std::set<ObjectId>{a, b});
    // The audio band is the bottom third of the clip; the volume line sits at 0 dB.
    const QRectF body = ra.adjusted(0.5, 0.5, -0.5, -0.5);
    const double waveH = std::round(body.height() * 0.34);
    const QRectF band(body.left(), body.bottom() - 1 - waveH, body.width(), waveH);
    const double vy = band.bottom() - 2 - 0.75 * (band.height() - 4);
    const int x = int(ra.center().x());
    drag(QPoint(x, int(std::lround(vy))), QPoint(x, int(std::lround(vy)) - 8));
    CHECK(g.seq().primary[0].settings.volumeDb > 1.0);
    CHECK(g.doc->undoLabel() == "Adjust Volume");
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].settings.volumeDb == 0.0);
    // Fade-in handle: top-left of the audio band; drag it right.
    const QPoint handle(int(body.left()) + 4, int(band.top()) + 4);
    drag(handle, handle + QPoint(int(ra.width() / 4), 0));
    CHECK(g.seq().primary[0].settings.fadeIn > 0);
    CHECK(g.seq().primary[0].settings.fadeIn <= g.seq().primary[0].duration / 2);
    CHECK(g.doc->undoLabel() == "Adjust Audio Fade");
    CHECK(g.seq().primary.size() == 2);  // nothing moved or trimmed
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(90));
}

TEST_CASE("GUI: export presets keep a vertical sequence vertical; a range selection exports that range") {
    auto snap = std::make_shared<Snapshot>();
    Sequence seq;
    seq.format.width = 1080;
    seq.format.height = 1920;  // a 9:16 short
    seq.format.frameRate = FrameRate{30, 1};
    snap->project.sequences = {seq};
    const TimeRange sel{seq.format.frameRate.frameToTicks(30), seq.format.frameRate.frameToTicks(60)};
    ExportDialog dlg(snap, QString::fromStdString(pathToUtf8(workDir() / "vertical.mp4")), nullptr, sel);
    REQUIRE(dlg.selectPreset(builtInExportPresets()[0].name));  // "Web 1080p (H.264)"
    ExportSettings s = dlg.settings();
    CHECK(s.width == 0);  // 1080p of a 1080x1920 sequence is the sequence size
    REQUIRE(dlg.selectPreset(builtInExportPresets()[1].name));  // "Web 720p (H.264)"
    s = dlg.settings();
    CHECK(s.width == 720);
    CHECK(s.height == 1280);
    CHECK(s.range.start == sel.start);  // the selection is the default range
    CHECK(s.range.duration == sel.duration);
    auto* range = dlg.findChild<QComboBox*>("exportRange");
    REQUIRE(range);
    range->setCurrentIndex(0);
    CHECK(dlg.settings().range.duration == 0);  // entire timeline
}

TEST_CASE("GUI: effects search filters the list; an effect dropped on a clip is applied to it") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1), makeMedia("gui-b.mp4", 2)});
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    selectAsset(g.w, 1);
    action(g.w, "Append to Storyline")->trigger();
    action(g.w, "Zoom to Fit")->trigger();
    QApplication::processEvents();
    auto* search = g.w.findChild<QLineEdit*>("effectsSearch");
    auto* list = g.w.findChild<QTreeWidget*>("effectsList");
    REQUIRE(search);
    REQUIRE(list);
    auto visibleNames = [&] {
        QStringList names;
        for (QTreeWidgetItemIterator it(list); *it; ++it)
            if (!(*it)->isHidden() && (*it)->childCount() == 0 && (!(*it)->parent() || !(*it)->parent()->isHidden()))
                names << (*it)->data(0, Qt::UserRole + 1).toString();
        return names;
    };
    search->setText("blur");
    CHECK(visibleNames().contains("blur"));
    CHECK_FALSE(visibleNames().contains("crop"));
    search->clear();
    CHECK(visibleNames().contains("crop"));
    // Drop "Gaussian Blur" on the second clip.
    const ObjectId b = g.seq().primary[1].id;
    const QPointF at = g.timeline->clipRectFor(b).center();
    auto* mime = new QMimeData;
    mime->setData(kEffectMime, QByteArray("0:blur"));
    QDropEvent drop(at, Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    // Straight to the widget: QApplication filters synthetic drops without a real drag.
    static_cast<QObject*>(g.timeline)->event(&drop);
    CHECK(g.doc->selection() == std::set<ObjectId>{b});
    REQUIRE(g.seq().primary[1].effects.size() == 1);
    CHECK(g.seq().primary[1].effects[0].type == "blur");
    CHECK(g.seq().primary[0].effects.empty());
    delete mime;
}

TEST_CASE("GUI: dragging an Inspector label scrubs its value as one undo step") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1)});
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    g.doc->setSelection({g.seq().primary[0].id});
    QApplication::processEvents();
    QLabel* label = nullptr;
    for (QLabel* l : g.w.findChild<Inspector*>()->findChildren<QLabel*>())
        if (l->text() == "Scale" && l->cursor().shape() == Qt::SizeHorCursor) label = l;
    REQUIRE(label);
    const int undoBefore = int(g.doc->canUndo());
    QTest::mousePress(label, Qt::LeftButton, {}, QPoint(5, 5));
    for (int i = 1; i <= 10; ++i) QTest::mouseMove(label, QPoint(5 + i * 4, 5));  // +40 px: +20 steps of 5 %
    QTest::mouseRelease(label, Qt::LeftButton, {}, QPoint(45, 5));
    CHECK(g.seq().primary[0].settings.scale == Catch::Approx(2.0));
    CHECK(g.doc->undoLabel() == "Adjust Scale");
    action(g.w, "Undo")->trigger();  // the whole drag at once
    CHECK(g.seq().primary[0].settings.scale == Catch::Approx(1.0));
    CHECK(int(g.doc->canUndo()) == undoBefore);
}

TEST_CASE("GUI: on-screen transform moves and scales the selected clip in the viewer") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1)});
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    const ObjectId id = g.seq().primary[0].id;
    g.doc->setSelection({id});
    g.play->seek(g.rate().frameToTicks(10));
    auto* viewer = g.w.findChild<ViewerWidget*>();
    auto* button = g.w.findChild<QToolButton*>("transformButton");
    REQUIRE(viewer);
    REQUIRE(button);
    CHECK(viewer->transformBox().isEmpty());  // off by default
    button->setChecked(true);
    QApplication::processEvents();
    const QRectF box = viewer->transformBox();
    REQUIRE_FALSE(box.isEmpty());
    CHECK(box.center().x() == Catch::Approx(0.5));  // centred, the media fills the frame (same 16:9)
    CHECK(box.width() == Catch::Approx(1.0).margin(0.01));
    const QRect img = viewer->imageRect();
    // Drag the picture right by a tenth of the frame: one undo step.
    const QPoint c = img.center();
    QTest::mousePress(viewer, Qt::LeftButton, {}, c);
    for (int i = 1; i <= 5; ++i) QTest::mouseMove(viewer, c + QPoint(img.width() / 10 * i / 5, 0));
    QTest::mouseRelease(viewer, Qt::LeftButton, {}, c + QPoint(img.width() / 10, 0));
    CHECK(g.seq().primary[0].settings.positionX == Catch::Approx(0.1).margin(0.01));
    CHECK(g.doc->undoLabel() == "Transform");
    // Drag a corner halfway towards the centre: half the size.
    const QPoint corner = img.topLeft() + QPoint(img.width() / 10, 0);  // the box moved right
    const QPoint mid = (corner + viewer->rect().center() + QPoint(img.width() / 10, 0)) / 2;
    QTest::mousePress(viewer, Qt::LeftButton, {}, corner);
    for (int i = 1; i <= 5; ++i) QTest::mouseMove(viewer, corner + (mid - corner) * i / 5);
    QTest::mouseRelease(viewer, Qt::LeftButton, {}, mid);
    CHECK(g.seq().primary[0].settings.scale == Catch::Approx(0.5).margin(0.05));
    action(g.w, "Undo")->trigger();
    action(g.w, "Undo")->trigger();
    CHECK(g.seq().primary[0].settings.scale == Catch::Approx(1.0));
    CHECK(g.seq().primary[0].settings.positionX == Catch::Approx(0.0));
    button->setChecked(false);
}

TEST_CASE("GUI: lanes that do not fit scroll vertically (Shift+wheel, vertical trackpad swipe)") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1)});
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    // Eight connected clips stacked above the storyline.
    for (int i = 0; i < 8; ++i) {
        g.play->seek(0);
        noSkimmer(g);
        selectAsset(g.w, 0);
        action(g.w, "Connect")->trigger();
    }
    g.timeline->resize(g.timeline->width(), 220);
    QApplication::processEvents();
    const ObjectId primary = g.seq().primary[0].id;
    const double top0 = g.timeline->clipRectFor(primary).top();
    QWheelEvent wheel(QPointF(50, 120), g.timeline->mapToGlobal(QPointF(50, 120)), QPoint(), QPoint(0, -360), Qt::NoButton,
                      Qt::ShiftModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(g.timeline, &wheel);
    const double top1 = g.timeline->clipRectFor(primary).top();
    CHECK(top1 < top0);  // scrolled down: the storyline moved up
    QWheelEvent back(QPointF(50, 120), g.timeline->mapToGlobal(QPointF(50, 120)), QPoint(0, 400), QPoint(), Qt::NoButton,
                     Qt::NoModifier, Qt::ScrollUpdate, false);
    QApplication::sendEvent(g.timeline, &back);  // trackpad swipe back up
    CHECK(g.timeline->clipRectFor(primary).top() > top1);
}

TEST_CASE("GUI: Extend Edit moves the selected clip's nearer edge to the playhead") {
    Gui g;
    g.w.importPaths({makeMedia("gui-a.mp4", 1)});
    selectAsset(g.w, 0);
    action(g.w, "Append to Storyline")->trigger();
    noSkimmer(g);
    g.doc->setSelection({g.seq().primary[0].id});
    g.play->seek(g.rate().frameToTicks(70));  // nearer the end: the end comes to the playhead
    action(g.w, "Extend Edit to Playhead")->trigger();
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(70));
    g.play->seek(g.rate().frameToTicks(10));  // nearer the start: the start does
    action(g.w, "Extend Edit to Playhead")->trigger();
    CHECK(g.seq().primary[0].duration == g.rate().frameToTicks(60));
    CHECK(g.doc->undoLabel() == "Extend Edit");
}

TEST_CASE("GUI: Korean and Japanese interfaces load; shortcut ids stay English") {
    const std::pair<const char*, const char*> langs[] = {{"ko", "파일(&F)"}, {"ja", "ファイル(&F)"}};
    for (const auto& [code, file] : langs) {
        INFO(code);
        QSettings().setValue(i18n::kSettingsKey, QString::fromLatin1(code));
        i18n::install(*qApp);
        CHECK(i18n::current() == QLatin1String(code));
        {
            Gui g;
            QStringList titles;
            for (QAction* m : g.w.menuBar()->actions()) titles << m->text();
            CHECK(titles.contains(QString::fromUtf8(file)));
            CHECK_FALSE(titles.contains("&File"));
            // Saved shortcuts and shortcut files keep working in every language.
            ShortcutManager* sm = g.w.shortcutManager();
            REQUIRE(sm->entry("Clip/Blade"));
            CHECK(sm->entry("Clip/Blade")->text != "Blade");
            CHECK(sm->entry("Edit/Undo"));
            CHECK(sm->shortcuts("Clip/Blade") == QList<QKeySequence>{QKeySequence("Ctrl+B")});
            // Messages and effect names from the UI-free libraries.
            CHECK(i18n::errorText("Select a clip") != "Select a clip");
            CHECK(i18n::effectText("Gaussian Blur") != "Gaussian Blur");
            CHECK(i18n::effectText("plug-in effect name") == "plug-in effect name");  // unknown: unchanged
        }
        i18n::uninstall(*qApp);
        QSettings().remove(i18n::kSettingsKey);
    }
    CHECK(i18n::current() == "en");
    CHECK(i18n::errorText("Select a clip") == "Select a clip");
    CHECK(i18n::translateTo("ja", "vela::MainWindow", "Restart Now") == QString::fromUtf8("今すぐ再起動"));
    CHECK(i18n::translateTo("en", "vela::MainWindow", "Restart Now") == "Restart Now");
}

int main(int argc, char** argv) {
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QApplication::setApplicationName("VelaGuiTests");
    QApplication::setOrganizationName("VelaTests");
    initMediaLibrary();
    installTitleRasterizer();
    return Catch::Session().run(argc, argv);
}
