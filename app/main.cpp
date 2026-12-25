#include "chronovault/desktop/MainWindow.hpp"

#include <QApplication>
#include <QFile>
#include <QString>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("ChronoVault"));
    app.setOrganizationName(QStringLiteral("ChronoVault"));

    QFile qss(QStringLiteral(":/chronovault/styles/dark_graphite.qss"));
    if (qss.open(QIODevice::ReadOnly)) {
        app.setStyleSheet(QString::fromUtf8(qss.readAll()));
    }

    chronovault::desktop::MainWindow window;
    window.show();

    if (argc >= 2) {
        window.openVaultPath(QString::fromLocal8Bit(argv[1]));
    }

    return app.exec();
}
