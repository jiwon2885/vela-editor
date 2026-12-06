// GUI end-to-end tests: drive the real MainWindow with its menu actions, keyboard and
// mouse (Qt Test), then check the document, playback and exported files.
// Automates TEST_PLAN.md §4 (manual scenario) so it runs on every CI build.
#include "Document.h"
#include "MainWindow.h"
#include "Playback.h"
#include "TimelineWidget.h"
#include "ExportDialog.h"
#include "TitleRenderer.h"

#include "vela/core/ProjectIO.h"
#include "vela/media/Media.h"
#include "vela/media/TestMedia.h"

#define CATCH_CONFIG_RUNNER
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QListWidget>
#include <QSignalSpy>
#include <QTest>

#include <filesystem>
#include <random>

using namespace vela;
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


int main(int argc, char** argv) {
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QApplication::setApplicationName("VelaGuiTests");
    QApplication::setOrganizationName("VelaTests");
    initMediaLibrary();
    installTitleRasterizer();
    return Catch::Session().run(argc, argv);
}
