#pragma once

#include <QObject>
#include <QString>
#include <QVector>
#include <functional>
#include <memory>

namespace Mucke::MediaPrivate {

class WasapiMonitor : public QObject {
public:
    explicit WasapiMonitor(QObject *parent = nullptr);
    ~WasapiMonitor() override;
    void setActive(bool active);
    std::function<void(QVector<float>, QVector<float>, float)> frames;
    std::function<void(QString)> status;

private:
    class Impl;
    std::unique_ptr<Impl> d;
};

}
