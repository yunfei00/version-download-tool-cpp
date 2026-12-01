#include "mainwindow.h"

#include <QDateTime>
#include <QComboBox>
#include <QCloseEvent>
#include <QMessageBox>
#include <QDesktopServices>
#include <QStandardPaths>
#include <QFile>
#include <QCheckBox>
#include <QSpinBox>
#include <QSignalBlocker>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QProgressBar>
#include <QGroupBox>
#include <QSettings>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include "core/DownloadManager.h"
#include "core/RemoteFileItem.h"
#include "core/RemoteScanner.h"
#include "ui/DownloadTableModel.h"

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setupUi();
    loadSettings();

    scanner_ = new RemoteScanner(this);
    downloader_ = new DownloadManager(this);

    connect(scanner_, &RemoteScanner::logMessage, this, &MainWindow::appendLog);
    connect(scanner_, &RemoteScanner::scanFailed, this, [this](const QString &error) {
        autoStartDownloadAfterScan_ = false;
        applyState(UiState::Failed);
        appendLog(error);
    });
    connect(scanner_, &RemoteScanner::scanFinished, this, [this](const QList<RemoteFileItem> &items) {
        model_->setItems(items);
        applyState(UiState::Ready);
        if (items.isEmpty()) { autoStartDownloadAfterScan_ = false; return; }
        if (autoStartDownloadAfterScan_) {
            autoStartDownloadAfterScan_ = false;
            startDownload();
        }
    });

    connect(downloader_, &DownloadManager::logMessage, this, &MainWindow::appendLog);
    connect(downloader_, &DownloadManager::rowSpeedChanged, this, [this](int row, qint64 speed) { model_->updateSpeed(retryRows_.isEmpty() ? row : retryRows_.value(row, -1), speed); });
    connect(downloader_, &DownloadManager::rowStatusChanged, this, [this](int row, const QString &status, int progress) {
        model_->updateRow(retryRows_.isEmpty() ? row : retryRows_.value(row, -1), status, progress);
    });
    connect(downloader_, &DownloadManager::currentRowChanged, this, [this](int row) {
        if (!retryRows_.isEmpty()) row = retryRows_.value(row, -1);
        model_->setCurrentRow(row);
        fileTable_->selectRow(row);
        fileTable_->scrollTo(model_->index(row, 0), QAbstractItemView::PositionAtCenter);
    });
    connect(downloader_, &DownloadManager::statisticsChanged, this, &MainWindow::updateStatsUi);
    connect(downloader_, &DownloadManager::allFinished, this, [this]() {
        retryRows_.clear();
        model_->setCurrentRow(-1);
        applyState(UiState::Finished);
    });
    applyState(UiState::Idle);
}

MainWindow::~MainWindow() { saveSettings(); }

