#include "DownloadTask.h"
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QCryptographicHash>
#include <QSettings>
#include <QDateTime>
#include <QNetworkRequest>
#include <QSslError>
#include <QRegularExpression>

DownloadTask::DownloadTask(const RemoteFileItem &item, const QString &localRoot, QNetworkAccessManager *network, QObject *parent, bool verifySsl)
    : QObject(parent), m_item(item), m_localRoot(localRoot), m_manager(network), m_verifySsl(verifySsl) {}

void DownloadTask::start() {
    if (m_canceled) { emit finished(false, QStringLiteral("下载已停止"), false); return; }
    const QString relative = m_item.relativePath;
    const auto parts = relative.split('/');
    QString target = QFileInfo(m_localRoot).canonicalFilePath();
    if (target.isEmpty() || QDir::isAbsolutePath(relative) || relative.contains(QRegularExpression(QStringLiteral("[\\\\:*?<>|]")))) {
        emit finished(false, QStringLiteral("不安全的下载路径"), false); return;
    }
    for (const auto &part : parts) {
        if (part.isEmpty() || part == "." || part == ".." || part.endsWith('.') || part.endsWith(' ')) {
            emit finished(false, QStringLiteral("不安全的下载路径"), false); return;
        }
        target = QDir(target).filePath(part);
        if (QFileInfo(target).isSymLink()) {
            emit finished(false, QStringLiteral("拒绝符号链接路径"), false); return;
        }
    }
    if (!QDir().mkpath(QFileInfo(target).path())) {
        emit finished(false, QStringLiteral("创建目录失败"), false); return;
    }
    // Only skip files previously committed by this tool with matching URL, strong ETag and local metadata.
    const QString key = QStringLiteral("verified/") + QString::fromLatin1(QCryptographicHash::hash(target.toUtf8(), QCryptographicHash::Sha256).toHex());
    if (!m_headChecked && QFileInfo(target).isFile()) {
        m_headChecked = true;
        QNetworkRequest head(m_item.url);
        head.setTransferTimeout(30000);
        head.setRawHeader("Accept-Encoding", "identity");
        m_reply = m_manager->head(head);
        connect(m_reply, &QNetworkReply::sslErrors, this, [this](const QList<QSslError> &errors) {
            for (const auto &error : errors) emit logMessage(error.errorString());
            if (!m_verifySsl) m_reply->ignoreSslErrors();
        });
        connect(m_reply, &QNetworkReply::finished, this, [this, target, key]() {
            auto *reply = m_reply; m_reply = nullptr;
            QSettings settings(QStringLiteral("VersionDownloadTool"), QStringLiteral("VersionDownloadTool"));
            const QFileInfo info(target);
            const auto tag = reply->rawHeader("ETag");
            const auto length = reply->header(QNetworkRequest::ContentLengthHeader);
            const bool same = !m_canceled && reply->error() == QNetworkReply::NoError
                && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200
                && !tag.isEmpty() && !tag.startsWith("W/") && length.isValid()
                && length.toLongLong() == info.size()
                && settings.value(key + "/url").toString() == m_item.url.toString()
                && settings.value(key + "/etag").toByteArray() == tag
                && settings.value(key + "/mtime").toLongLong() == info.lastModified().toMSecsSinceEpoch();
            reply->deleteLater();
            if (same) { emit finished(true, QStringLiteral("已验证的文件未变化"), true); }
            else start();
        });
        return;
    }
    ++m_attempt;
    m_lastReceived = 0;
    m_writeError.clear();
    m_outputFile = new QSaveFile(target, this);
    m_outputFile->setDirectWriteFallback(false);
    if (!m_outputFile->open(QIODevice::WriteOnly)) {
        const auto error = m_outputFile->errorString();
        m_outputFile->deleteLater(); m_outputFile = nullptr;
        emit finished(false, error, false); return;
    }
    QNetworkRequest request(m_item.url);
    request.setTransferTimeout(30000);
    request.setRawHeader("Accept-Encoding", "identity");
    m_reply = m_manager->get(request);
    connect(m_reply, &QNetworkReply::sslErrors, this, [this](const QList<QSslError> &errors) {
        for (const auto &error : errors) emit logMessage(QStringLiteral("SSL: %1").arg(error.errorString()));
        if (!m_verifySsl) m_reply->ignoreSslErrors();
    });
    connect(m_reply, &QNetworkReply::readyRead, this, [this]() { drain(); if (!m_writeError.isEmpty() && m_reply) m_reply->abort(); });
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (total > 0) emit progressChanged(int(double(received) * 100 / total));
    });
    connect(m_reply, &QNetworkReply::finished, this, [this, target, key]() {
        drain();
        auto *reply = m_reply;
        m_reply = nullptr;
        const auto code = reply->error();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto length = reply->header(QNetworkRequest::ContentLengthHeader);
        QString error = m_writeError;
        if (m_canceled) error = QStringLiteral("下载已停止");
        else if (error.isEmpty() && code != QNetworkReply::NoError) error = reply->errorString();
        else if (error.isEmpty() && status != 200) error = QStringLiteral("HTTP %1").arg(status);
        else if (error.isEmpty() && length.isValid() && length.toLongLong() != m_lastReceived) error = QStringLiteral("文件长度不匹配");
        bool retry = !m_canceled && m_writeError.isEmpty() && (code == QNetworkReply::TimeoutError || code == QNetworkReply::RemoteHostClosedError || code == QNetworkReply::TemporaryNetworkFailureError || code == QNetworkReply::ConnectionRefusedError || status >= 500);
        if (error.isEmpty() && !m_outputFile->commit()) { error = m_outputFile->errorString(); retry = false; }
        if (!error.isEmpty()) m_outputFile->cancelWriting();
        m_outputFile->deleteLater(); m_outputFile = nullptr;
        if (error.isEmpty()) {
            QSettings settings(QStringLiteral("VersionDownloadTool"), QStringLiteral("VersionDownloadTool"));
            settings.setValue(key + "/url", m_item.url.toString());
            settings.setValue(key + "/etag", reply->rawHeader("ETag"));
            settings.setValue(key + "/mtime", QFileInfo(target).lastModified().toMSecsSinceEpoch());
        }
        reply->deleteLater();
        if (error.isEmpty()) { emit progressChanged(100); emit finished(true, QStringLiteral("下载完成"), false); return; }
        emit bytesReceivedDelta(-m_lastReceived);
        if (retry && m_attempt < 4) {
            emit logMessage(QStringLiteral("重试 %1/3：%2").arg(m_attempt).arg(error));
            emit progressChanged(0);
            if (!m_retryTimer) {
                m_retryTimer = new QTimer(this);
                m_retryTimer->setSingleShot(true);
                connect(m_retryTimer, &QTimer::timeout, this, &DownloadTask::start);
            }
            m_retryTimer->start(1000 * m_attempt);
        } else emit finished(false, error, false);
    });
}

void DownloadTask::drain() {
    if (!m_reply || !m_outputFile || !m_writeError.isEmpty()) return;
    const auto bytes = m_reply->readAll();
    if (bytes.isEmpty()) return;
    if (m_outputFile->write(bytes) != bytes.size()) { m_writeError = m_outputFile->errorString(); return; }
    m_lastReceived += bytes.size();
    emit bytesReceivedDelta(bytes.size());
}

void DownloadTask::cancel() {
    m_canceled = true;
    if (m_reply) m_reply->abort();
    else if (m_retryTimer && m_retryTimer->isActive()) { m_retryTimer->stop(); emit finished(false, QStringLiteral("下载已停止"), false); }
}
