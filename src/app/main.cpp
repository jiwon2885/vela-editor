#include "MainWindow.h"
#include "Theme.h"
#include "TitleRenderer.h"

#include "vela/media/Media.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QTimer>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("Vela");
    QApplication::setOrganizationName("Vela");
    QApplication::setApplicationVersion(VELA_VERSION);
    vela::initMediaLibrary();
    vela::installTitleRasterizer();
    vela::theme::apply(app);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument("files", "Project (.vela) or media files to open");
    QCommandLineOption smoke("smoke-test", "Start, show the main window, then quit after the given milliseconds.", "ms");
    parser.addOption(smoke);
    parser.process(app);

    vela::MainWindow w;
    w.show();
    QStringList media;
    for (const QString& f : parser.positionalArguments()) {
        if (f.endsWith(".vela", Qt::CaseInsensitive)) w.openFile(QFileInfo(f).absoluteFilePath());
        else media << f;
    }
    if (!media.isEmpty()) w.importPaths(media);
    if (parser.isSet(smoke)) QTimer::singleShot(parser.value(smoke).toInt(), &app, [&] { app.exit(0); });
    return app.exec();
}
