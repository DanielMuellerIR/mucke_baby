#pragma once

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace Mucke::MediaPrivate {

// Alle Aufrufe einschließlich Destruktor gehören zum selben MTA-Thread.
class ProcessLoopback {
public:
    static constexpr int sampleRate = 44100;
    static constexpr int channels = 2;
    // nullptr kennzeichnet echte Stille. Der Block gehört WASAPI und gilt nur
    // für die Dauer des Callbacks. discontinuity markiert eine Abtastlücke.
    using Samples = std::function<void(const std::int16_t *, std::size_t, bool discontinuity)>;

    ProcessLoopback();
    ~ProcessLoopback();
    HRESULT start(DWORD processID);
    // S_FALSE solange die asynchrone Aktivierung noch läuft, S_OK bei Aufnahme.
    HRESULT poll(const Samples &samples);
    void stop();

private:
    class Impl;
    std::unique_ptr<Impl> d;
};

}