void MainWindow::setupUi() {
    setWindowTitle(QStringLiteral("版本下载工具"));
    resize(1100, 700);

    auto *central = new QWidget(this);
    setCentralWidget(central);

    auto *mainLayout = new QVBoxLayout(central);

    auto *configGroup = new QGroupBox(QStringLiteral("下载配置"), central);
    auto *configLayout = new QVBoxLayout(configGroup);

    auto *remoteLabel = new QLabel(QStringLiteral("远程版本地址"), configGroup);
    remoteHistory_ = new QComboBox(configGroup);
    remoteHistory_->setEditable(true);
    remoteUrlEdit_ = remoteHistory_->lineEdit();
    remoteHistory_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    remoteHistory_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    remoteHistory_->setMinimumContentsLength(12);
    remoteHistory_->setMinimumHeight(36);
    remoteUrlEdit_->setMinimumWidth(0);
    remoteUrlEdit_->setMinimumHeight(0);
    remoteUrlEdit_->setPlaceholderText(QStringLiteral("http://server/releases/version/"));
    remoteUrlEdit_->setCursorMoveStyle(Qt::LogicalMoveStyle);

    auto *localLabel = new QLabel(QStringLiteral("本地保存目录"), configGroup);
    localHistory_ = new QComboBox(configGroup);
    localHistory_->setEditable(true);
    localDirEdit_ = localHistory_->lineEdit();
    localHistory_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    localHistory_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    localHistory_->setMinimumContentsLength(12);
    localHistory_->setMinimumHeight(36);
    localDirEdit_->setMinimumWidth(0);
    localDirEdit_->setMinimumHeight(0);
    localDirEdit_->setPlaceholderText(QStringLiteral("D:/downloads/version/"));
    chooseDirButton_ = new QPushButton(QStringLiteral("选择目录"), configGroup);
    chooseDirButton_->setMinimumHeight(36);

    auto *localRowLayout = new QHBoxLayout();
    localRowLayout->addWidget(localHistory_, 1);
    localRowLayout->addWidget(chooseDirButton_);

    scanButton_ = new QPushButton(QStringLiteral("扫描"), configGroup);
    downloadButton_ = new QPushButton(QStringLiteral("开始下载"), configGroup);
    stopButton_ = new QPushButton(QStringLiteral("停止下载"), configGroup);
    clearButton_ = new QPushButton(QStringLiteral("清空"), configGroup);

    auto *actionRowLayout = new QHBoxLayout();
    actionRowLayout->addWidget(scanButton_);
    actionRowLayout->addWidget(downloadButton_);
    actionRowLayout->addWidget(stopButton_);
    actionRowLayout->addWidget(clearButton_);
    retryButton_ = new QPushButton(QStringLiteral("重试失败文件"), configGroup);
    actionRowLayout->addWidget(retryButton_);
    connect(retryButton_, &QPushButton::clicked, this, [this]() {
        if (downloader_->isDownloading() || state_ == UiState::Scanning) return;
        QList<RemoteFileItem> failed;
        retryRows_.clear();
        const auto items = model_->items();
        for (int i = 0; i < items.size(); ++i) if (items[i].status == QStringLiteral("失败")) {
            failed.append(items[i]); retryRows_.append(i);
        }
        if (failed.isEmpty()) return;
        applyState(UiState::Downloading);
        downloader_->start(failed, localDirEdit_->text().trimmed(), verifySsl_->isChecked(), concurrency_->value());
    });
    actionRowLayout->addStretch();

    configLayout->addWidget(remoteLabel);
    configLayout->addWidget(remoteHistory_);
    configLayout->addWidget(localLabel);
    configLayout->addLayout(localRowLayout);
    auto *options = new QHBoxLayout;
    verifySsl_ = new QCheckBox(QStringLiteral("验证 SSL 证书"), configGroup);
    verifySsl_->setToolTip(QStringLiteral("关闭校验可能导致中间人攻击，仅用于可信内部服务器"));
    concurrency_ = new QSpinBox(configGroup);
    concurrency_->setRange(1, DownloadManager::MaxConcurrency);
    concurrency_->setMinimumWidth(100);
    concurrency_->setMinimumHeight(30);
    options->addWidget(verifySsl_);
    options->addWidget(new QLabel(QStringLiteral("并发文件数"), configGroup));
    options->addWidget(concurrency_);
    options->addStretch();
    configLayout->addLayout(options);
    configLayout->addLayout(actionRowLayout);
    connect(verifySsl_, &QCheckBox::toggled, this, [this](bool checked) {
        saveSettings();
        if (!checked) appendLog(QStringLiteral("警告：SSL 证书校验已关闭，仅用于可信内部服务器"));
    });
    connect(concurrency_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) { saveSettings(); });

    model_ = new DownloadTableModel(this);
    fileTable_ = new QTableView(central);
    fileTable_->setModel(model_);
    fileTable_->verticalHeader()->setVisible(false);
    fileTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    fileTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    fileTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fileTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    fileTable_->horizontalHeader()->setStretchLastSection(true);

    logOutput_ = new QPlainTextEdit(central);
    logOutput_->setReadOnly(true);
    statsLabel_ = new QLabel(central);
    overallProgress_ = new QProgressBar(central);
    overallProgress_->setRange(0, 100);

    mainLayout->addWidget(configGroup);
    mainLayout->addWidget(fileTable_, 3);
    mainLayout->addWidget(statsLabel_);
    mainLayout->addWidget(overallProgress_);
    mainLayout->addWidget(logOutput_, 1);

    logOutput_->setMaximumBlockCount(3000);
    connect(remoteUrlEdit_, &QLineEdit::editingFinished, this, &MainWindow::saveSettings);
    connect(localDirEdit_, &QLineEdit::editingFinished, this, &MainWindow::saveSettings);
    auto *openDir = new QPushButton(QStringLiteral("打开保存目录"), configGroup);
    actionRowLayout->addWidget(openDir);
    connect(openDir, &QPushButton::clicked, this, [this]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(localDirEdit_->text()));
    });
    connect(chooseDirButton_, &QPushButton::clicked, this, &MainWindow::chooseDirectory);
    connect(scanButton_, &QPushButton::clicked, this, &MainWindow::scanVersions);
    connect(downloadButton_, &QPushButton::clicked, this, &MainWindow::startDownload);
    connect(stopButton_, &QPushButton::clicked, this, &MainWindow::stopDownload);
    connect(clearButton_, &QPushButton::clicked, this, &MainWindow::clearListAndLog);
}

