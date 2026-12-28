#pragma once

#include <filesystem>

namespace Mucke::WindowsInstall {

struct InstallState;

// Der Aufrufer hält die Startsperre. Der bestätigte Zustand ist bereits auf
// Platte, bevor Dateien einer älteren Paketversion entfernt werden.
void retireVersions(const std::filesystem::path &root, const InstallState &state);
// Die Deinstallation hält Start- und Zustandssperre.
void removePackages(const std::filesystem::path &root);

}
