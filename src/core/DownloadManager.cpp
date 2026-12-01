#include "DownloadManager.h"

#include "DownloadTask.h"
#include <QDir>

DownloadManager::DownloadManager(QObject *parent) : QObject(parent) {}

bool DownloadManager::isDownloading() const { return running_; }

DownloadManager::Statistics DownloadManager::statistics() const { return stats_; }

void DownloadManager::start(const QList<RemoteFileItem> &items, const QString &localRoot, bool verifySsl, int concurrency) {
    if (running_) return;
    running_ = true;
    verifySsl_ = verifySsl;
    concurrency_ = qBound(1, concurrency, MaxConcurrency);
    // Qt HTTP/1.x permits six simultaneous requests per host per manager.
    // Pool managers and assign each at most six active file tasks.
    const int poolSize = (qMin(concurrency_, int(items.size())) + 5) / 6;
    while (networks_.size() < poolSize)
        networks_.append(new QNetworkAccessManager(this));
    networkLoads_.clear();
    for (auto *network : networks_) network->clearAccessCache();
    items_ = items;
    localRoot_ = localRoot;
    currentIndex_ = -1;
    stopped_ = false;
    resetStatistics();
    destinations_.clear();
    progress_.clear();
    rowBytes_.clear();
    stats_.totalFiles = items_.size();
    for (int i = 0; i < items_.size(); ++i) {
        const RemoteFileItem &item = items_.at(i);
        if (item.size >= 0) {
            stats_.totalKnownBytes += item.size;
        }
    }
    elapsedTimer_.start();
    connect(&statsTimer_, &QTimer::timeout, this, &DownloadManager::updateStatisticsTick, Qt::UniqueConnection);
    statsTimer_.start(1000);
    emitStatistics();
    startNext();
}

void DownloadManager::stop() {
    stopped_ = true;
    const auto tasks = active_.values();
    for (auto *task : tasks) task->cancel();
    startNext();
    emit logMessage(QStringLiteral("收到停止下载请求"));
}

void DownloadManager::startNext() {
    if (!running_) return;
    while (!stopped_ && active_.size() < concurrency_ && currentIndex_ + 1 < items_.size()) {
        const int row = ++currentIndex_;
        const auto key = QDir::cleanPath(items_[row].relativePath).toCaseFolded();
        if (destinations_.contains(key)) {
            ++stats_.failedFiles;
            emit rowStatusChanged(row, QStringLiteral("失败"), 0);
            emit logMessage(QStringLiteral("重复目标路径：%1").arg(key));
            continue;
        }
        destinations_.insert(key);
        QNetworkAccessManager *network = nullptr;
        for (auto *candidate : networks_) {
            if (networkLoads_.value(candidate) < 6) { network = candidate; break; }
        }
        Q_ASSERT(network);
        ++networkLoads_[network];
        auto *task = new DownloadTask(items_[row], localRoot_, network, this, verifySsl_);
        active_.insert(row, task);
        emit currentRowChanged(row);
        emit rowStatusChanged(row, QStringLiteral("下载中"), 0);
        emit logMessage(QStringLiteral("开始下载：%1").arg(items_[row].relativePath));
        connect(task, &DownloadTask::logMessage, this, &DownloadManager::logMessage);
        connect(task, &DownloadTask::progressChanged, this, [this, row](int progress) {
            progress_[row] = progress;
        });
        connect(task, &DownloadTask::bytesReceivedDelta, this, [this, row](qint64 delta) {
            stats_.downloadedBytes += delta;
            if (delta > 0) { bytesSinceLastTick_ += delta; rowBytes_[row] += delta; }
        });
        connect(task, &DownloadTask::finished, this, [this, row, task, network](bool ok, const QString &msg, bool skipped) {
            if (skipped) {
                ++stats_.skippedFiles;
                if (items_[row].size > 0) stats_.downloadedBytes += items_[row].size;
            }
            if (ok) ++stats_.finishedFiles;
            else if (!stopped_) ++stats_.failedFiles;
            else ++stats_.stoppedFiles;
            progress_.remove(row);
            rowBytes_.remove(row);
            emit rowSpeedChanged(row, 0);
            emit rowStatusChanged(row, skipped ? QStringLiteral("已存在") : ok ? QStringLiteral("完成") : stopped_ ? QStringLiteral("已停止") : QStringLiteral("失败"), ok ? 100 : 0);
            emit logMessage(QStringLiteral("%1：%2").arg(items_[row].relativePath, msg));
            active_.remove(row);
            --networkLoads_[network];
            task->deleteLater();
            emitStatistics();
            QTimer::singleShot(0, this, &DownloadManager::startNext);
        });
        QTimer::singleShot(0, task, &DownloadTask::start);
    }
    if (active_.isEmpty() && (stopped_ || currentIndex_ + 1 >= items_.size())) {
        if (stopped_) {
            for (int row = currentIndex_ + 1; row < items_.size(); ++row) {
                ++stats_.stoppedFiles;
                emit rowStatusChanged(row, QStringLiteral("已停止"), 0);
            }
        }
        running_ = false;
        statsTimer_.stop();
        updateStatisticsTick();
        emit allFinished();
    }
}

void DownloadManager::resetStatistics() {
    stats_ = Statistics{};
    bytesSinceLastTick_ = 0;
}

void DownloadManager::updateStatisticsTick() {
    for (auto it = progress_.cbegin(); it != progress_.cend(); ++it) emit rowStatusChanged(it.key(), QStringLiteral("下载中"), it.value());
    for (auto it = active_.cbegin(); it != active_.cend(); ++it) emit rowSpeedChanged(it.key(), rowBytes_.value(it.key()));
    rowBytes_.clear();
    stats_.elapsedSeconds = elapsedTimer_.isValid() ? elapsedTimer_.elapsed() / 1000 : 0;
    stats_.currentSpeedBytesPerSecond = bytesSinceLastTick_;
    bytesSinceLastTick_ = 0;
    if (stats_.totalKnownBytes > 0 && stats_.currentSpeedBytesPerSecond > 0 && stats_.downloadedBytes <= stats_.totalKnownBytes) {
        stats_.estimatedRemainingSeconds = (stats_.totalKnownBytes - stats_.downloadedBytes) / stats_.currentSpeedBytesPerSecond;
    } else {
        stats_.estimatedRemainingSeconds = -1;
    }
    emitStatistics();
}

void DownloadManager::emitStatistics() { stats_.activeFiles = active_.size(); emit statisticsChanged(stats_); }
