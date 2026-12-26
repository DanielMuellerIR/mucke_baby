#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>

namespace Mucke::MediaPrivate {

struct PcmFrame {
    std::array<float, 256> waveform{};
    std::array<float, 512> spectrum{};
    float rms = 0;
};

// Der Visualizer erwartet 48 kHz, ein Hann-Fenster über 1024 Mono-Samples
// und FFT-Bins ohne Gleichanteil. Die Audioquelle bleibt Sache der Plattform.
class PcmAnalysis {
public:
    static constexpr int sampleRate = 48000;
    static constexpr std::size_t windowSize = 1024;

    void reset() {
        next = 0;
        available = 0;
    }

    void add(float value) {
        samples[next] = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0;
        next = (next + 1) % windowSize;
        available = std::min(available + 1, windowSize);
    }

    bool ready() const { return available == windowSize; }

    PcmFrame frame() const {
        PcmFrame result;
        if (!ready()) return result;

        constexpr double pi = 3.14159265358979323846;
        std::array<std::complex<float>, windowSize> fft{};
        float square = 0;
        for (std::size_t i = 0; i < windowSize; ++i) {
            const float value = samples[(next + i) % windowSize];
            square += value * value;
            fft[i] = value * float(0.5 - 0.5 * std::cos(2 * pi * i / (windowSize - 1)));
            if (i % 4 == 0) result.waveform[i / 4] = value;
        }

        for (std::size_t i = 1, j = 0; i < fft.size(); ++i) {
            std::size_t bit = fft.size() >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(fft[i], fft[j]);
        }
        for (std::size_t length = 2; length <= fft.size(); length <<= 1) {
            const double angle = -2 * pi / static_cast<double>(length);
            const std::complex<float> base(static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)));
            for (std::size_t start = 0; start < fft.size(); start += length) {
                std::complex<float> factor(1, 0);
                for (std::size_t j = 0; j < length / 2; ++j) {
                    const auto even = fft[start + j];
                    const auto odd = fft[start + j + length / 2] * factor;
                    fft[start + j] = even + odd;
                    fft[start + j + length / 2] = even - odd;
                    factor *= base;
                }
            }
        }
        for (std::size_t i = 0; i < result.spectrum.size(); ++i)
            result.spectrum[i] = std::clamp(std::abs(fft[i + 1]) / 256.0f, 0.0f, 1.0f);
        result.rms = std::sqrt(square / windowSize);
        return result;
    }

private:
    std::array<float, windowSize> samples{};
    std::size_t next = 0;
    std::size_t available = 0;
};

}
