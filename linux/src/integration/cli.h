#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <functional>

namespace Mucke {
class LibraryStore;
class MediaEngine;
inline constexpr auto cliRequestLimit = 8192;
inline constexpr auto cliReplyLimit = 4 * 1024 * 1024;

struct ControlResponse {
    bool connected = false;
    QByteArray bytes;
};
QString controlDataDirectory();
QString controlSocketName(const QString &dataDir);
ControlResponse sendControlRequest(const QString &dataDir, const QByteArray &request, int connectTimeoutMs = 500);
int writeCLIOutput(const QByteArray &bytes, int status);
int runCLI(int argc, char **argv);
void executeCLI(const QJsonObject &request, LibraryStore &store, MediaEngine &engine,
                std::function<void(QJsonObject)> reply);
}
