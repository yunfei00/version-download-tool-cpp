#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QHash>
#include <QSet>
#include <QElapsedTimer>
#include <QTimer>

#include "RemoteFileItem.h"

class DownloadTask;

class DownloadManager : public QObject {
    Q_OBJECT
public:
    static constexpr int MaxConcurrency = 64;
    struct Statistics {
        int totalFiles = 0;
        int finishedFiles = 0;
        int failedFiles = 0;
        int skippedFiles = 0;
        int stoppedFiles = 0;
        int activeFiles = 0;
        qint64 totalKnownBytes = 0;
        qint64 downloadedBytes = 0;
        qint64 currentSpeedBytesPerSecond = 0;
        qint64 elapsedSeconds = 0;
        qint64 estimatedRemainingSeconds = -1;
    };

    explicit DownloadManager(QObject *parent = nullptr);

    void start(const QList<RemoteFileItem> &items, const QString &localRoot, bool verifySsl = true, int concurrency = 4);
    void stop();
    bool isDownloading() const;
    Statistics statistics() const;

signals:
    void logMessage(const QString &message);
    void rowStatusChanged(int row, const QString &status, int progress);
    void currentRowChanged(int row);
    void rowSpeedChanged(int row, qint64 bytesPerSecond);
    void allFinished();
    void statisticsChanged(const DownloadManager::Statistics &stats);

private:
    void startNext();
    void resetStatistics();
    void updateStatisticsTick();
    void emitStatistics();

    QList<QNetworkAccessManager *> networks_;
    QHash<QNetworkAccessManager *, int> networkLoads_;
    QList<RemoteFileItem> items_;
    QString localRoot_;
    int currentIndex_ = -1;
    bool stopped_ = false;
    QHash<int, DownloadTask *> active_;
    QSet<QString> destinations_;
    QHash<int,int> progress_;
    QHash<int,qint64> rowBytes_;
    bool running_ = false;
    bool verifySsl_ = true;
    int concurrency_ = 4;
    Statistics stats_;
    QTimer statsTimer_;
    QElapsedTimer elapsedTimer_;
    qint64 bytesSinceLastTick_ = 0;
};
