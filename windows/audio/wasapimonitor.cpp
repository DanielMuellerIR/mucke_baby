#include "wasapimonitor.h"
#include "processloopback.h"
#include "processpcm_p.h"
#include "../../linux/src/i18n.h"
#include <QElapsedTimer>
#include <QTimer>

namespace Mucke::MediaPrivate {

class WasapiMonitor::Impl {
public:
    explicit Impl(WasapiMonitor *object) : owner(object) {
        clock.start();
        timer.setInterval(16);
        timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer, &QTimer::timeout, owner, [this] { tick(); });
    }

    void setActive(bool active) {
        if (active == timer.isActive()) return;
        if (active) {
            retryAt = 0;
            timer.start();
            tick();
        } else {
            timer.stop();
            close();
            message(germanOrEnglish("Visualizer inaktiv", "Visualizer inactive"));
        }
    }

private:
    void tick() {
        const auto now = clock.elapsed();
        if (now < retryAt) return;
        if (!requested) {
            const auto result = capture.start(GetCurrentProcessId());
            if (FAILED(result)) { failed(now); return; }
            requested = true;
            activationDeadline = now + 3000;
        }

        bool discontinuity = false;
        const auto result = capture.poll([&](const std::int16_t *samples, std::size_t count, bool gap) {
            if (gap) {
                pcm.reset();
                discontinuity = true;
            }
            pcm.add(samples, count);
            lastPacket = now;
            freshWindow = pcm.ready();
        });

        if (FAILED(result) || (result == S_FALSE && now >= activationDeadline)) {
            failed(now);
            return;
        }
        if (result == S_FALSE) return;

        message(germanOrEnglish("Privater Audio-Monitor der Anwendung", "Private application audio monitor"));
        if (lastPacket >= 0 && now - lastPacket >= 120) {
            clearFrame();
        } else if (freshWindow && now - lastFrame >= 34) {
            lastFrame = now;
            freshWindow = false;
            const auto frame = pcm.frame();
            if (owner->frames) owner->frames(QVector<float>(frame.waveform.begin(), frame.waveform.end()),
                QVector<float>(frame.spectrum.begin(), frame.spectrum.end()), frame.rms);
            displayed = true;
        } else if (discontinuity) {
            clearDisplayed();
        }
    }

    void clearFrame() {
        pcm.reset();
        freshWindow = false;
        lastPacket = -1;
        clearDisplayed();
    }

    void clearDisplayed() {
        if (displayed && owner->frames) owner->frames({}, {}, 0);
        displayed = false;
    }

    void close() {
        capture.stop();
        requested = false;
        clearFrame();
    }

    void failed(qint64 now) {
        close();
        // Das Audio-System kann nach Gerätewechsel oder Aufwachen wieder
        // verfügbar sein. Solange ruht nur der Visualizer.
        retryAt = now + 2000;
        message(germanOrEnglish("Privater Windows-Audiomonitor nicht verfügbar",
            "Private Windows audio monitor unavailable"));
    }

    void message(const QString &value) {
        if (value == lastStatus) return;
        lastStatus = value;
        if (owner->status) owner->status(value);
    }

    WasapiMonitor *owner;
    ProcessLoopback capture;
    ProcessPcm pcm{ProcessLoopback::sampleRate};
    QTimer timer;
    QElapsedTimer clock;
    QString lastStatus;
    qint64 retryAt = 0;
    qint64 activationDeadline = 0;
    qint64 lastPacket = -1;
    qint64 lastFrame = -34;
    bool requested = false;
    bool freshWindow = false;
    bool displayed = false;
};

WasapiMonitor::WasapiMonitor(QObject *parent) : QObject(parent), d(std::make_unique<Impl>(this)) {}
WasapiMonitor::~WasapiMonitor() = default;
void WasapiMonitor::setActive(bool active) { d->setActive(active); }

}
