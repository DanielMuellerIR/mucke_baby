#include "winsmtc.h"
#include <QEvent>
#include <QPointer>
#include <QWidget>
#include <QTimer>
#ifdef MUCKE_SMTC_PROBE
#include <QVariant>
#endif
#include <qt_windows.h>
#include <systemmediatransportcontrolsinterop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#include <mutex>
#include <tuple>

namespace Mucke {
namespace {
using namespace winrt::Windows::Media;

MediaPlaybackStatus toNative(MediaStatus status) {
    switch (status) {
    case MediaStatus::Opening: return MediaPlaybackStatus::Changing;
    case MediaStatus::Playing: return MediaPlaybackStatus::Playing;
    case MediaStatus::Paused: return MediaPlaybackStatus::Paused;
    case MediaStatus::Stopped: return MediaPlaybackStatus::Stopped;
    }
    return MediaPlaybackStatus::Closed;
}

void warn(winrt::hresult_error const &error) {
    qWarning("Cannot use Windows media controls (0x%08x)", unsigned(error.code().value));
}

winrt::hstring mediaText(const QString &text) {
    return winrt::hstring{text.left(512).toStdWString()};
}
}

class WindowsTransportControls::Impl {
public:
    Impl(WindowsTransportControls *owner, QWidget *window, ButtonHandler handler)
        : owner(owner), window(window), handler(std::move(handler)), dispatch(std::make_shared<Dispatch>()) {
        dispatch->target = owner;
        if (!window) return;
        try {
            // Qt hat für die Bedienoberfläche gegebenenfalls bereits OLE im STA initialisiert.
            winrt::init_apartment(winrt::apartment_type::single_threaded);
            apartment = true;
            retry.setSingleShot(true);
            QObject::connect(&retry, &QTimer::timeout, owner, [this] { rebind(); });
            rebind();
            window->installEventFilter(owner);
        } catch (const winrt::hresult_error &error) {
            warn(error);
        }
    }

    ~Impl() {
        if (window) window->removeEventFilter(owner);
        {
            const std::lock_guard lock(dispatch->mutex);
            dispatch->target = nullptr;
        }
        unbind();
        if (apartment) winrt::uninit_apartment();
    }

    void rebind() {
        if (!apartment || !window) return;
        const auto handle = reinterpret_cast<HWND>(window->winId());
        if (!handle || handle == boundWindow) return;
        unbind();
        try {
            const auto interop = winrt::get_activation_factory<SystemMediaTransportControls,
                                                               ISystemMediaTransportControlsInterop>();
            winrt::check_hresult(interop->GetForWindow(handle, winrt::guid_of<SystemMediaTransportControls>(),
                                                      winrt::put_abi(controls)));
            controls.IsNextEnabled(false);
            controls.IsPreviousEnabled(false);
            const auto lifetime = dispatch;
            token = controls.ButtonPressed([lifetime](auto const &, const SystemMediaTransportControlsButtonPressedEventArgs &args) {
                try {
                    const auto button = args.Button();
                    const std::lock_guard lock(lifetime->mutex);
                    auto *target = lifetime->target;
                    if (target) QMetaObject::invokeMethod(target, [target, button] {
                        target->d->pressed(button);
                    }, Qt::QueuedConnection);
                } catch (const winrt::hresult_error &error) {
                    warn(error);
                }
            });
            boundWindow = handle;
            writeState();
            retry.stop();
            retryDelay = 1000;
        } catch (const winrt::hresult_error &error) {
            warn(error);
            retryBinding();
        }
    }

    bool available() const { return bool(controls); }

    void update(const MediaControlsState &next) {
        if (fields(state) == fields(next)) return;
        state = next;
        try {
            writeState();
        } catch (const winrt::hresult_error &error) {
            warn(error);
            retryBinding();
        }
    }

private:
    struct Dispatch {
        std::mutex mutex;
        WindowsTransportControls *target = nullptr;
    };

    static auto fields(const MediaControlsState &value)
        -> std::tuple<const MediaStatus &, const bool &, const bool &, const bool &,
                      const QString &, const QString &, const QString &> {
        return std::tie(value.status, value.canPlay, value.canPause, value.canStop, value.title, value.artist, value.station);
    }

    void pressed(SystemMediaTransportControlsButton button) {
        if (!handler) return;
        switch (button) {
        case SystemMediaTransportControlsButton::Play: if (state.canPlay) handler(MediaButton::Play); break;
        case SystemMediaTransportControlsButton::Pause: if (state.canPause) handler(MediaButton::Pause); break;
        case SystemMediaTransportControlsButton::Stop: if (state.canStop) handler(MediaButton::Stop); break;
        default: break;
        }
    }

    void writeState() {
        if (!controls) return;
#ifdef MUCKE_SMTC_PROBE
        // Nur das separate Prüfprogramm kann den einmaligen COM-Fehler auslösen.
        if (owner->property("failNextWrite").toBool()) {
            owner->setProperty("failNextWrite", false);
            throw winrt::hresult_error(E_FAIL);
        }
#endif
        const auto display = controls.DisplayUpdater();
        if (state.title.isEmpty() && state.station.isEmpty()) {
            display.ClearAll();
        } else {
            display.Type(MediaPlaybackType::Music);
            const auto properties = display.MusicProperties();
            properties.Title(mediaText(state.title.isEmpty() ? state.station : state.title));
            properties.Artist(mediaText(state.artist));
            properties.AlbumTitle(mediaText(state.station));
        }
        display.Update();
        controls.IsPlayEnabled(state.canPlay);
        controls.IsPauseEnabled(state.canPause);
        controls.IsStopEnabled(state.canStop);
        controls.PlaybackStatus(toNative(state.status));
        controls.IsEnabled(state.canPlay || state.canPause || state.canStop);
    }

    void retryBinding() {
        unbind();
        // Auch ohne WinIdChange den letzten Status erneut übertragen.
        if (window && !retry.isActive()) {
            retry.start(retryDelay);
            retryDelay = qMin(30000, retryDelay * 2);
        }
    }

    void unbind() {
        if (!controls) return;
        try {
            if (token.value) controls.ButtonPressed(token);
            controls.PlaybackStatus(MediaPlaybackStatus::Closed);
            controls.IsEnabled(false);
        } catch (const winrt::hresult_error &) {
        }
        token = {};
        controls = nullptr;
        boundWindow = nullptr;
    }

    WindowsTransportControls *owner;
    QPointer<QWidget> window;
    ButtonHandler handler;
    std::shared_ptr<Dispatch> dispatch;
    QTimer retry;
    int retryDelay = 1000;
    bool apartment = false;
    HWND boundWindow = nullptr;
    SystemMediaTransportControls controls{nullptr};
    winrt::event_token token{};
    MediaControlsState state;
};

WindowsTransportControls::WindowsTransportControls(QWidget *window, ButtonHandler handler)
    : d(std::make_unique<Impl>(this, window, std::move(handler))) {}
WindowsTransportControls::~WindowsTransportControls() = default;
bool WindowsTransportControls::isAvailable() const { return d->available(); }
void WindowsTransportControls::publish(const MediaControlsState &state) { d->update(state); }
bool WindowsTransportControls::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::WinIdChange) {
        QMetaObject::invokeMethod(this, [this] { d->rebind(); }, Qt::QueuedConnection);
    }
    return QObject::eventFilter(watched, event);
}
}
