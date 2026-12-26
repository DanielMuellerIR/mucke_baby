#pragma once
#include <QObject>
#include <QString>
#include <functional>
#include <memory>

class QWidget;

namespace Mucke {
enum class MediaButton { Play, Pause, Stop };
enum class MediaStatus { Stopped, Opening, Playing, Paused };

struct MediaControlsState {
    MediaStatus status = MediaStatus::Stopped;
    bool canPlay = false;
    bool canPause = false;
    bool canStop = false;
    QString title, artist, station;
};

class WindowsTransportControls : public QObject {
public:
    using ButtonHandler = std::function<void(MediaButton)>;
    WindowsTransportControls(QWidget *window, ButtonHandler handler);
    ~WindowsTransportControls() override;
    bool isAvailable() const;
    void publish(const MediaControlsState &state);

private:
    bool eventFilter(QObject *watched, QEvent *event) override;
    class Impl;
    std::unique_ptr<Impl> d;
};
}
