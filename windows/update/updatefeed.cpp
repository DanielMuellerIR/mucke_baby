#include "updatefeed.h"
#include "../packaging/installstate.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QStringDecoder>

#include <sodium.h>

#ifndef MUCKE_WINDOWS_FEED_URL
#define MUCKE_WINDOWS_FEED_URL ""
#endif
#ifndef MUCKE_WINDOWS_FEED_PUBLIC_KEY_HEX
#define MUCKE_WINDOWS_FEED_PUBLIC_KEY_HEX ""
#endif
#ifndef MUCKE_WINDOWS_DOWNLOAD_HOSTS
#define MUCKE_WINDOWS_DOWNLOAD_HOSTS ""
#endif

namespace Mucke::WindowsUpdate {
namespace {

QByteArray decodeHex(const QByteArray &hex, qsizetype size) {
    if (hex.size() != 2 * size) return {};
    const auto decoded = QByteArray::fromHex(hex);
    return decoded.toHex() == hex.toLower() ? decoded : QByteArray{};
}

const unsigned char *unsignedBytes(const QByteArray &bytes) {
    return reinterpret_cast<const unsigned char *>(bytes.constData());
}

}

bool allowedHttpsUrl(const QUrl &url, const QSet<QString> &hosts) {
    return url.isValid() && url.scheme() == QStringLiteral("https")
        && hosts.contains(url.host().toLower()) && !url.host().isEmpty()
        && !url.authority().contains(QLatin1Char('@')) && !url.hasFragment()
        && (url.port() == -1 || url.port() == 443) && url.path().startsWith(QLatin1Char('/'));
}

bool FeedConfig::enabled() const {
    return allowedHttpsUrl(feed, {feed.host().toLower()}) && !feed.hasQuery()
        && publicKey.size() == crypto_sign_PUBLICKEYBYTES
        && sodium_init() >= 0
        && crypto_core_ed25519_is_valid_point(unsignedBytes(publicKey)) == 1;
}

FeedConfig configuredFeed() {
    FeedConfig config;
    config.feed = QUrl(QStringLiteral(MUCKE_WINDOWS_FEED_URL), QUrl::StrictMode);
    config.publicKey = decodeHex(QByteArrayLiteral(MUCKE_WINDOWS_FEED_PUBLIC_KEY_HEX), crypto_sign_PUBLICKEYBYTES);
    const auto hosts = QStringLiteral(MUCKE_WINDOWS_DOWNLOAD_HOSTS).toLower().split(',', Qt::SkipEmptyParts);
    for (const auto &host : hosts) config.downloadHosts.insert(host.trimmed());
    if (config.downloadHosts.isEmpty()) config.downloadHosts.insert(config.feed.host().toLower());
    return config;
}

std::optional<Release> verifyFeed(const QByteArray &bytes, const QByteArray &signature, const FeedConfig &config) {
    static_assert(signatureBytes == crypto_sign_BYTES);
    if (bytes.isEmpty() || bytes.size() > maximumFeedBytes || signature.size() != signatureBytes
        || !config.enabled()
        || crypto_sign_verify_detached(unsignedBytes(signature), unsignedBytes(bytes),
                                       static_cast<unsigned long long>(bytes.size()),
                                       unsignedBytes(config.publicKey)) != 0) return std::nullopt;

    // Die Signatur gilt für die empfangenen Bytes. Erst danach wird UTF-8/JSON verarbeitet.
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString decoded = decoder.decode(bytes);
    if (decoded.isEmpty() || decoder.hasError()) return std::nullopt;
    const auto document = QJsonDocument::fromJson(bytes);
    if (!document.isObject()) return std::nullopt;
    const auto data = document.object();
    if (data.size() != 10 || data.value("schema").toInteger(-1) != 1
        || data.value("product").toString() != QStringLiteral("mucke-baby")
        || data.value("channel").toString() != QStringLiteral("stable")
        || data.value("architecture").toString() != QStringLiteral("x64")
        || !data.value("notes").isString()) return std::nullopt;

    Release release;
    release.version = data.value("version").toString();
    release.notes = data.value("notes").toString();
    release.url = QUrl(data.value("url").toString(), QUrl::StrictMode);
    release.size = data.value("size").toInteger(-1);
    release.sha256 = decodeHex(data.value("sha256").toString().toLatin1(), 32);
    const auto build = data.value("minimumWindowsBuild").toInteger(-1);
    if (!WindowsInstall::validVersion(release.version.toStdString())
        || release.notes.size() > 32768 || !allowedHttpsUrl(release.url, config.downloadHosts)
        || release.size <= 0 || release.size > maximumInstallerBytes || release.sha256.size() != 32
        || build < 22000 || build > 999999) return std::nullopt;
    release.minimumWindowsBuild = static_cast<int>(build);
    return release;
}

bool newerThan(const Release &release, const QString &installed, const QString &prepared, int windowsBuild) {
    return windowsBuild >= release.minimumWindowsBuild
        && WindowsInstall::newerVersion(release.version.toStdString(), installed.toStdString())
        && WindowsInstall::newerVersion(release.version.toStdString(), prepared.toStdString());
}

}