void MainWindow::appendLog(const QString &message) {
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss"));
    const auto line = QStringLiteral("[%1] %2").arg(ts, message);
    logOutput_->appendPlainText(line);
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (QDir().mkpath(dir)) {
        QFile log(QDir(dir).filePath("download.log"));
        if (log.open(QIODevice::Append)) log.write((line + '\n').toUtf8());
    }
}

void MainWindow::chooseDirectory() {
    const QString selected = QFileDialog::getExistingDirectory(this, QStringLiteral("选择保存目录"), localDirEdit_->text());
    if (!selected.isEmpty()) { localDirEdit_->setText(selected); saveSettings(); }
}

void MainWindow::scanVersions() {
    QUrl url;
    if (!validateInputs(&url)) return;
    autoStartDownloadAfterScan_ = false;
    model_->setItems({});
    applyState(UiState::Scanning);
    saveSettings();
    scanner_->scan(url, verifySsl_->isChecked());
}

void MainWindow::startDownload() {
    QUrl url;
    if (!validateInputs(&url)) return;
    const QString dir = localDirEdit_->text().trimmed();
    if (state_ == UiState::Downloading || state_ == UiState::Scanning) {
        appendLog(QStringLiteral("当前流程正在执行，请勿重复启动"));
        return;
    }
    if (!QDir().mkpath(dir)) {
        appendLog(QStringLiteral("无法创建目录：%1").arg(dir));
        return;
    }
    if (model_->items().isEmpty() || state_ == UiState::Finished || state_ == UiState::Idle || state_ == UiState::Failed) {
        autoStartDownloadAfterScan_ = true;
        model_->setItems({});
        applyState(UiState::Scanning);
        saveSettings();
    scanner_->scan(url, verifySsl_->isChecked());
        return;
    }
    applyState(UiState::Downloading);
    saveSettings();
    downloader_->start(model_->items(), dir, verifySsl_->isChecked(), concurrency_->value());
}

void MainWindow::stopDownload() {
    applyState(UiState::Stopping);
    downloader_->stop();
}

void MainWindow::clearListAndLog() {
    model_->setItems({});
    model_->setCurrentRow(-1);
    logOutput_->clear();
    overallProgress_->setValue(0);
    statsLabel_->clear();
}

bool MainWindow::validateInputs(QUrl *urlOut) {
    const QString text = remoteUrlEdit_->text().trimmed();
    const QString dir = localDirEdit_->text().trimmed();
    remoteUrlEdit_->setText(text);
    localDirEdit_->setText(dir);
    if (text.isEmpty()) { appendLog(QStringLiteral("参数错误：远程地址为空")); return false; }
    if (dir.isEmpty()) { appendLog(QStringLiteral("参数错误：本地目录为空")); return false; }
    QUrl url = QUrl::fromUserInput(text);
    if (!url.isValid() || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https"))) {
        appendLog(QStringLiteral("参数错误：请输入有效 HTTP/HTTPS 地址"));
        return false;
    }
    if (urlOut) *urlOut = url;
    return true;
}

void MainWindow::applyState(UiState state) {
    state_ = state;
    const bool busy = state == UiState::Scanning || state == UiState::Downloading || state == UiState::Stopping;
    for (QWidget *widget : QList<QWidget *>{remoteHistory_, localHistory_, retryButton_, chooseDirButton_, scanButton_, downloadButton_, clearButton_, verifySsl_, concurrency_})
        widget->setEnabled(!busy);
    stopButton_->setEnabled(state == UiState::Downloading);
}

