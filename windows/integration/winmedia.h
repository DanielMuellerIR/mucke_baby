#pragma once
#include "winsmtc.h"

namespace Mucke {
class LibraryStore;
class MediaEngine;
struct PlaybackSnapshot;

class WindowsMediaBridge final : public QObject {
public:
    WindowsMediaBridge(MediaEngine *engine, LibraryStore *store, QWidget *window);
    void playPause();

private:
    void play();
    void update(const PlaybackSnapshot &snapshot);
    MediaEngine *engine;
    LibraryStore *store;
    WindowsTransportControls controls;
};
}
