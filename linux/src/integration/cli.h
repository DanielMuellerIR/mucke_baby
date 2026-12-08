#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <functional>

namespace Mucke {
class LibraryStore;
class MediaEngine;
inline constexpr auto cliReplyLimit = 4 * 1024 * 1024;
QString controlSocketName(const QString &dataDir);
int writeCLIOutput(const QByteArray &bytes, int status);
int runCLI(int argc, char **argv);
void executeCLI(const QJsonObject &request, const LibraryStore &store, MediaEngine &engine,
                std::function<void(QJsonObject)> reply);
}
