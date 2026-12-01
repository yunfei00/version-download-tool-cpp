#include <QtTest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QFile>
#include "core/DownloadManager.h"

class DownloadTests : public QObject {
    Q_OBJECT
private slots:
    void concurrent_data() {
        QTest::addColumn<int>("limit");
        for (int n : {1,2,4,6}) QTest::newRow(qPrintable(QString::number(n))) << n;
    }
    void concurrent() {
        QFETCH(int, limit);
        QTemporaryDir dir;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int active = 0, peak = 0;
        connect(&server, &QTcpServer::newConnection, &server, [&]() {
            while (server.hasPendingConnections()) {
                auto *socket = server.nextPendingConnection();
                connect(socket, &QTcpSocket::readyRead, socket, [&, socket]() {
                    if (socket->property("handled").toBool()) return;
                    if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) return;
                    socket->readAll(); socket->setProperty("handled", true);
                    peak = qMax(peak, ++active);
                    QTimer::singleShot(150, socket, [&, socket]() {
                        --active;
                        socket->write("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\nabc");
                        socket->disconnectFromHost();
                    });
                });
            }
        });
        QList<RemoteFileItem> items;
        for (int i=0;i<6;++i) {
            RemoteFileItem item; item.relativePath = QString::number(i);
            item.url = QUrl(QString("http://127.0.0.1:%1/%2").arg(server.serverPort()).arg(i));
            item.size=3; items.append(item);
        }
        DownloadManager manager;
        QSignalSpy done(&manager, &DownloadManager::allFinished);
        manager.start(items, dir.path(), true, limit);
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 15000);
        QCOMPARE(manager.statistics().finishedFiles, 6);
        QCOMPARE(peak, limit);
        for (const auto &item : items) {
            QFile file(dir.filePath(item.relativePath)); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("abc"));
        }
    }
    void unsafePath() {
        QTemporaryDir dir;
        RemoteFileItem item; item.relativePath="../escape"; item.url=QUrl("http://127.0.0.1/");
        DownloadManager manager; QSignalSpy done(&manager,&DownloadManager::allFinished);
        manager.start({item},dir.path());
        QTRY_COMPARE(done.size(),1);
        QCOMPARE(manager.statistics().failedFiles,1);
    }
};
QTEST_GUILESS_MAIN(DownloadTests)
#include "download_tests.moc"
