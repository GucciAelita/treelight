#include "mainwindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QFile>
#include <QTimer>

#include <cstdio>
#include <cstring>

int main(int argc, char **argv)
{
    // --scan-only prints totals without opening a window
    if (argc >= 3 && !std::strcmp(argv[1], "--scan-only")) {
        QCoreApplication app(argc, argv);
        ScanProgress progress;
        QElapsedTimer t;
        t.start();
        auto root = scanTree(argv[2], progress);
        if (!root) {
            std::fprintf(stderr, "cannot read %s\n", argv[2]);
            return 1;
        }
        std::printf("allocated=%llu size=%llu files=%u folders=%u unreadable=%llu seconds=%.2f\n", (unsigned long long)root->alloc,
                    (unsigned long long)root->size, root->files, root->folders, (unsigned long long)progress.unreadable.load(), t.elapsed() / 1000.0);
        for (size_t i = 0; i < root->children.size() && i < 10; ++i)
            std::printf("  %llu\t%s\n", (unsigned long long)root->children[i]->alloc, root->children[i]->name.c_str());
        return 0;
    }

    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("treelight"));
    QCoreApplication::setApplicationName(QStringLiteral("treelight"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1"));
    QGuiApplication::setDesktopFileName(QStringLiteral("treelight"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("treelight")));

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("folder"), QStringLiteral("Folder to scan"), QStringLiteral("[folder]"));
    QCommandLineOption shot(QStringLiteral("screenshot"), QStringLiteral("Scan, save a picture of the window, quit"), QStringLiteral("png"));
    QCommandLineOption files(QStringLiteral("files"), QStringLiteral("Open the File View tab"));
    parser.addOption(shot);
    parser.addOption(files);
    parser.process(app);

    MainWindow w;
    w.show();
    if (parser.isSet(files))
        w.showFileView();
    if (parser.isSet(shot)) {
        const QString png = parser.value(shot);
        QObject::connect(&w, &MainWindow::scanFinished, &w, [&w, png] {
            QTimer::singleShot(600, &w, [&w, png] {
                w.grab().save(png);
                qApp->quit();
            });
        });
    }
    if (!parser.positionalArguments().isEmpty())
        w.scan(parser.positionalArguments().constFirst());
    return app.exec();
}
