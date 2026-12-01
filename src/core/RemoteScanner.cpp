#include "RemoteScanner.h"

#include <QNetworkReply>
#include <QSslError>
#include <QRegularExpression>
#include <limits>

namespace {
QString normalizeHref(const QString &href) {
    return href.section('#', 0, 0).section('?', 0, 0).trimmed();
}

bool shouldSkipHref(const QString &href) {
    if (href.isEmpty()) return true;
    if (href.startsWith('#') || href.startsWith('?')) return true;
    if (href == QStringLiteral("../") || href == QStringLiteral("..")) return true;
    if (href.contains(QStringLiteral("?C="), Qt::CaseInsensitive)) return true;
    return false;
}
}

RemoteScanner::RemoteScanner(QObject *parent) : QObject(parent) {}

void RemoteScanner::scan(const QUrl &baseUrl, bool verifySsl) {
    verifySsl_ = verifySsl;
    network_.clearAccessCache();
    items_.clear();
    nextSizeIndex_ = 0;
    activeSizeRequests_ = 0;
    pendingDirs_.clear();
    visitedDirs_.clear();

    baseUrl_ = baseUrl;
    if (!baseUrl_.path().endsWith('/')) {
        QString path = baseUrl_.path();
        path.append('/');
        baseUrl_.setPath(path);
    }

    emit logMessage(QStringLiteral("开始扫描：%1").arg(baseUrl_.toString()));
    pendingDirs_.enqueue({baseUrl_, QString()});
    requestNextDirectory();
}

void RemoteScanner::requestNextDirectory() {
    if (pendingDirs_.isEmpty()) {
        resolveFileSizes();
        return;
    }

    const PendingDir dir = pendingDirs_.dequeue();
    const QString dirKey = dir.url.toString(QUrl::RemoveFragment | QUrl::NormalizePathSegments);
    if (visitedDirs_.contains(dirKey)) {
        requestNextDirectory();
        return;
    }
    visitedDirs_.insert(dirKey);

    QNetworkRequest request(dir.url);
    request.setTransferTimeout(30000);
    auto *reply = network_.get(request);
    connect(reply, &QNetworkReply::sslErrors, this, [this, reply](const QList<QSslError> &errors) {
        for (const auto &error : errors) emit logMessage(QStringLiteral("SSL: %1").arg(error.errorString()));
        if (!verifySsl_) reply->ignoreSslErrors();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, dir]() {
        if (reply->error() != QNetworkReply::NoError) {
            emit logMessage(QStringLiteral("扫描目录失败：%1，原因：%2").arg(dir.url.toString(), reply->errorString()));
            const auto error = reply->errorString();
            reply->deleteLater();
            pendingDirs_.clear();
            emit scanFailed(error);
            return;
        }

        const QByteArray content = reply->readAll();
        reply->deleteLater();
        handleDirectoryResponse(dir.url, dir.relativePrefix, content);
        requestNextDirectory();
    });
}

