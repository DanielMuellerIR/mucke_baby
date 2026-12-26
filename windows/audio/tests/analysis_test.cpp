#include "../processpcm_p.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>

namespace {
using Mucke::MediaPrivate::PcmAnalysis;
using Mucke::MediaPrivate::PcmFrame;
using Mucke::MediaPrivate::ProcessPcm;

constexpr int inputRate = 44100;
constexpr double pi = 3.14159265358979323846;

bool silent(const PcmFrame &frame) {
    return frame.rms == 0
        && std::all_of(frame.waveform.begin(), frame.waveform.end(), [](float v) { return v == 0; })
        && std::all_of(frame.spectrum.begin(), frame.spectrum.end(), [](float v) { return v == 0; });
}

bool check(bool condition, const char *name) {
    if (!condition) std::fprintf(stderr, "%s failed\n", name);
    return condition;
}

bool tone(int frequency) {
    ProcessPcm windows(inputRate);
    std::array<std::int16_t, inputRate / 10 * 2> stereo{};
    for (std::size_t i = 0; i < stereo.size() / 2; ++i) {
        const auto value = static_cast<std::int16_t>(16384 * std::sin(2 * pi * frequency * i / inputRate));
        stereo[2 * i] = value;
        stereo[2 * i + 1] = value;
    }
    // Unterschiedliche Blockgrenzen dürfen weder Frequenz noch Phase ändern.
    ProcessPcm other(inputRate);
    for (std::size_t i = 0; i < stereo.size() / 2;) {
        const auto count = std::min<std::size_t>(137, stereo.size() / 2 - i);
        windows.add(stereo.data() + 2 * i, count);
        i += count;
    }
    for (std::size_t i = 0; i < stereo.size() / 2;) {
        const auto count = std::min<std::size_t>(251, stereo.size() / 2 - i);
        other.add(stereo.data() + 2 * i, count);
        i += count;
    }

    const auto frame = windows.frame();
    const auto split = other.frame();
    const auto peak = std::max_element(frame.spectrum.begin(), frame.spectrum.end());
    const auto bin = peak - frame.spectrum.begin() + 1;
    return check(windows.ready() && frame.rms > 0.25f && frame.rms < 0.37f, "resampled RMS")
        && check(std::abs(bin * double(PcmAnalysis::sampleRate) / PcmAnalysis::windowSize - frequency) < 30,
            "spectrum frequency")
        && check(frame.waveform == split.waveform && frame.spectrum == split.spectrum && frame.rms == split.rms,
            "packet-independent resampling");
}

bool silenceAndReset() {
    ProcessPcm windows(inputRate);
    std::array<std::int16_t, 3200> samples;
    samples.fill(16384);
    windows.add(samples.data(), samples.size() / 2);
    if (!check(windows.ready() && windows.frame().rms == 0.5f, "constant PCM")) return false;

    windows.reset();
    windows.add(nullptr, 100);
    if (!check(!windows.ready() && silent(windows.frame()), "packet gap")) return false;
    windows.add(nullptr, 1600);
    if (!check(windows.ready() && silent(windows.frame()), "WASAPI silent packet")) return false;

    // Gleiche Gegenphasensignale ergeben echtes Nullsignal im Mono-Visualizer.
    for (std::size_t i = 1; i < samples.size(); i += 2) samples[i] = -16384;
    windows.add(samples.data(), samples.size() / 2);
    if (!check(silent(windows.frame()), "stereo downmix")) return false;

    PcmAnalysis mono;
    for (std::size_t i = 0; i < PcmAnalysis::windowSize; ++i)
        mono.add(std::numeric_limits<float>::quiet_NaN());
    return check(mono.ready() && silent(mono.frame()), "non-finite Pulse sample");
}
}

int main() {
    if (!tone(470) || !tone(12000) || !silenceAndReset()) return 1;
    std::puts("PCM analysis passed");
    return 0;
}
