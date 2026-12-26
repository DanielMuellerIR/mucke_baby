#include "processloopback.h"

#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <wrl/implements.h>
#include <wrl/client.h>
#include <atomic>
#include <utility>

namespace Mucke::MediaPrivate {
namespace {
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::FtmBase;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

class Activation final : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
    IActivateAudioInterfaceCompletionHandler, FtmBase> {
public:
    HRESULT begin(DWORD processID, IActivateAudioInterfaceAsyncOperation **operation) {
        parameters.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        parameters.ProcessLoopbackParams.TargetProcessId = processID;
        parameters.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
        variant.vt = VT_BLOB;
        variant.blob.cbSize = sizeof(parameters);
        variant.blob.pBlobData = reinterpret_cast<BYTE *>(&parameters);
        // Nur den virtuellen Eingang verwenden, der den Prozessbaum filtert.
        return ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
            __uuidof(IAudioClient), &variant, this, operation);
    }

    IFACEMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation *operation) override {
        ComPtr<IUnknown> activated;
        HRESULT activation = E_FAIL;
        result = operation->GetActivateResult(&activation, activated.GetAddressOf());
        if (SUCCEEDED(result)) result = activation;
        if (SUCCEEDED(result)) result = activated ? activated.As(&client) : E_UNEXPECTED;
        done.store(true, std::memory_order_release);
        return S_OK;
    }

    HRESULT take(ComPtr<IAudioClient> &output) {
        if (!done.load(std::memory_order_acquire)) return S_FALSE;
        output = std::move(client);
        return result;
    }

private:
    AUDIOCLIENT_ACTIVATION_PARAMS parameters{};
    PROPVARIANT variant{};
    ComPtr<IAudioClient> client;
    HRESULT result = E_FAIL;
    std::atomic<bool> done{false};
};

HRESULT lastError() {
    const auto error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}
}

class ProcessLoopback::Impl {
public:
    ~Impl() { stop(); }

    HRESULT start(DWORD processID) {
        stop();
        if (!processID) return E_INVALIDARG;

        const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(hr)) return hr;
        initializedCOM = true;

        activation = Make<Activation>();
        if (!activation) { stop(); return E_OUTOFMEMORY; }
        const auto result = activation->begin(processID, operation.GetAddressOf());
        if (FAILED(result)) stop();
        return result;
    }

    HRESULT open() {
        if (!activation) return E_UNEXPECTED;
        auto hr = activation->take(client);
        if (hr == S_FALSE || FAILED(hr)) return hr;
        operation.Reset();
        activation.Reset();

        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event) return lastError();

        const WAVEFORMATEX format{WAVE_FORMAT_PCM, channels, sampleRate,
            sampleRate * channels * sizeof(std::int16_t), channels * sizeof(std::int16_t), 16, 0};
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
                | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
            0, 0, &format, nullptr);
        if (FAILED(hr)) return hr;
        hr = client->SetEventHandle(event);
        if (FAILED(hr)) return hr;
        hr = client->GetService(IID_PPV_ARGS(capture.GetAddressOf()));
        if (FAILED(hr)) return hr;
        hr = client->Start();
        started = SUCCEEDED(hr);
        return hr;
    }

    HRESULT poll(const Samples &samples) {
        if (!started) {
            const auto hr = open();
            if (hr != S_OK) {
                if (FAILED(hr)) stop();
                return hr;
            }
        }

        // Begrenzte Arbeit pro Tick, damit Netzwerk und libVLC bedienbar bleiben.
        // GetNextPacketSize liefert auch nach einer Abtastlücke den Fehlerstatus.
        for (int i = 0; i < 16; ++i) {
            UINT32 count = 0;
            auto hr = capture->GetNextPacketSize(&count);
            if (FAILED(hr)) { stop(); return hr; }
            if (!count) break;
            BYTE *data = nullptr;
            DWORD flags = 0;
            hr = capture->GetBuffer(&data, &count, &flags, nullptr, nullptr);
            if (FAILED(hr)) { stop(); return hr; }
            if (hr == AUDCLNT_S_BUFFER_EMPTY) break;
            const auto *pcm = flags & AUDCLNT_BUFFERFLAGS_SILENT
                ? nullptr : reinterpret_cast<const std::int16_t *>(data);
            samples(pcm, count, (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0);
            hr = capture->ReleaseBuffer(count);
            if (FAILED(hr)) { stop(); return hr; }
        }
        return S_OK;
    }

    void stop() {
        if (started) client->Stop();
        started = false;
        capture.Reset();
        client.Reset();
        // Windows hält den agilen Callback bis zum Abschluss der Aktivierung;
        // weder der Callback noch seine Parameter verweisen auf diesen Monitor.
        operation.Reset();
        activation.Reset();
        if (event) CloseHandle(event);
        event = nullptr;
        if (initializedCOM) CoUninitialize();
        initializedCOM = false;
    }

private:
    ComPtr<Activation> activation;
    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    HANDLE event = nullptr;
    bool started = false;
    bool initializedCOM = false;
};

ProcessLoopback::ProcessLoopback() : d(std::make_unique<Impl>()) {}
ProcessLoopback::~ProcessLoopback() = default;
HRESULT ProcessLoopback::start(DWORD processID) { return d->start(processID); }
HRESULT ProcessLoopback::poll(const Samples &samples) { return d->poll(samples); }
void ProcessLoopback::stop() { d->stop(); }

}
