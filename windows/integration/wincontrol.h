#pragma once
#include <QObject>
#include <QJsonObject>
#include <functional>
#include <memory>

namespace Mucke {
class WindowsControlServer final : public QObject {
public:
    using Reply = std::function<void(QJsonObject)>;
    using Handler = std::function<void(const QJsonObject &, Reply)>;

    WindowsControlServer();
    ~WindowsControlServer() override;
    bool listen(const QString &dataDir, Handler handler);

private:
    class Impl;
    std::unique_ptr<Impl> d;
};
}
