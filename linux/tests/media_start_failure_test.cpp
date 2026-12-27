#include "../src/media/mediaengine.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>
#include <atomic>
#include <vlc/vlc.h>

using namespace Mucke;

static std::atomic_int starts{0};

// Nur dieses Testprogramm ersetzt den Startaufruf. Empfang, Parser,
// Wiedergabezustand und das Budget für Wiederholungen bleiben unverändert.
extern "C" int libvlc_media_player_play(libvlc_media_player_t *) {
    ++starts;
    return -1;
}

class StartFailureTest final : public QObject {
    Q_OBJECT
private slots:
    void synchronousFailure() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int connections = 0;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            while (auto *client = server.nextPendingConnection()) {
                ++connections;
                connect(client, &QTcpSocket::readyRead, client, [client] {
                    client->readAll();
                    // Mehr als 512 kleine Audioblöcke erschöpfen den AAC-Vorlauf
                    // mitten im Aufruf von ICYParser::feed().
                    client->write("HTTP/1.1 200 OK\r\nContent-Type: audio/aac\r\nicy-metaint: 1\r\n\r\n");
                    client->write(QByteArray(8192, '\0'));
                });
                connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
            }
        });
        MediaEngine engine(directory.filePath("recordings"), directory.filePath("cache"));
        const Station station{"fixture", "Local", QString("http://127.0.0.1:%1/live").arg(server.serverPort()), {}};
        QSignalSpy ended(&engine, &MediaEngine::receptionEnded);
        engine.setTimeshiftEnabled(true);
        engine.play(station);
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 5000);
        QCOMPARE(connections, 1);
        QCOMPARE(starts.load(), 1);

        engine.stop();
        engine.setTimeshiftEnabled(false);
        engine.setRecordingEnabled(true);
        engine.play(station);
        QTRY_VERIFY_WITH_TIMEOUT(engine.snapshot().state == PlaybackState::Error, 30000);
        QCOMPARE(starts.load(), 5);
        QTest::qWait(250);
        QCOMPARE(connections, 1);
        QVERIFY(!engine.snapshot().recordActive);
        QVERIFY(engine.recordings().isEmpty());
    }
};
QTEST_GUILESS_MAIN(StartFailureTest)
#include "media_start_failure_test.moc"
