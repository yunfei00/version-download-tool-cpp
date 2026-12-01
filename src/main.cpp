#include <QApplication>

#include "mainwindow.h"

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationVersion(QStringLiteral(APP_VERSION));

    MainWindow window;
    window.show();

    return app.exec();
}
