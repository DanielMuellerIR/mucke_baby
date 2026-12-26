#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "startup.h"

#include <charconv>
#include <cstdint>

namespace Mucke {

void signalWindowsUpdateReady() {
    char value[32];
    const auto length = GetEnvironmentVariableA("MUCKE_WINDOWS_STARTUP_EVENT", value, sizeof(value));
    SetEnvironmentVariableW(L"MUCKE_WINDOWS_STARTUP_EVENT", nullptr);
    if (length == 0 || length >= sizeof(value)) return;

    std::uintptr_t handle = 0;
    const auto result = std::from_chars(value, value + length, handle);
    if (result.ec == std::errc{} && result.ptr == value + length && handle != 0) {
        const auto event = reinterpret_cast<HANDLE>(handle);
        if (SetEvent(event)) CloseHandle(event);
    }
}

}
