#include "../processloopback.h"

#include <mmsystem.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {
using Mucke::MediaPrivate::ProcessLoopback;
using Clock = std::chrono::steady_clock;
constexpr int rate = ProcessLoopback::sampleRate;
constexpr double pi = 3.14159265358979323846;
constexpr std::array<int, 3> frequencies{470, 930, 1410};
constexpr std::size_t own = 0;
constexpr std::size_t foreign = 1;
constexpr std::size_t descendant = 2;
constexpr double required = 0.015;
constexpr double excluded = 0.002;

struct Wave {
    char riff[4] = {'R', 'I', 'F', 'F'};
    DWORD size = sizeof(Wave) - 8;
    char wave[4] = {'W', 'A', 'V', 'E'};
    char fmt[4] = {'f', 'm', 't', ' '};
    DWORD fmtSize = 16;
    WORD format = WAVE_FORMAT_PCM;
    WORD channels = 1;
    DWORD sampleRate = rate;
    DWORD bytesPerSecond = rate * sizeof(std::int16_t);
    WORD alignment = sizeof(std::int16_t);
    WORD bits = 16;
    char data[4] = {'d', 'a', 't', 'a'};
    DWORD dataSize = rate * sizeof(std::int16_t);
    std::array<std::int16_t, rate> samples{};
};
static_assert(offsetof(Wave, samples) == 44);

class Tone {
public:
    explicit Tone(int frequency) {
        for (std::size_t i = 0; i < wave.samples.size(); ++i)
            wave.samples[i] = static_cast<std::int16_t>(4400 * std::sin(2 * pi * frequency * i / rate));
    }

    ~Tone() { stop(); }

    bool start() {
        playing = PlaySoundW(reinterpret_cast<LPCWSTR>(&wave), nullptr, SND_ASYNC | SND_LOOP | SND_MEMORY | SND_NODEFAULT);
        if (!playing) std::puts("PlaySoundW failed");
        return playing;
    }

    void stop() {
        if (playing) PlaySoundW(nullptr, nullptr, 0);
        playing = false;
    }

private:
    Wave wave;
    bool playing = false;
};

class Child {
public:
    ~Child() {
        if (!process) return;
        if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
            TerminateProcess(process, 2);
            WaitForSingleObject(process, 2000);
        }
        CloseHandle(process);
    }

    bool start(const wchar_t *mode) {
        std::vector<wchar_t> path(32768);
        const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!length || length >= path.size()) return false;
        std::wstring command = L"\"" + std::wstring(path.data(), length) + L"\" " + mode;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION information{};
        if (!CreateProcessW(path.data(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                &startup, &information)) {
            std::printf("CreateProcessW failed: %lu\n", GetLastError());
            return false;
        }
        process = information.hProcess;
        CloseHandle(information.hThread);
        return true;
    }

    int wait(DWORD timeout) {
        DWORD code = 2;
        if (WaitForSingleObject(process, timeout) != WAIT_OBJECT_0 || !GetExitCodeProcess(process, &code))
            return 2;
        return static_cast<int>(code);
    }

private:
    HANDLE process = nullptr;
};

struct Measurement {
    std::size_t frames = 0;
    double square = 0;
    std::array<double, frequencies.size()> sine{};
    std::array<double, frequencies.size()> cosine{};

    void add(const std::int16_t *samples, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i, ++frames) {
            if (!samples) continue;
            const double value = (samples[2 * i] + samples[2 * i + 1]) / 65536.0;
            square += value * value;
            for (std::size_t f = 0; f < frequencies.size(); ++f) {
                const double phase = 2 * pi * frequencies[f] * (frames % rate) / rate;
                sine[f] += value * std::sin(phase);
                cosine[f] += value * std::cos(phase);
            }
        }
    }

    double strength(std::size_t f) const {
        return frames ? 2 * std::hypot(sine[f], cosine[f]) / frames : 0;
    }

    double rms() const { return frames ? std::sqrt(square / frames) : 0; }
};

bool observe(ProcessLoopback &input, const char *description, int expected) {
    using namespace std::chrono_literals;
    const auto begin = Clock::now();
    bool ready = false;
    Measurement measurement;
    while (Clock::now() - begin < 1600ms) {
        const bool measuring = Clock::now() - begin > 700ms;
        const auto result = input.poll([&](const std::int16_t *pcm, std::size_t count, bool) {
            if (measuring) measurement.add(pcm, count);
        });
        if (FAILED(result)) {
            std::printf("%s: WASAPI failed (0x%08lX)\n", description, static_cast<unsigned long>(result));
            return false;
        }
        ready |= measuring && result == S_OK;
        Sleep(8);
    }

    std::printf("%s: frames=%zu rms=%.5f own=%.5f foreign=%.5f child=%.5f\n", description,
        measurement.frames, measurement.rms(), measurement.strength(own),
        measurement.strength(foreign), measurement.strength(descendant));
    if (!ready) return false;
    if (expected < 0 && measurement.rms() >= excluded) return false;
    if (expected >= 0 && measurement.frames < rate / 2) return false;
    for (std::size_t f = 0; f < frequencies.size(); ++f) {
        const double strength = measurement.strength(f);
        if (static_cast<int>(f) == expected ? strength < required : strength >= excluded) return false;
    }
    return true;
}

bool startOwn(ProcessLoopback &input) {
    const auto result = input.start(GetCurrentProcessId());
    if (FAILED(result)) std::printf("Process Loopback activation failed (0x%08lX)\n", static_cast<unsigned long>(result));
    return SUCCEEDED(result);
}
}

int wmain(int argc, wchar_t **argv) {
    if (argc == 2 && std::wstring(argv[1]) == L"--tone") {
        Tone tone(frequencies[descendant]);
        if (!tone.start()) return 2;
        Sleep(5000);
        return 0;
    }
    if (argc == 2 && std::wstring(argv[1]) == L"--capture") {
        ProcessLoopback input;
        if (!startOwn(input) || !observe(input, "unrelated audio only", -1)) return 1;
        Tone tone(frequencies[own]);
        if (!tone.start() || !observe(input, "own and unrelated audio", own)) return 1;
        tone.stop();
        if (!observe(input, "own stopped, unrelated audio continues", -1)) return 1;
        Child child;
        if (!child.start(L"--tone") || !observe(input, "child and unrelated audio", descendant)) return 1;
        return 0;
    }
    if (argc != 1) return 2;

    Tone tone(frequencies[foreign]);
    ProcessLoopback input;
    if (!tone.start() || !startOwn(input) || !observe(input, "unrelated renderer positive control", foreign)) return 1;
    input.stop();
    Child target;
    if (!target.start(L"--capture")) return 2;
    return target.wait(15000);
}
