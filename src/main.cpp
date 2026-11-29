// ECC Memory Error Log Viewer - entry point.
//
// GUI:       EccLogViewer [--file <saved log>]
// Headless:  EccLogViewer --csv <out.csv> [--all] [--file <saved log>]
//            (writes memory errors, or all hardware errors with --all, and exits)
#include "mainwindow.h"
#include "source.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFile>

#include <cstdio>
#include <cstring>

static int runHeadless(const QString& out, const QString& file, bool all) {
    const LoadResult res = loadEvents(file);
    QVector<int> rows;
    for (int i = 0; i < res.events.size(); ++i)
        if (all || res.events[i].isMemory) rows << i;
    QFile f(out);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || !writeCsv(f, res.events, rows)) {
        std::fprintf(stderr, "Could not write %s\n", qPrintable(out));
        return 2;
    }
    std::fprintf(stderr, "%s: wrote %d rows to %s\n", qPrintable(res.sourceName), int(rows.size()), qPrintable(out));
    for (const QString& n : res.notes) std::fprintf(stderr, "note: %s\n", qPrintable(n));
    for (const EdacCounter& c : res.counters)
        std::fprintf(stderr, "edac: %s CE=%lld UE=%lld\n", qPrintable(c.name), c.ce, c.ue);
    if (!res.error.isEmpty()) {
        std::fprintf(stderr, "error: %s\n", qPrintable(res.error));
        return 1;
    }
    return 0;
}

int main(int argc, char** argv) {
    QString csvOut, file, screenshot;
    bool all = false;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        auto next = [&]() { return i + 1 < argc ? QString::fromLocal8Bit(argv[++i]) : QString(); };
        if (!std::strcmp(a, "--csv")) csvOut = next();
        else if (!std::strcmp(a, "--file") || !std::strcmp(a, "--evtx")) file = next();
        else if (!std::strcmp(a, "--all")) all = true;
        else if (!std::strcmp(a, "--screenshot")) screenshot = next();   // testing aid
    }

    QCoreApplication::setOrganizationName(QStringLiteral("dvquilting"));
    QCoreApplication::setApplicationName(QStringLiteral("EccLogViewer"));
    QCoreApplication::setApplicationVersion(QStringLiteral(APP_VERSION));

    if (!csvOut.isEmpty()) {
        QCoreApplication app(argc, argv);
        return runHeadless(csvOut, file, all);
    }

    QApplication app(argc, argv);
    QApplication::setApplicationDisplayName(QStringLiteral("ECC Memory Error Log Viewer"));
    QApplication::setDesktopFileName(QStringLiteral("io.github.dvquilting.EccLogViewer"));
    MainWindow w;
    if (!screenshot.isEmpty()) w.setScreenshotPath(screenshot);
    if (!file.isEmpty()) w.setSourceFile(file);
    w.show();
    return app.exec();
}
