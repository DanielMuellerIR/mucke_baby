#pragma once

#include <string>
#include <vector>

namespace Mucke {

// Erst melden, wenn Daten, Steuerung und Wiedergabe bereit sind, auch ohne Fenster.
void signalWindowsUpdateReady();

inline constexpr char windowsUpdateRestartArgument[] = "--mucke-restart-after-exit";
bool scheduleWindowsUpdateRestart(const std::vector<std::wstring> &arguments);
int runWindowsUpdateRestart(const std::vector<std::wstring> &arguments);

}
