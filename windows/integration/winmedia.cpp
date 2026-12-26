#include "winmedia.h"
#include "data/librarystore.h"
#include "media/mediaengine.h"
#include <algorithm>

namespace Mucke {
namespace {
bool isStarting(PlaybackState state) {
    return state == PlaybackState::Resolving || state == PlaybackState::Buffering;
}

bool isActive(PlaybackState state) {
    return isStarting(state) || state == PlaybackState::Playing;
}

bool isPlayable(const Station &station) {
    return station.enabled && validStreamURL(station.url);
}
}

WindowsMediaBridge::WindowsMediaBridge(MediaEngine *engine, LibraryStore *store, QWidget *window)
    : engine(engine), store(store), controls(window, [this](MediaButton button) {
        switch (button) {
        case MediaButton::Play: play(); break;
        case MediaButton::Pause: this->engine->pauseOrStop(); break;
        case MediaButton::Stop: this->engine->stop(); break;
        }
    }) {
    update(engine->snapshot());
    connect(engine, &MediaEngine::snapshotChanged, this, &WindowsMediaBridge::update);
    connect(store, &LibraryStore::libraryChanged, this, [this] { update(this->engine->snapshot()); });
}

void WindowsMediaBridge::play() {
    const auto snapshot = engine->snapshot();
    if (isActive(snapshot.state)) return;
    if (snapshot.state == PlaybackState::Paused || !snapshot.stationID.isEmpty()) {
        engine->resume();
        return;
    }
    const auto stations = store->stations();
    const auto first = std::find_if(stations.begin(), stations.end(), isPlayable);
    if (first != stations.end()) engine->play(*first);
}

void WindowsMediaBridge::playPause() {
    if (isActive(engine->snapshot().state)) engine->pauseOrStop();
    else play();
}

void WindowsMediaBridge::update(const PlaybackSnapshot &snapshot) {
    MediaControlsState state;
    if (snapshot.state == PlaybackState::Paused) state.status = MediaStatus::Paused;
    else if (snapshot.state == PlaybackState::Playing) state.status = MediaStatus::Playing;
    else if (isStarting(snapshot.state)) state.status = MediaStatus::Opening;

    state.canPlay = !snapshot.stationID.isEmpty() || snapshot.previewActive;
    if (!state.canPlay) {
        const auto stations = store->stations();
        state.canPlay = std::any_of(stations.begin(), stations.end(), isPlayable);
    }
    state.canPause = isActive(snapshot.state);
    state.canStop = state.canPause || snapshot.state == PlaybackState::Paused;
    if (state.canStop) {
        const auto &track = snapshot.heardTrack;
        if (!track.placeholder) {
            state.title = track.title.isEmpty() ? track.raw : track.title;
            state.artist = track.artist;
        }
        state.station = snapshot.stationName;
    }
    controls.publish(state);
}
}
