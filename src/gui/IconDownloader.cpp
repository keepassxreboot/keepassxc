/*
 *  Copyright (C) 2023 KeePassXC Team <team@keepassxc.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 or (at your option)
 *  version 3 of the License.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "IconDownloader.h"
#include "core/Config.h"
#include "gui/UrlTools.h"
#include "networking/NetworkManager.h"

#include <QBuffer>
#include <QImageReader>
#include <QNetworkReply>
#include <QRegularExpression>

#define MAX_REDIRECTS 5
#define MAX_FAVICON_BYTES (2 * 1024 * 1024)

namespace
{
    bool isPublicInternetDomain(const QString& host, bool hostIsIp)
    {
        if (host.isEmpty() || hostIsIp || !host.contains('.')) {
            return false;
        }
        const QString lower = host.toLower();
        for (const auto& suffix : {QStringLiteral(".local"),
                                   QStringLiteral(".localdomain"),
                                   QStringLiteral(".internal"),
                                   QStringLiteral(".localhost"),
                                   QStringLiteral(".lan"),
                                   QStringLiteral(".home"),
                                   QStringLiteral(".corp"),
                                   QStringLiteral(".arpa"),
                                   QStringLiteral(".test"),
                                   QStringLiteral(".invalid")}) {
            if (lower.endsWith(suffix)) {
                return false;
            }
        }
        return true;
    }

    bool isSafeHtmlFaviconTarget(const QUrl& resolved, const QUrl& baseUrl)
    {
        if (!resolved.isValid()
            || (resolved.scheme() != QLatin1String("https") && resolved.scheme() != QLatin1String("http"))) {
            return false;
        }
        const QString targetHost = resolved.host().toLower();
        const QString baseHost = baseUrl.host().toLower();
        if (targetHost.isEmpty() || baseHost.isEmpty()) {
            return false;
        }
        if (targetHost == baseHost) {
            return true;
        }
        if (UrlTools::isIpAddress(targetHost) || !isPublicInternetDomain(targetHost, false)) {
            return false;
        }
        const QString baseDomain = UrlTools::getBaseDomainFromUrl(baseUrl.toString()).toLower();
        const QString targetDomain = UrlTools::getBaseDomainFromUrl(resolved.toString()).toLower();
        return !baseDomain.isEmpty() && baseDomain == targetDomain;
    }
} // namespace

QList<QUrl> IconDownloader::extractHtmlFaviconUrls(const QByteArray& bytes, const QUrl& baseUrl)
{
    QList<QUrl> urls;
    const QString html = QString::fromUtf8(bytes.left(65536));
    if (!html.contains(QStringLiteral("<link"), Qt::CaseInsensitive)) {
        return urls;
    }
    static const QRegularExpression linkRe(
        QStringLiteral("<link\\b[^>]*rel\\s*=\\s*[\"'][^\"']*\\bicon\\b[^\"']*[\"'][^>]*>"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression hrefRe(QStringLiteral("href\\s*=\\s*[\"']([^\"']+)[\"']"),
                                           QRegularExpression::CaseInsensitiveOption);
    auto it = linkRe.globalMatch(html);
    while (it.hasNext()) {
        const auto tagMatch = it.next();
        const auto hrefMatch = hrefRe.match(tagMatch.captured(0));
        if (hrefMatch.hasMatch()) {
            const QUrl resolved = baseUrl.resolved(QUrl(hrefMatch.captured(1).trimmed()));
            if (isSafeHtmlFaviconTarget(resolved, baseUrl)) {
                urls.append(resolved);
            }
        }
    }
    return urls;
}

IconDownloader::IconDownloader(QObject* parent)
    : QObject(parent)
    , m_reply(nullptr)
    , m_redirects(0)
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, SIGNAL(timeout()), SLOT(abortDownload()));
}

IconDownloader::~IconDownloader()
{
    abortDownload();
}

void IconDownloader::setUrl(const QString& entryUrl)
{
    m_url = entryUrl;
    QUrl url = QUrl::fromUserInput(m_url);
    if (!url.isValid() || url.host().isEmpty()) {
        return;
    }

    m_redirects = 0;
    m_triedHtmlLink = false;
    m_urlsToTry.clear();

    // Fall back to https if no scheme is specified
    // fromUserInput defaults to http. Hence, we need to replace the default scheme should we detect that it has
    // been added by fromUserInput
    if (!entryUrl.startsWith(url.scheme())) {
        url.setScheme("https");
    } else if (url.scheme() != "https" && url.scheme() != "http") {
        return;
    }

    // Remove query string - if any
    if (url.hasQuery()) {
        url.setQuery(QString());
    }
    // Remove fragment - if any
    if (url.hasFragment()) {
        url.setFragment(QString());
    }

    QString fullyQualifiedDomain = url.host();

    // Determine if host portion of URL is an IP address. This must not resolve the
    // host name, as a blocking DNS lookup would freeze the UI.
    const bool hostIsIp = UrlTools::isIpAddress(fullyQualifiedDomain);

    // Determine the second-level domain, if available
    QString secondLevelDomain;
    if (!hostIsIp) {
        secondLevelDomain = UrlTools::getBaseDomainFromUrl(url.toString());
    }

    // Start with the "fallback" url (if enabled and host is a public internet domain) to try to get the best favicon
    if (config()->get(Config::Security_IconDownloadFallback).toBool()
        && isPublicInternetDomain(fullyQualifiedDomain, hostIsIp)) {
        QUrl fallbackUrl = QUrl("https://icons.duckduckgo.com");
        fallbackUrl.setPath("/ip3/" + QUrl::toPercentEncoding(fullyQualifiedDomain) + ".ico");
        m_urlsToTry.append(fallbackUrl);

        // Also try a direct pull of the second-level domain (if possible)
        if (fullyQualifiedDomain != secondLevelDomain && !secondLevelDomain.isEmpty()) {
            fallbackUrl.setPath("/ip3/" + QUrl::toPercentEncoding(secondLevelDomain) + ".ico");
            m_urlsToTry.append(fallbackUrl);
        }

        // Fallback to Google's high-resolution favicon service
        QUrl googleFaviconUrl(QStringLiteral("https://www.google.com/s2/favicons?domain=%1&sz=64")
                                  .arg(QString::fromUtf8(QUrl::toPercentEncoding(fullyQualifiedDomain))));
        m_urlsToTry.append(googleFaviconUrl);
    }

    // Add a pull that preserves the query if there is one.
    if (!url.path().isEmpty()) {
        // Appends /favicon.ico to the last segment of the path.
        // stem/something/ will become stem/something/favicon.ico, and stem/something will become stem/favicon.ico
        m_urlsToTry.append(url.resolved(QUrl("./favicon.ico")));
    }

    // Add a direct pull of the website's own favicon.ico file
    QUrl favicon_url = url;
    favicon_url.setPath("/favicon.ico");
    m_urlsToTry.append(favicon_url);

    // Also try a direct pull of the second-level domain (if possible)
    if (!hostIsIp && fullyQualifiedDomain != secondLevelDomain && !secondLevelDomain.isEmpty()) {
        favicon_url.setHost(secondLevelDomain);
        m_urlsToTry.append(favicon_url);
        if (!favicon_url.userInfo().isEmpty() || favicon_url.port() != -1) {
            // Remove additional fields from the URL as a fallback. Keep only host and scheme
            // Fragment and query have been removed earlier
            favicon_url.setPort(-1);
            favicon_url.setUserInfo(QString());
            m_urlsToTry.append(favicon_url);
        }
    }
}

void IconDownloader::download()
{
    if (m_urlsToTry.isEmpty()) {
        return;
    }

    if (!m_timeout.isActive()) {
        int timeout = config()->get(Config::FaviconDownloadTimeout).toInt();
        m_timeout.start(timeout * 1000);

        // Use the first URL to start the download process
        // If a favicon is not found, the next URL will be tried
        fetchFavicon(m_urlsToTry.takeFirst());
    }
}

void IconDownloader::abortDownload()
{
    if (m_reply) {
        m_reply->abort();
    }
}

void IconDownloader::fetchFavicon(const QUrl& url)
{
    m_bytesReceived.clear();
    m_fetchUrl = url;

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) KeePassXC"));
    m_reply = getNetMgr()->get(request);

    connect(m_reply, &QNetworkReply::finished, this, &IconDownloader::fetchFinished);
    connect(m_reply, &QIODevice::readyRead, this, &IconDownloader::fetchReadyRead);
}

void IconDownloader::fetchReadyRead()
{
    m_bytesReceived += m_reply->readAll();
    if (m_bytesReceived.size() > MAX_FAVICON_BYTES) {
        m_bytesReceived.clear();
        m_reply->abort();
    }
}

void IconDownloader::fetchFinished()
{
    QImage image;
    QString url = m_url;

    bool error = (m_reply->error() != QNetworkReply::NoError);
    QUrl redirectTarget = UrlTools::getRedirectTarget(m_reply);
    const QUrl currentFetchUrl = m_fetchUrl;

    m_reply->deleteLater();
    m_reply = nullptr;

    if (!error) {
        if (redirectTarget.isValid()) {
            // Redirected, we need to follow it, or fall through if we have
            // done too many redirects already.
            if (m_redirects < MAX_REDIRECTS) {
                m_redirects++;
                if (redirectTarget.isRelative()) {
                    redirectTarget = currentFetchUrl.resolved(redirectTarget);
                }
                const bool redirectSchemeAllowed = (redirectTarget.scheme() == QLatin1String("https")
                                                    || redirectTarget.scheme() == QLatin1String("http"));
                const bool sourcePublic =
                    isPublicInternetDomain(currentFetchUrl.host(), UrlTools::isIpAddress(currentFetchUrl.host()));
                const bool targetIsLocalOrIp = UrlTools::isIpAddress(redirectTarget.host())
                                               || !isPublicInternetDomain(redirectTarget.host(), false);
                if (redirectSchemeAllowed && (!sourcePublic || !targetIsLocalOrIp)) {
                    fetchFavicon(redirectTarget);
                    return;
                }
            }
        } else {
            // No redirect, and we theoretically have some icon data now.
            image = parseImage(m_bytesReceived);
            if (image.isNull() && !m_triedHtmlLink) {
                m_triedHtmlLink = true;
                const auto htmlIcons = extractHtmlFaviconUrls(m_bytesReceived, m_fetchUrl);
                for (int i = htmlIcons.size() - 1; i >= 0; --i) {
                    if (!m_urlsToTry.contains(htmlIcons.at(i))) {
                        m_urlsToTry.prepend(htmlIcons.at(i));
                    }
                }
            }
        }
    }

    if (!image.isNull()) {
        // Valid icon received
        m_timeout.stop();
        emit finished(url, image);
    } else if (!m_urlsToTry.empty()) {
        // Try the next url
        m_redirects = 0;
        fetchFavicon(m_urlsToTry.takeFirst());
    } else {
        // No icon found
        m_timeout.stop();
        emit finished(url, image);
    }
}

/**
 * Parse fetched image bytes.
 *
 * Parses the given byte array into a QImage. Unlike QImage::loadFromData(), this method
 * tries to extract the highest resolution image from .ICO files.
 *
 * @param imageBytes raw image bytes
 * @return parsed image
 */
QImage IconDownloader::parseImage(QByteArray& imageBytes) const
{
    QBuffer buff(&imageBytes);
    buff.open(QIODevice::ReadOnly);
    QImageReader reader(&buff);

    if (reader.imageCount() <= 0) {
        return reader.read();
    }

    QImage img;
    for (int i = 0; i < reader.imageCount(); ++i) {
        if (img.isNull() || reader.size().width() > img.size().width()) {
            img = reader.read();
        }
        reader.jumpToNextImage();
    }

    return img;
}