void RemoteScanner::handleDirectoryResponse(const QUrl &dirUrl, const QString &relativePrefix, const QByteArray &content) {
    const QString html = QString::fromUtf8(content);
    static const QRegularExpression rowRegex(
        QStringLiteral(R"(<a\s+[^>]*href\s*=\s*["']([^"']+)["'][^>]*>([^<]*)</a>([^\n\r<]*)?)"),
        QRegularExpression::CaseInsensitiveOption);

    QRegularExpressionMatchIterator it = rowRegex.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        const QString href = match.captured(1).trimmed();
        if (shouldSkipHref(href)) {
            continue;
        }

        const QString cleaned = normalizeHref(href);
        if (cleaned.isEmpty() || cleaned == QStringLiteral(".") || cleaned == QStringLiteral("..")) {
            continue;
        }

        const QUrl resolved = dirUrl.resolved(QUrl(href));
        if (!resolved.isValid()) {
            continue;
        }
        if (resolved.scheme() != QStringLiteral("http") && resolved.scheme() != QStringLiteral("https")) {
            continue;
        }
        if (resolved.host().compare(baseUrl_.host(), Qt::CaseInsensitive) != 0
            || resolved.port(baseUrl_.port()) != baseUrl_.port(resolved.port())) {
            continue;
        }

        if (resolved.scheme() != baseUrl_.scheme() || !resolved.path().startsWith(baseUrl_.path())) continue;
        if (isLikelyDirectoryLink(cleaned)) {
            QString dirName = cleaned;
            if (dirName.endsWith('/')) dirName.chop(1);
            dirName = dirName.section('/', -1);
            pendingDirs_.enqueue({resolved, relativePrefix + dirName + '/'});
            continue;
        }

        RemoteFileItem item;
        item.url = resolved;
        item.name = cleaned.section('/', -1);
        item.relativePath = relativePrefix + item.name;
        item.size = -1;

        // Apache/nginx preformatted listings and HTML table listings.
        QString trailing = match.captured(3);
        const int afterAnchor = match.capturedEnd(2) + 4;
        const QString tail = html.mid(afterAnchor);
        static const QRegularExpression tableEnd(QStringLiteral(R"(</tr\s*>)"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression nextAnchor(QStringLiteral(R"(<a\s)"), QRegularExpression::CaseInsensitiveOption);
        const auto rowEnd = tableEnd.match(tail);
        const auto next = nextAnchor.match(tail);
        if (rowEnd.hasMatch() && (!next.hasMatch() || rowEnd.capturedStart() < next.capturedStart())) {
            trailing = tail.left(rowEnd.capturedStart());
            trailing.replace(QRegularExpression(QStringLiteral("<[^>]+>")), QStringLiteral(" "));
        }
        trailing.replace(QStringLiteral("&nbsp;"), QStringLiteral(" "));
        static const QRegularExpression sizeRegex(
            QStringLiteral(R"((?:^|\s)(\d+(?:\.\d+)?)\s*([KMGT](?:i?B)?|B)?\s*$)"),
            QRegularExpression::CaseInsensitiveOption);
        const auto sizeMatch = sizeRegex.match(trailing);
        if (sizeMatch.hasMatch()) {
            const QString token = sizeMatch.captured(1);
            const QString unit = sizeMatch.captured(2).toUpper();
            // Unitless integer is bytes; reject unitless decimal and timestamp fragments.
            if (!unit.isEmpty() || !token.contains('.')) {
                double value = token.toDouble();
                if (unit.startsWith('K')) value *= 1024.0;
                else if (unit.startsWith('M')) value *= 1048576.0;
                else if (unit.startsWith('G')) value *= 1073741824.0;
                else if (unit.startsWith('T')) value *= 1099511627776.0;
                if (value >= 0 && value < double(std::numeric_limits<qint64>::max()))
                    item.size = static_cast<qint64>(value);
            }
        }

        items_.append(item);
    }
}

void RemoteScanner::resolveFileSizes() {
    while (activeSizeRequests_ < 4 && nextSizeIndex_ < items_.size()) {
        const int index = nextSizeIndex_++;
        if (items_[index].size >= 0) continue;
        ++activeSizeRequests_;
        QNetworkRequest request(items_[index].url);
        request.setTransferTimeout(10000);
        request.setRawHeader("Accept-Encoding", "identity");
        auto *reply = network_.head(request);
        connect(reply, &QNetworkReply::sslErrors, this, [this, reply](const QList<QSslError> &errors) {
            for (const auto &error : errors) emit logMessage(error.errorString());
            if (!verifySsl_) reply->ignoreSslErrors();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, index]() {
            bool ok = false;
            const auto size = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong(&ok);
            if (reply->error() == QNetworkReply::NoError &&
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 && ok && size >= 0)
                items_[index].size = size;
            reply->deleteLater();
            --activeSizeRequests_;
            resolveFileSizes();
        });
    }
    if (activeSizeRequests_ == 0 && nextSizeIndex_ >= items_.size()) {
        emit logMessage(QStringLiteral("扫描完成，发现文件数量：%1").arg(items_.size()));
        emit scanFinished(items_);
    }
}

bool RemoteScanner::isLikelyDirectoryLink(const QString &href) {
    return href.endsWith('/');
}