void MainWindow::updateStatsUi(const DownloadManager::Statistics &stats) {
    QString totalSize = formatBytes(stats.totalKnownBytes);
    if (stats.totalFiles > 0 && stats.totalKnownBytes >= 0) {
        int unknown = 0;
        const QList<RemoteFileItem> currentItems = model_->items();
        for (int i = 0; i < currentItems.size(); ++i) {
            const RemoteFileItem &item = currentItems.at(i);
            if (item.size < 0) {
                ++unknown;
            }
        }
        if (unknown > 0) totalSize += QStringLiteral(" + %1个未知文件").arg(unknown);
    }
    statsLabel_->setText(QStringLiteral("文件 %1/%2 失败:%3 跳过:%4 | 总大小:%5 | 已下载:%6 | 速度:%7/s | 已用:%8 | 剩余:%9 | 并发:%10 停止:%11")
                             .arg(stats.finishedFiles).arg(stats.totalFiles).arg(stats.failedFiles).arg(stats.skippedFiles)
                             .arg(totalSize).arg(formatBytes(stats.downloadedBytes)).arg(formatBytes(stats.currentSpeedBytesPerSecond))
                             .arg(formatDuration(stats.elapsedSeconds)).arg(stats.estimatedRemainingSeconds >= 0 ? formatDuration(stats.estimatedRemainingSeconds) : QStringLiteral("未知")).arg(stats.activeFiles).arg(stats.stoppedFiles));
    int progress = 0;
    if (stats.totalKnownBytes > 0) progress = static_cast<int>((stats.downloadedBytes * 100) / stats.totalKnownBytes);
    else if (stats.totalFiles > 0) progress = (stats.finishedFiles * 100) / stats.totalFiles;
    overallProgress_->setValue(qBound(0, progress, 100));
}

QString MainWindow::formatBytes(qint64 bytes) {
    if (bytes < 0) return QStringLiteral("未知");
    double value = static_cast<double>(bytes);
    const char *units[] = {"B", "KB", "MB", "GB"};
    int i = 0;
    while (value >= 1024.0 && i < 3) { value /= 1024.0; ++i; }
    return i == 0 ? QStringLiteral("%1 B").arg(static_cast<qint64>(value)) : QStringLiteral("%1 %2").arg(QString::number(value, 'f', 1), units[i]);
}

QString MainWindow::formatDuration(qint64 seconds) {
    if (seconds < 0) {
        return QStringLiteral("未知");
    }

    const qint64 hours = seconds / 3600;
    const qint64 minutes = (seconds % 3600) / 60;
    const qint64 secs = seconds % 60;

    return QStringLiteral("%1:%2:%3")
        .arg(hours, 2, 10, QLatin1Char('0'))
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'));
}

void MainWindow::loadSettings() {
    QSettings s(QStringLiteral("VersionDownloadTool"), QStringLiteral("VersionDownloadTool"));
    const QSignalBlocker sslBlock(verifySsl_);
    const QSignalBlocker concurrencyBlock(concurrency_);
    verifySsl_->setChecked(s.value(QStringLiteral("verifySsl"), true).toBool());
    concurrency_->setValue(s.value(QStringLiteral("concurrency"), 4).toInt());
    remoteHistory_->addItems(s.value(QStringLiteral("remoteHistory")).toStringList());
    localHistory_->addItems(s.value(QStringLiteral("localHistory")).toStringList());
    remoteUrlEdit_->setText(s.value(QStringLiteral("remoteUrl")).toString());
    localDirEdit_->setText(s.value(QStringLiteral("localDir")).toString());
}

void MainWindow::saveSettings() {
    QSettings s(QStringLiteral("VersionDownloadTool"), QStringLiteral("VersionDownloadTool"));
    for (auto *combo : {remoteHistory_, localHistory_}) {
        const auto value = combo->currentText().trimmed();
        QStringList history;
        if (!value.isEmpty()) history.append(value);
        for (int i = 0; i < combo->count() && history.size() < 15; ++i)
            if (!history.contains(combo->itemText(i))) history.append(combo->itemText(i));
        const QSignalBlocker block(combo);
        combo->clear(); combo->addItems(history); combo->setEditText(value);
        s.setValue(combo == remoteHistory_ ? "remoteHistory" : "localHistory", history);
    }
    s.setValue(QStringLiteral("verifySsl"), verifySsl_->isChecked());
    s.setValue(QStringLiteral("concurrency"), concurrency_->value());
    s.setValue(QStringLiteral("remoteUrl"), remoteUrlEdit_->text().trimmed());
    s.setValue(QStringLiteral("localDir"), localDirEdit_->text().trimmed());
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (state_ == UiState::Scanning || downloader_->isDownloading()) {
        QMessageBox::information(this, QStringLiteral("任务运行中"), QStringLiteral("请等待扫描结束或停止下载后再关闭。"));
        event->ignore(); return;
    }
    saveSettings();
    event->accept();
}
