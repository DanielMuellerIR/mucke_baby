#include "../updatefeed.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <sodium.h>

#include <cstdlib>
#include <iostream>

using namespace Mucke::WindowsUpdate;

void require(bool success, const char *description) {
    if (!success) {
        std::cerr << description << '\n';
        std::exit(1);
    }
}

struct TestKey {
    unsigned char publicKey[crypto_sign_PUBLICKEYBYTES];
    unsigned char secretKey[crypto_sign_SECRETKEYBYTES];
    TestKey() { require(crypto_sign_keypair(publicKey, secretKey) == 0, "test key"); }
    ~TestKey() { sodium_memzero(secretKey, sizeof(secretKey)); }

    QByteArray sign(const QByteArray &bytes) const {
        QByteArray signature(crypto_sign_BYTES, Qt::Uninitialized);
        require(crypto_sign_detached(reinterpret_cast<unsigned char *>(signature.data()), nullptr,
                                     reinterpret_cast<const unsigned char *>(bytes.constData()),
                                     static_cast<unsigned long long>(bytes.size()), secretKey) == 0, "sign test feed");
        return signature;
    }
};

// Optionale Releaseprüfung mit dem tatsächlich einkompilierten Schlüssel und
// dem auf dem Mac signierten Dateipaar. Das Setup wird nur gelesen.
void verifyRelease(const QDir &directory) {
    QFile feed(directory.filePath("windows-x64.json"));
    QFile signature(directory.filePath("windows-x64.json.sig"));
    require(feed.open(QIODevice::ReadOnly) && signature.open(QIODevice::ReadOnly), "missing feed files");
    const auto release = verifyFeed(feed.read(maximumFeedBytes + 1), signature.read(signatureBytes + 1),
                                    configuredFeed());
    require(release.has_value(), "release rejected by configured Windows client");
    const auto filename = QStringLiteral("MuckeBaby-%1-windows-x64.exe").arg(release->version);
    QFile installer(directory.filePath(filename));
    require(release->url.fileName() == filename && installer.open(QIODevice::ReadOnly)
            && installer.size() == release->size, "unexpected installer");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    require(hash.addData(&installer) && hash.result() == release->sha256, "installer hash mismatch");
    std::cout << "Configured Windows client verified release " << release->version.toStdString() << '\n';
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc != 1) {
        require(argc == 3 && app.arguments().at(1) == "--release", "usage: updatefeed_test [--release DIR]");
        verifyRelease(QDir(app.arguments().at(2)));
        return 0;
    }
    require(sodium_init() >= 0, "libsodium");
    const TestKey key;
    const TestKey other;
    const QUrl endpoint("https://updates.example.test/windows-x64.json");
    const FeedConfig config{endpoint, QByteArray(reinterpret_cast<const char *>(key.publicKey),
                                                crypto_sign_PUBLICKEYBYTES), {"install.example.test"}};
    require(config.enabled() && !FeedConfig{}.enabled(), "feed configuration");
    QJsonObject data{{"schema", 1}, {"product", "mucke-baby"}, {"channel", "stable"},
                     {"version", "1.11.0"}, {"architecture", "x64"}, {"minimumWindowsBuild", 22000},
                     {"url", "https://install.example.test/MuckeBaby.exe"}, {"size", 123456},
                     {"sha256", QString(64, 'a')}, {"notes", QString::fromUtf8("Größere Schrift")}};
    const auto feed = [&] { return QJsonDocument(data).toJson(QJsonDocument::Compact); };
    const auto bytes = feed();
    const auto signature = key.sign(bytes);
    const auto release = verifyFeed(bytes, signature, config);
    require(release && release->version == "1.11.0" && release->size == 123456
            && release->notes == QString::fromUtf8("Größere Schrift"), "signed feed");
    require(newerThan(*release, "1.10.23", "", 22000), "candidate not offered");
    require(!newerThan(*release, "1.11.0", "", 22000), "equal version offered");
    require(!newerThan(*release, "1.11.1", "", 22000), "older version offered");
    require(!newerThan(*release, "1.10.23", "1.11.0", 22000), "prepared version offered again");
    require(!newerThan(*release, "1.10.23", "2.0.0", 22000), "older than prepared version offered");
    require(!newerThan(*release, "1.10.23", "", 21999), "unsupported Windows build offered");
    require(!verifyFeed(bytes + '\n', signature, config), "altered signed bytes accepted");
    require(!verifyFeed(bytes, other.sign(bytes), config), "wrong signing key accepted");
    require(!verifyFeed(bytes, signature.left(63), config), "short signature accepted");
    require(!verifyFeed(bytes, signature, {}), "unconfigured feed accepted");
    const auto oversize = QByteArray(maximumFeedBytes + 1, ' ');
    require(!verifyFeed(oversize, key.sign(oversize), config), "oversize feed accepted");

    auto invalidUtf8 = bytes;
    const auto note = invalidUtf8.indexOf("Gr");
    require(note >= 0, "UTF-8 test fixture");
    invalidUtf8[note] = static_cast<char>(0xff);
    require(!verifyFeed(invalidUtf8, key.sign(invalidUtf8), config), "invalid UTF-8 accepted");

    const auto rejects = [&](const char *name, const QJsonValue &value) {
        const auto previous = data.value(name);
        data.insert(name, value);
        const auto changed = feed();
        require(!verifyFeed(changed, key.sign(changed), config), name);
        data.insert(name, previous);
    };
    rejects("architecture", "arm64");
    rejects("channel", "test");
    rejects("product", "other");
    rejects("version", "../1.11.0");
    rejects("version", "01.11.0");
    rejects("minimumWindowsBuild", 19045);
    rejects("minimumWindowsBuild", "22000");
    rejects("size", 0);
    rejects("size", 1.5);
    rejects("size", maximumInstallerBytes + 1);
    rejects("sha256", QString(64, 'x'));
    rejects("url", "http://install.example.test/MuckeBaby.exe");
    rejects("url", "https://unlisted.example.test/MuckeBaby.exe");
    rejects("url", "https://install.example.test:8443/MuckeBaby.exe");
    rejects("url", "https://user@install.example.test/MuckeBaby.exe");
    rejects("url", "https://install.example.test/MuckeBaby.exe#fragment");
    std::cout << "Ed25519, exact feed bytes, release policy and trust boundaries verified\n";
}
