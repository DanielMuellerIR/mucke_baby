// Nur das Testziel ersetzt die Herkunft der Konfiguration. Es übersetzt dieselbe
// Feed-, URL- und Signaturprüfung wie die Anwendung.
#define configuredFeed compiledInFeed
#include "../updatefeed.cpp"
#undef configuredFeed

namespace Mucke::WindowsUpdate {

FeedConfig configuredFeed() {
    return {QUrl(QStringLiteral("https://127.0.0.1/windows-x64.json")),
            QByteArray::fromHex(qgetenv("MUCKE_FIXTURE_UPDATE_PUBLIC_KEY")),
            {QStringLiteral("127.0.0.1")}};
}

}
