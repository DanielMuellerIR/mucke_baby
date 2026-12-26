#pragma once

#include <QByteArray>
#include <QSet>
#include <QString>
#include <QUrl>

#include <optional>

namespace Mucke::WindowsUpdate {

constexpr qint64 maximumFeedBytes = 128 * 1024;
constexpr qint64 maximumInstallerBytes = 1024 * 1024 * 1024;
constexpr qint64 signatureBytes = 64;

struct FeedConfig {
    QUrl feed;
    QByteArray publicKey;
    QSet<QString> downloadHosts;
    bool enabled() const;
};

struct Release {
    QString version;
    QString notes;
    QUrl url;
    qint64 size = 0;
    QByteArray sha256;
    int minimumWindowsBuild = 0;
};

FeedConfig configuredFeed();
bool allowedHttpsUrl(const QUrl &url, const QSet<QString> &hosts);
std::optional<Release> verifyFeed(const QByteArray &bytes, const QByteArray &signature, const FeedConfig &config);
bool newerThan(const Release &release, const QString &installed, const QString &prepared, int windowsBuild);

}
