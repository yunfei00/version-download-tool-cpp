#pragma once

#include <QSaveFile>
#include <QTimer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>

#include "RemoteFileItem.h"

class DownloadTask : public QObject {
    Q_OBJECT
public:
    DownloadTask(const RemoteFileItem &item, const QString &localRoot, QNetworkAccessManager *network, QObject *parent = nullptr, bool verifySsl = true);

    void start();
    void cancel();

signals:
    void logMessage(const QString &message);
    void progressChanged(int percent);
    void bytesReceivedDelta(qint64 delta);
    void finished(bool ok, const QString &message, bool skipped);

private:
    RemoteFileItem m_item;
    QString m_localRoot;
    QNetworkReply *m_reply = nullptr;
    QSaveFile *m_outputFile = nullptr;
    int m_attempt = 0;
    QString m_writeError;
    void drain();
    bool m_headChecked = false;
    QTimer *m_retryTimer = nullptr;
    QNetworkAccessManager *m_manager = nullptr;
    qint64 m_lastReceived = 0;
    bool m_canceled = false;
    bool m_verifySsl = true;
};
