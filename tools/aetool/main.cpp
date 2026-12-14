// 'pnes' Area Editor Tool

#include "main_window.hpp"

#include <QApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QScreen>

#include <cstdio>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("aetool");
    QApplication::setApplicationDisplayName("pnes Area Editor");

    MainWindow window;

    // Open on whichever screen the cursor is on, at ~3/4 of its free space.
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = app.primaryScreen();
    if (screen) {
        const QRect avail = screen->availableGeometry();
        window.resize(avail.width() * 3 / 4, avail.height() * 3 / 4);
        window.move(avail.center() - window.rect().center());
    }

    // aetool [project.aet] [-b|--blob chr.bin]
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString& arg = args.at(i);
        if (arg == "-b" || arg == "--blob") {
            if (++i >= args.size()) {
                std::fprintf(stderr, "aetool: %s needs a path\n", qPrintable(arg));
                return 1;
            }
            window.openBlob(args.at(i));
        } else {
            window.openProject(arg);
        }
    }

    window.show();
    return app.exec();
}
