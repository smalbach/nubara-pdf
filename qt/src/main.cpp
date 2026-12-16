#include "icons.h"
#include "mainwindow.h"
#include "render.h"
#include <QApplication>
#include <QLibraryInfo>
#include <QTranslator>

int selfTest(const QStringList &args);

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("NubaraPDF");
    QApplication::setApplicationDisplayName("Nubara PDF");
    QApplication::setApplicationVersion(NUBARAPDF_VERSION);
    QApplication::setDesktopFileName("nubarapdf");
    QApplication::setWindowIcon(appIcon());
    pdf::renderPdf = renderFirstPage;

    // Texts of the standard dialogs.
    QTranslator qt;
    if (qt.load("qtbase_es", QLibraryInfo::path(QLibraryInfo::TranslationsPath)) || qt.load("qt_es", QCoreApplication::applicationDirPath() + "/translations")) app.installTranslator(&qt);

    const QStringList args = app.arguments();
    if (args.value(1) == "--selftest") return selfTest(args);
    bool opened = false;
    for (const QString &a : args.mid(1)) opened |= MainWindow::openPath(a) != nullptr;
    if (!opened) (new MainWindow)->show();
    return app.exec();
}
