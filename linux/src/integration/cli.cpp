#include "cli.h"
#include "cli_protocol_p.h"
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QStandardPaths>
#include <cstdio>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <QFileInfo>
#include <fcntl.h>
#include <io.h>
#else
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QLocalSocket>
#include <csignal>
#include <unistd.h>
#endif

namespace Mucke {
namespace {
int printJSON(const QJsonObject &value, int status) {
    return writeCLIOutput(QJsonDocument(value).toJson(QJsonDocument::Compact) + '\n', status);
}
int printError(const QString &code, int status) { return printJSON({{"error", code}}, status); }
}

QString controlDataDirectory() {
    return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/MuckeBaby");
}

#ifndef Q_OS_WIN
QString controlSocketName(const QString &dataDir) {
    const auto digest = QCryptographicHash::hash(dataDir.toUtf8(), QCryptographicHash::Sha256).toHex().left(20);
    return QStringLiteral("mucke-baby-%1-%2").arg(getuid()).arg(QString::fromLatin1(digest));
}

ControlResponse sendControlRequest(const QString &dataDir, const QByteArray &request, int connectTimeoutMs) {
    QLocalSocket client;
    client.setReadBufferSize(cliReplyLimit + 1);
    client.connectToServer(controlSocketName(dataDir));
    if (client.state() != QLocalSocket::ConnectedState && !client.waitForConnected(connectTimeoutMs)) return {};

    QDeadlineTimer deadline(3500);
    if (client.write(request) != request.size() || (client.bytesToWrite() > 0 && !client.waitForBytesWritten(1000))) {
        return {true, {}};
    }
    QByteArray response;
    while (!deadline.hasExpired()) {
        response += client.readAll();
        if (response.size() > cliReplyLimit) break;
        if (const auto end = response.indexOf('\n'); end >= 0) return {true, response.left(end + 1)};
        if (!client.waitForReadyRead(int(deadline.remainingTime()))) break;
    }
    return {true, {}};
}
#endif

int writeCLIOutput(const QByteArray &bytes, int status) {
    auto *output = status == 0 ? stdout : stderr;
#ifdef Q_OS_WIN
    // Umleitungen bekommen unverändertes UTF-8. Die Windows-Konsole erwartet dagegen UTF-16.
    const auto handle = GetStdHandle(status == 0 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(handle, &mode)) {
        const auto text = QString::fromUtf8(bytes);
        qsizetype offset = 0;
        while (offset < text.size()) {
            qsizetype count = qMin<qsizetype>(32768, text.size() - offset);
            if (offset + count < text.size() && text.at(offset + count - 1).isHighSurrogate()) --count;
            DWORD written = 0;
            if (!WriteConsoleW(handle, text.utf16() + offset, DWORD(count), &written, nullptr) || !written) {
                return status == 0 ? 1 : status;
            }
            offset += written;
        }
        return status;
    }
    if (_setmode(_fileno(output), _O_BINARY) < 0) return status == 0 ? 1 : status;
#endif
    const auto size = size_t(bytes.size());
    const bool written = std::fwrite(bytes.constData(), 1, size, output) == size
        && std::fflush(output) == 0;
    return status == 0 && !written ? 1 : status;
}

int runCLI(int argc, char **argv) {
#ifndef Q_OS_WIN
    std::signal(SIGPIPE, SIG_IGN);
#endif
    QCoreApplication app(argc, argv);
    auto args = app.arguments().mid(1);
    QString directory = controlDataDirectory();
#ifdef Q_OS_WIN
    if (!args.isEmpty() && args.first() == "--data-dir") {
        if (args.size() < 3 || args[1].isEmpty()) return printError("invalid_arguments", 2);
        directory = QDir::cleanPath(QFileInfo(args[1]).absoluteFilePath());
        args = args.mid(2);
    }
#endif
    QJsonObject request{{"cli", 1}};
    if (args.size() == 3 && args[0] == "find" && (args[1] == "--name" || args[1] == "--group") &&
        !args[2].isEmpty() && args[2].toUtf8().size() <= 4096) {
        request.insert("operation", args[1].mid(2));
        request.insert("value", args[2]);
    } else if (args.size() == 2 && args[0] == "play" && stationIDIsValid(args[1])) {
        request.insert("operation", "play");
        request.insert("value", args[1]);
    } else if (args == QStringList{"current-title"}) {
        request.insert("operation", "currentTitle");
    } else if (args == QStringList{"stop"}) {
        request.insert("operation", "stop");
    } else if (args == QStringList{"bookmark-current-title"}) {
        request.insert("operation", "bookmarkCurrentTitle");
    } else if (args.size() == 2 && args[0] == "volume") {
        bool ok = false;
        const double percent = args[1].toDouble(&ok);
        if (!ok || !volumeIsValid(percent)) return printError("invalid_arguments", 2);
        request.insert("operation", "volume");
        request.insert("value", percent);
    } else {
        return printError("invalid_arguments", 2);
    }
    const auto bytes = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    if (bytes.size() > cliRequestLimit) return printError("invalid_arguments", 2);
    const auto response = sendControlRequest(directory, bytes);
    if (!response.connected) return printError("app_unavailable", 1);
    auto reply = QJsonDocument::fromJson(response.bytes).object();
    if (reply.take("cli").toInt() != 1) return printError("control_unavailable", 1);
    return printJSON(reply, reply.contains("error") ? 1 : 0);
}
}
