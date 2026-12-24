#include "appicon.h"
#include "mainwindow.h"

#include <QApplication>
#include <QSettings>
#include <QTimer>
#include <cstdio>

int main(int argc, char **argv)
{
    // For packaging: saves the icon files that are kept in packaging/icons, then stops.
    if (argc == 3 && qstrcmp(argv[1], "--write-icons") == 0) {
        QString error;
        if (writeAppIcons(QString::fromLocal8Bit(argv[2]), &error))
            return 0;
        std::fprintf(stderr, "%s\n", qPrintable(error));
        return 1;
    }

    QApplication app(argc, argv);
    QApplication::setOrganizationName("Driftline");
    QApplication::setApplicationName("Driftline");
    QApplication::setApplicationVersion(DRIFTLINE_VERSION);
    // Ties the window to its menu entry on Linux; inside a Flatpak that entry is named after the app's id.
    QApplication::setDesktopFileName(qEnvironmentVariable("FLATPAK_ID", "driftline"));

    applyTheme();

    MainWindow window;
    window.show();
    const QStringList args = app.arguments();
    if (window.recoverWork())
        ;       // work a crash left behind comes first
    else if (args.size() > 1)
        window.openFile(args[1]);
    else if (!QSettings().value("welcome/hide", false).toBool())
        QTimer::singleShot(0, &window, &MainWindow::showWelcome);
    return app.exec();
}
