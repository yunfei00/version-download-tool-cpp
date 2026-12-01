#include <QtTest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QFile>
#include "core/DownloadManager.h"
#include "core/RemoteScanner.h"

class DownloadTests : public QObject {
    Q_OBJECT
private slots:
    void concurrent_data() {
        QTest::addColumn<int>("limit");
        for (int n : {1,2,4,6,8,16,32,64}) QTest::newRow(qPrintable(QString::number(n))) << n;
    }
    void concurrent() {
        QFETCH(int, limit);
        QTemporaryDir dir;
        QTcpServer server;
        server.setMaxPendingConnections(128);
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
                    QTimer::singleShot(750, socket, [&, socket]() {
                        --active;
                        socket->write("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\nabc");
                        socket->disconnectFromHost();
                    });
                });
            }
        });
        QList<RemoteFileItem> items;
        for (int i=0;i<qMax(6, limit + 2);++i) {
            RemoteFileItem item; item.relativePath = QString::number(i);
            item.url = QUrl(QString("http://127.0.0.1:%1/%2").arg(server.serverPort()).arg(i));
            item.size=3; items.append(item);
        }
        DownloadManager manager;
        QSignalSpy done(&manager, &DownloadManager::allFinished);
        manager.start(items, dir.path(), true, limit);
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 15000);
        QCOMPARE(manager.statistics().finishedFiles, int(items.size()));
        QCOMPARE(peak, limit);
        for (const auto &item : items) {
            QFile file(dir.filePath(item.relativePath)); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("abc"));
        }
    }
    void scanSizes() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&]() {
            while (server.hasPendingConnections()) {
                auto *socket = server.nextPendingConnection();
                connect(socket, &QTcpSocket::readyRead, socket, [socket]() {
                    if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) return;
                    const auto request = socket->readAll();
                    QByteArray body = "<pre><a href=\"a.bin\">a.bin</a> 2026-12-01 12:30 12345\n"
                        "<a href=\"b.bin\">b.bin</a> 2026-12-01 12:30 1.5M\n"
                        "<a href=\"c.bin\">c.bin</a>\n</pre>"
                        "<table><tr><td><a href=\"d.bin\">d.bin</a></td><td>2026-12-01</td><td>42 KB</td></tr></table>";
                    if (request.startsWith("HEAD ")) socket->write("HTTP/1.1 200 OK\r\nContent-Length: 77\r\nConnection: close\r\n\r\n");
                    else socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
        RemoteScanner scanner;
        QList<RemoteFileItem> items;
        bool done = false;
        connect(&scanner, &RemoteScanner::scanFinished, &scanner, [&](const QList<RemoteFileItem> &result) { items = result; done = true; });
        scanner.scan(QUrl(QString("http://127.0.0.1:%1/").arg(server.serverPort())));
        QTRY_VERIFY_WITH_TIMEOUT(done, 15000);
        QCOMPARE(items.size(), 4);
        QCOMPARE(items[0].size, qint64(12345));
        QCOMPARE(items[1].size, qint64(1572864));
        QCOMPARE(items[2].size, qint64(77));
        QCOMPARE(items[3].size, qint64(43008));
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
