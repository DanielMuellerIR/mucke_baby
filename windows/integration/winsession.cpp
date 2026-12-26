#include "winsession.h"
#include <QDebug>
#include <qt_windows.h>

namespace Mucke {
namespace {
constexpr wchar_t windowClass[] = L"MuckeBaby.SessionMonitor";
}

class WindowsSessionMonitor::Impl {
public:
    Impl(SleepHandler sleep, EndHandler end) : sleep(std::move(sleep)), end(std::move(end)) {
        const auto module = GetModuleHandleW(nullptr);
        WNDCLASSW type{};
        type.hInstance = module;
        type.lpszClassName = windowClass;
        type.lpfnWndProc = windowProc;
        if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            qWarning("Cannot register Windows session monitor (%lu)", GetLastError());
            return;
        }
        // Ein unsichtbares Top-Level-Fenster erhält Sitzungsende-Broadcasts
        // auch wenn Qt ohne sichtbares Fenster oder nur im Tray läuft.
        window = CreateWindowExW(0, windowClass, L"", WS_POPUP, 0, 0, 0, 0,
                                  nullptr, nullptr, module, this);
        if (!window) {
            qWarning("Cannot create Windows session monitor (%lu)", GetLastError());
            return;
        }
        powerRegistration = RegisterSuspendResumeNotification(window, DEVICE_NOTIFY_WINDOW_HANDLE);
        if (!powerRegistration) qWarning("Cannot register for Windows suspend/resume (%lu)", GetLastError());
    }

    ~Impl() {
        if (powerRegistration) UnregisterSuspendResumeNotification(powerRegistration);
        if (window) DestroyWindow(window);
    }

    bool isAvailable() const { return window && powerRegistration; }

private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto create = reinterpret_cast<const CREATESTRUCTW *>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto *monitor = reinterpret_cast<Impl *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        return monitor ? monitor->handle(window, message, wParam, lParam)
                       : DefWindowProcW(window, message, wParam, lParam);
    }

    LRESULT handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_QUERYENDSESSION) return TRUE;
        if (message == WM_ENDSESSION) {
            if (wParam && !ending) {
                ending = true;
                if (end) end();
            }
            return 0;
        }
        if (message == WM_POWERBROADCAST) {
            if (wParam == PBT_APMSUSPEND) {
                updateSleep(true);
                return TRUE;
            }
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                updateSleep(false);
                return TRUE;
            }
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    void updateSleep(bool sleeping) {
        if (ending || sleeping == asleep) return;
        asleep = sleeping;
        if (sleep) sleep(sleeping);
    }

    SleepHandler sleep;
    EndHandler end;
    HWND window = nullptr;
    HPOWERNOTIFY powerRegistration = nullptr;
    bool ending = false;
    bool asleep = false;
};

WindowsSessionMonitor::WindowsSessionMonitor(SleepHandler sleep, EndHandler end)
    : d(std::make_unique<Impl>(std::move(sleep), std::move(end))) {}
WindowsSessionMonitor::~WindowsSessionMonitor() = default;
bool WindowsSessionMonitor::isAvailable() const { return d->isAvailable(); }
}
