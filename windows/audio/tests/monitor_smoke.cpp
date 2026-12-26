#include "../wasapimonitor.h"
#include "../../../linux/src/media/pcmanalysis_p.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <vlc/vlc.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <memory>

namespace {
constexpr int rate = Mucke::MediaPrivate::PcmAnalysis::sampleRate;
constexpr int low = 500;
constexpr int high = 8000;

int unavailable(const char *step, const char *detail = nullptr) {
    std::fprintf(stderr, "%s: %s\n", step, detail ? detail : "no diagnostic");
    return 2;
}

QString writeSignal(const QString &path) {
    constexpr double pi = 3.14159265358979323846;
    constexpr int frames = rate * 25;
    constexpr int dataBytes = frames * 2;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return file.errorString();
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    out.writeRawData("RIFF", 4);
    out << quint32(36 + dataBytes);
    out.writeRawData("WAVEfmt ", 8);
    out << quint32(16) << quint16(1) << quint16(1) << quint32(rate) << quint32(rate * 2)
        << quint16(2) << quint16(16);
    out.writeRawData("data", 4);
    out << quint32(dataBytes);
    // Ein periodischer Block enthält beide Töne ohne Knackser an den Blockgrenzen.
    QByteArray bytes;
    QDataStream pcm(&bytes, QIODevice::WriteOnly);
    pcm.setByteOrder(QDataStream::LittleEndian);
    for (int i = 0; i < rate; ++i) {
        const double phase = 2 * pi * i / rate;
        pcm << qint16(2700 * (std::sin(low * phase) + std::sin(high * phase)));
    }
    const auto blockBytes = static_cast<int>(bytes.size());
    for (int i = 0; i < frames / rate; ++i)
        if (out.writeRawData(bytes.constData(), blockBytes) != blockBytes) return file.errorString();
    if (out.status() != QDataStream::Ok || !file.flush()) return file.errorString();
    return {};
}

float band(const QVector<float> &spectrum, int frequency) {
    using Mucke::MediaPrivate::PcmAnalysis;
    constexpr auto width = static_cast<double>(rate) / PcmAnalysis::windowSize;
    const auto middle = static_cast<qsizetype>(std::lround(frequency / width)) - 1;
    if (middle < 1 || middle + 1 >= spectrum.size()) return 0;
    return std::max({spectrum[middle - 1], spectrum[middle], spectrum[middle + 1]});
}

struct Reading {
    int frames = 0;
    float rms = 0;
    float lowBand = 0;
    float highBand = 0;
};

Reading observe(Mucke::MediaPrivate::WasapiMonitor &monitor, const char *description, int settle = 700) {
    QElapsedTimer clock;
    clock.start();
    Reading result;
    monitor.frames = [&](QVector<float>, QVector<float> spectrum, float rms) {
        if (clock.elapsed() < settle) return;
        ++result.frames;
        result.rms = std::max(result.rms, rms);
        result.lowBand = std::max(result.lowBand, band(spectrum, low));
        result.highBand = std::max(result.highBand, band(spectrum, high));
    };
    while (clock.elapsed() < settle + 700) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(5);
    }
    monitor.frames = {};
    std::printf("%s: frames=%d rms=%.6f low=%.6f high=%.6f\n", description, result.frames,
        result.rms, result.lowBand, result.highBand);
    return result;
}

bool audible(const Reading &reading) {
    return reading.frames >= 5 && reading.rms > 0.00001
        && reading.lowBand > 0.00001 && reading.highBand > 0.00001;
}
}

int main(int argc, char **argv) {
    QCoreApplication application(argc, argv);
    QTemporaryDir directory;
    if (!directory.isValid()) return unavailable("create temporary directory", directory.errorString().toUtf8().constData());
    const auto path = directory.filePath(QStringLiteral("process-monitor.wav"));
    const auto writeError = writeSignal(path);
    if (!writeError.isEmpty()) return unavailable("write WAV fixture", writeError.toUtf8().constData());
    std::printf("libVLC %s\n", libvlc_get_version());

    const char *options[] = {"--ignore-config", "--no-video", "--no-plugins-cache",
        "--no-metadata-network-access", "--equalizer-2pass", "--no-equalizer-vlcfreqs"};
    const std::unique_ptr<libvlc_instance_t, decltype(&libvlc_release)>
        vlc(libvlc_new(int(std::size(options)), options), libvlc_release);
    if (!vlc) return unavailable("initialize libVLC", libvlc_errmsg());
    const auto nativePath = QDir::toNativeSeparators(path).toUtf8();
    const std::unique_ptr<libvlc_media_t, decltype(&libvlc_media_release)>
        media(libvlc_media_new_path(vlc.get(), nativePath.constData()), libvlc_media_release);
    if (!media) return unavailable("create WAV media", libvlc_errmsg());
    const std::unique_ptr<libvlc_media_player_t, decltype(&libvlc_media_player_release)>
        player(libvlc_media_player_new_from_media(media.get()), libvlc_media_player_release);
    if (!player) return unavailable("create libVLC player", libvlc_errmsg());

    Mucke::MediaPrivate::WasapiMonitor monitor;
    monitor.status = [](QString message) { std::puts(message.toUtf8().constData()); };
    monitor.setActive(true);
    int status = libvlc_media_player_play(player.get());
    if (status < 0) return unavailable("start libVLC playback", libvlc_errmsg());
    observe(monitor, "startup", 1300);

    const auto volume = [&](int value, const char *description) {
        if (libvlc_audio_set_volume(player.get(), value) < 0) {
            unavailable(description, libvlc_errmsg());
            status = -1;
        }
        return observe(monitor, description);
    };
    const auto full = volume(100, "volume 100%");
    const auto half = volume(50, "volume 50%");
    const auto lowVolume = volume(10, "volume 10%");
    const auto zero = volume(0, "volume 0%");
    const auto restored = volume(100, "volume restored");

    const std::unique_ptr<libvlc_equalizer_t, decltype(&libvlc_audio_equalizer_release)>
        eq(libvlc_audio_equalizer_new(), libvlc_audio_equalizer_release);
    if (!eq) return unavailable("create libVLC equalizer", libvlc_errmsg());
    // Die App verwendet die ISO-Frequenzen. Die beiden Testtöne entsprechen
    // den Bändern 4 und 8 (500 Hz und 8 kHz, nullbasiert).
    if (libvlc_audio_equalizer_set_amp_at_index(eq.get(), 10, 4) < 0
        || libvlc_audio_equalizer_set_amp_at_index(eq.get(), -10, 8) < 0
        || libvlc_media_player_set_equalizer(player.get(), eq.get()) < 0)
        return unavailable("apply libVLC equalizer", libvlc_errmsg());
    const auto equalized = observe(monitor, "equalizer", 1000);

    libvlc_media_player_set_pause(player.get(), 1);
    const auto paused = observe(monitor, "paused", 1000);
    libvlc_media_player_set_pause(player.get(), 0);
    const auto resumed = observe(monitor, "resumed", 1000);
    monitor.setActive(false);
    const auto inactive = observe(monitor, "monitor inactive", 0);
    libvlc_media_player_stop(player.get());

    const bool volumeWorks = audible(full) && audible(half) && audible(lowVolume) && audible(restored)
        && full.rms > half.rms && half.rms > lowVolume.rms && zero.rms < 0.001f;
    const bool eqWorks = audible(equalized)
        && equalized.lowBand * restored.highBand > 1.4f * equalized.highBand * restored.lowBand;
    return status >= 0 && volumeWorks && eqWorks && paused.rms < 0.001f
        && audible(resumed) && inactive.frames == 0 ? 0 : 1;
}
