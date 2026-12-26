#pragma once

#include "../../linux/src/media/pcmanalysis_p.h"
#include <cstdint>

namespace Mucke::MediaPrivate {

// Der virtuelle WASAPI-Eingang liefert Stereo-PCM16. Die Analyse bekommt
// Mono bei 48 kHz. Die Phase bleibt über Paketgrenzen exakt in Ganzzahlen.
class ProcessPcm {
public:
    explicit ProcessPcm(int inputRate) : rate(inputRate) {}

    void reset() {
        nextOutput = 0;
        analysis.reset();
    }

    void add(const std::int16_t *samples, std::size_t frames) {
        constexpr std::size_t maximumFrames = PcmAnalysis::windowSize * 2;
        if (frames > maximumFrames) {
            if (samples) samples += (frames - maximumFrames) * 2;
            frames = maximumFrames;
            reset();
        }
        for (std::size_t i = 0; i < frames; ++i) {
            const float current = samples ? (samples[2 * i] + samples[2 * i + 1]) / 65536.0f : 0;
            if (!nextOutput) {
                analysis.add(current);
                nextOutput = rate;
            } else {
                while (nextOutput <= PcmAnalysis::sampleRate) {
                    const float fraction = float(nextOutput) / PcmAnalysis::sampleRate;
                    analysis.add(previous + (current - previous) * fraction);
                    nextOutput += rate;
                }
                nextOutput -= PcmAnalysis::sampleRate;
            }
            previous = current;
        }
    }

    bool ready() const { return analysis.ready(); }
    PcmFrame frame() const { return analysis.frame(); }

private:
    const int rate;
    PcmAnalysis analysis;
    float previous = 0;
    int nextOutput = 0;
};

}
